// apps/voyager_agent/src/ExploreDrive.cpp
// Implementation of the Explore / surface-return drive. See ExploreDrive.hpp.
#include "voyager/ExploreDrive.hpp"
#include <cmath>

namespace phyriad::voyager {

namespace {
constexpr float kPi          = 3.14159265358979323846f;
// The surface seed must lie OUTSIDE the localmap active radius (kRMax=24) so the B1 nav treats it
// as a frontier goal → the light-aware exit frontier / recovery dig-up engage (climb out).
constexpr float kSurfaceFar  = 32.0f;
constexpr float kExploreDist = 24.0f;        // surface explore leg length
constexpr float kReach       = 2.5f;         // within this of the waypoint = reached → re-pick
constexpr std::uint32_t kLegTimeout = 200u;  // ~10 s @20 Hz: no arrival → leg stalled, re-pick
// ── Hazard-detour commitment tunables (arbitration-flap fix) ────────────────────────────────────
constexpr float kDetourDist  = 10.0f;        // committed detour waypoint length along the routed bearing
constexpr float kDetourReach = 2.0f;         // within this of the detour waypoint = rounded → release
constexpr std::uint32_t kDetourDwell = 40u;  // ~2 s @20 Hz: HOLD the detour before re-evaluating (commitment)
} // namespace

ExploreGoal explore_decide(const shm::RawPerception& p, ExploreState& st,
                           float detour_dx, float detour_dz, bool peril_ahead) noexcept {
    ExploreGoal g{};
    const std::uint32_t tick = static_cast<std::uint32_t>(p.game_tick);

    // ── Underground → SURFACE-RETURN. Aim a far seed in the current facing; the seed direction is
    //    only a hint — B1a's light frontier routes toward the brightest reachable cell (daylight),
    //    and when fully enclosed B1b's Recovery digs / staircases up. Either way: toward the surface.
    if (p.vitals.can_see_sky == 0) {
        const float yaw = p.yaw * (kPi / 180.0f);
        g.has = true;
        g.surface_return = true;
        g.x = p.px - kSurfaceFar * std::sin(yaw);   // MC forward = (-sin yaw, +cos yaw)
        g.z = p.pz + kSurfaceFar * std::cos(yaw);
        st.has_wp = false;                          // drop any stale surface waypoint
        st.detour_active = false;                   // surface-return owns locomotion → drop any detour
        return g;
    }

    // ── HAZARD-DETOUR COMMITMENT (the arbitration-flap fix) ──────────────────────────────────────
    // Release a committed detour once it is REACHED (rounded the hazard) or its dwell has EXPIRED.
    if (st.detour_active) {
        const float ddx = p.px - st.detour_x, ddz = p.pz - st.detour_z;
        const bool reached = (ddx * ddx + ddz * ddz) < (kDetourReach * kDetourReach);
        const bool expired = (tick - st.detour_tick) > kDetourDwell;
        if (reached || expired) st.detour_active = false;
    }
    // Arm a NEW detour when peril is close ahead AND the cortex offers a routed-around bearing AND we
    // are not already committed — then HOLD it (below) for the dwell so the next fanning tick cannot
    // overwrite it (the flap). The committed waypoint is a fixed WORLD point → it persists across ticks.
    if (!st.detour_active && peril_ahead && (detour_dx != 0.0f || detour_dz != 0.0f)) {
        const float m = std::sqrt(detour_dx * detour_dx + detour_dz * detour_dz);
        if (m > 1e-4f) {
            st.detour_x = p.px + (detour_dx / m) * kDetourDist;
            st.detour_z = p.pz + (detour_dz / m) * kDetourDist;
            st.detour_active = true;
            st.detour_tick = tick;
        }
    }
    if (st.detour_active) {                          // drive the COMMITTED detour (held for the dwell)
        g.has = true; g.detour = true;
        g.x = st.detour_x; g.z = st.detour_z;
        return g;
    }

    // ── On the surface → EXPLORE. Keep one waypoint; re-pick when reached or when a leg stalls
    //    (likely blocked), rotating an 8-point compass so successive legs fan out.
    const float ddx = p.px - st.wp_x, ddz = p.pz - st.wp_z;
    const bool reached = st.has_wp && (ddx * ddx + ddz * ddz < kReach * kReach);
    const bool stalled = st.has_wp && (tick - st.picked_tick > kLegTimeout);
    if (!st.has_wp || reached || stalled) {
        // reached → small turn (keep fanning); not-reached re-pick (stall/first) → bigger turn.
        st.heading_idx = static_cast<std::uint8_t>((st.heading_idx + (reached ? 1u : 3u)) & 7u);
        const float ang = static_cast<float>(st.heading_idx) * (kPi / 4.0f);
        st.wp_x = p.px + kExploreDist * std::cos(ang);
        st.wp_z = p.pz + kExploreDist * std::sin(ang);
        st.has_wp = true;
        st.picked_tick = tick;
    }
    g.has = true;
    g.x = st.wp_x;
    g.z = st.wp_z;
    return g;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
