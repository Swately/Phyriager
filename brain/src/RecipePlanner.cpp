// apps/voyager_agent/src/RecipePlanner.cpp
// FR-PHYRIAGER-11 (brain side) — the data-driven tech-tree planner. See RecipePlanner.hpp.
//
// Builds ONE phyriad::search::Graph of the crafting tree (cold) and answers "what is the next
// concrete step toward goal item X?" with COUNTED inventory. Two layers, both honest:
//   1) search::plan_backward over the AND-OR graph → reachability (honest no-plan if a needed
//      raw is neither craftable nor gatherable) — this is the data-driven replacement for the
//      hardcoded ladder, and the mandated consumer of the `search` pillar (D-12).
//   2) a recursive demand resolver over the RecipeBook + counts → the single concrete action
//      (Gather a raw / Craft a result / Done). It NEVER returns Craft unless every ingredient
//      slot's summed count (across a tag's members) and the 3x3-table prerequisite are satisfied
//      — the fix for bug 2 (the "≥1 plank" caps-bit firing a 4-plank table craft).
//
// Graph shape: item = OR node; recipe = AND node; a multi-choice slot (resolved tag) = an OR
// "group" node over its member items; a gatherable raw (logs/stone) = an AND "drop" leaf (zero
// ingredients → obtainable at cost 0, i.e. "go break a block").
//
// Dogmas: D-2 (graph/tables built once; plan_next is zero-alloc over the heap PIMPL's arenas),
// D-7 noexcept, D-12 (reuses search), D-13 honesty (public rules; counts only HUD-known items).
#include "voyager/RecipePlanner.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/SpeciesChoice.hpp"   // bug 1: canonical_species — deterministic Or-group resolution

#include <phyriad/search/Plan.hpp>   // Graph, SearchArena, PlanStep, plan_backward, NodeKind

#include <cstdio>    // std::snprintf
#include <cstring>   // std::strcmp, std::strlen, std::memcmp
#include <new>       // std::nothrow

namespace phyriad::voyager {

namespace {
namespace bk = phyriad::voyager::shm::block;
namespace ic = phyriad::voyager::shm::item;
using phyriad::search::NodeId;
using phyriad::search::kInvalidNode;
using phyriad::search::NodeKind;

constexpr std::uint32_t kMaxN      = 4096u;                 // item + group + recipe + drop nodes
constexpr std::uint32_t kMaxE      = 16384u;                // producer + ingredient + group edges
constexpr std::uint16_t kMaxItemId = ItemTable::kMaxItems;  // 1600
constexpr std::uint16_t kMaxGroups = 512u;                  // distinct resolved tag member-sets
constexpr int           kMaxDepth  = 24;                    // demand-recursion guard (anti-cycle)

// Graph node payload: kind (OR item vs AND recipe) + the item id (OR non-group) or group index.
struct PNode {
    std::uint8_t  kind     = 0u;       // 0 = OrItem (item or group), 1 = AndRecipe (recipe or drop)
    std::uint8_t  is_group = 0u;       // 1 = OrItem that is a tag-group (sat = Σ members)
    std::uint16_t item_id  = 0xFFFFu;  // OrItem non-group: the item id
    std::uint16_t group_idx= 0u;       // OrItem group: index into Impl::group_*
    std::uint16_t _pad     = 0u;
};
struct PEdge { std::uint32_t w = 0u; };   // unused by first-obtainable plan_backward; POD for Graph

using PGraph = phyriad::search::Graph<PNode, PEdge, kMaxN, kMaxE>;

bool ends_with(const char* s, const char* suf) noexcept {
    const std::size_t ls = std::strlen(s), lf = std::strlen(suf);
    return ls >= lf && std::strcmp(s + (ls - lf), suf) == 0;
}

// Classify a raw item the agent can GATHER by breaking a block (the only honest drops the early
// tree needs). block_cat drives the FOV-fan chop target; item_cat is the verifier's expectation.
struct Gat { std::uint8_t block_cat = 0u; std::uint16_t item_cat = 0u; bool valid = false; };
Gat classify_gather(const char* name) noexcept {
    if (!name || !name[0]) return {};
    if (ends_with(name, "_log") || ends_with(name, "_wood")) return { bk::LOG, ic::WOOD, true };
    static const char* const kStones[] = {
        "cobblestone", "stone", "cobbled_deepslate", "deepslate", "blackstone",
        "andesite", "diorite", "granite", "tuff"
    };
    for (const char* st : kStones) if (std::strcmp(name, st) == 0) return { bk::STONE, ic::STONE, true };
    return {};
}
} // namespace

// ── PIMPL: the big graph/arena live here, heap-allocated once (address-stable) ───────────────
struct RecipePlanner::Impl {
    const ItemTable*  items = nullptr;
    const RecipeBook* book  = nullptr;

    PGraph                              g;
    phyriad::search::SearchArena<kMaxN> arena;
    phyriad::search::PlanStep           steps[kMaxN];

    NodeId        item_node[kMaxItemId];                       // item_id -> node (kInvalidNode = absent)
    std::uint16_t group_members[kMaxGroups][RecipeBook::kMaxMembers];
    std::uint8_t  group_n[kMaxGroups];
    NodeId        group_node_id[kMaxGroups];
    std::uint16_t n_groups = 0u;

    Gat           gather_of[kMaxItemId];                       // raw-gather classification per item
    std::uint32_t counted[kMaxItemId];                         // inventory count by item id (per call)
    std::uint16_t table_item_id = ItemTable::kInvalidId;
    bool          built = false;

    // ── build helpers (cold) ─────────────────────────────────────────────────────────────────
    NodeId get_item_node(std::uint16_t id) noexcept {
        if (id >= kMaxItemId) return kInvalidNode;
        if (item_node[id] != kInvalidNode) return item_node[id];
        const NodeId n = g.add_node(PNode{ 0u, 0u, id, 0u, 0u });
        item_node[id] = n;
        return n;
    }
    NodeId get_group_node(const std::uint16_t* m, std::uint8_t n) noexcept {
        for (std::uint16_t gi = 0u; gi < n_groups; ++gi)
            if (group_n[gi] == n &&
                std::memcmp(group_members[gi], m, static_cast<std::size_t>(n) * sizeof(std::uint16_t)) == 0)
                return group_node_id[gi];
        if (n_groups >= kMaxGroups) return get_item_node(m[0]);   // cap fallback: treat as single
        const std::uint16_t gi = n_groups++;
        std::memcpy(group_members[gi], m, static_cast<std::size_t>(n) * sizeof(std::uint16_t));
        group_n[gi] = n;
        const NodeId gn = g.add_node(PNode{ 0u, 1u, 0xFFFFu, gi, 0u });
        group_node_id[gi] = gn;
        if (gn != kInvalidNode)
            for (std::uint8_t k = 0u; k < n; ++k) {
                const NodeId mem = get_item_node(m[k]);
                if (mem != kInvalidNode) g.add_edge(gn, mem, PEdge{});
            }
        return gn;
    }

    // ── plan_backward callbacks (captureless; ctx = this) ────────────────────────────────────
    static bool sat_cb(NodeId nid, void* ctx) noexcept {
        const Impl* im = static_cast<const Impl*>(ctx);
        const PNode& nd = im->g.node(nid);
        if (nd.kind != 0u) return false;                        // recipe / drop: never "already had"
        if (nd.is_group) {
            std::uint32_t sum = 0u;
            const std::uint8_t gn = im->group_n[nd.group_idx];
            for (std::uint8_t k = 0u; k < gn; ++k)
                sum += im->counted[im->group_members[nd.group_idx][k]];
            return sum >= 1u;
        }
        return nd.item_id < kMaxItemId && im->counted[nd.item_id] >= 1u;
    }
    static NodeKind kind_cb(NodeId nid, void* ctx) noexcept {
        return static_cast<const Impl*>(ctx)->g.node(nid).kind ? NodeKind::AndRecipe : NodeKind::OrItem;
    }

    // ── demand resolver (the bug-2 fix; reads counts, never mutates) ───────────────────────────
    std::uint32_t counted_slot(const CraftRecipeSlot& sl) const noexcept {
        std::uint32_t s = 0u;
        for (std::uint8_t k = 0u; k < sl.n_members; ++k) {
            const std::uint16_t id = sl.members[k];
            if (id < kMaxItemId) s += counted[id];
        }
        return s;
    }
    bool craftable_now(std::uint16_t id) const noexcept {
        const CraftRecipe* R = book->recipe_for_result(id);
        if (!R) return false;
        if (R->needs_table && table_item_id != ItemTable::kInvalidId && table_item_id < kMaxItemId
            && counted[table_item_id] < 1u) return false;
        for (std::uint8_t s = 0u; s < R->n_slots; ++s)
            if (counted_slot(R->slots[s]) < R->slots[s].count) return false;
        return true;
    }
    // BUG 1: resolve an Or-group (a #tag / wood family) to a CONCRETE species deterministically.
    // Choice order (honest, no randomness): CRAFTABLE-NOW (ingredients in hand) → already HELD →
    // gatherable raw → has a producing recipe → the CANONICAL default (oak). Producible-now leads
    // because choose_member only runs on a DEFICIT and any held amount is already counted toward it
    // (a #tag slot sums ALL members via counted_slot) — so holding oak_log makes the planner pick
    // oak_planks, and holding 3 birch_planks but no birch_log no longer dead-ends on "gather
    // birch_log": it makes the 4th plank from the oak_log in hand (mixed planks craft the table).
    std::uint16_t choose_member(const CraftRecipeSlot& sl) const noexcept {
        const std::uint16_t oak = canonical_species(sl, *items);             // oak family, or members[0]
        const auto held    = [&](std::uint16_t id) noexcept { return id < kMaxItemId && counted[id] > 0u; };
        const auto raw_gat = [&](std::uint16_t id) noexcept {
            return gather_of[id].valid && book->recipe_for_result(id) == nullptr; };
        // 1) craftable now from ingredients in hand (canonical oak first) — e.g. oak_log → oak_planks.
        //    Leads because the deficit must be PRODUCED; merely-held-but-unproducible (birch_planks with
        //    no birch_log) would dead-end, and the held amount is already counted toward `have`.
        if (craftable_now(oak)) return oak;
        for (std::uint8_t k = 0u; k < sl.n_members; ++k) if (craftable_now(sl.members[k])) return sl.members[k];
        // 2) already held (a held raw to gather more of, or a held species we'll obtain the deficit of)
        if (held(oak)) return oak;
        for (std::uint8_t k = 0u; k < sl.n_members; ++k) if (held(sl.members[k])) return sl.members[k];
        // 3) a gatherable raw with no producing recipe (e.g. the log under a plank)
        if (raw_gat(oak)) return oak;
        for (std::uint8_t k = 0u; k < sl.n_members; ++k) if (raw_gat(sl.members[k])) return sl.members[k];
        // 4) has a producing recipe (reachable, deeper) — canonical-first
        if (book->recipe_for_result(oak) != nullptr) return oak;
        for (std::uint8_t k = 0u; k < sl.n_members; ++k)
            if (book->recipe_for_result(sl.members[k]) != nullptr) return sl.members[k];
        // 5) last resort: the canonical default (deterministic, not the alphabetical members[0])
        return oak;
    }
    PlanDecision obtain(std::uint16_t want, std::uint32_t deficit, int depth) const noexcept {
        PlanDecision d{};
        d.want_item_id = want;
        if (depth > kMaxDepth || want >= kMaxItemId) { d.kind = PlanKind::NoPlan; return d; }
        const CraftRecipe* R = book->recipe_for_result(want);
        if (!R) {                                               // raw material — gather it if we can
            const Gat& gt = gather_of[want];
            if (gt.valid) {
                d.kind = PlanKind::Gather;
                d.gather_block_cat = gt.block_cat;
                d.gather_item_cat  = gt.item_cat;
                d.need = deficit; d.have = counted[want];
            } else {
                d.kind = PlanKind::NoPlan;
            }
            return d;
        }
        // A 3x3 recipe (Σ slot.count > 4, e.g. a tool) needs a crafting table present first.
        if (R->needs_table && table_item_id != ItemTable::kInvalidId && table_item_id < kMaxItemId
            && counted[table_item_id] < 1u)
            return obtain(table_item_id, 1u, depth + 1);
        const std::uint32_t rc      = R->result_count > 0u ? R->result_count : 1u;
        const std::uint32_t batches = (deficit + rc - 1u) / rc;
        for (std::uint8_t s = 0u; s < R->n_slots; ++s) {
            const std::uint32_t have = counted_slot(R->slots[s]);
            const std::uint32_t need = static_cast<std::uint32_t>(R->slots[s].count) * batches;
            if (have < need)                                    // ingredient short → go obtain more FIRST
                return obtain(choose_member(R->slots[s]), need - have, depth + 1);
        }
        d.kind = PlanKind::Craft;                               // every slot satisfied by count → craft
        d.craft_item_id = want; d.need = deficit; d.have = counted[want];
        return d;
    }
};

RecipePlanner::~RecipePlanner() noexcept { delete impl_; }

bool RecipePlanner::build(const ItemTable& items, const RecipeBook& book) noexcept {
    if (impl_) return impl_->built;
    impl_ = new (std::nothrow) Impl();
    if (!impl_) return false;
    Impl& im = *impl_;
    im.items = &items;
    im.book  = &book;
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) {
        im.item_node[i] = kInvalidNode;
        im.gather_of[i] = Gat{};
        im.counted[i]   = 0u;
    }
    if (!items.loaded() || book.count() == 0u) { im.built = false; return false; }
    im.table_item_id = items.id_of("crafting_table");

    // 1) recipe AND-nodes + producer edge (result→recipe) + ingredient edges (recipe→slot target)
    for (std::uint16_t ri = 0u; ri < book.count(); ++ri) {
        const CraftRecipe& r = book.recipe(ri);
        const NodeId rnode = im.g.add_node(PNode{ 1u, 0u, 0xFFFFu, 0u, 0u });
        if (rnode == kInvalidNode) break;                       // node cap — stop (early tree unaffected)
        const NodeId res = im.get_item_node(r.result_id);
        if (res != kInvalidNode) im.g.add_edge(res, rnode, PEdge{});
        for (std::uint8_t s = 0u; s < r.n_slots; ++s) {
            const CraftRecipeSlot& sl = r.slots[s];
            NodeId tgt = kInvalidNode;
            if (sl.n_members == 1u)      tgt = im.get_item_node(sl.members[0]);
            else if (sl.n_members > 1u)  tgt = im.get_group_node(sl.members, sl.n_members);
            if (tgt != kInvalidNode) im.g.add_edge(rnode, tgt, PEdge{});
        }
    }
    // 2) gatherable raws: a drop AND-leaf (zero ingredients → obtainable) for each referenced
    //    item that is gatherable AND has no producing recipe. Also records gather_of for ALL items.
    for (std::uint16_t id = 0u; id < kMaxItemId; ++id) {
        if (im.item_node[id] == kInvalidNode) continue;
        const Gat gt = classify_gather(items.name_of(id));
        im.gather_of[id] = gt;
        if (gt.valid && book.recipe_for_result(id) == nullptr) {
            const NodeId drop = im.g.add_node(PNode{ 1u, 0u, 0xFFFFu, 0u, 0u });
            if (drop != kInvalidNode) im.g.add_edge(im.item_node[id], drop, PEdge{});
        }
    }
    im.g.finalize();
    im.built = true;
    return true;
}

bool RecipePlanner::ready() const noexcept { return impl_ && impl_->built; }

PlanDecision RecipePlanner::plan_next(const shm::RawPerception& p,
                                      std::uint16_t goal_item_id) const noexcept {
    PlanDecision d{};
    if (!impl_ || !impl_->built) {
        std::snprintf(d.digest, sizeof(d.digest), "planner not built");
        return d;
    }
    Impl& im = *impl_;

    // Count the inventory by FINE item id (Σ count over slots) — the bug-2-defeating measurement.
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) im.counted[i] = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxInv; ++i) {
        const auto& s = p.inv[i];
        if (s.count == 0u) continue;
        if (s.item_id < kMaxItemId) im.counted[s.item_id] += s.count;
    }

    const char* gname = im.items->name_of(goal_item_id);
    if (goal_item_id < kMaxItemId && im.counted[goal_item_id] >= 1u) {
        d.kind = PlanKind::Done; d.want_item_id = goal_item_id; d.have = im.counted[goal_item_id];
        std::snprintf(d.digest, sizeof(d.digest), "have %s", gname);
        return d;
    }

    // Reachability via search::plan_backward (the mandated `search` consumer + honest no-plan).
    const NodeId gnode = (goal_item_id < kMaxItemId) ? im.item_node[goal_item_id] : kInvalidNode;
    bool reachable = false;
    if (gnode != kInvalidNode) {
        std::uint32_t nplan = 0u;
        reachable = phyriad::search::plan_backward(im.g, gnode, &Impl::sat_cb, &Impl::kind_cb,
                                                   &im, im.arena, im.steps, &nplan);
    }
    if (!reachable) {
        d.kind = PlanKind::NoPlan; d.want_item_id = goal_item_id;
        std::snprintf(d.digest, sizeof(d.digest), "cannot reach %s", gname);
        return d;
    }

    // Concrete next step with counts.
    d = im.obtain(goal_item_id, 1u, 0);
    const char* wname = im.items->name_of(d.want_item_id);
    switch (d.kind) {
        case PlanKind::Gather: {
            const char* what = (d.gather_item_cat == ic::WOOD)  ? "wood"
                             : (d.gather_item_cat == ic::STONE) ? "stone" : wname;
            std::snprintf(d.digest, sizeof(d.digest), "make %s: gather %s (need %u %s, have %u)",
                          gname, what, static_cast<unsigned>(d.need), wname,
                          static_cast<unsigned>(d.have));
            break;
        }
        case PlanKind::Craft:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: craft %s now (counts ok)", gname, wname);
            break;
        case PlanKind::Done:
            std::snprintf(d.digest, sizeof(d.digest), "have %s", gname);
            break;
        default:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: blocked (need %s)", gname, wname);
            break;
    }
    return d;
}

std::uint32_t RecipePlanner::count_item(const shm::RawPerception& p, std::uint16_t item_id) noexcept {
    std::uint32_t n = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxInv; ++i)
        if (p.inv[i].count > 0u && p.inv[i].item_id == item_id) n += p.inv[i].count;
    return n;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
