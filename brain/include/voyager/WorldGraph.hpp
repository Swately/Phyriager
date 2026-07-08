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
enum class ObtainMethod : std::uint8_t {
    None = 0, Craft = 1, Smelt = 2, Gather = 3, MineBranch = 4, MineDigDown = 5, Hunt = 6,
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
    // (nullptr → "G:/phyriad/apps/voyager_agent/data"). Both `items` and `recipes` must outlive this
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
    // satisfied / no advancements loaded. Cold/warm.
    [[nodiscard]] std::uint16_t next_goal_item(const shm::RawPerception& p) const noexcept;

    // Convenience (cold/warm): total held count of one item id, summed across inventory slots.
    [[nodiscard]] static std::uint32_t count_item(const shm::RawPerception& p,
                                                  std::uint16_t item_id) noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;   // heap PIMPL: the unified graph / arenas / world tables (built once)
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
