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
    //    (likely blocked). SEENMAP P1 (S6): when the glue offers a seen/unseen FRONTIER target
    //    (frontier_has), a re-pick walks toward it — directed exploration into the unmapped rim
    //    instead of the blind 8-point compass. No frontier ⇒ the compass fan (honest degrade). The
    //    reach/stall/commitment machinery is UNCHANGED (the leg is still held until reached/stalled).
    const float ddx = p.px - st.wp_x, ddz = p.pz - st.wp_z;
    const bool reached = st.has_wp && (ddx * ddx + ddz * ddz < kReach * kReach);
    const bool stalled = st.has_wp && (tick - st.picked_tick > kLegTimeout);
    if (!st.has_wp || reached || stalled) {
        if (st.frontier_has) {
            st.wp_x = st.frontier_x;
            st.wp_z = st.frontier_z;
            st.wp_frontier = true;
        } else {
            // reached → small turn (keep fanning); not-reached re-pick (stall/first) → bigger turn.
            st.heading_idx = static_cast<std::uint8_t>((st.heading_idx + (reached ? 1u : 3u)) & 7u);
            const float ang = static_cast<float>(st.heading_idx) * (kPi / 4.0f);
            st.wp_x = p.px + kExploreDist * std::cos(ang);
            st.wp_z = p.pz + kExploreDist * std::sin(ang);
            st.wp_frontier = false;
        }
        st.has_wp = true;
        st.picked_tick = tick;
    }
    g.frontier = st.wp_frontier;   // narrate the leg by what it ACTUALLY is (set at pick time)
    g.has = true;
    g.x = st.wp_x;
    g.z = st.wp_z;
    return g;
}

// ── SEENMAP P1 (S4): scan-before-commit sweep ────────────────────────────────────────────────────
bool scan_should_arm(const ScanState& st, const shm::RawPerception& p,
                     std::uint32_t walk_cells, std::uint32_t walk_threshold) noexcept {
    if (st.active) return false;                                  // already sweeping
    if (walk_cells >= walk_threshold) return false;              // knowledge is adequate → no sweep
    const std::uint32_t tick = static_cast<std::uint32_t>(p.game_tick);
    if (st.last_scan != 0u && (tick - st.last_scan) < kScanCooldown) return false;  // cooldown not elapsed
    return true;
}

bool scan_step(ScanState& st, const shm::RawPerception& p, shm::RawCommand& out) noexcept {
    if (!st.active) return false;
    const std::uint32_t tick    = static_cast<std::uint32_t>(p.game_tick);
    const std::uint32_t elapsed = tick - st.start_tick;
    if (elapsed >= kScanTicks) {                                  // sweep complete → resume commit
        st.active = false;
        st.last_scan = tick;
        return false;
    }
    const float phase = static_cast<float>(elapsed) / static_cast<float>(kScanTicks);   // [0,1)
    // yaw: one full 360° turn relative to the arm-time facing → the localmap fills in every direction
    // (the freeze is a FIXED yaw, so the live walkable set only ever reflects one bearing).
    out.yaw = st.base_yaw + 360.0f * phase;
    // pitch: two shallow up/down cycles across the turn (MC: + = down, − = up) so the near ceiling and
    // near floor also enter the localmap. ±35° keeps it a scan, not a stargaze.
    out.pitch = 35.0f * std::sin(phase * (2.0f * kPi) * 2.0f);
    out.has_move = 0u;                                            // LOOK only — do not move while sweeping
    out.walk = 0u;
    return true;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
