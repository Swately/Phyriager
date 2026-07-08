// apps/voyager_agent/src/WorldGraph.cpp
// WorldModel Foundation A (brain side) — the unified game-knowledge graph. See WorldGraph.hpp.
//
// Generalises FR-PHYRIAGER-11: one search::Graph whose item nodes are an OR over every PRODUCER —
// Craft (RecipeBook kind=Craft) / Smelt (cooking recipes) / Mine (block_drops + block_table tier) /
// MobDrop (entity_drops) / Gather (hand-breakable raws). search::plan_backward gates reachability;
// a count-aware recursive resolver picks the next primitive, never firing a step whose counted
// prerequisites (ingredients / input+fuel+furnace / tool-tier / table) aren't met. Honesty: public
// rules only; an out-of-sight mine target → Locate(dig-to-Y), never a vein coordinate (§0 of the plan).
//
// Modeling note (implementer's resolution of the §A.1 prose vs POD): the PNode POD is {PKind,id}; we
// use PKind::Item for both items and synthetic OR-groups (id≥kGroupBase) and PKind::AndStep for every
// producer (craft/smelt/mine/mobdrop/gather). Block/Mob/Advancement do not need their own graph nodes:
// a mine/mob producer is an AndStep that yields the item directly, and advancements are a separate
// goal layer (next_goal_item) — a valid AND-OR shape that keeps plan_backward the reachability engine.
//
// Dogmas: D-2 (built once cold; plan() zero-alloc over the PIMPL arenas), D-4 fixed caps, D-7 noexcept,
// D-12 (reuses search + the FR-9/10/11 tables), D-13/honesty.
#include "voyager/WorldGraph.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/SpeciesChoice.hpp"   // bug 1: canonical_species — deterministic Or-group resolution

#include <phyriad/search/Plan.hpp>

#include <cstdio>
#include <cstdlib>   // std::atoi
#include <cstring>
#include <new>

namespace phyriad::voyager {

namespace {
namespace bk = phyriad::voyager::shm::block;
namespace ic = phyriad::voyager::shm::item;
using phyriad::search::NodeId;
using phyriad::search::kInvalidNode;
using phyriad::search::NodeKind;

constexpr std::uint32_t kMaxN      = 16384u;
constexpr std::uint32_t kMaxE      = 131072u;
constexpr std::uint16_t kMaxItemId = ItemTable::kMaxItems;   // 1600
constexpr std::uint16_t kGroupBase = 40000u;                 // item-id ≥ this ⇒ a synthetic OR-group
constexpr std::uint16_t kMaxGroups = 1024u;
constexpr std::uint16_t kMaxBlocks = 1400u;
constexpr std::uint16_t kMaxMobs   = 256u;
constexpr std::uint16_t kMaxAdv    = 96u;
constexpr int           kMaxDepth  = 32;

enum class PKind : std::uint8_t { Item, Block, Mob, Advancement, AndStep };
struct PNode { std::uint8_t kind; std::uint16_t id; };                 // id<kGroupBase item, ≥ group
// Phase C: `method` (ObtainMethod) is set on a PRODUCER edge (item OR-node → its AndStep) so the
// risk-aware WeightFn can price it; other edges (step→ingredient, group→member) leave method=None.
struct PEdge { std::uint8_t kind; std::uint16_t count; std::uint16_t prereq_id; std::uint8_t prereq_kind;
               std::uint8_t method; };
using PGraph = phyriad::search::Graph<PNode, PEdge, kMaxN, kMaxE>;

// Phase C risk model (PHYRIAGER_OBTAIN_MASTER_PLAN §4 / IMPLEMENTATION_STRATEGIES §3.2): base cost +
// inherent risk per method, data-derived (NOT per-goal). The WeightFn inflates the risky branch when
// the agent's PERCEIVED safety is low → a fresh agent branch-mines; a well-equipped one may dig down.
constexpr float kRiskWeight = 8.0f;    // how hard low safety penalises a risky method
inline std::uint8_t method_u8(ObtainMethod m) noexcept { return static_cast<std::uint8_t>(m); }

// File scratch (cold; BSS). The biggest world JSON (recipes) is ~326 KB; block_table ~205 KB.
char s_wg_buf[1024u * 1024u];

bool ends_with(const char* s, const char* suf) noexcept {
    const std::size_t ls = std::strlen(s), lf = std::strlen(suf);
    return ls >= lf && std::strcmp(s + (ls - lf), suf) == 0;
}
const char* tier_name(std::uint8_t rank) noexcept {
    switch (rank) { case 0: case 1: return "wooden"; case 2: return "stone";
                    case 3: return "iron"; case 4: return "diamond"; default: return "netherite"; }
}
// block tier word ("wood/stone/iron/diamond") → required tool rank (none → 0).
std::uint8_t block_tier_rank(const char* w) noexcept {
    if (!w) return 0u;
    if (std::strncmp(w, "wood", 4) == 0) return 1u;
    if (std::strncmp(w, "stone", 5) == 0) return 2u;
    if (std::strncmp(w, "iron", 4) == 0) return 3u;
    if (std::strncmp(w, "diamond", 7) == 0) return 4u;
    return 0u;
}
bool is_stone_family(const char* n) noexcept {
    static const char* const kS[] = { "stone","cobblestone","cobbled_deepslate","deepslate",
                                      "blackstone","andesite","diorite","granite","tuff" };
    for (const char* s : kS) if (std::strcmp(n, s) == 0) return true;
    return false;
}
std::uint8_t block_cat_of(const char* n) noexcept {
    if (ends_with(n, "_ore")) return bk::ORE;
    if (is_stone_family(n))   return bk::STONE;
    if (ends_with(n, "_log") || ends_with(n, "_wood")) return bk::LOG;
    return bk::SOLID;
}
std::uint16_t item_cat_of(const char* n) noexcept {
    if (ends_with(n, "_log") || ends_with(n, "_wood") || ends_with(n, "_planks") || std::strcmp(n, "stick") == 0)
        return ic::WOOD;
    if (is_stone_family(n)) return ic::STONE;
    if (ends_with(n, "_pickaxe") || ends_with(n, "_axe") || ends_with(n, "_sword")
        || ends_with(n, "_shovel") || ends_with(n, "_hoe")) return ic::TOOL;
    return ic::OTHER;
}
// Fuel burn units (items smelted per one item) — INLINE FIXTURE (fuels_<ver>.json not dumped yet).
std::uint32_t fuel_units_of(const char* n) noexcept {
    if (std::strcmp(n, "coal") == 0 || std::strcmp(n, "charcoal") == 0) return 8u;
    if (std::strcmp(n, "coal_block") == 0)  return 80u;
    if (std::strcmp(n, "blaze_rod") == 0)   return 12u;
    if (std::strcmp(n, "lava_bucket") == 0) return 100u;
    if (ends_with(n, "_log") || ends_with(n, "_wood") || ends_with(n, "_planks")) return 1u;  // 300t → 1 smelt
    return 0u;
}
// Read the FIRST quoted string after `key` (within [from,end)). Returns length or 0; writes to out.
std::size_t read_str_after(const char* key, const char* from, const char* end,
                           char* out, std::size_t cap) noexcept {
    const char* k = std::strstr(from, key);
    if (!k || k >= end) return 0u;
    const char* s = std::strchr(k + std::strlen(key), '"');
    if (!s || s >= end) return 0u;
    const char* e = std::strchr(s + 1, '"');
    if (!e || e > end) return 0u;
    std::size_t len = static_cast<std::size_t>(e - (s + 1));
    if (len >= cap) len = cap - 1u;
    std::memcpy(out, s + 1, len); out[len] = '\0';
    return len;
}
const char* match_close(const char* from, char open, char close) noexcept {
    int depth = 0;
    for (const char* p = from; *p; ++p) {
        if (*p == open) ++depth; else if (*p == close) { if (--depth == 0) return p; }
    }
    return nullptr;
}
std::size_t read_file(const char* path) noexcept {   // → s_wg_buf, returns bytes (0 on fail), NUL-terminated
    if (!path) return 0u;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return 0u;
    const std::size_t n = std::fread(s_wg_buf, 1u, sizeof(s_wg_buf) - 1u, f);
    std::fclose(f);
    s_wg_buf[n] = '\0';
    return n;
}
} // namespace

// ── PIMPL ────────────────────────────────────────────────────────────────────────────────────────
struct WorldGraph::Impl {
    const ItemTable*  items = nullptr;
    const RecipeBook* recipes = nullptr;

    PGraph                              g;
    phyriad::search::SearchArena<kMaxN> arena;
    phyriad::search::PlanStep           steps[kMaxN];

    NodeId        item_node[kMaxItemId];
    NodeId        group_node_id[kMaxGroups];
    std::uint16_t group_members[kMaxGroups][24];
    std::uint8_t  group_n[kMaxGroups];
    std::uint16_t n_groups = 0u;

    // per-item world facts
    std::uint32_t counted[kMaxItemId];          // filled per plan()
    std::uint32_t fuel_units[kMaxItemId];       // fixture
    std::uint16_t first_smelt_of[kMaxItemId];   // recipe idx of first Smelt/Blast producer (kInvalid)
    struct Mine { std::uint8_t valid; std::uint8_t block_cat; std::uint16_t item_cat;
                  std::uint8_t gated; std::uint8_t tier; std::int32_t locate_y; };
    Mine          mine_of[kMaxItemId];          // the block this item is broken from
    std::int16_t  mob_of[kMaxItemId];           // mob index that drops it (−1 none)

    char          mob_name[kMaxMobs][32];
    std::uint16_t n_mobs = 0u;

    struct Adv { char id[48]; char parent[48]; std::uint16_t crit[8]; std::uint8_t n_crit; };
    Adv           adv[kMaxAdv];
    std::uint16_t n_adv = 0u;

    std::uint16_t furnace_id = ItemTable::kInvalidId;
    std::uint16_t water_bucket_id = ItemTable::kInvalidId;   // Phase C: safety mitigator (MLG water)
    const shm::RawPerception* cur_perception = nullptr;      // Phase C: set per plan() for the WeightFn
    bool          built = false;

    // ── graph build helpers ────────────────────────────────────────────────────────────────────
    NodeId get_item_node(std::uint16_t id) noexcept {
        if (id >= kMaxItemId) return kInvalidNode;
        if (item_node[id] != kInvalidNode) return item_node[id];
        const NodeId n = g.add_node(PNode{ static_cast<std::uint8_t>(PKind::Item), id });
        item_node[id] = n;
        return n;
    }
    NodeId get_group_node(const std::uint16_t* m, std::uint8_t n) noexcept {
        for (std::uint16_t gi = 0u; gi < n_groups; ++gi)
            if (group_n[gi] == n &&
                std::memcmp(group_members[gi], m, static_cast<std::size_t>(n) * 2u) == 0)
                return group_node_id[gi];
        if (n_groups >= kMaxGroups || n > 24u) return n ? get_item_node(m[0]) : kInvalidNode;
        const std::uint16_t gi = n_groups++;
        std::memcpy(group_members[gi], m, static_cast<std::size_t>(n) * 2u);
        group_n[gi] = n;
        const NodeId gn = g.add_node(PNode{ static_cast<std::uint8_t>(PKind::Item),
                                            static_cast<std::uint16_t>(kGroupBase + gi) });
        group_node_id[gi] = gn;
        if (gn != kInvalidNode)
            for (std::uint8_t k = 0u; k < n; ++k) {
                const NodeId mem = get_item_node(m[k]);
                if (mem != kInvalidNode) g.add_edge(gn, mem, PEdge{});
            }
        return gn;
    }
    NodeId add_step() noexcept {
        return g.add_node(PNode{ static_cast<std::uint8_t>(PKind::AndStep), 0u });
    }
    // The set of <mine_tool> tools of rank ≥ T (T==0 → rank ≥ 1, i.e. any tier of that tool).
    NodeId tool_tier_group(const char* mine_tool, std::uint8_t T) noexcept {
        std::uint16_t mem[8]; std::uint8_t n = 0u;
        const std::uint8_t lo = (T < 1u) ? 1u : T;
        char nm[ItemTable::kMaxName];
        for (std::uint8_t r = lo; r <= 5u && n < 8u; ++r) {
            std::snprintf(nm, sizeof(nm), "%s_%s", tier_name(r), mine_tool);
            const std::uint16_t id = items->id_of(nm);
            if (id != ItemTable::kInvalidId) mem[n++] = id;
        }
        return n ? get_group_node(mem, n) : kInvalidNode;
    }

    // ── plan_backward callbacks (ctx = this) ────────────────────────────────────────────────────
    static bool sat_cb(NodeId nid, void* ctx) noexcept {
        const Impl* im = static_cast<const Impl*>(ctx);
        const PNode& nd = im->g.node(nid);
        if (nd.kind == static_cast<std::uint8_t>(PKind::AndStep)) return false;
        if (nd.id >= kGroupBase) {
            const std::uint16_t gi = static_cast<std::uint16_t>(nd.id - kGroupBase);
            std::uint32_t s = 0u;
            for (std::uint8_t k = 0u; k < im->group_n[gi]; ++k) s += im->counted[im->group_members[gi][k]];
            return s >= 1u;
        }
        return nd.id < kMaxItemId && im->counted[nd.id] >= 1u;
    }
    static NodeKind kind_cb(NodeId nid, void* ctx) noexcept {
        return static_cast<const Impl*>(ctx)->g.node(nid).kind == static_cast<std::uint8_t>(PKind::AndStep)
                   ? NodeKind::AndRecipe : NodeKind::OrItem;
    }

    // ── Phase C: perceived self-safety 0..1 (honest — own HUD only, no omniscience) ───────────────
    // armour points (HUD) + a water bucket held (lava/fall MLG) + current health. A fresh agent ≈ low;
    // a full-armour, water-bucket, full-hp agent ≈ 1. Pure, noexcept, fixed-cap over kMaxInv.
    float self_safety(const shm::RawPerception& p) const noexcept {
        auto clamp01 = [](float v) noexcept { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); };
        const float armor = clamp01(static_cast<float>(p.vitals.armor) / 20.0f);  // HUD armour points
        const float hp    = clamp01(p.health / 20.0f);
        bool water = false;
        if (water_bucket_id != ItemTable::kInvalidId)
            for (int i = 0; i < shm::RawPerception::kMaxInv; ++i)
                if (p.inv[i].count && p.inv[i].item_id == water_bucket_id) { water = true; break; }
        const float wb = water ? 1.0f : 0.0f;
        // Armour matters most for surviving a fall/mob; a water bucket negates fall/lava; hp is baseline.
        return clamp01(0.45f * armor + 0.30f * wb + 0.25f * hp);
    }

    // The risk-aware producer-edge weight (captureless; ctx = the Impl). Reads the edge's method and
    // the perceived safety → base_cost + kRiskWeight·risk·(1 − safety). plan_backward_cost minimises it.
    static float weight_cb(phyriad::search::EdgeId e, void* ctx) noexcept {
        const Impl* im = static_cast<const Impl*>(ctx);
        const PEdge& pe = im->g.edge_payload(e);
        float base, risk;
        switch (static_cast<ObtainMethod>(pe.method)) {
            case ObtainMethod::Craft: case ObtainMethod::Smelt:
            case ObtainMethod::Gather:      base = 1.0f; risk = 0.0f;  break;
            case ObtainMethod::MineBranch:  base = 4.0f; risk = 0.15f; break;  // slow, controlled tunnel
            case ObtainMethod::MineDigDown: base = 2.0f; risk = 0.85f; break;  // fast but lava/fall death
            case ObtainMethod::Hunt:        base = 3.0f; risk = 0.30f; break;
            default:                        base = 2.0f; risk = 0.20f; break;  // untagged (groups) — neutral
        }
        const float safety = im->cur_perception ? im->self_safety(*im->cur_perception) : 0.5f;
        return base + kRiskWeight * risk * (1.0f - safety);
    }

    // After plan_backward_cost, the ObtainMethod of the producer the cost-plan chose for `item_id`
    // (read from arena.came_from_ → the res→AndStep producer edge). 0/None if not solved/unknown.
    std::uint8_t chosen_method(std::uint16_t item_id) const noexcept {
        if (item_id >= kMaxItemId) return 0u;
        const NodeId itemN = item_node[item_id];
        if (itemN == kInvalidNode) return 0u;
        const NodeId chosen = arena.came_from_[itemN];
        if (chosen == kInvalidNode) return 0u;
        const auto nbrs = g.neighbors(itemN);
        for (std::uint32_t i = 0u; i < nbrs.size(); ++i)
            if (nbrs[i].to == chosen) return nbrs[i].edge->method;
        return 0u;
    }

    // ── resolver helpers (read counts; never mutate) ────────────────────────────────────────────
    std::uint32_t counted_slot(const CraftRecipeSlot& sl) const noexcept {
        std::uint32_t s = 0u;
        for (std::uint8_t k = 0u; k < sl.n_members; ++k)
            if (sl.members[k] < kMaxItemId) s += counted[sl.members[k]];
        return s;
    }
    std::uint32_t fuel_units_avail() const noexcept {
        std::uint32_t u = 0u;
        for (std::uint16_t i = 0u; i < kMaxItemId; ++i)
            if (counted[i] && fuel_units[i]) u += counted[i] * fuel_units[i];
        return u;
    }
    bool have_tool(std::uint8_t T) const noexcept {     // any pickaxe of rank ≥ max(T,1) (pickaxe-gated blocks)
        const std::uint8_t lo = (T < 1u) ? 1u : T;
        char nm[ItemTable::kMaxName];
        for (std::uint8_t r = lo; r <= 5u; ++r) {
            std::snprintf(nm, sizeof(nm), "%s_pickaxe", tier_name(r));
            const std::uint16_t id = items->id_of(nm);
            if (id != ItemTable::kInvalidId && id < kMaxItemId && counted[id]) return true;
        }
        return false;
    }
    const CraftRecipe* craft_of(std::uint16_t id) const noexcept { return recipes->recipe_for_result(id); }
    const CraftRecipe* smelt_of(std::uint16_t id) const noexcept {
        if (id >= kMaxItemId) return nullptr;
        const std::uint16_t ri = first_smelt_of[id];
        return ri == RecipeBook::kInvalidRecipe ? nullptr : &recipes->recipe(ri);
    }
    bool craft_satisfiable(const CraftRecipe* R) const noexcept {
        if (!R) return false;
        if (R->needs_table) { const std::uint16_t t = items->id_of("crafting_table");
                              if (t == ItemTable::kInvalidId || t >= kMaxItemId || !counted[t]) return false; }
        for (std::uint8_t s = 0u; s < R->n_slots; ++s)
            if (counted_slot(R->slots[s]) < R->slots[s].count) return false;
        return true;
    }

    WorldPlan obtain(std::uint16_t want, std::uint32_t deficit, int depth) const noexcept;
};

WorldGraph::~WorldGraph() noexcept { delete impl_; }
bool WorldGraph::ready() const noexcept { return impl_ && impl_->built; }

// ── the deep, count-aware demand resolver ──────────────────────────────────────────────────────
WorldPlan WorldGraph::Impl::obtain(std::uint16_t want, std::uint32_t deficit, int depth) const noexcept {
    WorldPlan d{};
    d.want_item_id = want;
    if (depth > kMaxDepth || want >= kMaxItemId) { d.kind = Primitive::NoPlan; return d; }
    d.have = counted[want];

    const CraftRecipe* C = craft_of(want);
    const CraftRecipe* S = smelt_of(want);
    const Mine&        M = mine_of[want];
    const std::int16_t mob = mob_of[want];
    // A natural resource is identified by its SOURCE BLOCK's category (LOG / ORE / STONE), NOT by the
    // absence of a recipe: many raws have a compaction reverse-craft (raw_iron ↔ raw_iron_block) that
    // must NOT make us "craft" them, and many manufactured blocks (table/furnace) drop themselves but
    // must be CRAFTED, not gathered. block_cat is the honest line between the two.
    const bool gatherable   = M.valid && !M.gated && M.block_cat == bk::LOG;                       // logs (hand)
    const bool mineable_raw = M.valid &&  M.gated && (M.block_cat == bk::ORE || M.block_cat == bk::STONE);

    // Robust wood floor: a *_log/_wood with no producer in the tables is still hand-gatherable — so a
    // missing block_drops entry never collapses the chain to NoPlan (the wood line always bottoms out).
    if (!C && !S && !M.valid && mob < 0) {
        const char* wn = items->name_of(want);
        if (wn && (ends_with(wn, "_log") || ends_with(wn, "_wood"))) {
            d.kind = Primitive::Gather; d.gather_block_cat = bk::LOG; d.gather_item_cat = ic::WOOD;
            d.need = deficit; return d;
        }
    }

    // 1) prefer an EXECUTABLE producer (counted prereqs met) — kind-agnostic.
    const bool craft_ok = craft_satisfiable(C);
    bool smelt_ok = false;
    if (S) { const std::uint16_t fz = furnace_id;
             smelt_ok = (fz != ItemTable::kInvalidId && fz < kMaxItemId && counted[fz] >= 1u)
                        && (S->n_slots >= 1u && counted_slot(S->slots[0]) >= 1u)
                        && fuel_units_avail() >= 1u; }
    const bool mine_ok = mineable_raw && have_tool(M.tier);

    // 2) choose producer. Order: executable-now (have the inputs) → act on a raw we can → else by what
    // the item fundamentally IS (smelted good → SMELT, manufactured → CRAFT, raw → MINE/GATHER, mob → HUNT).
    enum { P_NONE, P_GATHER, P_MINE, P_SMELT, P_CRAFT, P_MOB } pick = P_NONE;
    if      (craft_ok)      pick = P_CRAFT;        // have ingredients (+ table): make it now
    else if (smelt_ok)      pick = P_SMELT;        // have input + fuel + furnace: smelt now
    else if (mine_ok)       pick = P_MINE;         // gated raw + the right pickaxe in hand
    else if (gatherable)    pick = P_GATHER;       // ungated raw (logs)
    else if (S)             pick = P_SMELT;        // smelted good (e.g. ingot) — recurse input/fuel/furnace
    else if (mineable_raw)  pick = P_MINE;         // ore/stone raw, tool missing → recurse the tool (BEFORE craft:
                                                   // a raw with a compaction reverse-craft is still MINED)
    else if (C)             pick = P_CRAFT;        // manufactured good — recurse ingredients/table
    else if (mob >= 0)      pick = P_MOB;
    else { d.kind = Primitive::NoPlan; return d; }

    switch (pick) {
        case P_GATHER:
            d.kind = Primitive::Gather; d.gather_block_cat = M.block_cat; d.gather_item_cat = M.item_cat;
            d.need = deficit; return d;
        case P_MINE: {
            if (!have_tool(M.tier)) {                                   // need a pickaxe of rank ≥ tier
                char nm[ItemTable::kMaxName];
                std::snprintf(nm, sizeof(nm), "%s_pickaxe", tier_name(M.tier < 1u ? 1u : M.tier));
                const std::uint16_t tool = items->id_of(nm);
                if (tool != ItemTable::kInvalidId) return obtain(tool, 1u, depth + 1);
                d.kind = Primitive::NoPlan; return d;
            }
            d.kind = Primitive::Mine; d.gather_block_cat = M.block_cat; d.gather_item_cat = M.item_cat;
            d.tool_tier = M.tier; d.locate_y = M.locate_y; d.need = deficit; return d;
        }
        case P_SMELT: {
            const std::uint16_t fz = furnace_id;
            if (fz == ItemTable::kInvalidId) { d.kind = Primitive::NoPlan; return d; }
            if (fz < kMaxItemId && counted[fz] < 1u) return obtain(fz, 1u, depth + 1);   // craft a furnace first
            const std::uint32_t rc = S->result_count > 0u ? S->result_count : 1u;
            const std::uint32_t batches = (deficit + rc - 1u) / rc;
            if (S->n_slots >= 1u) {
                const std::uint32_t have = counted_slot(S->slots[0]);
                if (have < batches) {
                    // BUG 1: smelt input Or-group (e.g. #logs_that_burn → charcoal) → species:
                    // canonical oak default, overridden by a held member.
                    std::uint16_t mem = canonical_species(S->slots[0], *items);
                    if (!(mem < kMaxItemId && counted[mem] > 0u))
                        for (std::uint8_t k = 0u; k < S->slots[0].n_members; ++k)
                            if (counted[S->slots[0].members[k]] > 0u) { mem = S->slots[0].members[k]; break; }
                    return obtain(mem, batches - have, depth + 1);
                }
            }
            if (fuel_units_avail() < batches) {                          // obtain fuel (logs are hand-gatherable)
                const std::uint16_t logf = items->id_of("oak_log");
                if (logf != ItemTable::kInvalidId) return obtain(logf, batches - fuel_units_avail(), depth + 1);
            }
            d.kind = Primitive::Smelt; d.result_item_id = want; d.need = deficit; return d;
        }
        case P_CRAFT: {
            if (C->needs_table) { const std::uint16_t t = items->id_of("crafting_table");
                if (t != ItemTable::kInvalidId && t < kMaxItemId && counted[t] < 1u)
                    return obtain(t, 1u, depth + 1); }
            const std::uint32_t rc = C->result_count > 0u ? C->result_count : 1u;
            const std::uint32_t batches = (deficit + rc - 1u) / rc;
            for (std::uint8_t s = 0u; s < C->n_slots; ++s) {
                const std::uint32_t have = counted_slot(C->slots[s]);
                const std::uint32_t need = static_cast<std::uint32_t>(C->slots[s].count) * batches;
                if (have < need) {
                    const CraftRecipeSlot& sl = C->slots[s];
                    // BUG 1: deterministic Or-group → species. held → craftable-now → canonical oak;
                    // oak-first within each tier (so holding oak_log picks oak_planks, never birch).
                    std::uint16_t mem = canonical_species(sl, *items);          // canonical default (oak)
                    if (!(mem < kMaxItemId && counted[mem] > 0u)) {             // oak not held → look further
                        bool has_held = false;
                        for (std::uint8_t k = 0u; k < sl.n_members; ++k)
                            if (counted[sl.members[k]] > 0u) { mem = sl.members[k]; has_held = true; break; }
                        if (!has_held && !craft_satisfiable(craft_of(mem)))    // oak not craftable → any craftable
                            for (std::uint8_t k = 0u; k < sl.n_members; ++k)
                                if (craft_satisfiable(craft_of(sl.members[k]))) { mem = sl.members[k]; break; }
                    }
                    return obtain(mem, need - have, depth + 1);
                }
            }
            d.kind = Primitive::Craft; d.result_item_id = want; d.need = deficit; return d;
        }
        case P_MOB:
            d.kind = Primitive::Hunt; d.mob_id = static_cast<std::uint16_t>(mob); d.need = deficit; return d;
        default:
            d.kind = Primitive::NoPlan; return d;
    }
}

// ── build ────────────────────────────────────────────────────────────────────────────────────────
bool WorldGraph::build(const ItemTable& items, const RecipeBook& recipes, const char* data_dir) noexcept {
    if (impl_) return impl_->built;
    impl_ = new (std::nothrow) Impl();
    if (!impl_) return false;
    Impl& im = *impl_;
    im.items = &items; im.recipes = &recipes;
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) {
        im.item_node[i] = kInvalidNode; im.counted[i] = 0u;
        im.first_smelt_of[i] = RecipeBook::kInvalidRecipe; im.mob_of[i] = -1;
        im.mine_of[i] = Impl::Mine{};
        const char* nm = items.name_of(i);
        im.fuel_units[i] = (nm && nm[0]) ? fuel_units_of(nm) : 0u;
    }
    if (!items.loaded() || recipes.count() == 0u) { im.built = false; return false; }
    im.furnace_id = items.id_of("furnace");
    im.water_bucket_id = items.id_of("water_bucket");   // Phase C: a held water bucket raises self_safety

    char base[512];
    if (data_dir && data_dir[0]) std::snprintf(base, sizeof(base), "%s", data_dir);
    else std::snprintf(base, sizeof(base), "G:/Phyriager/brain/data");   // P4 repoint: fork data dir
    char path[640];

    // ── block_table → name → {mine tool, tier rank} (temp parse into a parallel array) ──────────
    static char     s_bt_name[kMaxBlocks][48];
    static std::uint8_t s_bt_pick[kMaxBlocks];   // 1 = mine==pickaxe (tool-gated)
    static std::uint8_t s_bt_tier[kMaxBlocks];   // required tool rank
    std::uint16_t bt_n = 0u;
    std::snprintf(path, sizeof(path), "%s/block_table_26.1.2.json", base);
    if (read_file(path) > 0u) {
        const char* bk_obj = std::strstr(s_wg_buf, "\"blocks\":");
        const char* p = bk_obj ? std::strchr(bk_obj, '{') : nullptr;
        while (p && bt_n < kMaxBlocks) {
            // each block entry: "<name>": { "i":.., "mine":..., "tier":... }
            const char* ns = std::strchr(p + 1, '"'); if (!ns) break;
            const char* ne = std::strchr(ns + 1, '"'); if (!ne) break;
            std::size_t len = static_cast<std::size_t>(ne - (ns + 1));
            if (len >= 48u) len = 47u;
            const char* ob = std::strchr(ne + 1, '{'); if (!ob) break;
            const char* oe = match_close(ob, '{', '}'); if (!oe) break;
            std::memcpy(s_bt_name[bt_n], ns + 1, len); s_bt_name[bt_n][len] = '\0';
            char tool[16] = {0}; read_str_after("\"mine\":", ob, oe, tool, sizeof(tool));
            char tw[16]   = {0}; read_str_after("\"tier\":", ob, oe, tw, sizeof(tw));
            s_bt_pick[bt_n] = (std::strcmp(tool, "pickaxe") == 0) ? 1u : 0u;
            s_bt_tier[bt_n] = block_tier_rank(tw[0] ? tw : nullptr);
            ++bt_n;
            p = oe + 1;
            if (*p == ',') continue;
            if (*p == '}') break;   // end of "blocks" object
        }
    }
    auto bt_lookup = [&](const char* bname, std::uint8_t* pick, std::uint8_t* tier) noexcept {
        for (std::uint16_t i = 0u; i < bt_n; ++i)
            if (std::strcmp(s_bt_name[i], bname) == 0) { *pick = s_bt_pick[i]; *tier = s_bt_tier[i]; return true; }
        *pick = 0u; *tier = 0u; return false;
    };

    // ── resource_depth → block name → best_y (peak ?? mid) ──────────────────────────────────────
    auto depth_lookup = [&](const char* bname) noexcept -> std::int32_t {
        const char* o = std::strstr(s_wg_buf, "\"depth\":");
        if (!o) return 0;
        char key[64]; std::snprintf(key, sizeof(key), "\"%s\":", bname);
        const char* k = std::strstr(o, key);
        if (!k) return 0;
        const char* pk = std::strstr(k, "\"peak\":");
        const char* lb = std::strstr(k, "\"y_min\":");
        const char* ub = std::strstr(k, "\"y_max\":");
        if (pk && (!lb || pk < lb + 400)) return std::atoi(pk + 7);
        if (lb && ub) return (std::atoi(lb + 8) + std::atoi(ub + 8)) / 2;
        return 0;
    };
    const bool have_depth = (std::snprintf(path, sizeof(path), "%s/resource_depth_26.1.2.json", base) > 0)
                            && read_file(path) > 0u;
    (void)have_depth;   // s_wg_buf now holds resource_depth for depth_lookup below (parsed inline)

    // ── block_drops → item ← block (normal, non-silk drop); fill mine_of ────────────────────────
    std::snprintf(path, sizeof(path), "%s/block_drops_26.1.2.json", base);
    if (read_file(path) > 0u) {
        const char* o = std::strstr(s_wg_buf, "\"drops\":");
        const char* p = o ? std::strchr(o, '{') : nullptr;
        while (p) {
            const char* ns = std::strchr(p + 1, '"'); if (!ns) break;
            const char* ne = std::strchr(ns + 1, '"'); if (!ne) break;
            char bname[48];
            std::size_t blen = static_cast<std::size_t>(ne - (ns + 1));
            if (blen >= 48u) blen = 47u;
            std::memcpy(bname, ns + 1, blen);
            bname[blen] = '\0';
            // value is '[' (array of drops) or '{' (single drop)
            const char* v = ne + 1; while (*v == ':' || *v == ' ' || *v == '\t' || *v == '\n' || *v == '\r') ++v;
            const char open = *v, close = (open == '[') ? ']' : '}';
            const char* vend = match_close(v, open, close);
            if (!vend) break;
            // pick the first drop whose "tool" is NOT silk_touch (the normal drop)
            char drop[48] = {0};
            for (const char* dp = v; dp && dp < vend; ) {
                const char* di = std::strstr(dp, "\"item\":"); if (!di || di >= vend) break;
                char it[48] = {0}; read_str_after("\"item\":", di, vend, it, sizeof(it));
                // tool field of THIS drop (scoped to before the next "item":)
                const char* ni = std::strstr(di + 6, "\"item\":");
                const char* dscope = (ni && ni < vend) ? ni : vend;
                char tool[16] = {0}; read_str_after("\"tool\":", di, dscope, tool, sizeof(tool));
                if (std::strcmp(tool, "silk_touch") != 0) { std::snprintf(drop, sizeof(drop), "%s", it); break; }
                dp = (ni && ni < vend) ? ni : vend;
            }
            if (drop[0]) {
                const std::uint16_t iid = items.id_of(drop);
                if (iid != ItemTable::kInvalidId && iid < kMaxItemId && !im.mine_of[iid].valid) {
                    std::uint8_t pick = 0u, tier = 0u; bt_lookup(bname, &pick, &tier);
                    Impl::Mine mi{};
                    mi.valid = 1u; mi.block_cat = block_cat_of(bname); mi.item_cat = item_cat_of(drop);
                    mi.gated = pick; mi.tier = tier; mi.locate_y = 0;   // depth filled in a 2nd pass below
                    im.mine_of[iid] = mi;
                }
            }
            p = vend + 1;
            if (*p == ',') continue;
            if (*p == '}' || *p == '\0') break;
        }
    }
    // depth pass (re-read resource_depth, fill locate_y for mineables whose block we know)
    if (std::snprintf(path, sizeof(path), "%s/resource_depth_26.1.2.json", base) > 0 && read_file(path) > 0u) {
        // For each ore item with a mine source, look its block up by re-deriving the block name is not
        // stored; instead set locate_y for the well-known deep ores by the drop item's source block.
        // (We kept block_cat but not the block name; resource_depth is keyed by block. We look up the
        //  common ores directly — honest Y-band for the digest; absence ⇒ 0 = surface.)
        static const char* const kOreItems[][2] = {
            {"raw_iron","iron_ore"}, {"raw_copper","copper_ore"}, {"raw_gold","gold_ore"},
            {"coal","coal_ore"}, {"diamond","diamond_ore"}, {"redstone","redstone_ore"},
            {"lapis_lazuli","lapis_ore"}, {"emerald","emerald_ore"}, {"cobblestone","stone"} };
        for (const auto& oi : kOreItems) {
            const std::uint16_t iid = items.id_of(oi[0]);
            if (iid != ItemTable::kInvalidId && iid < kMaxItemId && im.mine_of[iid].valid)
                im.mine_of[iid].locate_y = depth_lookup(oi[1]);
        }
    }

    // ── entity_drops → item ← mob (first mob); fill mob_of + mob_name ───────────────────────────
    std::snprintf(path, sizeof(path), "%s/entity_drops_26.1.2.json", base);
    if (read_file(path) > 0u) {
        const char* o = std::strstr(s_wg_buf, "\"drops\":");
        const char* p = o ? std::strchr(o, '{') : nullptr;
        while (p && im.n_mobs < kMaxMobs) {
            const char* ns = std::strchr(p + 1, '"'); if (!ns) break;
            const char* ne = std::strchr(ns + 1, '"'); if (!ne) break;
            std::size_t mlen = static_cast<std::size_t>(ne - (ns + 1));
            if (mlen >= 32u) mlen = 31u;
            const char* v = ne + 1; while (*v == ':' || *v == ' ') ++v;
            const char* vend = match_close(v, '[', ']'); if (!vend) { const char* o2 = match_close(v,'{','}'); vend = o2; }
            if (!vend) break;
            const std::uint16_t midx = im.n_mobs;
            std::memcpy(im.mob_name[midx], ns + 1, mlen); im.mob_name[midx][mlen] = '\0';
            ++im.n_mobs;
            for (const char* dp = v; dp && dp < vend; ) {
                const char* di = std::strstr(dp, "\"item\":"); if (!di || di >= vend) break;
                char it[48] = {0}; read_str_after("\"item\":", di, vend, it, sizeof(it));
                const std::uint16_t iid = items.id_of(it);
                if (iid != ItemTable::kInvalidId && iid < kMaxItemId && im.mob_of[iid] < 0)
                    im.mob_of[iid] = static_cast<std::int16_t>(midx);
                const char* ni = std::strstr(di + 6, "\"item\":");
                dp = (ni && ni < vend) ? ni : vend;
            }
            p = vend + 1;
            if (*p == ',') continue;
            if (*p == '}' || *p == '\0') break;
        }
    }

    // ── advancements (story/*) → {parent, criteria item ids} ────────────────────────────────────
    std::snprintf(path, sizeof(path), "%s/advancements_26.1.2.json", base);
    if (read_file(path) > 0u) {
        const char* o = std::strstr(s_wg_buf, "\"advancements\":");
        const char* p = o ? std::strchr(o, '{') : nullptr;
        while (p && im.n_adv < kMaxAdv) {
            const char* ns = std::strchr(p + 1, '"'); if (!ns) break;
            const char* ne = std::strchr(ns + 1, '"'); if (!ne) break;
            char aid[64];
            std::size_t al = static_cast<std::size_t>(ne - (ns + 1));
            if (al >= 64u) al = 63u;
            std::memcpy(aid, ns + 1, al);
            aid[al] = '\0';
            const char* ob = std::strchr(ne + 1, '{'); if (!ob) break;
            const char* oe = match_close(ob, '{', '}'); if (!oe) break;
            if (std::strncmp(aid, "story/", 6) == 0) {
                Impl::Adv& a = im.adv[im.n_adv];
                std::snprintf(a.id, sizeof(a.id), "%s", aid);
                a.parent[0] = '\0'; a.n_crit = 0u;
                read_str_after("\"parent\":", ob, oe, a.parent, sizeof(a.parent));
                // criteria: each criterion object has "ids":["<item>"] — collect the first id of each.
                const char* cb = std::strstr(ob, "\"criteria\":");
                if (cb && cb < oe) {
                    const char* cob = std::strchr(cb, '{');
                    const char* coe = cob ? match_close(cob, '{', '}') : nullptr;
                    for (const char* ip = cob; ip && coe && ip < coe && a.n_crit < 8u; ) {
                        const char* ids = std::strstr(ip, "\"ids\":"); if (!ids || ids >= coe) break;
                        char it[48] = {0}; read_str_after("\"ids\":", ids, coe, it, sizeof(it));
                        const std::uint16_t iid = items.id_of(it);
                        if (iid != ItemTable::kInvalidId) a.crit[a.n_crit++] = iid;
                        ip = ids + 6;
                    }
                }
                if (a.n_crit > 0u) ++im.n_adv;
            }
            p = oe + 1;
            if (*p == ',') continue;
            if (*p == '}' || *p == '\0') break;
        }
    }

    // ── build the graph ─────────────────────────────────────────────────────────────────────────
    // CRAFT + SMELT producers from RecipeBook (kind split).
    for (std::uint16_t ri = 0u; ri < recipes.count(); ++ri) {
        const CraftRecipe& r = recipes.recipe(ri);
        const bool is_craft = (r.kind == static_cast<std::uint8_t>(RecipeKind::Craft));
        const bool is_smelt = (r.kind == static_cast<std::uint8_t>(RecipeKind::Smelt)
                            || r.kind == static_cast<std::uint8_t>(RecipeKind::Blast));
        if (!is_craft && !is_smelt) continue;                 // skip campfire/smoking (food only) for v1
        if (is_smelt && r.result_id < kMaxItemId) {
            // Prefer the smelt whose INPUT is not an *_ore: raw_iron → iron_ingot beats
            // {iron_ore,deepslate_iron_ore} → iron_ingot, since raw_iron is what mining yields.
            bool take = (im.first_smelt_of[r.result_id] == RecipeBook::kInvalidRecipe);
            if (!take) {
                const CraftRecipe& cur = recipes.recipe(im.first_smelt_of[r.result_id]);
                const char* ci = (cur.n_slots && cur.slots[0].n_members) ? items.name_of(cur.slots[0].members[0]) : "";
                const char* ni = (r.n_slots && r.slots[0].n_members)     ? items.name_of(r.slots[0].members[0])   : "";
                if (ends_with(ci, "_ore") && !ends_with(ni, "_ore")) take = true;
            }
            if (take) im.first_smelt_of[r.result_id] = ri;
        }
        const NodeId step = im.add_step();
        if (step == kInvalidNode) break;
        const NodeId res = im.get_item_node(r.result_id);
        if (res != kInvalidNode) {                                // Phase C: tag the producer's method
            PEdge pe{}; pe.method = method_u8(is_smelt ? ObtainMethod::Smelt : ObtainMethod::Craft);
            im.g.add_edge(res, step, pe);
        }
        for (std::uint8_t s = 0u; s < r.n_slots; ++s) {
            const CraftRecipeSlot& sl = r.slots[s];
            NodeId tgt = (sl.n_members == 1u) ? im.get_item_node(sl.members[0])
                       : (sl.n_members > 1u)  ? im.get_group_node(sl.members, sl.n_members) : kInvalidNode;
            if (tgt != kInvalidNode) im.g.add_edge(step, tgt, PEdge{});
        }
        if (is_smelt && im.furnace_id != ItemTable::kInvalidId) {   // + furnace prereq (reachability)
            const NodeId fn = im.get_item_node(im.furnace_id);
            if (fn != kInvalidNode) im.g.add_edge(step, fn, PEdge{});
        }
        // Fuel is NOT a graph edge: FUEL_ANY would exceed a 24-member group (logs+planks+coal+…), and
        // fuel is always reachable via hand-gathered logs — so the resolver enforces the fuel BUDGET
        // by count (fuel_units_avail) while plan_backward treats smelt as reachable given input+furnace.
    }

    // MINE + GATHER producers (per item with a known source block).
    // Phase C: a gated ORE raw gets TWO honest producers — MineBranch (safe/slow) AND MineDigDown
    // (fast/deadly) — so plan_backward_cost can pick by perceived risk. STONE/ungated get one.
    for (std::uint16_t id = 0u; id < kMaxItemId; ++id) {
        const Impl::Mine& M = im.mine_of[id];
        if (!M.valid) continue;
        const NodeId res = im.get_item_node(id);
        if (res == kInvalidNode) continue;
        const bool gated_ore = M.gated && M.block_cat == bk::ORE;   // deep raw → has a dig-down alternative
        const NodeId tg = M.gated ? im.tool_tier_group("pickaxe", M.tier) : kInvalidNode;  // pickaxe ≥ tier

        // Producer 1: the safe branch-mine (or surface gather/stone-mine).
        const NodeId step = im.add_step();
        if (step == kInvalidNode) break;
        {
            PEdge pe{};
            pe.method = method_u8(M.gated ? ObtainMethod::MineBranch : ObtainMethod::Gather);
            im.g.add_edge(res, step, pe);
        }
        if (M.gated && tg != kInvalidNode) im.g.add_edge(step, tg, PEdge{});

        // Producer 2 (ORE only): the fast, lava-risky dig-straight-down — same tool prereq, MineDigDown.
        if (gated_ore) {
            const NodeId step2 = im.add_step();
            if (step2 == kInvalidNode) break;
            PEdge pe2{}; pe2.method = method_u8(ObtainMethod::MineDigDown);
            im.g.add_edge(res, step2, pe2);
            if (tg != kInvalidNode) im.g.add_edge(step2, tg, PEdge{});
        }
    }

    // MOB_DROP producers (leaf step — the mob exists; nav/combat finds it).
    for (std::uint16_t id = 0u; id < kMaxItemId; ++id) {
        if (im.mob_of[id] < 0) continue;
        const NodeId res = im.get_item_node(id);
        if (res == kInvalidNode) continue;
        const NodeId step = im.add_step();
        if (step == kInvalidNode) break;
        PEdge pe{}; pe.method = method_u8(ObtainMethod::Hunt);
        im.g.add_edge(res, step, pe);                          // AND over nothing → obtainable leaf
    }

    im.g.finalize();
    im.built = true;
    std::fprintf(stderr, "[worldgraph] built: %u nodes / %u edges (cap %u/%u), %u mobs, %u story-advs\n",
                 static_cast<unsigned>(im.g.node_count()), static_cast<unsigned>(im.g.edge_count()),
                 static_cast<unsigned>(kMaxN), static_cast<unsigned>(kMaxE),
                 static_cast<unsigned>(im.n_mobs), static_cast<unsigned>(im.n_adv));
    return true;
}

WorldPlan WorldGraph::plan(const shm::RawPerception& p, std::uint16_t goal_item_id,
                           std::uint32_t want_count) const noexcept {
    WorldPlan d{};
    if (want_count < 1u) want_count = 1u;
    if (!impl_ || !impl_->built) { std::snprintf(d.digest, sizeof(d.digest), "worldgraph not built"); return d; }
    Impl& im = *impl_;
    im.cur_perception = &p;   // Phase C: the risk WeightFn reads perceived self-state from here
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) im.counted[i] = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxInv; ++i) {
        const auto& s = p.inv[i];
        if (s.count == 0u) continue;
        if (s.item_id < kMaxItemId) im.counted[s.item_id] += s.count;
    }
    const char* gname = im.items->name_of(goal_item_id);
    if (goal_item_id < kMaxItemId && im.counted[goal_item_id] >= want_count) {
        d.kind = Primitive::Done; d.want_item_id = goal_item_id; d.have = im.counted[goal_item_id];
        std::snprintf(d.digest, sizeof(d.digest), "have %s (%u/%u)", gname,
                      static_cast<unsigned>(d.have), static_cast<unsigned>(want_count)); return d;
    }
    const NodeId gnode = (goal_item_id < kMaxItemId) ? im.item_node[goal_item_id] : kInvalidNode;
    bool reachable = false;
    if (gnode != kInvalidNode) {
        std::uint32_t n = 0u;
        // Phase C: cost-aware plan — among an item's producers, pick the one minimising
        // (risk-weighted edge cost + downstream cost). Reachability semantics unchanged (false ⇒ no plan);
        // the WeightFn only selects WHICH producer (recorded in arena.came_from_ → chosen_method()).
        reachable = phyriad::search::plan_backward_cost(im.g, gnode, &Impl::sat_cb, &Impl::kind_cb,
                                                        &Impl::weight_cb, &im, im.arena, im.steps, &n);
    }
    if (!reachable) {
        d.kind = Primitive::NoPlan; d.want_item_id = goal_item_id;
        std::snprintf(d.digest, sizeof(d.digest), "cannot reach %s", gname); return d;
    }
    const std::uint32_t held = (goal_item_id < kMaxItemId) ? im.counted[goal_item_id] : 0u;
    d = im.obtain(goal_item_id, (want_count > held) ? (want_count - held) : 1u, 0);
    // Phase C: surface the risk pick (which producer the cost-plan chose for the actionable sub-target).
    d.method = im.chosen_method(d.want_item_id);
    const char* wname = im.items->name_of(d.want_item_id);
    switch (d.kind) {
        case Primitive::Gather:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: gather %s (need %u, have %u)",
                          gname, wname, static_cast<unsigned>(d.need), static_cast<unsigned>(d.have)); break;
        case Primitive::Mine:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: mine %s (tier %u, dig~Y%d)",
                          gname, wname, static_cast<unsigned>(d.tool_tier), static_cast<int>(d.locate_y)); break;
        case Primitive::Smelt:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: smelt %s (counts+fuel+furnace ok)", gname, wname); break;
        case Primitive::Craft:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: craft %s (counts ok)", gname, wname); break;
        case Primitive::Hunt:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: hunt %s for %s", gname,
                          (d.mob_id < im.n_mobs ? im.mob_name[d.mob_id] : "mob"), wname); break;
        default:
            std::snprintf(d.digest, sizeof(d.digest), "make %s: blocked (need %s)", gname, wname); break;
    }
    return d;
}

std::uint16_t WorldGraph::next_goal_item(const shm::RawPerception& p) const noexcept {
    if (!impl_ || !impl_->built) return 0u;
    Impl& im = *impl_;
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) im.counted[i] = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxInv; ++i)
        if (p.inv[i].count && p.inv[i].item_id < kMaxItemId) im.counted[p.inv[i].item_id] += p.inv[i].count;
    auto adv_sat = [&](const Impl::Adv& a) noexcept {
        for (std::uint8_t k = 0u; k < a.n_crit; ++k) if (im.counted[a.crit[k]] >= 1u) return true;
        return false;
    };
    auto parent_sat = [&](const char* parent) noexcept {
        if (!parent || !parent[0]) return true;
        for (std::uint16_t i = 0u; i < im.n_adv; ++i)
            if (std::strcmp(im.adv[i].id, parent) == 0) return adv_sat(im.adv[i]);
        return true;   // parent outside the loaded story set ⇒ assume done
    };
    for (std::uint16_t i = 0u; i < im.n_adv; ++i) {
        const Impl::Adv& a = im.adv[i];
        if (adv_sat(a) || !parent_sat(a.parent)) continue;
        std::uint16_t best = 0u; std::uint32_t best_cost = 0xFFFFFFFFu;       // cheapest unheld criterion
        for (std::uint8_t k = 0u; k < a.n_crit; ++k) {
            const std::uint16_t it = a.crit[k];
            if (im.counted[it] >= 1u) continue;
            const CraftRecipe* C = im.recipes->recipe_for_result(it);
            const std::uint32_t cost = C ? C->total_count : 100u;
            if (cost < best_cost) { best_cost = cost; best = it; }
        }
        if (best) return best;
    }
    return 0u;
}

std::uint32_t WorldGraph::count_item(const shm::RawPerception& p, std::uint16_t item_id) noexcept {
    std::uint32_t n = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxInv; ++i)
        if (p.inv[i].count > 0u && p.inv[i].item_id == item_id) n += p.inv[i].count;
    return n;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
