// apps/voyager_agent/src/InventoryUtility.cpp
// INV-A — marginal item-utility ranker. See InventoryUtility.hpp.
//
// utility(item) = role(item) × goal_relevance(item, goal) × marginal(qty, sufficiency(item))
//
// role(item): category table by item_id + item_cat (public-knowledge game data).
// goal_relevance: ×2 if item appears in the goal's prereq tree (walk WorldGraph::plan up to
//   kPrereqDepth levels); ×1 if WorldGraph not ready or item not found.
// marginal(qty, suf): 1.0 when qty≤suf; clamp(suf/qty, kMarginalMin, 1.0) when excess.
// excess: qty > suf.
// hand_worthy: role ≥ kHandWorthy (≥4) — belongs in the hotbar.
//
// hotbar_want: top-9 hand_worthy items by utility descending.
// discard: up to 8 excess !hand_worthy items by utility ascending (lowest first = drop first).
// capacity_tight: (kMaxInv - occupied_slots) ≤ kCapTightThreshold.
//
// D-2 zero-alloc (all working state on the stack; bounded loops); D-4 (kMaxInv=16 cap);
// D-7 noexcept; D-13 honesty (perceived inv[] + public-knowledge role/sufficiency data).
#include "voyager/InventoryUtility.hpp"

#include <cstring>

namespace phyriad::voyager {

namespace sh  = phyriad::voyager::shm;

namespace {

// ── Item classification tables (item_table_26.1.2.json canonical IDs — public game data) ─────

// Armor item_ids (all tiers: leather/chainmail/iron/golden/diamond/netherite + turtle_helmet)
constexpr std::uint16_t kArmorIds[] = {
    702u,208u,652u,563u,433u,872u,1336u,   // helmets
    701u,207u,649u,561u,432u,871u,         // chestplates
    704u,209u,656u,566u,436u,876u,         // leggings
    700u,206u,647u,559u,431u,870u,         // boots
};
constexpr int kNArmor = static_cast<int>(sizeof(kArmorIds)/sizeof(kArmorIds[0]));

// Food item_ids (cooked/raw foods and other edibles)
constexpr std::uint16_t kFoodIds[] = {
    152u,277u,278u,280u,283u,279u,282u,32u,557u,471u,804u,  // bread/cooked meats/apple/golden
    1297u,544u,829u,76u,1088u,44u,1057u,191u,284u,457u,623u, // sweet berries/soups/cookies/cake/honey
};
constexpr int kNFood = static_cast<int>(sizeof(kFoodIds)/sizeof(kFoodIds[0]));

// Build-block / torch item_ids (MED_HIGH tier)
constexpr std::uint16_t kBuildIds[] = {
    1311u,  // torch (keystone)
    262u,895u,88u,1234u,678u,9u,379u,790u,220u,56u,  // cobblestone + planks (all wood types)
    1252u,1202u,1151u,320u,                           // stone_bricks/smooth_stone/sandstone/crafting_table
    1247u,                                             // stone
};
constexpr int kNBuild = static_cast<int>(sizeof(kBuildIds)/sizeof(kBuildIds[0]));

// Raw ore / ingot / fuel item_ids (MED tier — processable resources)
constexpr std::uint16_t kOreIds[] = {
    1096u,1092u,1094u,   // raw_iron/raw_copper/raw_gold
    655u,300u,554u,      // iron_ingot/copper_ingot/gold_ingot
    253u,210u,           // coal/charcoal
    521u,428u,467u,692u,1126u,1078u,  // flint/diamond/emerald/lapis/redstone/quartz
};
constexpr int kNOre = static_cast<int>(sizeof(kOreIds)/sizeof(kOreIds[0]));

// Tool item_ids (all tiers × pickaxe/axe/sword/shovel/hoe) — HIGH role. Used as a fallback when
// item_cat is not set to item::TOOL (e.g. item_sufficiency() with an unloaded ItemTable).
constexpr std::uint16_t kToolIds[] = {
    1478u,1476u,1481u,1479u,1477u,   // wooden  pickaxe/axe/sword/shovel/hoe
    1255u,1248u,1261u,1257u,1254u,   // stone
    660u,644u,663u,661u,653u,        // iron
    568u,558u,571u,569u,564u,        // golden
    439u,429u,442u,440u,434u,        // diamond
    878u,868u,882u,880u,873u,        // netherite
};
constexpr int kNTool = static_cast<int>(sizeof(kToolIds)/sizeof(kToolIds[0]));

// Junk item_ids (LOW tier — worth very little, first to discard when space is tight)
constexpr std::uint16_t kJunkIds[] = {
    447u,577u,443u,26u,572u,    // dirt/gravel/diorite/andesite/granite
    1449u,75u,803u,1058u,       // wheat/beetroot/melon/pumpkin seeds
    1150u,884u,1214u,           // sand/netherrack/soul_sand
    1145u,141u,266u,398u,509u,  // rotten_flesh/bone/cobweb/fern/dead_bush
};
constexpr int kNJunk = static_cast<int>(sizeof(kJunkIds)/sizeof(kJunkIds[0]));

// ── Linear-scan membership helpers ───────────────────────────────────────────────────────────
template<int N>
bool in_set(const std::uint16_t (&arr)[N], std::uint16_t id) noexcept {
    for (int i = 0; i < N; ++i) if (arr[i] == id) return true;
    return false;
}

// ── Item classification ───────────────────────────────────────────────────────────────────────
// Returns role weight for item classification (and fills out_suf with the sufficiency threshold).
float classify(std::uint16_t item_id, std::uint16_t item_cat, float& out_suf) noexcept {
    using namespace inv_th;
    if (item_id == 0u) { out_suf = 0.f; return 0.f; }

    // item_cat == item::TOOL covers all pickaxes/axes/swords/shovels/hoes; the id set is a fallback
    // for when the mod did not stamp item_cat (e.g. a synthetic perception in a test).
    if (item_cat == sh::item::TOOL || in_set(kToolIds, item_id)) { out_suf = kSufTool; return kRoleHigh; }
    if (in_set(kArmorIds, item_id)) { out_suf = kSufArmor; return kRoleHigh; }
    if (in_set(kFoodIds,  item_id)) { out_suf = kSufFood;  return kRoleHigh; }
    if (in_set(kBuildIds, item_id)) {
        out_suf = (item_id == 1311u) ? kSufTorch : kSufBuild;
        return kRoleMedHigh;
    }
    if (in_set(kOreIds, item_id)) { out_suf = kSufOre;     return kRoleMed; }
    if (in_set(kJunkIds,item_id)) { out_suf = kSufJunk;    return kRoleLow; }

    out_suf = kSufDefault;
    return kRoleMedLow;
}

// ── Marginal utility ─────────────────────────────────────────────────────────────────────────
float marginal(float qty, float suf) noexcept {
    if (qty <= suf || suf <= 0.f) return 1.0f;
    const float r = suf / qty;
    return r < inv_th::kMarginalMin ? inv_th::kMarginalMin : r;
}

// ── Goal relevance via WorldGraph prereq tree walk (bounded, zero-alloc) ─────────────────────
constexpr int kPrereqDepth = 4;   // walk up to 4 levels deep in the prereq tree

float goal_relevance(std::uint16_t item_id, std::uint16_t goal_item,
                     const WorldGraph& wg, const sh::RawPerception& p) noexcept {
    if (goal_item == 0u || item_id == 0u) return 1.0f;
    if (item_id == goal_item) return 2.0f;   // the goal itself is maximally relevant (no graph needed)
    if (!wg.ready()) return 1.0f;            // can't walk the prereq tree without a built graph
    std::uint16_t cur = goal_item;
    for (int depth = 0; depth < kPrereqDepth; ++depth) {
        const WorldPlan wp = wg.plan(p, cur);
        if (wp.kind == Primitive::NoPlan || wp.kind == Primitive::Done) break;
        if (wp.want_item_id == 0u || wp.want_item_id == cur) break;   // no progress
        if (wp.want_item_id == item_id) return 2.0f;
        cur = wp.want_item_id;
    }
    return 1.0f;
}

// ── Simple insertion-sort (small N, zero-alloc on stack) ─────────────────────────────────────
// Sort items_out[0..n-1] by utility descending (for hotbar_want).
void sort_desc(std::uint16_t* ids, float* utils, int n) noexcept {
    for (int i = 1; i < n; ++i) {
        const std::uint16_t ki = ids[i];
        const float         vi = utils[i];
        int j = i - 1;
        while (j >= 0 && utils[j] < vi) {
            ids[j+1] = ids[j]; utils[j+1] = utils[j]; --j;
        }
        ids[j+1] = ki; utils[j+1] = vi;
    }
}
// Sort ascending (for discard order — lowest first = drop these first).
void sort_asc(std::uint16_t* ids, float* utils, int n) noexcept {
    for (int i = 1; i < n; ++i) {
        const std::uint16_t ki = ids[i];
        const float         vi = utils[i];
        int j = i - 1;
        while (j >= 0 && utils[j] > vi) {
            ids[j+1] = ids[j]; utils[j+1] = utils[j]; --j;
        }
        ids[j+1] = ki; utils[j+1] = vi;
    }
}

} // namespace

// ── item_sufficiency ──────────────────────────────────────────────────────────────────────────
float item_sufficiency(std::uint16_t item_id, const ItemTable& it) noexcept {
    using namespace inv_th;
    if (item_id == 0u) return 0.f;

    // When ItemTable is loaded, use the name for better classification.
    if (it.loaded()) {
        const char* name = it.name_of(item_id);
        if (name && name[0] != '\0') {
            // Fast string-matching helpers (no std::string, no alloc).
            auto has = [&](const char* sub) noexcept -> bool {
                for (const char* p = name; *p; ++p) {
                    const char* s = sub; const char* n = p;
                    while (*s && *n == *s) { ++s; ++n; }
                    if (!*s) return true;
                }
                return false;
            };
            // Tools and weapons
            if (has("pickaxe")||has("_axe")||has("sword")||has("shovel")||has("hoe")) return kSufTool;
            // Armor
            if (has("helmet")||has("chestplate")||has("leggings")||has("boots")) return kSufArmor;
            // Cooked food
            if (has("bread")||has("cooked_")||has("apple")||has("_soup")||has("honey")||
                has("_berries")||has("cookie")||has("cake")||has("pie")||has("_slice")) return kSufFood;
            // Torch specifically (different from generic build blocks)
            if (has("torch")) return kSufTorch;
            // Build blocks (planks/cobble etc.)
            if (has("plank")||has("cobblestone")||has("stone_brick")||
                has("sandstone")||has("crafting_table")) return kSufBuild;
            // Ore / ingot / fuel
            if (has("raw_")||has("_ingot")||has("coal")||has("charcoal")||
                has("diamond")||has("emerald")||has("lapis")||has("quartz")||
                has("redstone")||has("flint")) return kSufOre;
        }
    }

    // Fallback: item_id-based classification (no ItemTable or unknown name).
    // Reuse the same classification sets defined in the anonymous namespace.
    if (in_set(kToolIds,  item_id)) return kSufTool;
    if (in_set(kArmorIds, item_id)) return kSufArmor;
    if (in_set(kFoodIds,  item_id)) return kSufFood;
    if (in_set(kBuildIds, item_id)) return (item_id == 1311u) ? kSufTorch : kSufBuild;
    if (in_set(kOreIds,   item_id)) return kSufOre;
    if (in_set(kJunkIds,  item_id)) return kSufJunk;
    return kSufDefault;
}

// ── rank_inventory ────────────────────────────────────────────────────────────────────────────
InvRanking rank_inventory(const sh::RawPerception& p,
                          const WorldGraph& wg,
                          std::uint16_t goal_item) noexcept {
    using namespace inv_th;
    InvRanking ranking{};

    // ── 1. Aggregate inventory by item_id ─────────────────────────────────────────────────────
    // Stack-allocated aggregation (D-2 zero-alloc). Max kMaxInv unique items.
    struct Agg {
        std::uint16_t item_id  = 0u;
        std::uint16_t item_cat = 0u;
        std::uint32_t qty      = 0u;
    };
    Agg agg[sh::RawPerception::kMaxInv] = {};
    int n_agg = 0;
    int occupied = 0;

    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i) {
        const auto& slot = p.inv[i];
        if (slot.item_id == 0u || slot.count == 0u) continue;
        ++occupied;
        // Find or create the aggregated entry for this item_id.
        int found = -1;
        for (int j = 0; j < n_agg; ++j) {
            if (agg[j].item_id == slot.item_id) { found = j; break; }
        }
        if (found < 0) {
            if (n_agg < sh::RawPerception::kMaxInv) {
                agg[n_agg].item_id  = slot.item_id;
                agg[n_agg].item_cat = slot.item_cat;
                agg[n_agg].qty      = slot.count;
                ++n_agg;
            }
        } else {
            agg[found].qty += slot.count;
            if (agg[found].item_cat == 0u) agg[found].item_cat = slot.item_cat;
        }
    }

    // ── 2. Compute ItemUtility for each unique item ───────────────────────────────────────────
    // Working arrays for hotbar / discard sorting (stack only).
    std::uint16_t hotbar_ids[9];  float hotbar_utils[9];  int n_hotbar_cand = 0;
    std::uint16_t discard_ids[8]; float discard_utils[8]; int n_discard_cand = 0;

    for (int i = 0; i < n_agg; ++i) {
        const Agg& a = agg[i];
        float suf = 0.f;
        const float role = classify(a.item_id, a.item_cat, suf);
        const float gr   = goal_relevance(a.item_id, goal_item, wg, p);
        const float qty  = static_cast<float>(a.qty);
        const float marg = marginal(qty, suf);
        const float util = role * gr * marg;
        const bool  exc  = (suf > 0.f) && (qty > suf);
        const bool  hw   = (role >= kHandWorthy);

        ItemUtility& iu = ranking.items[i];
        iu.item_id     = a.item_id;
        iu.qty         = (a.qty > 0xFFFFu) ? 0xFFFFu : static_cast<std::uint16_t>(a.qty);
        iu.utility     = util;
        iu.excess      = exc;
        iu.hand_worthy = hw;

        // Hotbar candidates: hand_worthy items.
        if (hw) {
            if (n_hotbar_cand < 9) {
                hotbar_ids[n_hotbar_cand]   = a.item_id;
                hotbar_utils[n_hotbar_cand] = util;
                ++n_hotbar_cand;
            } else {
                // Replace the lowest-utility slot if this item has higher utility.
                int min_idx = 0;
                for (int k = 1; k < 9; ++k)
                    if (hotbar_utils[k] < hotbar_utils[min_idx]) min_idx = k;
                if (util > hotbar_utils[min_idx]) {
                    hotbar_ids[min_idx]   = a.item_id;
                    hotbar_utils[min_idx] = util;
                }
            }
        }

        // Discard candidates: excess + !hand_worthy, AND never the goal item or a goal-relevant
        // item (gr > 1 → in the goal's prereq tree). We keep what the current objective needs.
        const bool goal_protected = (a.item_id == goal_item) || (gr > 1.0f);
        if (exc && !hw && !goal_protected) {
            if (n_discard_cand < 8) {
                discard_ids[n_discard_cand]   = a.item_id;
                discard_utils[n_discard_cand] = util;
                ++n_discard_cand;
            } else {
                // Replace highest-utility discard slot if this item has LOWER utility.
                int max_idx = 0;
                for (int k = 1; k < 8; ++k)
                    if (discard_utils[k] > discard_utils[max_idx]) max_idx = k;
                if (util < discard_utils[max_idx]) {
                    discard_ids[max_idx]   = a.item_id;
                    discard_utils[max_idx] = util;
                }
            }
        }
    }

    ranking.n = static_cast<std::uint8_t>(n_agg);

    // ── 3. Sort hotbar_want (descending utility) and discard (ascending utility) ──────────────
    sort_desc(hotbar_ids, hotbar_utils, n_hotbar_cand);
    for (int i = 0; i < n_hotbar_cand; ++i) ranking.hotbar_want[i] = hotbar_ids[i];
    ranking.n_hotbar = static_cast<std::uint8_t>(n_hotbar_cand);

    sort_asc(discard_ids, discard_utils, n_discard_cand);
    for (int i = 0; i < n_discard_cand; ++i) ranking.discard[i] = discard_ids[i];
    ranking.n_discard = static_cast<std::uint8_t>(n_discard_cand);

    // ── 4. Capacity-tight ─────────────────────────────────────────────────────────────────────
    const int free_slots = sh::RawPerception::kMaxInv - occupied;
    ranking.capacity_tight = (free_slots <= kCapTightThreshold);

    return ranking;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
