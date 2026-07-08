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
} // namespace

ExploreGoal explore_decide(const shm::RawPerception& p, ExploreState& st) noexcept {
    ExploreGoal g{};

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
        return g;
    }

    // ── On the surface → EXPLORE. Keep one waypoint; re-pick when reached or when a leg stalls
    //    (likely blocked), rotating an 8-point compass so successive legs fan out.
    const std::uint32_t tick = static_cast<std::uint32_t>(p.game_tick);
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
