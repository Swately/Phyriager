// apps/voyager_agent/include/voyager/MaintenanceGoals.hpp
// MP-0 — the maintenance-goal spine. The standing-goal layer that turns Phyriager from a one-shot
// tech-tree climber into an agent that SUSTAINS itself indefinitely: it keeps tools, weapons,
// armour, food-stock, light, and a base working — re-triggering whenever any lapses.
//
// This is the PINNED contract (PHYRIAGER_LOOPS_MASTER_PLAN.md §1a). Each loop module (MP-1..MP-6)
// EXPORTS a `static const MaintenanceGoal[]` registry; it must `#include` this header but MUST NOT
// edit it. The supervisor concatenates the registries + wires `select_maintenance_goal` into the
// brain (replacing the fixed `goal_milestones[]` scan); the WorldGraph/RecipePlanner remain the
// "how", this layer is the "what to keep". Survival (Vitals/Combat/Shelter) still preempts via the
// arb:: urgency arbiter — maintenance goals only drive the planner in the safe time.
#pragma once
#include "voyager/ShmChannels.hpp"
#include <cstdint>

namespace phyriad::voyager {

// What kind of standing need a maintenance goal represents (drives how the predicate is evaluated).
enum class MaintainKind : std::uint8_t {
    None      = 0,
    Tool      = 1,   // keep a working tool of a category (pickaxe/axe/shovel) — durable
    Weapon    = 2,   // keep a sword (combat) — durable
    Armor     = 3,   // keep a worn armour piece — durable
    FoodStock = 4,   // keep >= min_count edible items in inventory (consumable stock)
    Light     = 5,   // keep >= min_count torches stocked (base lighting)
    ProcessRaw= 6,   // keep >= min_count of a processed/raw resource (ore/ingot pipeline)
    BaseInfra = 7,   // keep one of a base station present/owned (table/furnace/chest)
};

// A standing goal. POD (D-8). `item` is the canonical item to keep (0 = a category the planner
// resolves). Durables use `min_durability_pct` (re-acquire when the best held one drops below it);
// stocks use `min_count`. `priority` ranks goals against EACH OTHER (highest unsatisfied wins) — it
// is NOT an arb::URG_* value (survival arbitration happens separately, post-selection).
struct MaintenanceGoal {
    MaintainKind  kind               = MaintainKind::None;
    std::uint16_t item               = 0u;
    std::uint16_t min_count          = 1u;   // keep >= this many (stock); 1 for a single durable
    std::uint8_t  min_durability_pct = 0u;   // durable: re-acquire if best-held durability % < this (0 = ignore)
    float         priority           = 0.0f; // higher = pursued first among UNSATISFIED goals
};

// The selector's verdict: the highest-priority UNSATISFIED maintenance goal (or none).
struct MaintainResult {
    bool          has_goal  = false;
    std::uint16_t goal_item = 0u;            // → fed to RecipePlanner::plan_next / the WorldGraph
    MaintainKind  kind      = MaintainKind::None;
    std::uint16_t min_count = 1u;            // how many to keep → WorldGraph.plan(want_count) for spares
};

// Scan the registry against the honest perception; return the highest-priority goal whose condition
// is currently unmet. Pure, noexcept, zero-alloc (D-2). `goals` is the concatenated registry the
// supervisor assembles from every loop module; `n` its length.
[[nodiscard]] MaintainResult select_maintenance_goal(const shm::RawPerception& p,
                                                     const MaintenanceGoal* goals, int n) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
