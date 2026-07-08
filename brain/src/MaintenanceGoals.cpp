// apps/voyager_agent/src/MaintenanceGoals.cpp
// MP-0 — the maintenance-goal selector. See MaintenanceGoals.hpp. Pure, noexcept, zero-alloc (D-2):
// scan the concatenated registry against the honest perception and return the highest-priority goal
// whose condition is currently UNMET. The brain feeds the result to RecipePlanner/WorldGraph (the
// "how"); survival preempts via the arb:: arbiter (this only chooses what to keep in the safe time).
#include "voyager/MaintenanceGoals.hpp"

namespace phyriad::voyager {

MaintainResult select_maintenance_goal(const shm::RawPerception& p,
                                       const MaintenanceGoal* goals, int n) noexcept {
    MaintainResult best{};
    float best_prio = -1.0f;
    if (goals == nullptr) return best;

    for (int i = 0; i < n; ++i) {
        const MaintenanceGoal& g = goals[i];
        if (g.kind == MaintainKind::None || g.item == 0u) continue;   // category goals (item 0) deferred

        // Count this item across the inventory + worn/held gear (the agent's own HUD — no discern gate).
        std::uint32_t count   = 0u;
        std::uint8_t  worn_dur = 255u;          // best (lowest) durability% of this item if held/worn
        bool          worn     = false;
        const int ic = p.inv_count < shm::RawPerception::kMaxInv
                     ? static_cast<int>(p.inv_count) : shm::RawPerception::kMaxInv;
        for (int k = 0; k < ic; ++k)
            if (p.inv[k].item_id == g.item) count += p.inv[k].count;
        for (int k = 0; k < shm::RawPerception::kGearSlots; ++k)
            if (p.gear[k].item_id == g.item) {
                worn = true;
                if (p.gear[k].durability_pct < worn_dur) worn_dur = p.gear[k].durability_pct;
                // gear[0] (mainhand) is the SELECTED hotbar slot — already counted in inv[] above; only
                // the worn ARMOUR (gear[1..4]) is not in inv[], so add those. (Double-counting the held
                // tool made a min_count=2 "keep a spare" goal satisfied by a single held tool.)
                if (k != 0) count += 1u;
            }

        bool satisfied = (count >= g.min_count);
        // Durable maintenance: a present-but-WORN-OUT durable is NOT satisfied — re-acquire before it
        // breaks. (255 = non-damageable → never triggers; inv spares have no HUD durability, so the
        // owning module's decide() resolves equip-spare vs craft-new once we flag the goal unmet.)
        if (satisfied && g.min_durability_pct > 0u && worn
            && worn_dur != 255u && worn_dur < g.min_durability_pct)
            satisfied = false;

        if (!satisfied && g.priority > best_prio) {
            best_prio     = g.priority;
            best.has_goal = true;
            best.goal_item = g.item;
            best.kind     = g.kind;
            best.min_count = g.min_count;
        }
    }
    return best;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
