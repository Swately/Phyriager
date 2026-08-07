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
#include "voyager/ProjectPaths.hpp"   // paths::data_dir() — derived, not a drive letter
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

// D-4 caps. Post-P3 usage MEASURED & printed at build (legacy + recipes_all + loot_* + tags on the real
// 26.1.2 tables): 4267 nodes / 12316 edges — the caps below keep ~3.8× / ~10.6× headroom, asserted loud
// at finalize (add_node/add_edge return kInvalidNode at the cap → cap_overflow flips → the build prints
// FATAL, never silently truncates).
constexpr std::uint32_t kMaxN      = 16384u;
constexpr std::uint32_t kMaxE      = 131072u;
constexpr std::uint16_t kMaxItemId = ItemTable::kMaxItems;   // 1600
constexpr std::uint16_t kGroupBase = 40000u;                 // item-id ≥ this ⇒ a synthetic OR-group
constexpr std::uint16_t kTagBase   = 50000u;                 // item-id ≥ this ⇒ a harvested tag OR-node
constexpr std::uint16_t kMaxGroups = 1024u;
constexpr std::uint16_t kMaxBlocks = 1400u;
constexpr std::uint16_t kMaxMobs   = 256u;
constexpr std::uint16_t kMaxAdv    = 96u;
constexpr int           kMaxDepth  = 32;
// P2/P3 new-table caps (derived from the harvested counts + headroom; asserted at load):
constexpr std::uint16_t kMaxGoalN     = phyriad::voyager::kMaxGoals;   // 160 (125 visible advs + headroom)
constexpr std::uint16_t kMaxGoalSpec  = 512u;      // Σ criteria over the 125 visible advs = 403 + headroom
constexpr std::uint16_t kMaxTags      = 512u;      // 40 recipe-referenced (455 exist) + headroom
constexpr std::uint32_t kMaxTagMemPool= 8192u;     // Σ referenced-tag members = 350 + headroom
constexpr std::uint8_t  kMaxTagMem    = 64u;       // largest referenced tag (#logs = 44) + headroom
// P5: the measured-cost table cap. A row per active (method × item) + the coarse (method × 0) fallbacks;
// a real run touches a few dozen — 2048 is generous, and load_measured_costs fails LOUD past it (D-4).
constexpr std::uint16_t kMaxMeasured  = 2048u;

enum class PKind : std::uint8_t { Item, Block, Mob, Advancement, AndStep };
struct PNode { std::uint8_t kind; std::uint16_t id; };                 // id<kGroupBase item, ≥ group, ≥kTagBase tag
// Phase C / P3: `method` (ObtainMethod) is set on a PRODUCER edge (item OR-node → its AndStep) so the
// risk-aware WeightFn can price it; other edges (step→ingredient, group/tag→member) leave method=None.
// P3 additions: `prov` (Provenance jar/legacy, D-13) + `base_cost` (the deterministic table-derived
// cost, see BASE-COST FORMULA below; >0 for jar producers, 0 for legacy — which keep the method model).
// P5 addition: `result_item` — the item id a PRODUCER edge yields (0 on structural step/group/tag
// edges), the key the measured-cost blend joins on (see MEASURED-COST BLEND). It reuses the struct's
// existing padding, so sizeof(PEdge) is UNCHANGED (16 B) — no growth of the kMaxE edge arena (D-2).
struct PEdge { std::uint8_t kind; std::uint16_t count; std::uint16_t prereq_id; std::uint8_t prereq_kind;
               std::uint8_t method; std::uint8_t prov; std::uint16_t result_item; float base_cost; };
using PGraph = phyriad::search::Graph<PNode, PEdge, kMaxN, kMaxE>;

// Phase C risk model (PHYRIAGER_OBTAIN_MASTER_PLAN §4 / IMPLEMENTATION_STRATEGIES §3.2): base cost +
// inherent risk per method, data-derived (NOT per-goal). The WeightFn inflates the risky branch when
// the agent's PERCEIVED safety is low → a fresh agent branch-mines; a well-equipped one may dig down.
constexpr float kRiskWeight = 8.0f;    // how hard low safety penalises a risky method
inline std::uint8_t method_u8(ObtainMethod m) noexcept { return static_cast<std::uint8_t>(m); }
inline std::uint8_t prov_u8(Provenance p) noexcept { return static_cast<std::uint8_t>(p); }

// ── BASE-COST FORMULA (P3 / ADVANCEMENT_GRAPH S4) — a pure function of harvested table data ────────
// Each producer edge carries a `base_cost`: the expected work to obtain ONE unit, deterministic (NO
// perception, NO randomness — weight_cb() adds only the perceived-risk term on top). Legacy edges keep
// base_cost=0 and are priced by the method model (unchanged); jar edges set it (>0) as follows.
//
//   RECIPE (recipes_all):  base = station_base(station) + kPerIngredient · Σ(ingredient counts) / result_count
//       station_base = the one-off "you must have this station" work: crafting_table/stonecutter → 1,
//       furnace/blast_furnace/smoker/campfire → 2, smithing_table → 3.
//   LOOT (loot_* tables):  expected table-generations to see the item once, from the pool weights —
//       p = rolls_avg · weight_item / Σ(pool item-entry weights);  base = loot_class_base / max(p, kMinP).
//       loot_class_base: block 2, entity 4, chest 24, gameplay 16 (a structure chest is far + rare; a
//       fishing/bartering roll is a repeatable but slow gameplay loop). SIMPLIFICATIONS (documented,
//       deterministic): avg drop-count folded to 1; Σweights is over pool entries whose "name" resolves
//       to a known item id (non-item entries — loot-table refs, tags, empty — are excluded).
//   This yields craft (~1) << block-loot (≥2) << gameplay (≥16) << chest (≥24) — the cost-order gate.
constexpr float kPerIngredient = 0.25f;
constexpr float kMinP          = 0.0005f;   // clamp: a 1-in-2000 drop → loot_class_base·2000, never /0
inline float station_base(const char* st) noexcept {
    if (!st || !st[0]) return 1.0f;
    if (std::strcmp(st, "smithing_table") == 0) return 3.0f;
    if (std::strcmp(st, "furnace") == 0 || std::strcmp(st, "blast_furnace") == 0
        || std::strcmp(st, "smoker") == 0 || std::strcmp(st, "campfire") == 0) return 2.0f;
    return 1.0f;   // crafting_table / stonecutter
}
inline float loot_class_base(ObtainMethod m) noexcept {
    switch (m) { case ObtainMethod::LootBlock:    return 2.0f;  case ObtainMethod::LootEntity:   return 4.0f;
                 case ObtainMethod::LootChest:    return 24.0f; case ObtainMethod::LootGameplay: return 16.0f;
                 default:                          return 8.0f; }
}
// ── MEASURED-COST BLEND (P5 / ADVANCEMENT_GRAPH S6) — refine the base cost with VERIFIED telemetry ──
// tools/costs_aggregate.py distils the P4 event log into per-(method × item) rows: attempts n,
// successes ok, and the mean primitive duration avg_ticks. load_measured_costs() keeps only rows with
// n ≥ kMeasuredCostMinSamples (below that, too few samples to trust → the row is DROPPED, so the weight
// is unchanged, D-11), and precomputes a `measured_scaled` in the SAME unit the base formula uses:
//     ok_rate         = ok / n                                (clamped ≥ kMinOkRate so a total-failure
//     avg_ticks_norm  = avg_ticks / kTicksPerCostUnit          via is a FINITE, not infinite, cost)
//     measured_scaled = avg_ticks_norm / max(ok_rate, kMinOkRate)
// i.e. a via that takes longer OR fails more becomes MORE expensive — a fail-heavy branch is penalised
// by the 1/ok_rate factor (Gather-logs measured 1/10 ok ⇒ ×10). The WeightFn then blends, per producer
// edge whose (method,result_item) matches an active row:
//     w = (1 − kMeasuredAlpha) · w_base  +  kMeasuredAlpha · measured_scaled
// kMeasuredAlpha lets the measurement DOMINATE while the deterministic base keeps a floor (a single
// unlucky run cannot zero a cost). kTicksPerCostUnit is a rough anchor (~a 5 s / ~100-tick primitive ≈
// one base cost unit): it sets the ABSOLUTE scale but NOT the within-item ranking, which the fail-rate
// term drives. HONEST WALL: these four constants are reasoned, NOT yet calibrated against a real
// long-run (none exists — only the P4 smoke); the no-data weight path is byte-identical (the P5 gate).
constexpr std::uint32_t kMeasuredCostMinSamples = 5u;      // rows below this are untrusted → dropped
constexpr float         kMeasuredAlpha          = 0.7f;    // measured share of the blend (base keeps 0.3)
constexpr float         kTicksPerCostUnit       = 100.0f;  // ticks of primitive work ≈ one base cost unit
constexpr float         kMinOkRate              = 0.1f;    // ok-rate floor: a total-failure via is ≤ 10×

// Inherent method risk (0 = safe). Legacy Mine/Hunt keep their Phase-C values; the jar loot classes get
// modest values so their (already-large) base dominates. Perceived-safety scales this in weight_cb.
inline float method_risk(ObtainMethod m) noexcept {
    switch (m) {
        case ObtainMethod::MineBranch:   return 0.15f; case ObtainMethod::MineDigDown:  return 0.85f;
        case ObtainMethod::Hunt:         return 0.30f;
        case ObtainMethod::LootBlock:    return 0.15f; case ObtainMethod::LootEntity:   return 0.30f;
        case ObtainMethod::LootChest:    return 0.10f; case ObtainMethod::LootGameplay: return 0.05f;
        case ObtainMethod::Craft: case ObtainMethod::Smelt: case ObtainMethod::Gather: return 0.0f;
        default:                         return 0.20f;
    }
}

// File scratch (cold; BSS). Sized for the LARGEST harvested table (advancements_full ≈ 3.1 MB) with
// headroom; read_file() fails LOUD (never silently truncates) if a file would overflow it.
constexpr std::size_t kWgBufBytes = 5u * 1024u * 1024u;
char s_wg_buf[kWgBufBytes];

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
    const bool overflow = (n == sizeof(s_wg_buf) - 1u) && (std::fgetc(f) != EOF);  // more bytes remain?
    std::fclose(f);
    if (overflow) {   // LOUD (D-4 / efficiency-mandate): a truncated table is NEVER accepted silently.
        std::fprintf(stderr, "[worldgraph] FATAL: '%s' exceeds the %zu-byte parse buffer — table skipped "
                             "(raise kWgBufBytes)\n", path, sizeof(s_wg_buf));
        return 0u;
    }
    s_wg_buf[n] = '\0';
    return n;
}
// Read the integer after `key` (e.g. "\"count\":") within [from,end); -1 if absent. std::atoi truncates
// the float loot rolls/counts ("3.0" → 3), which is exactly the whole-count we want.
long read_num_after(const char* key, const char* from, const char* end) noexcept {
    const char* k = std::strstr(from, key);
    if (!k || k >= end) return -1;
    const char* p = k + std::strlen(key);
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    return std::atoi(p);
}
// P5: read the FLOATING value after `key` within [from,end); 0.0 if absent (for avg_ticks — atoi would
// truncate the fractional mean). std::strtod stops at the first non-numeric char (comma/brace/space).
double read_dbl_after(const char* key, const char* from, const char* end) noexcept {
    const char* k = std::strstr(from, key);
    if (!k || k >= end) return 0.0;
    const char* p = k + std::strlen(key);
    while (p < end && (*p == ' ' || *p == '\t')) ++p;
    return std::strtod(p, nullptr);
}
// P5: telemetry method wire-name (EventLog `method`, brain kMethName) → ObtainMethod. The Loot* classes
// never appear in the log (no executor yet; the brain guards method<7 → "none"), so they are absent by
// design; an unknown / empty name → None (its rows can match no producer edge → never alter a weight).
ObtainMethod method_of_name(const char* s) noexcept {
    if (!s || !s[0])                        return ObtainMethod::None;
    if (std::strcmp(s, "craft") == 0)       return ObtainMethod::Craft;
    if (std::strcmp(s, "smelt") == 0)       return ObtainMethod::Smelt;
    if (std::strcmp(s, "gather") == 0)      return ObtainMethod::Gather;
    if (std::strcmp(s, "branch_mine") == 0) return ObtainMethod::MineBranch;
    if (std::strcmp(s, "dig_down") == 0)    return ObtainMethod::MineDigDown;
    if (std::strcmp(s, "hunt") == 0)        return ObtainMethod::Hunt;
    return ObtainMethod::None;
}
// Read the first "minecraft:<id>" (or "#minecraft:<id>") registry token in [from,end); strips both
// prefixes into `out`, sets *was_tag when it was a #tag. Returns length (0 if none). The id charset is
// [a-z0-9_] — the token stops at the closing quote / any other char.
std::size_t read_first_mc(const char* from, const char* end, char* out, std::size_t cap, bool* was_tag) noexcept {
    const char* k = std::strstr(from, "minecraft:");
    if (!k || k >= end) { out[0] = '\0'; return 0u; }
    if (was_tag) *was_tag = (k > from && k[-1] == '#');
    const char* s = k + 10;   // past "minecraft:"
    const char* e = s;
    while (e < end && (*e == '_' || (*e >= 'a' && *e <= 'z') || (*e >= '0' && *e <= '9'))) ++e;
    std::size_t len = static_cast<std::size_t>(e - s);
    if (len >= cap) len = cap - 1u;
    std::memcpy(out, s, len); out[len] = '\0';
    return len;
}
// P2: map one advancement criterion's `trigger` (+ its conditions scope, for location→biome/structure)
// to a GoalKind. Every observed 26.1.2 trigger is covered; the long tail (tame/interact/feat triggers)
// honestly falls through to Interact (documented in voyager_worldmodel_test.cpp). See ADVANCEMENTS_DAG.
GoalKind goal_kind_of(const char* trig, const char* xb, const char* xe) noexcept {
    auto eq = [&](const char* s) noexcept { return std::strcmp(trig, s) == 0; };
    if (eq("player_killed_entity") || eq("killed_by_arrow") || eq("player_hurt_entity")
        || eq("entity_hurt_player") || eq("entity_killed_player") || eq("spear_mobs")
        || eq("kill_mob_near_sculk_catalyst")) return GoalKind::KillMob;
    if (eq("changed_dimension") || eq("nether_travel")) return GoalKind::EnterDimension;
    if (eq("effects_changed") || eq("levitation") || eq("used_totem") || eq("hero_of_the_village"))
        return GoalKind::StatusEffects;
    if (eq("started_riding") || eq("ride_entity_in_lava")) return GoalKind::Ride;
    if (eq("bred_animals")) return GoalKind::Breed;
    if (eq("player_generates_container_loot")) return GoalKind::VisitStructure;
    if (eq("location")) {
        const char* s = std::strstr(xb, "\"structures\"");
        return (s && s < xe) ? GoalKind::VisitStructure : GoalKind::VisitBiome;
    }
    if (eq("inventory_changed") || eq("recipe_crafted") || eq("crafter_recipe_crafted")
        || eq("consume_item") || eq("placed_block") || eq("filled_bucket") || eq("using_item")
        || eq("item_durability_changed") || eq("enchanted_item") || eq("brewed_potion")
        || eq("construct_beacon") || eq("shot_crossbow") || eq("fishing_rod_hooked")
        || eq("thrown_item_picked_up_by_player") || eq("thrown_item_picked_up_by_entity")
        || eq("allay_drop_item_on_block") || eq("target_hit")) return GoalKind::HaveItem;
    return GoalKind::Interact;   // honest minimal mapping for the long tail (assert the 125 count, never drop)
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

    // ── P3: harvested item/block tags (referenced by recipes_all; a tag is an OR over its members) ──
    char          tag_name[kMaxTags][48];
    std::uint32_t tag_mem_start[kMaxTags];
    std::uint8_t  tag_mem_n[kMaxTags];
    std::uint16_t tag_mem_pool[kMaxTagMemPool];
    NodeId        tag_node[kMaxTags];               // lazily-created graph OR-node (kInvalidNode until used)
    std::uint16_t n_tags = 0u;
    std::uint32_t tag_mem_used = 0u;

    // ── P2: the all-advancements goal table (125 visible advancements) + their GoalSpec checklists ──
    struct Goal { char id[52]; std::uint8_t tab; std::uint16_t spec_start; std::uint8_t n_spec; };
    Goal          goals[kMaxGoalN];
    std::uint16_t n_goals = 0u;
    GoalSpec      goal_spec_pool[kMaxGoalSpec];
    std::uint16_t n_goal_spec = 0u;

    // ── P5: the loaded measured-cost table (ACTIVE rows only: n ≥ kMeasuredCostMinSamples), key-sorted ──
    // for a zero-alloc binary-search lookup on the weight path. `scaled` is precomputed at load (cold);
    // n/ok/avg_ticks are retained for introspection (measured_of). n_measured==0 ⇒ the no-data path.
    struct MRow { std::uint32_t key;        // (method << 16) | item — the lookup/sort key
                  float         scaled;      // measured_scaled (avg_ticks + fail-rate), precomputed
                  std::uint32_t n, ok;       // raw attempts / successes (introspection)
                  float         avg_ticks; };
    MRow          measured[kMaxMeasured];
    std::uint16_t n_measured = 0u;

    NodeId        loot_leaf = kInvalidNode;         // P3: shared satisfiable AND-leaf for all loot producers
    bool          cap_overflow = false;             // set if any add_node/add_edge hit a D-4 cap (loud fail)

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
    // P3: find a harvested tag's index by name (linear scan over the loaded tags), kInvalid if absent.
    std::uint16_t tag_index(const char* name) const noexcept {
        for (std::uint16_t i = 0u; i < n_tags; ++i)
            if (std::strcmp(tag_name[i], name) == 0) return i;
        return 0xFFFFu;
    }
    // P3: the graph OR-node for tag `ti` (id = kTagBase+ti), created lazily with an edge to each member
    // item node — "a recipe consuming #logs links the tag node; the tag links every resolved member".
    NodeId get_tag_node(std::uint16_t ti) noexcept {
        if (ti >= n_tags) return kInvalidNode;
        if (tag_node[ti] != kInvalidNode) return tag_node[ti];
        const NodeId tn = g.add_node(PNode{ static_cast<std::uint8_t>(PKind::Item),
                                            static_cast<std::uint16_t>(kTagBase + ti) });
        tag_node[ti] = tn;
        if (tn == kInvalidNode) { cap_overflow = true; return kInvalidNode; }
        for (std::uint8_t k = 0u; k < tag_mem_n[ti]; ++k) {
            const std::uint16_t mid = tag_mem_pool[tag_mem_start[ti] + k];
            const NodeId mem = get_item_node(mid);
            if (mem != kInvalidNode) g.add_edge(tn, mem, PEdge{});
        }
        return tn;
    }
    // P3: shared satisfiable AND-leaf that every loot producer edge targets (an AND over nothing =
    // obtainable). Cheap on nodes; each producer's method/prov/cost live on ITS edge, not the leaf.
    NodeId ensure_loot_leaf() noexcept {
        if (loot_leaf == kInvalidNode) { loot_leaf = add_step(); if (loot_leaf == kInvalidNode) cap_overflow = true; }
        return loot_leaf;
    }

    // ── plan_backward callbacks (ctx = this) ────────────────────────────────────────────────────
    static bool sat_cb(NodeId nid, void* ctx) noexcept {
        const Impl* im = static_cast<const Impl*>(ctx);
        const PNode& nd = im->g.node(nid);
        if (nd.kind == static_cast<std::uint8_t>(PKind::AndStep)) return false;
        if (nd.id >= kTagBase) {   // P3 tag OR-node: satisfied if ANY resolved member is held (cost 0)
            const std::uint16_t ti = static_cast<std::uint16_t>(nd.id - kTagBase);
            if (ti >= im->n_tags) return false;
            std::uint32_t s = 0u;
            for (std::uint8_t k = 0u; k < im->tag_mem_n[ti]; ++k) {
                const std::uint16_t mid = im->tag_mem_pool[im->tag_mem_start[ti] + k];
                if (mid < kMaxItemId) s += im->counted[mid];
            }
            return s >= 1u;
        }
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

    // ── P5: measured-cost lookup (zero-alloc; the weight path) ─────────────────────────────────────
    // Binary search the key-sorted `measured` array; 0xFFFF if the key is absent.
    std::uint16_t find_measured_row(std::uint32_t key) const noexcept {
        std::uint16_t lo = 0u, hi = n_measured;
        while (lo < hi) {
            const std::uint16_t mid = static_cast<std::uint16_t>((lo + hi) >> 1);
            if (measured[mid].key < key) lo = static_cast<std::uint16_t>(mid + 1u); else hi = mid;
        }
        return (lo < n_measured && measured[lo].key == key) ? lo : 0xFFFFu;
    }
    // The precomputed measured_scaled for a producer edge's (method, item): the FINE (method,item) row
    // if present, else the COARSE (method,0) fallback. −1 when no active row applies (⇒ no blend).
    float measured_scaled_of(ObtainMethod m, std::uint16_t item) const noexcept {
        if (n_measured == 0u || m == ObtainMethod::None) return -1.0f;
        const std::uint32_t mk = static_cast<std::uint32_t>(method_u8(m)) << 16;
        std::uint16_t idx = find_measured_row(mk | item);
        if (idx == 0xFFFFu && item != 0u) idx = find_measured_row(mk);   // coarse (method,0) fallback
        return (idx == 0xFFFFu) ? -1.0f : measured[idx].scaled;
    }

    // The risk-aware producer-edge weight (captureless; ctx = the Impl). plan_backward_cost minimises it.
    // P3: a JAR producer edge carries its deterministic table-derived base_cost (>0) → that + the method
    // risk term. A LEGACY edge (base_cost==0) keeps the ORIGINAL Phase-C method pricing byte-for-byte, so
    // every pre-existing risk-pick (MineBranch vs MineDigDown, etc.) resolves exactly as before.
    // P5: when an ACTIVE measured row matches this producer's (method, result_item), blend it in — see
    // the MEASURED-COST BLEND block. The no-data path (n_measured==0) returns w_base UNCHANGED (bit-exact).
    static float weight_cb(phyriad::search::EdgeId e, void* ctx) noexcept {
        const Impl* im = static_cast<const Impl*>(ctx);
        const PEdge& pe = im->g.edge_payload(e);
        const ObtainMethod m = static_cast<ObtainMethod>(pe.method);
        const float safety = im->cur_perception ? im->self_safety(*im->cur_perception) : 0.5f;
        float w_base;
        if (pe.base_cost > 0.0f)   // jar producer (P3): stored deterministic base + perceived-risk term
            w_base = pe.base_cost + kRiskWeight * method_risk(m) * (1.0f - safety);
        else {
            float base, risk;
            switch (m) {
                case ObtainMethod::Craft: case ObtainMethod::Smelt:
                case ObtainMethod::Gather:      base = 1.0f; risk = 0.0f;  break;
                case ObtainMethod::MineBranch:  base = 4.0f; risk = 0.15f; break;  // slow, controlled tunnel
                case ObtainMethod::MineDigDown: base = 2.0f; risk = 0.85f; break;  // fast but lava/fall death
                case ObtainMethod::Hunt:        base = 3.0f; risk = 0.30f; break;
                default:                        base = 0.0f; risk = 0.0f;  break;  // OR-choice (group/tag member
                                                                                  // selection): picking a species is
                                                                                  // FREE work — the member's own
                                                                                  // producer carries the real cost.
            }
            w_base = base + kRiskWeight * risk * (1.0f - safety);
        }
        // MEASURED-COST BLEND (P5): only PRODUCER edges (method != None) with an active matching row.
        if (im->n_measured != 0u && m != ObtainMethod::None) {
            const float ms = im->measured_scaled_of(m, pe.result_item);
            if (ms >= 0.0f) return (1.0f - kMeasuredAlpha) * w_base + kMeasuredAlpha * ms;
        }
        return w_base;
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

    // P2: turn one advancement criterion into a GoalSpec (kind via goal_kind_of + a discernible payload:
    // HaveItem→item id (tag→first member), KillMob→mob index, else the criterion ordinal = a checklist slot).
    GoalSpec build_goal_spec(const ItemTable& it, const char* trig,
                             const char* xb, const char* xe, std::uint16_t ord) const noexcept;
};

GoalSpec WorldGraph::Impl::build_goal_spec(const ItemTable& it, const char* trig,
                                           const char* xb, const char* xe, std::uint16_t ord) const noexcept {
    GoalSpec gs; gs.kind = goal_kind_of(trig, xb, xe); gs.payload = ord;   // default: checklist ordinal
    if (gs.kind == GoalKind::HaveItem) {
        const char* item = std::strstr(xb, "\"item");                      // "item"/"items" condition key
        const char* from = (item && item < xe) ? item : xb;
        char nm[48] = {0}; bool tag = false; read_first_mc(from, xe, nm, sizeof(nm), &tag);
        std::uint16_t id = ItemTable::kInvalidId;
        if (nm[0]) {
            if (tag) { const std::uint16_t ti = tag_index(nm);
                       if (ti != 0xFFFFu && tag_mem_n[ti] > 0u) id = tag_mem_pool[tag_mem_start[ti]]; }
            else      id = it.id_of(nm);
        }
        gs.payload = (id != ItemTable::kInvalidId) ? id : 0u;   // 0 = "any item" (undiscernible)
    } else if (gs.kind == GoalKind::KillMob) {
        const char* ty = std::strstr(xb, "\"type\"");
        const char* from = (ty && ty < xe) ? ty : xb;
        char nm[48] = {0}; bool tag = false; read_first_mc(from, xe, nm, sizeof(nm), &tag);
        if (nm[0]) for (std::uint16_t i = 0u; i < n_mobs; ++i)
                       if (std::strcmp(mob_name[i], nm) == 0) { gs.payload = i; break; }
    }
    return gs;
}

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
                    // VIA-LEVEL REACHABILITY (auditor addendum). A stone-tool-material Or-group resolves
                    // (jar-tag order) to [blackstone, cobbled_deepslate, cobblestone] → canonical_species
                    // (no oak) picked members[0]=BLACKSTONE, a Nether-only block whose resource_depth is a
                    // DEEP ore-band (y5..31): the resolver committed the executor to an unreachable
                    // 'mine blackstone' deep-descent that STARVED it in an Overworld forest (obtain drove
                    // nothing → the recovery/light drives won arbitration by default). When none is held or
                    // craftable, prefer the member the agent can actually reach IN CONTEXT: a BULK-SURFACE
                    // raw (mine locate_y==0 — no deep ore-band, e.g. cobblestone/stone) over a DEEP /
                    // dimension-gated one (a resource_depth ore-band, e.g. blackstone). Tie-break to the
                    // canonical Overworld-shallowest stone tool material (cobblestone/stone). Honest: only
                    // PUBLIC resource_depth data + names; wood/oak canonical above is untouched (planks are
                    // craft members, never a mine → mine_of invalid → this gate no-ops for them).
                    if (mem < kMaxItemId && counted[mem] == 0u && !craft_satisfiable(craft_of(mem))) {
                        std::uint16_t surf = 0u; bool have_surf = false;
                        for (std::uint8_t k = 0u; k < sl.n_members; ++k) {
                            const std::uint16_t mk = sl.members[k];
                            if (mk >= kMaxItemId || counted[mk] > 0u) continue;
                            if (mine_of[mk].valid && mine_of[mk].locate_y == 0) {      // bulk-surface raw
                                const char* mn = items->name_of(mk);
                                const bool canon = mn && (std::strcmp(mn, "cobblestone") == 0
                                                          || std::strcmp(mn, "stone") == 0);
                                if (!have_surf || canon) { surf = mk; have_surf = true; if (canon) break; }
                            }
                        }
                        if (have_surf) mem = surf;   // else: no shallow member — keep canonical/members[0]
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
    for (std::uint16_t i = 0u; i < kMaxTags; ++i) im.tag_node[i] = kInvalidNode;
    if (!items.loaded() || recipes.count() == 0u) { im.built = false; return false; }
    im.furnace_id = items.id_of("furnace");
    im.water_bucket_id = items.id_of("water_bucket");   // Phase C: a held water bucket raises self_safety

    char base[512];
    if (data_dir && data_dir[0]) std::snprintf(base, sizeof(base), "%s", data_dir);
    else std::snprintf(base, sizeof(base), "%s", paths::data_dir());   // derived, never a drive letter
    char path[640];

    // ── block_table → name → {mine tool, tier rank} (temp parse into a parallel array) ──────────
    static char     s_bt_name[kMaxBlocks][48];
    static std::uint8_t s_bt_pick[kMaxBlocks];   // 1 = mine==pickaxe (tool-gated)
    static std::uint8_t s_bt_tier[kMaxBlocks];   // required tool rank
    std::uint16_t bt_n = 0u;
    std::snprintf(path, sizeof(path), "%s/block_table_" PHYRIAGER_DATA_VERSION ".json", base);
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
    const bool have_depth = (std::snprintf(path, sizeof(path), "%s/resource_depth_" PHYRIAGER_DATA_VERSION ".json", base) > 0)
                            && read_file(path) > 0u;
    (void)have_depth;   // s_wg_buf now holds resource_depth for depth_lookup below (parsed inline)

    // ── block_drops → item ← block (normal, non-silk drop); fill mine_of ────────────────────────
    std::snprintf(path, sizeof(path), "%s/block_drops_" PHYRIAGER_DATA_VERSION ".json", base);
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
    if (std::snprintf(path, sizeof(path), "%s/resource_depth_" PHYRIAGER_DATA_VERSION ".json", base) > 0 && read_file(path) > 0u) {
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
    std::snprintf(path, sizeof(path), "%s/entity_drops_" PHYRIAGER_DATA_VERSION ".json", base);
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
    std::snprintf(path, sizeof(path), "%s/advancements_" PHYRIAGER_DATA_VERSION ".json", base);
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
            pe.result_item = r.result_id;                         // P5: the measured-cost join key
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
        // Model ONLY the producers obtain() actually acts on (honest cost + reachability): an ungated LOG
        // is hand-gatherable; a gated ORE/STONE is pickaxe-mineable. A self-dropping SOLID (crop, dragon
        // egg, obsidian block…) is NOT hand-gatherable by the resolver — obtain() returns NoPlan for it —
        // so it gets NO legacy gather producer here (it may still be reachable via a jar loot/mob producer,
        // which is honest: a via exists, but the digest is "blocked" until an executor for it lands). This
        // keeps plan_backward_cost's cost/reachability aligned with what the agent can DO (P2 next_goal).
        const bool log_gather = (!M.gated && M.block_cat == bk::LOG);
        const bool ore_stone  = ( M.gated && (M.block_cat == bk::ORE || M.block_cat == bk::STONE));
        if (!log_gather && !ore_stone) continue;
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
            pe.result_item = id;                                  // P5: the measured-cost join key
            im.g.add_edge(res, step, pe);
        }
        if (M.gated && tg != kInvalidNode) im.g.add_edge(step, tg, PEdge{});

        // Producer 2 (ORE only): the fast, lava-risky dig-straight-down — same tool prereq, MineDigDown.
        if (gated_ore) {
            const NodeId step2 = im.add_step();
            if (step2 == kInvalidNode) break;
            PEdge pe2{}; pe2.method = method_u8(ObtainMethod::MineDigDown); pe2.result_item = id;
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
        PEdge pe{}; pe.method = method_u8(ObtainMethod::Hunt); pe.result_item = id;   // P5 join key
        im.g.add_edge(res, step, pe);                          // AND over nothing → obtainable leaf
    }

    // ══ P2/P3: HARVESTED-JAR PRODUCERS + GOAL TABLE (added ALONGSIDE the legacy producers above) ══════
    // (1) TAGS — only those recipes_all references (pre-scan), harvested from tags_items + tags_blocks.
    static char   s_ref_tags[128][48];
    std::uint16_t n_ref = 0u;
    std::snprintf(path, sizeof(path), "%s/recipes_all_" PHYRIAGER_DATA_VERSION ".json", base);
    if (read_file(path) > 0u) {                        // pass 1: collect referenced tag names
        const char* p = s_wg_buf;
        while ((p = std::strstr(p, "\"tag\":")) != nullptr && n_ref < 128u) {
            char tg[48] = {0}; read_str_after("\"tag\":", p, p + 96, tg, sizeof(tg));
            p += 6;
            if (!tg[0]) continue;
            bool dup = false;
            for (std::uint16_t i = 0u; i < n_ref; ++i) if (std::strcmp(s_ref_tags[i], tg) == 0) { dup = true; break; }
            if (!dup) std::snprintf(s_ref_tags[n_ref++], sizeof(s_ref_tags[0]), "%s", tg);
        }
    }
    auto is_ref = [&](const char* nm) noexcept {
        for (std::uint16_t i = 0u; i < n_ref; ++i) if (std::strcmp(s_ref_tags[i], nm) == 0) return true;
        return false;
    };
    auto load_tags = [&](const char* fname) noexcept {
        std::snprintf(path, sizeof(path), "%s/%s", base, fname);
        if (read_file(path) == 0u) return;
        const char* lo = std::strstr(s_wg_buf, "\"tags\":");
        const char* cb = lo ? std::strchr(lo, '{') : nullptr;
        const char* ce = cb ? match_close(cb, '{', '}') : nullptr;
        if (!cb || !ce) return;
        const char* p = cb + 1;
        while (p < ce && im.n_tags < kMaxTags) {
            const char* ns = std::strchr(p, '"');       if (!ns || ns >= ce) break;
            const char* ne = std::strchr(ns + 1, '"');  if (!ne || ne >= ce) break;
            char tn[48]; std::size_t tl = static_cast<std::size_t>(ne - (ns + 1)); if (tl >= 48u) tl = 47u;
            std::memcpy(tn, ns + 1, tl); tn[tl] = '\0';
            const char* ob = std::strchr(ne + 1, '{');  if (!ob || ob >= ce) break;
            const char* oe = match_close(ob, '{', '}'); if (!oe) break;
            if (is_ref(tn) && im.tag_index(tn) == 0xFFFFu) {   // only referenced tags, deduped across files
                const std::uint16_t ti = im.n_tags;
                std::snprintf(im.tag_name[ti], sizeof(im.tag_name[ti]), "%s", tn);
                im.tag_mem_start[ti] = im.tag_mem_used;
                std::uint8_t mn = 0u;
                const char* rm = std::strstr(ob, "\"resolved_members\":");
                const char* ab = (rm && rm < oe) ? std::strchr(rm, '[') : nullptr;
                const char* ae = ab ? match_close(ab, '[', ']') : nullptr;
                for (const char* q = ab ? ab + 1 : nullptr; q && ae && q < ae && mn < kMaxTagMem; ) {
                    const char* ms = std::strchr(q, '"');       if (!ms || ms >= ae) break;
                    const char* me = std::strchr(ms + 1, '"');  if (!me || me > ae) break;
                    char mnm[48]; std::size_t ml = static_cast<std::size_t>(me - (ms + 1)); if (ml >= 48u) ml = 47u;
                    std::memcpy(mnm, ms + 1, ml); mnm[ml] = '\0';
                    const std::uint16_t mid = items.id_of(mnm);
                    if (mid != ItemTable::kInvalidId && mid < kMaxItemId && im.tag_mem_used < kMaxTagMemPool) {
                        im.tag_mem_pool[im.tag_mem_used++] = mid; ++mn;
                    }
                    q = me + 1;
                }
                im.tag_mem_n[ti] = mn;
                ++im.n_tags;
            }
            p = oe + 1;
        }
    };
    load_tags("tags_items_" PHYRIAGER_DATA_VERSION ".json");
    load_tags("tags_blocks_" PHYRIAGER_DATA_VERSION ".json");

    // (2) RECIPES_ALL — a JAR producer per recipe (all types; station-aware method + tag ingredients).
    std::snprintf(path, sizeof(path), "%s/recipes_all_" PHYRIAGER_DATA_VERSION ".json", base);
    if (read_file(path) > 0u) {
        const char* arr = std::strstr(s_wg_buf, "\"recipes\":");
        const char* ab  = arr ? std::strchr(arr, '[') : nullptr;
        const char* ae  = ab ? match_close(ab, '[', ']') : nullptr;
        const char* p   = ab ? ab + 1 : nullptr;
        while (p && ae && p < ae && !im.cap_overflow) {
            const char* rb = std::strchr(p, '{'); if (!rb || rb >= ae) break;
            const char* re = match_close(rb, '{', '}'); if (!re) break;
            // result: the NORMALIZED top-level result object (its "id" has no ':'; raw.result carries "minecraft:")
            std::uint16_t rid = ItemTable::kInvalidId; std::uint32_t rcount = 1u;
            for (const char* scan = rb; scan && scan < re; ) {
                const char* rs = std::strstr(scan, "\"result\":"); if (!rs || rs >= re) break;
                const char* v = rs + 9; while (v < re && (*v==' '||*v=='\t'||*v=='\n'||*v=='\r')) ++v;
                if (*v == '{') {
                    const char* ve = match_close(v, '{', '}'); if (!ve) break;
                    char nm[48] = {0}; read_str_after("\"id\":", v, ve, nm, sizeof(nm));
                    if (nm[0] && !std::strchr(nm, ':')) {
                        rid = items.id_of(nm);
                        const long c = read_num_after("\"count\":", v, ve); rcount = (c > 0) ? (std::uint32_t)c : 1u;
                        break;
                    }
                    scan = ve;
                } else scan = rs + 9;   // "result": null (e.g. smithing_trim) → skip
            }
            if (rid != ItemTable::kInvalidId && rid < kMaxItemId) {
                char st[24] = {0}; read_str_after("\"station\":", rb, re, st, sizeof(st));
                const bool is_smelt = (std::strcmp(st,"furnace")==0 || std::strcmp(st,"blast_furnace")==0
                                    || std::strcmp(st,"smoker")==0 || std::strcmp(st,"campfire")==0);
                const NodeId res  = im.get_item_node(rid);
                const NodeId step = im.add_step();
                if (step == kInvalidNode) { im.cap_overflow = true; break; }
                std::uint32_t ing_units = 0u;
                const char* ig  = std::strstr(rb, "\"ingredients\":");
                const char* igb = ig ? std::strchr(ig, '[') : nullptr;
                const char* ige = igb ? match_close(igb, '[', ']') : nullptr;
                for (const char* q = igb ? igb + 1 : nullptr; q && ige && q < ige; ) {
                    const char* eb = std::strchr(q, '{'); if (!eb || eb >= ige) break;
                    const char* ee = match_close(eb, '{', '}'); if (!ee) break;
                    const long c = read_num_after("\"count\":", eb, ee);
                    ing_units += (c > 0) ? (std::uint32_t)c : 1u;
                    char inm[48] = {0}, itg[48] = {0};
                    read_str_after("\"item\":", eb, ee, inm, sizeof(inm));
                    read_str_after("\"tag\":",  eb, ee, itg, sizeof(itg));
                    NodeId tgt = kInvalidNode;
                    if (inm[0]) { const std::uint16_t iid = items.id_of(inm);
                                  if (iid != ItemTable::kInvalidId) tgt = im.get_item_node(iid); }
                    else if (itg[0]) { const std::uint16_t ti = im.tag_index(itg);
                                       if (ti != 0xFFFFu) tgt = im.get_tag_node(ti); }
                    if (tgt != kInvalidNode) im.g.add_edge(step, tgt, PEdge{});
                    q = ee + 1;
                }
                const std::uint16_t sid = st[0] ? items.id_of(st) : ItemTable::kInvalidId;   // station prereq
                if (sid != ItemTable::kInvalidId && sid < kMaxItemId) {
                    const NodeId sn = im.get_item_node(sid);
                    if (sn != kInvalidNode) im.g.add_edge(step, sn, PEdge{});
                }
                if (res != kInvalidNode) {
                    PEdge pe{}; pe.method = method_u8(is_smelt ? ObtainMethod::Smelt : ObtainMethod::Craft);
                    pe.prov = prov_u8(Provenance::Jar); pe.result_item = rid;   // P5 join key
                    pe.base_cost = station_base(st) + kPerIngredient * static_cast<float>(ing_units)
                                                    / (rcount > 0u ? static_cast<float>(rcount) : 1.0f);
                    if (im.g.add_edge(res, step, pe) == kInvalidNode) im.cap_overflow = true;
                }
            }
            p = re + 1;
        }
    }

    // (3) LOOT — a JAR producer per (table, item), one class per file. Cost = expected table-generations
    // from the pool weights/rolls (BASE-COST FORMULA above). One shared satisfiable leaf per producer.
    auto load_loot = [&](const char* fname, ObtainMethod cls) noexcept {
        std::snprintf(path, sizeof(path), "%s/%s", base, fname);
        if (read_file(path) == 0u) return;
        const char* lo = std::strstr(s_wg_buf, "\"loot_tables\":");
        const char* cb = lo ? std::strchr(lo, '{') : nullptr;
        const char* ce = cb ? match_close(cb, '{', '}') : nullptr;
        if (!cb || !ce) return;
        const char* p = cb + 1;
        while (p < ce && !im.cap_overflow) {
            const char* ns = std::strchr(p, '"');       if (!ns || ns >= ce) break;      // table id key
            const char* ne = std::strchr(ns + 1, '"');  if (!ne || ne >= ce) break;
            const char* ob = std::strchr(ne + 1, '{');  if (!ob || ob >= ce) break;      // table value
            const char* oe = match_close(ob, '{', '}'); if (!oe) break;
            const char* rw   = std::strstr(ob, "\"raw\":");
            const char* rawb = (rw && rw < oe) ? std::strchr(rw, '{') : nullptr;
            const char* rawe = rawb ? match_close(rawb, '{', '}') : nullptr;
            if (rawb && rawe) {
                std::uint16_t titem[96]; float tcost[96]; std::uint8_t tn = 0u;   // per-table item→min cost
                const char* pl  = std::strstr(rawb, "\"pools\":");
                const char* pab = (pl && pl < rawe) ? std::strchr(pl, '[') : nullptr;
                const char* pae = pab ? match_close(pab, '[', ']') : nullptr;
                for (const char* pp = pab ? pab + 1 : nullptr; pp && pae && pp < pae; ) {
                    const char* pb  = std::strchr(pp, '{'); if (!pb || pb >= pae) break;
                    const char* pnd = match_close(pb, '{', '}'); if (!pnd) break;        // pool object [pb,pnd]
                    float rolls = 1.0f;                                                  // rolls avg
                    const char* rr = std::strstr(pb, "\"rolls\":");
                    if (rr && rr < pnd) {
                        const char* v = rr + 8; while (v < pnd && (*v==' '||*v=='\t'||*v=='\n'||*v=='\r')) ++v;
                        if (*v == '{') { const char* ve = match_close(v, '{', '}');
                            const long mn = read_num_after("\"min\":", v, ve), mx = read_num_after("\"max\":", v, ve);
                            const float a = (mn > 0) ? (float)mn : 1.0f, b = (mx > 0) ? (float)mx : a;
                            rolls = 0.5f * (a + b); }
                        else { const long n = std::atoi(v); rolls = (n > 0) ? (float)n : 1.0f; }
                    }
                    // pass A: Σ weights of item entries (names that resolve to a known item id)
                    float W = 0.0f;
                    for (const char* q = pb; q < pnd; ) {
                        const char* nk = std::strstr(q, "\"name\":"); if (!nk || nk >= pnd) break;
                        const char* nn = std::strstr(nk + 7, "\"name\":");
                        const char* sc = (nn && nn < pnd) ? nn : pnd;
                        char inm[48] = {0}; bool wt = false; read_first_mc(nk + 7, sc, inm, sizeof(inm), &wt);
                        if (inm[0] && !wt && items.id_of(inm) != ItemTable::kInvalidId) {
                            const long w = read_num_after("\"weight\":", nk, sc); W += (w > 0) ? (float)w : 1.0f;
                        }
                        q = nk + 7;
                    }
                    if (W <= 0.0f) W = 1.0f;
                    // pass B: base cost per item, min-folded into the per-table map
                    for (const char* q = pb; q < pnd; ) {
                        const char* nk = std::strstr(q, "\"name\":"); if (!nk || nk >= pnd) break;
                        const char* nn = std::strstr(nk + 7, "\"name\":");
                        const char* sc = (nn && nn < pnd) ? nn : pnd;
                        char inm[48] = {0}; bool wt = false; read_first_mc(nk + 7, sc, inm, sizeof(inm), &wt);
                        if (inm[0] && !wt) {
                            const std::uint16_t iid = items.id_of(inm);
                            if (iid != ItemTable::kInvalidId && iid < kMaxItemId) {
                                const long w = read_num_after("\"weight\":", nk, sc);
                                const float wf = (w > 0) ? (float)w : 1.0f;
                                float pr = rolls * wf / W; if (pr < kMinP) pr = kMinP; if (pr > 1.0f) pr = 1.0f;
                                const float base = loot_class_base(cls) / pr;
                                bool found = false;
                                for (std::uint8_t k = 0u; k < tn; ++k) if (titem[k] == iid) { if (base < tcost[k]) tcost[k] = base; found = true; break; }
                                if (!found && tn < 96u) { titem[tn] = iid; tcost[tn] = base; ++tn; }
                            }
                        }
                        q = nk + 7;
                    }
                    pp = pnd + 1;
                }
                for (std::uint8_t k = 0u; k < tn && !im.cap_overflow; ++k) {   // emit one edge per distinct item
                    const NodeId res  = im.get_item_node(titem[k]);
                    const NodeId leaf = im.ensure_loot_leaf();
                    if (res != kInvalidNode && leaf != kInvalidNode) {
                        PEdge pe{}; pe.method = method_u8(cls); pe.prov = prov_u8(Provenance::Jar);
                        pe.result_item = titem[k]; pe.base_cost = tcost[k];   // P5 join key
                        if (im.g.add_edge(res, leaf, pe) == kInvalidNode) im.cap_overflow = true;
                    }
                }
            }
            p = oe + 1;
        }
    };
    load_loot("loot_blocks_" PHYRIAGER_DATA_VERSION ".json",   ObtainMethod::LootBlock);
    load_loot("loot_entities_" PHYRIAGER_DATA_VERSION ".json", ObtainMethod::LootEntity);
    load_loot("loot_chests_" PHYRIAGER_DATA_VERSION ".json",   ObtainMethod::LootChest);
    load_loot("loot_gameplay_" PHYRIAGER_DATA_VERSION ".json", ObtainMethod::LootGameplay);

    // (4) GOAL TABLE — every VISIBLE advancement (NOT under recipes/) → one goal node + its GoalSpec
    // checklist (one spec per criterion; the spec list IS the version-exact roster). Never drop one: a
    // 0-criteria visible advancement still gets a lone Interact spec (the 125 count is asserted).
    std::snprintf(path, sizeof(path), "%s/advancements_full_" PHYRIAGER_DATA_VERSION ".json", base);
    if (read_file(path) > 0u) {
        const char* arr = std::strstr(s_wg_buf, "\"advancements\":");
        const char* ab  = arr ? std::strchr(arr, '[') : nullptr;
        const char* ae  = ab ? match_close(ab, '[', ']') : nullptr;
        const char* p   = ab ? ab + 1 : nullptr;
        while (p && ae && p < ae && im.n_goals < kMaxGoalN) {
            const char* rb = std::strchr(p, '{'); if (!rb || rb >= ae) break;
            const char* re = match_close(rb, '{', '}'); if (!re) break;
            char aid[52] = {0};                                          // the advancement id: '/' and no ':'
            for (const char* sp = rb; sp && sp < re; ) {
                const char* k = std::strstr(sp, "\"id\":"); if (!k || k >= re) break;
                char v[64] = {0}; read_str_after("\"id\":", k, re, v, sizeof(v));
                if (v[0] && std::strchr(v, '/') && !std::strchr(v, ':')) { std::snprintf(aid, sizeof(aid), "%s", v); break; }
                sp = k + 5;
            }
            if (aid[0] && !std::strstr(aid, "recipes/")) {
                Impl::Goal& G = im.goals[im.n_goals];
                std::snprintf(G.id, sizeof(G.id), "%s", aid);
                G.tab = 0u; G.spec_start = im.n_goal_spec; G.n_spec = 0u;
                const char* cb  = std::strstr(rb, "\"criteria\":");        // FIRST criteria (array, before raw)
                const char* csb = cb ? std::strchr(cb, '[') : nullptr;
                const char* cse = csb ? match_close(csb, '[', ']') : nullptr;
                std::uint16_t ord = 0u;
                for (const char* q = csb ? csb + 1 : nullptr;
                     q && cse && q < cse && G.n_spec < 0xFFu && im.n_goal_spec < kMaxGoalSpec; ) {
                    const char* xb = std::strchr(q, '{'); if (!xb || xb >= cse) break;
                    const char* xe = match_close(xb, '{', '}'); if (!xe) break;
                    char trig[48] = {0}; read_str_after("\"trigger\":", xb, xe, trig, sizeof(trig));
                    if (trig[0]) { im.goal_spec_pool[im.n_goal_spec++] = im.build_goal_spec(items, trig, xb, xe, ord); ++G.n_spec; }
                    ++ord;
                    q = xe + 1;
                }
                if (G.n_spec == 0u && im.n_goal_spec < kMaxGoalSpec) {     // never drop a visible advancement
                    im.goal_spec_pool[im.n_goal_spec++] = GoalSpec{ GoalKind::Interact, 0u }; G.n_spec = 1u;
                }
                ++im.n_goals;
            }
            p = re + 1;
        }
    }

    im.g.finalize();
    im.built = true;
    if (im.cap_overflow)   // LOUD (D-4 / efficiency-mandate): never silently drop producers at a cap
        std::fprintf(stderr, "[worldgraph] FATAL: D-4 node/edge cap exceeded (nodes=%u/%u edges=%u/%u) — "
                             "raise kMaxN/kMaxE\n", static_cast<unsigned>(im.g.node_count()),
                             static_cast<unsigned>(kMaxN), static_cast<unsigned>(im.g.edge_count()),
                             static_cast<unsigned>(kMaxE));
    std::fprintf(stderr, "[worldgraph] built: %u nodes / %u edges (cap %u/%u), %u mobs, %u story-advs, "
                         "%u goals, %u tags\n",
                 static_cast<unsigned>(im.g.node_count()), static_cast<unsigned>(im.g.edge_count()),
                 static_cast<unsigned>(kMaxN), static_cast<unsigned>(kMaxE),
                 static_cast<unsigned>(im.n_mobs), static_cast<unsigned>(im.n_adv),
                 static_cast<unsigned>(im.n_goals), static_cast<unsigned>(im.n_tags));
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

// ── P2: the generalised goal frontier over ALL visible advancements ─────────────────────────────
GoalChoice WorldGraph::next_goal(const shm::RawPerception& p, const GoalBitset& done,
                                 GoalCand* alts, std::uint8_t* n_alts,
                                 std::uint8_t alt_cap) const noexcept {
    GoalChoice out;
    if (n_alts) *n_alts = 0u;
    if (!impl_ || !impl_->built) return out;
    Impl& im = *impl_;
    im.cur_perception = &p;                                   // the risk WeightFn reads self-state here
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) im.counted[i] = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxInv; ++i)
        if (p.inv[i].count && p.inv[i].item_id < kMaxItemId) im.counted[p.inv[i].item_id] += p.inv[i].count;
    constexpr float kNavGoalCost = 40.0f;   // a pure nav/interact goal: reachable, but pricier than early item goals
    float best = phyriad::search::kUnreachedDist; std::uint16_t best_goal = kInvalidGoal, best_item = 0u;
    // OLA-2 telemetry: a tiny fixed cheapest-first candidate ring (D-2 zero-alloc; capacity bounds the
    // caller's request). Insertion-sorted as goals are scored → the top-`alt_cap` reachable candidates.
    constexpr std::uint8_t kCandMax = 8u;
    GoalCand      cand[kCandMax];
    std::uint8_t  n_cand = 0u;
    const std::uint8_t want_cand = (alts && alt_cap) ? (alt_cap < kCandMax ? alt_cap : kCandMax) : 0u;
    auto try_insert = [&](std::uint16_t item, float c) noexcept {
        if (!want_cand) return;
        if (n_cand == want_cand && c >= cand[n_cand - 1u].cost) return;   // no room + not cheaper than the worst
        std::uint8_t i = (n_cand < want_cand) ? n_cand : static_cast<std::uint8_t>(want_cand - 1u);
        if (n_cand < want_cand) ++n_cand;
        for (; i > 0u && cand[i - 1u].cost > c; --i) cand[i] = cand[i - 1u];   // shift worse entries right
        cand[i].want_item_id = item; cand[i].cost = c;
    };
    for (std::uint16_t gi = 0u; gi < im.n_goals; ++gi) {
        if (done.test(gi)) continue;                          // ProgressReader says this advancement is done
        const Impl::Goal& G = im.goals[gi];
        float gcost = phyriad::search::kUnreachedDist; std::uint16_t gitem = 0u; bool any = false;
        for (std::uint16_t s = G.spec_start; s < static_cast<std::uint16_t>(G.spec_start + G.n_spec); ++s) {
            const GoalSpec& sp = im.goal_spec_pool[s];
            if (sp.kind == GoalKind::HaveItem && sp.payload != 0u && sp.payload < kMaxItemId) {
                const NodeId it = im.item_node[sp.payload];
                if (it == kInvalidNode) continue;
                std::uint32_t n = 0u;                         // cheapest REACHABLE enabling item, by plan cost
                if (phyriad::search::plan_backward_cost(im.g, it, &Impl::sat_cb, &Impl::kind_cb,
                                                        &Impl::weight_cb, &im, im.arena, im.steps, &n)
                    // Honest gate: plan_backward_cost's reachability is optimistic (it prices any self-
                    // dropping block as a cost-1 gather — e.g. dragon_egg). Require the counted resolver
                    // to also yield a real, actionable primitive before we treat the item as obtainable.
                    && im.obtain(sp.payload, 1u, 0).kind != Primitive::NoPlan) {
                    const float c = im.arena.dist_[it];
                    if (c < gcost) { gcost = c; gitem = sp.payload; any = true; }
                }
            } else if (kNavGoalCost < gcost) {                // non-item goal → reachable-by-nav, constant cost
                gcost = kNavGoalCost; gitem = 0u; any = true;
            }
        }
        if (any) {
            try_insert(gitem, gcost);                          // OLA-2: rank this goal's cheapest enabling item
            if (gcost < best) { best = gcost; best_goal = gi; best_item = gitem; }
        }
    }
    out.goal_index = best_goal; out.want_item_id = best_item;
    out.cost = (best_goal == kInvalidGoal) ? 0.0f : best;
    if (alts && n_alts) { for (std::uint8_t i = 0u; i < n_cand; ++i) alts[i] = cand[i]; *n_alts = n_cand; }
    return out;
}

std::uint16_t WorldGraph::goal_count() const noexcept { return (impl_ && impl_->built) ? impl_->n_goals : 0u; }
const char* WorldGraph::goal_adv_id(std::uint16_t goal_index) const noexcept {
    return (impl_ && impl_->built && goal_index < impl_->n_goals) ? impl_->goals[goal_index].id : "";
}
std::uint16_t WorldGraph::goal_index_of(const char* adv_id) const noexcept {
    if (!impl_ || !impl_->built || !adv_id) return kInvalidGoal;
    // The goal table stores advancement ids BARE ("story/upgrade_tools" — built with the ':'-free
    // filter at construction, line ~1326). The save records them NAMESPACED ("minecraft:story/..."),
    // and ProgressReader hands those raw prefixed ids straight in. Tolerate the "minecraft:" namespace
    // so the done-ids actually map — otherwise adv_done never populates and next_goal re-selects an
    // already-done advancement (whose held enabling item resolves Done) forever: the >1h goal-
    // stagnation root (2026-07-09, probe-verified: bare->124, "minecraft:"->kInvalidGoal).
    if (std::strncmp(adv_id, "minecraft:", 10) == 0) adv_id += 10;
    for (std::uint16_t i = 0u; i < impl_->n_goals; ++i)
        if (std::strcmp(impl_->goals[i].id, adv_id) == 0) return i;
    return kInvalidGoal;
}
std::uint8_t WorldGraph::goal_specs(std::uint16_t goal_index, GoalSpec* out, std::uint8_t cap) const noexcept {
    if (!impl_ || !impl_->built || goal_index >= impl_->n_goals || !out) return 0u;
    const Impl::Goal& G = impl_->goals[goal_index];
    std::uint8_t n = 0u;
    for (std::uint16_t s = G.spec_start; s < static_cast<std::uint16_t>(G.spec_start + G.n_spec) && n < cap; ++s)
        out[n++] = impl_->goal_spec_pool[s];
    return n;
}

// ── P3: enumerate an item's producer vias (each producer edge → one Via) ────────────────────────
std::uint8_t WorldGraph::vias_of(std::uint16_t item_id, Via* out, std::uint8_t cap) const noexcept {
    if (!impl_ || !impl_->built || item_id >= kMaxItemId || !out) return 0u;
    const Impl& im = *impl_;
    const NodeId itemN = im.item_node[item_id];
    if (itemN == kInvalidNode) return 0u;
    std::uint8_t n = 0u;
    const auto nbrs = im.g.neighbors(itemN);
    for (std::uint32_t i = 0u; i < nbrs.size() && n < cap; ++i) {
        const PEdge* pe = nbrs[i].edge;
        Via v;
        v.method    = static_cast<ObtainMethod>(pe->method);
        v.prov      = static_cast<Provenance>(pe->prov);
        v.detail    = pe->prereq_id;
        v.base_cost = pe->base_cost;
        out[n++] = v;
    }
    return n;
}

std::uint8_t WorldGraph::tag_members(const char* tag_name, std::uint16_t* out, std::uint8_t cap) const noexcept {
    if (!impl_ || !impl_->built || !tag_name || !out) return 0u;
    const Impl& im = *impl_;
    const std::uint16_t ti = im.tag_index(tag_name);
    if (ti == 0xFFFFu) return 0u;
    std::uint8_t n = 0u;
    for (std::uint8_t k = 0u; k < im.tag_mem_n[ti] && n < cap; ++k)
        out[n++] = im.tag_mem_pool[im.tag_mem_start[ti] + k];
    return n;
}

// ── P5: load the measured-cost table (costs_measured.v1.json) and blend it into the WeightFn ────────
// ── MENU_PRIMITIVE P2: a REMEMBERED chest is a producer ──────────────────────────────────────────
// Until now the place-book knew WHERE chests were and the graph knew how to CRAFT/SMELT/MINE/HUNT,
// and the two never met: LmKind::Chest had no consumer anywhere in the brain. A chest the agent has
// actually had open, holding N of item X, is a genuine third way to obtain X — usually the cheapest
// one, because the work is walking rather than mining.
//
// COST, derived rather than invented. The P5 blend already fixes the currency: kTicksPerCostUnit
// (=100) ticks of primitive work ≈ one cost unit. So both constants below are just that currency
// applied to work this codebase can already bound:
//   * the actuation — open + a short slot sweep + close is ~80 brain ticks (chest_deposit /
//     chest_withdraw declare tick_bound 168 for a FULL 27-slot sweep; a targeted withdraw exits
//     early), so 80/100 = 0.8 cost units;
//   * the walk — a sprinting agent covers ~5 blocks/s ≈ 4 ticks per block, so 4/100 = 0.04 per block.
// This is the FIRST position-dependent input to the graph's cost (self_safety reads armour/hp/water
// bucket, never px/pz), which is exactly the intent: "worth walking 50 blocks for diamonds, not for
// dirt" is a statement about distance. Break-even vs a legacy branch-mine (4.0 + risk) lands around
// 80-90 blocks at neutral safety. HONEST WALL: reasoned from the same anchors as the P5 constants,
// NOT calibrated against a real long-run — none exists.
constexpr float kChestBaseCost     = 0.8f;    // open + sweep + close ≈ 80 ticks / kTicksPerCostUnit
constexpr float kChestCostPerBlock = 0.04f;   // ~4 ticks per block sprinting / kTicksPerCostUnit

std::uint8_t WorldGraph::add_chest_producers(const ChestStock* stocks, std::uint8_t n) noexcept {
    if (!impl_ || !impl_->built || !stocks || n == 0u) return 0u;
    Impl& im = *impl_;

    std::uint8_t added = 0u;
    for (std::uint8_t i = 0u; i < n; ++i) {
        const ChestStock& cs = stocks[i];
        // An unrecorded chest is NOT a producer. This is the byte-identical no-data gate: a
        // place-book where nothing has been opened yet adds zero edges and cannot move any weight.
        if (cs.item_id == 0u || cs.count == 0u) continue;

        const NodeId res  = im.get_item_node(cs.item_id);
        const NodeId leaf = im.ensure_loot_leaf();      // AND over nothing → an obtainable leaf
        if (res == kInvalidNode || leaf == kInvalidNode) { im.cap_overflow = true; break; }

        const float dist = (cs.distance > 0.0f) ? cs.distance : 0.0f;
        PEdge pe{};
        pe.method      = method_u8(ObtainMethod::LootChest);
        pe.prov        = prov_u8(Provenance::Legacy);   // PERCEIVED memory, not a jar loot table
        pe.result_item = cs.item_id;                    // P5 measured-cost join key
        pe.base_cost   = kChestBaseCost + kChestCostPerBlock * dist;
        if (im.g.add_edge(res, leaf, pe) == kInvalidNode) { im.cap_overflow = true; break; }
        ++added;
    }

    // Re-bake the CSR. Graph::finalize() recomputes row_start_ from out_deg_ (which add_edge keeps
    // incrementing) and re-scatters ALL of tmp_ (which retains every edge ever staged), so a second
    // finalize after post-build add_edge calls yields a correct adjacency — verified against
    // Graph.hpp:65-80 rather than assumed. Cold only: it puts a MaxN-wide cursor array on the stack
    // and must never run while a search is in flight.
    if (added != 0u) im.g.finalize();
    return added;
}

bool WorldGraph::load_measured_costs(const char* path) noexcept {
    if (!impl_ || !impl_->built) return false;
    Impl& im = *impl_;
    im.n_measured = 0u;                                   // reset first → the no-data path is byte-identical
    if (!path || !path[0]) return false;
    if (read_file(path) == 0u) return false;             // missing / corrupt / oversized → zero entries

    const char* arr = std::strstr(s_wg_buf, "\"rows\":");
    const char* ab  = arr ? std::strchr(arr, '[') : nullptr;
    const char* ae  = ab ? match_close(ab, '[', ']') : nullptr;
    bool overflow = false;
    for (const char* p = ab ? ab + 1 : nullptr; p && ae && p < ae; ) {
        const char* rb = std::strchr(p, '{'); if (!rb || rb >= ae) break;
        const char* re = match_close(rb, '{', '}'); if (!re) break;
        p = re + 1;                                       // advance before any `continue`

        char meth[24] = {0}; read_str_after("\"method\":", rb, re, meth, sizeof(meth));
        const ObtainMethod m = method_of_name(meth);
        if (m == ObtainMethod::None) continue;            // not a producer method (e.g. "") → cannot match
        const long item = read_num_after("\"item\":", rb, re);
        const long n     = read_num_after("\"n\":",   rb, re);
        const long okv   = read_num_after("\"ok\":",  rb, re);
        if (n < static_cast<long>(kMeasuredCostMinSamples)) continue;   // untrusted → drop (weight unchanged)
        if (item < 0 || item >= static_cast<long>(kMaxItemId)) continue;
        if (im.n_measured >= kMaxMeasured) { overflow = true; break; }

        const double avg  = read_dbl_after("\"avg_ticks\":", rb, re);
        const float ok_rate = (n > 0) ? static_cast<float>(okv < 0 ? 0 : okv) / static_cast<float>(n) : 0.0f;
        const float clamped = ok_rate < kMinOkRate ? kMinOkRate : ok_rate;
        Impl::MRow& row = im.measured[im.n_measured++];
        row.key       = (static_cast<std::uint32_t>(method_u8(m)) << 16) | static_cast<std::uint32_t>(item);
        row.scaled    = (static_cast<float>(avg) / kTicksPerCostUnit) / clamped;
        row.n         = static_cast<std::uint32_t>(n);
        row.ok        = static_cast<std::uint32_t>(okv < 0 ? 0 : okv);
        row.avg_ticks = static_cast<float>(avg);
    }
    if (overflow) {   // D-4 / efficiency-mandate: never a partially-applied table — reject the whole file.
        std::fprintf(stderr, "[worldgraph] FATAL: measured-cost rows exceed kMaxMeasured=%u — table "
                             "REJECTED (raise the cap)\n", static_cast<unsigned>(kMaxMeasured));
        im.n_measured = 0u;
        return false;
    }
    // Key-sort (insertion sort; cold, ≤kMaxMeasured, deterministic) for the binary-search weight lookup.
    for (std::uint16_t i = 1u; i < im.n_measured; ++i) {
        const Impl::MRow t = im.measured[i];
        std::int32_t j = static_cast<std::int32_t>(i) - 1;
        while (j >= 0 && im.measured[j].key > t.key) { im.measured[j + 1] = im.measured[j]; --j; }
        im.measured[j + 1] = t;
    }
    std::fprintf(stderr, "[worldgraph] measured costs: %u active row(s) from '%s' (kept n>=%u, alpha=%.2f)\n",
                 static_cast<unsigned>(im.n_measured), path,
                 static_cast<unsigned>(kMeasuredCostMinSamples), static_cast<double>(kMeasuredAlpha));
    return im.n_measured > 0u;
}

bool WorldGraph::measured_of(ObtainMethod method, std::uint16_t item, std::uint32_t* n,
                             std::uint32_t* ok, float* avg_ticks) const noexcept {
    if (!impl_ || !impl_->built || impl_->n_measured == 0u || method == ObtainMethod::None) return false;
    const Impl& im = *impl_;
    const std::uint32_t mk = static_cast<std::uint32_t>(method_u8(method)) << 16;
    std::uint16_t idx = im.find_measured_row(mk | static_cast<std::uint32_t>(item));
    if (idx == 0xFFFFu && item != 0u) idx = im.find_measured_row(mk);   // coarse (method,0) fallback
    if (idx == 0xFFFFu) return false;
    const Impl::MRow& r = im.measured[idx];
    if (n) *n = r.n;
    if (ok) *ok = r.ok;
    if (avg_ticks) *avg_ticks = r.avg_ticks;
    return true;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
