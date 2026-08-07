// apps/voyager_agent/include/voyager/WorldGraph.hpp
// WorldModel Foundation A (brain side) — the unified, deep, decomposing game-knowledge graph.
//
// GENERALISES FR-PHYRIAGER-11's RecipePlanner from CRAFT-only to EVERY way an item is obtained —
// CRAFT, SMELT (+ fuel + furnace), MINE (+ tool-tier + Y-band), MOB_DROP, GATHER — plus the
// Minecraft advancement tree as the goal source. ONE search::Graph<PNode,PEdge,…> is built once
// (cold) from the shipped tables (ItemTable, RecipeBook) + the world tables loaded here
// (block_drops, block_table, entity_drops, resource_depth, advancements; fuels via an inline
// fixture until the mod dumps fuels_<ver>.json). `plan()` runs search::plan_backward for an honest
// reachability gate, then a COUNT-aware recursive demand resolver that — exactly as FR-11's bug-2
// fix, now spanning fuel budgets and tool tiers — never returns an "execute" step unless every
// counted prerequisite (ingredients / input + fuel + furnace / tool-tier / table) is satisfied.
//
// Honesty (PHYRIAGER_CANON §0 + MASTER_PLAN §0): the graph encodes only PUBLIC game RULES — recipes,
// drop tables, fuel values, tool tiers, ore Y-band DISTRIBUTIONS. It never encodes a specific unseen
// vein's coordinate: a mine target out of sight yields a `Locate(dig-to-Y)` strategy handed to nav,
// never a fake position. Counts come from the HUD.
//
// Dogmas: D-2 (graph + tables built once cold; plan() is zero-alloc over the heap PIMPL's arenas),
// D-4 fixed caps, D-7 noexcept, D-12 (reuses the `search` pillar + the FR-9/10/11 tables — no
// hand-rolled planner), D-13/honesty. Reflex survival still arbitrates ABOVE the planner.
#pragma once
#include "voyager/ShmChannels.hpp"   // shm::RawPerception, block::*, item::*

#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

class ItemTable;
class RecipeBook;

// The next primitive action the resolver commits to (handed to the brain / nav).
enum class Primitive : std::uint8_t {
    NoPlan = 0,   // goal unreachable from current public knowledge (honest no-plan)
    Done   = 1,   // already have the goal
    Gather = 2,   // hand-break a tier-0 raw (logs) — gather_block_cat/item_cat
    Mine   = 3,   // break a tool-gated block (stone/ore) — needs the tool tier (already satisfied)
    Smelt  = 4,   // smelt result_item_id (furnace + input + fuel already counted-satisfied)
    Craft  = 5,   // craft result_item_id (ingredients + table already counted-satisfied)
    Hunt   = 6,   // kill a mob for its drop (mob_id) — nav/combat finds it
    Locate = 7,   // the mine target is not obtainable at the surface → dig toward locate_y (nav)
};

// The production METHOD a producer edge represents (Phase C risk layer). Stored on the producer
// PEdge so the risk-aware WeightFn can price it, and surfaced on the chosen WorldPlan.method so the
// executor honours the risk pick. A deep ore has BOTH a MineBranch (safe/slow) and a MineDigDown
// (fast/deadly) producer; plan_backward_cost picks the cheaper one given the agent's perceived safety.
// P3 (ADVANCEMENT_GRAPH S4): the four Loot* methods are the harvested loot-table producers — one per
// obtainment class (block break, mob kill, structure chest, gameplay: fishing/bartering/gifts/…).
enum class ObtainMethod : std::uint8_t {
    None = 0, Craft = 1, Smelt = 2, Gather = 3, MineBranch = 4, MineDigDown = 5, Hunt = 6,
    LootBlock = 7, LootEntity = 8, LootChest = 9, LootGameplay = 10,
};

// P3 (ADVANCEMENT_GRAPH §5 D-13): every producer edge carries its provenance — `Legacy` = the
// pre-existing hand-curated tables (block_drops/entity_drops/RecipeBook, loaded as today), `Jar` =
// the harvested-from-the-real-jar tables (recipes_all / loot_* / tags). The new tables ADD producers
// alongside the legacy ones; they never replace them (so every existing behaviour is preserved).
enum class Provenance : std::uint8_t { Legacy = 0, Jar = 1 };

// P2 (ADVANCEMENT_GRAPH S3): the goal vocabulary beyond item-goals. Each visible advancement's
// criteria triggers map onto these capability classes (ADVANCEMENTS_DAG.md). A goal node holds one
// GoalSpec PER criterion, so the spec LIST *is* the version-exact checklist harvested from the jar
// (adventuring_time → 54 VisitBiome specs = the biome roster; monsters_hunted → the mob roster;
// balanced_diet → the food set) — D-16, derived not hand-copied.
enum class GoalKind : std::uint8_t {
    HaveItem = 0,       // inventory_changed / recipe_crafted / consume_item / placed_block / filled_bucket …
    VisitBiome = 1,     // location (biome predicate)
    VisitStructure = 2, // location (structure predicate) / player_generates_container_loot
    EnterDimension = 3, // changed_dimension / nether_travel
    KillMob = 4,        // player_killed_entity / killed_by_arrow / player_hurt_entity / spear_mobs …
    StatusEffects = 5,  // effects_changed / levitation / used_totem / hero_of_the_village
    Ride = 6,           // started_riding / ride_entity_in_lava
    Breed = 7,          // bred_animals
    Interact = 8,       // tame_animal / item_used_on_block / villager_trade / … (honest catch-all)
};

// One criterion, mapped to a goal capability. `payload`: for HaveItem = the item id (tag → first
// resolved member) when discernible else 0; for KillMob = the mob-table index when discernible else
// 0; for the location/dimension/interact classes = the criterion's ordinal within its advancement
// (an opaque checklist slot — the count of specs is the roster size, which is what the gate asserts).
struct GoalSpec {
    GoalKind      kind    = GoalKind::Interact;
    std::uint16_t payload = 0u;
};

// One obtainment VIA of an item = one producer edge, surfaced for the golden-via-set oracle tests
// (ADVANCEMENT_GRAPH P3). `base_cost` is the deterministic table-derived cost (see WorldGraph.cpp
// "BASE-COST FORMULA"); jar producers set it (>0), legacy producers report 0 (their cost is the
// method risk model). `detail` = recipe index / loot-class ordinal (diagnostic only).
struct Via {
    ObtainMethod  method    = ObtainMethod::None;
    Provenance    prov      = Provenance::Legacy;
    std::uint16_t detail    = 0u;
    float         base_cost = 0.0f;
};

// The all-advancements goal layer (ADVANCEMENT_GRAPH P2). kMaxGoals caps the visible-advancement set
// (125 today = the rows NOT under minecraft:recipes/) with headroom; the done-bitset is over the
// SAME index order (goal_index_of / goal_adv_id expose the mapping so ProgressReader's done-id
// strings can be turned into bits without this header depending on ProgressReader).
inline constexpr std::uint16_t kMaxGoals    = 160u;      // 125 visible advancements + headroom
inline constexpr std::uint16_t kInvalidGoal = 0xFFFFu;

// A fixed-width done set over the goal-index space (bit i ⇔ goal i complete). POD, alloc-free — the
// caller (a mapper over ProgressReader.snapshot().done_ids) sets bits via goal_index_of(id).
struct GoalBitset {
    std::uint64_t w[(kMaxGoals + 63u) / 64u] = {};
    void set(std::uint16_t i) noexcept { if (i < kMaxGoals) w[i >> 6] |= (std::uint64_t{1} << (i & 63u)); }
    bool test(std::uint16_t i) const noexcept { return i < kMaxGoals && (w[i >> 6] & (std::uint64_t{1} << (i & 63u))); }
};

// next_goal()'s pick: the cheapest reachable unsatisfied goal + the actionable item to pursue toward
// it now (0 for a pure nav/interact goal). goal_index == kInvalidGoal ⇒ nothing left / nothing
// reachable.
struct GoalChoice {
    std::uint16_t goal_index   = kInvalidGoal;
    std::uint16_t want_item_id = 0u;
    float         cost         = 0.0f;
};

// OLA-2 telemetry (the "goal" kind's rationale array): one ranked alternate goal — the enabling
// item to pursue toward a runner-up advancement, with its plan cost. POD, alloc-free. next_goal()
// can fill a small caller-owned array of these (cheapest-first) so the brain can log WHY it chose
// the goal it did and what the near-alternatives cost, without a second graph pass.
struct GoalCand {
    std::uint16_t want_item_id = 0u;
    float         cost         = 0.0f;
};

struct WorldPlan {
    Primitive     kind            = Primitive::NoPlan;
    std::uint16_t result_item_id  = 0u;   // Craft/Smelt: the item to produce (→ RawCommand.craft_item / smelt_item)
    std::uint8_t  gather_block_cat= 0u;   // Gather/Mine: block::* category to seek in the FOV fan
    std::uint16_t gather_item_cat = 0u;   // Gather/Mine: item::* the block drops (verifier expectation)
    std::uint8_t  tool_tier       = 0u;   // Mine: required tool tier (0=none/any) — hold_slot/digest hint
    std::uint16_t mob_id          = 0u;   // Hunt: mob table index (for the digest + nav target)
    std::int32_t  locate_y        = 0;    // Locate: dig-toward Y from resource_depth (0 = none)
    std::uint16_t want_item_id    = 0u;   // the immediate sub-target this step is about
    std::uint32_t need = 0u, have = 0u;   // counted: units needed / held of want
    std::uint8_t  method          = 0u;   // ObtainMethod of the cost-chosen producer (Phase C risk pick) —
                                          // e.g. Mine ⇒ MineBranch (safe) vs MineDigDown (fast, lava-risk).
    char          digest[112]     = {};   // "make X: smelt Y (need 8 raw_iron, have 3; fuel ok)" — LLM/goal
};

class WorldGraph {
public:
    WorldGraph() noexcept = default;
    ~WorldGraph() noexcept;
    WorldGraph(const WorldGraph&)            = delete;   // holds a big address-stable graph (heap PIMPL)
    WorldGraph& operator=(const WorldGraph&) = delete;

    // Cold: build the unified graph from the shipped tables + the world tables under `data_dir`
    // (nullptr → paths::data_dir()). Both `items` and `recipes` must outlive this
    // (non-owning). Returns false if the core tables are empty (honest degrade → plan yields NoPlan).
    // Missing optional files (fuels/mobs/depth/advancements) degrade gracefully (fewer producers).
    [[nodiscard]] bool build(const ItemTable& items, const RecipeBook& recipes,
                             const char* data_dir = nullptr) noexcept;
    [[nodiscard]] bool ready() const noexcept;

    // Hot-ish (brain tick), zero-alloc: the next concrete primitive toward `goal_item_id`
    // (search::plan_backward reachability + the counted demand resolver).
    // want_count = how many of the goal to have (default 1). >1 lets a "keep a spare" maintenance goal
    // (e.g. 2 stone_pickaxes) drive a craft even when 1 is already held — Done only at counted ≥ want_count.
    [[nodiscard]] WorldPlan plan(const shm::RawPerception& p, std::uint16_t goal_item_id,
                                 std::uint32_t want_count = 1u) const noexcept;

    // Goal layer: the cheapest still-unheld item among the FIRST unsatisfied `story/*` advancement
    // whose parent is satisfied (the data-driven goal, replacing the hardcoded ladder). 0 if all
    // satisfied / no advancements loaded. Cold/warm. UNCHANGED (the brain-facing compat surface).
    [[nodiscard]] std::uint16_t next_goal_item(const shm::RawPerception& p) const noexcept;

    // P2 (ADVANCEMENT_GRAPH S3): the generalised goal frontier over ALL visible advancements. Given a
    // `done` bitset (produced elsewhere from the save read-back — this class does NOT depend on
    // ProgressReader), returns the cheapest REACHABLE unsatisfied goal by plan_backward_cost over its
    // enabling item(s). An overload of next_goal_item's role (kept alongside it, not replacing it).
    // Hot-ish, zero-alloc (reuses the PIMPL arena; no heap growth).
    // OLA-2: `alts`/`n_alts`/`alt_cap` are OPTIONAL telemetry out-params (default nullptr/0 → the
    // existing call-sites are byte-for-byte unchanged). When supplied, next_goal writes the top
    // `alt_cap` reachable candidates (their enabling want_item_id + plan cost) cheapest-first into
    // `alts[]` — including the chosen best at [0] — and sets *n_alts to the count written. No heap.
    [[nodiscard]] GoalChoice next_goal(const shm::RawPerception& p, const GoalBitset& done,
                                       GoalCand* alts = nullptr, std::uint8_t* n_alts = nullptr,
                                       std::uint8_t alt_cap = 0u) const noexcept;

    // ── goal-table introspection (cold/warm; alloc-free) ──────────────────────────────────────────
    [[nodiscard]] std::uint16_t goal_count() const noexcept;                    // # visible advancements loaded
    [[nodiscard]] const char*   goal_adv_id(std::uint16_t goal_index) const noexcept;   // "" if out of range
    [[nodiscard]] std::uint16_t goal_index_of(const char* adv_id) const noexcept;       // kInvalidGoal if absent
    // The goal's criteria-derived GoalSpec checklist. Writes up to `cap` specs into `out`, returns the
    // count written (== the full criterion count when cap is large enough). 0 for an unknown index.
    [[nodiscard]] std::uint8_t  goal_specs(std::uint16_t goal_index, GoalSpec* out, std::uint8_t cap) const noexcept;

    // ── producer-edge introspection (cold/warm; alloc-free) — the golden via-set oracle (P3) ──────
    // Enumerate every obtainment via of `item_id` (each producer edge → one Via with its method +
    // provenance + table-derived base cost). Writes up to `cap`, returns the count.
    [[nodiscard]] std::uint8_t  vias_of(std::uint16_t item_id, Via* out, std::uint8_t cap) const noexcept;

    // Resolved members of a harvested item/block tag (e.g. "oak_logs" → {oak_log, oak_wood, …}).
    // Writes up to `cap` member item ids, returns the count (0 if the tag was not harvested).
    [[nodiscard]] std::uint8_t  tag_members(const char* tag_name, std::uint16_t* out, std::uint8_t cap) const noexcept;

    // ── P5 (ADVANCEMENT_GRAPH S6): measured-cost blending ─────────────────────────────────────────
    // COLD (callable after build()): parse the measured-cost table `costs_measured.v1.json` (emitted
    // by tools/costs_aggregate.py from the P4 telemetry log) into a fixed-cap array (explicit kMax +
    // loud D-4 overflow) and blend it into the WeightFn. Only rows with n ≥ the sample threshold are
    // retained. A missing / corrupt / oversized file → false + ZERO entries, and the weight path stays
    // BYTE-IDENTICAL to the no-data behaviour (the P5 gate). Idempotent: each call fully replaces the
    // table. Returns true iff ≥1 active row loaded. D-11: refine from VERIFIED data, not trained weights.
    [[nodiscard]] bool load_measured_costs(const char* path) noexcept;

    // ── MENU_PRIMITIVE P2: a REMEMBERED chest is a producer ───────────────────────────────────────
    // One entry = "a Chest landmark I have actually had open records holding `count` of `item_id`,
    // and it is `distance` blocks away". Deliberately NOT a LandmarkMemory reference: the caller
    // projects the place-book into this flat POD, so WorldGraph gains no dependency on the place-book
    // and the producer is unit-testable without one.
    struct ChestStock {
        std::uint16_t item_id  = 0u;   // item-table id the chest was last seen to hold (0 = ignored)
        std::uint16_t count    = 0u;   // how many (0 = ignored — an unrecorded chest is NOT a producer)
        float         distance = 0.0f; // blocks from the agent to that chest
    };

    // COLD (callable after build(), like load_measured_costs): register one LootChest producer edge
    // per stock entry, then re-bake the CSR. Returns the number of edges added.
    //
    // Cost is NOT invented — it is derived from the constants already in this file's cost model, so a
    // chest competes with mining on the same scale (see WorldGraph.cpp kChestBaseCost /
    // kChestCostPerBlock, both expressed in the P5 kTicksPerCostUnit currency). The edge reuses
    // ObtainMethod::LootChest, and `prov` is what distinguishes the two senses of it:
    //   Provenance::Jar    — "a structure chest of this class MIGHT contain this" (loot tables)
    //   Provenance::Legacy — "THIS chest, at this spot, WAS SEEN holding this" (a perceived memory)
    //
    // An entry with item_id == 0 or count == 0 is skipped, so a place-book with nothing recorded adds
    // ZERO edges and leaves the weight path byte-identical to the no-data behaviour (the same gate
    // load_measured_costs honours). Not for the hot path: it re-runs Graph::finalize().
    std::uint8_t add_chest_producers(const ChestStock* stocks, std::uint8_t n) noexcept;

    // P5 introspection (cold/warm; alloc-free): the loaded measured row for (method, item) — the fine
    // (method,item) row preferred, else the coarse (method,0) fallback (mirroring the weight-path
    // lookup). Fills n / ok / avg_ticks when an ACTIVE row exists (only n ≥ threshold rows are kept);
    // returns false otherwise. Any out-pointer may be null.
    [[nodiscard]] bool measured_of(ObtainMethod method, std::uint16_t item, std::uint32_t* n,
                                   std::uint32_t* ok, float* avg_ticks) const noexcept;

    // Convenience (cold/warm): total held count of one item id, summed across inventory slots.
    [[nodiscard]] static std::uint32_t count_item(const shm::RawPerception& p,
                                                  std::uint16_t item_id) noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;   // heap PIMPL: the unified graph / arenas / world tables (built once)
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
