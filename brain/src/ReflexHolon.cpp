// apps/voyager_agent/src/ReflexHolon.cpp
// Reflex holon implementation — the SURVIVAL reflex (top veto). See ReflexHolon.hpp.
//
// Foundation B1b retire: the speed-based stuck trigger (moved<0.25 / 30 ticks) and the blind
// 120° escape spin (set_escape_heading) + the escape-commit machinery were DELETED — "stuck" is
// now a pathfinding verdict (NavResult::Unreachable) handled by the Recovery maneuver toolkit.
// What remains is the drowning survival override, KEPT identical in behaviour (same air
// thresholds, same urgencies, same swim-to-dry-land target).
#include "voyager/ReflexHolon.hpp"

#include <cmath>

namespace phyriad::voyager {

namespace {
constexpr double kPi       = 3.14159265358979323846;
constexpr int    kAirReact = 150;   // air (0..300) below this while submerged → react (drowning)
constexpr int    kAirCrit  = 60;    // air below this → critical: surface NOW, override everything
} // namespace

// Aim the drowning escape forward (current yaw) when no dry-land destination is known yet.
// (Straight ahead — NOT the retired rotating blind spin; just "swim out the way I'm facing".)
static void set_forward_target(const shm::RawPerception& p, AgentBlackboard& bb, double dist) noexcept {
    const double rad = static_cast<double>(p.yaw) * kPi / 180.0;   // MC forward: (-sin yaw, cos yaw)
    bb.override_x = p.px + static_cast<float>(-std::sin(rad) * dist);
    bb.override_z = p.pz + static_cast<float>( std::cos(rad) * dist);
}

void reflex_tick(const shm::RawPerception& p, AgentBlackboard& bb, ReflexState& st,
                 bool intends_move, bool cortex_boxed_in) noexcept {
    // The speed-stuck/dig-out logic that used these moved to the Recovery toolkit (B1b).
    (void)intends_move;
    (void)cortex_boxed_in;

    // Remember the last dry-land position — the preferred water-escape destination.
    if (!p.in_water) { st.last_dry_x = p.px; st.last_dry_z = p.pz; st.has_dry = true; }

    // ── Drowning: air running out underwater is LIFE-THREATENING. Surface immediately,
    // overriding whatever the planner is doing (life > goal) — the highest urgency, and the
    // only survival override implemented today. Checked every tick (you can be drowning while
    // still drifting). This block is unchanged from before the B1b retire.
    if (p.in_water && p.vitals.air < kAirReact) {
        bb.threat         = Threat::Drowning;
        bb.threat_urgency = (p.vitals.air < kAirCrit) ? arb::URG_DROWN_CRIT : arb::URG_DROWN_LOW;
        bb.has_override   = true;
        bb.override_dig   = false;         // drowning = swim to land, not dig
        if (st.has_dry) { bb.override_x = st.last_dry_x; bb.override_z = st.last_dry_z; }
        else            { set_forward_target(p, bb, 14.0); }   // no known land → swim straight out
        return;
    }

    // Not drowning → the reflex stands down. "Stuck" is no longer a reflex concern: a blocked
    // path is NavResult::Unreachable, handled by the Recovery maneuver toolkit (the new layer).
    bb.has_override   = false;
    bb.override_dig   = false;
    bb.threat         = Threat::None;
    bb.threat_urgency = 0.0f;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
