// brain/src/NavSolvers.cpp
// PF1 v2 — the invocable stall-breakers. See NavSolvers.hpp for the contract and the outcome
// translation the supervisor hook must perform.
//
// EVERY route in this file comes from LocalNav. There is no new search here: the module is the
// PROGRAM (pick the target, apply the known corrections, judge the outcome honestly), LocalNav is
// the ENGINE. Each site below cites the live brain code it was read from first-hand.
#include "voyager/NavSolvers.hpp"

#include <cmath>

namespace phyriad::voyager::navsolve {

namespace {

inline constexpr double kPi = 3.14159265358979323846;

// Saturating ++ — a solver that runs for 65535 ticks must not wrap its telemetry into a lie.
inline void bump(std::uint16_t& v) noexcept { if (v < 0xFFFFu) ++v; }

// Capture the arm-time anchors on the first call after a reset (`SolverState st{}` == armed).
inline void prime(const shm::RawPerception& p, SolverState& st) noexcept {
    if (st.primed) return;
    st.last_px = p.px; st.last_py = p.py; st.last_pz = p.pz;
    st.start_py = p.py;               // the y-gain baseline for escape_up
    st.stall_ticks = 0u; st.total_ticks = 0u;
    st.primed = true;
}

// NavResult -> RawCommand, with the two corrections follow_step does not make itself.
void apply_route(const NavResult& nr, const shm::RawPerception& p, shm::RawCommand& out) noexcept {
    // dig_step -> attack=1 / has_move=0 / walk=0 / hold_slot=0x40 (== obtain::kHoldBestPickaxe:
    // "mod, equip the best pickaxe"); else walk (LocalNav.cpp:1080-1099).
    follow_step(nr, out);

    if (nr.dig_step) {
        // follow_step leaves `jump` UNTOUCHED on a dig step (it only writes it in the walk branch,
        // LocalNav.cpp:1097). The move channel is ours to drive, so we state it: never hop while
        // mining in place. The brain gets this for free from its per-tick action-flag clear
        // (MotionScript.hpp:10-11); a solver called from anywhere must not depend on that.
        out.jump = 0u;
        // THE DIG AIM. follow_step deliberately delegates it ("The brain (Piece B) sets yaw/pitch
        // from step_* - agent_eye", LocalNav.cpp:1085-1086). Math copied verbatim from the
        // boxed-escape block, phyriager_brain.cpp:2178-2184 (eye = feet + 1.6).
        const double ex = static_cast<double>(p.px);
        const double ey = static_cast<double>(p.py) + static_cast<double>(kEyeHeight);
        const double ez = static_cast<double>(p.pz);
        const double ddx = static_cast<double>(nr.step_x) - ex;
        // AIM FIX (2026-08-08, the module census's defect #2): step_y is the block's BASE y
        // (step_x/z get +0.5, step_y deliberately does not — it anchors jump comparisons), so
        // aiming at it points ~0.5 low (measured +31°/+58° error). Aim the block CENTER.
        const double ddy = (static_cast<double>(nr.step_y) + 0.5) - ey;
        const double ddz = static_cast<double>(nr.step_z) - ez;
        const double horiz = std::sqrt(ddx * ddx + ddz * ddz);
        out.yaw   = static_cast<float>(std::atan2(-ddx, ddz) * 180.0 / kPi);
        out.pitch = static_cast<float>(-std::atan2(ddy, horiz) * 180.0 / kPi);
    } else {
        // PF0.3 (PATHFINDING_MASTER_PLAN): follow_step's jump compares an ABSOLUTE step_y > 0.4
        // (LocalNav.cpp:1097) — always true in the overworld, so every walk step hopped. World-y
        // override, identical to phyriager_brain.cpp:1402 / :1430 / :2177.
        out.jump = (nr.step_y > p.py + 0.4f) ? 1u : 0u;
    }
}

// No route yet -> LOOK to reveal the frontier instead of pretending to walk. Honest: perceive
// before digging (phyriager_brain.cpp:1385-1396). Releases the motion channel so a stale move from
// the routine step cannot leak through while we are only looking.
void reveal_look(bool up, float yaw, shm::RawCommand& out) noexcept {
    out.has_move = 0u; out.walk = 0u; out.attack = 0u; out.jump = 0u;   // :1390
    out.yaw   = yaw;
    out.pitch = up ? kRevealPitchUp : kRevealPitchDn;                    // :1392
}

// The displacement bookkeeping AND the honest verdict, in one place.
//
// `last_p*` is a PROGRESS anchor, not the previous tick's position: it re-anchors only on real
// displacement, so a freeze is still detected after the agent has already travelled. When the
// budget runs out the verdict depends on WHY nothing moved this tick — that is the whole
// distinction between the two failure statuses, and it is why they never need separate counters:
//   have_route == true   -> we commanded a real route and the world did not move us  => Stalled
//   have_route == false  -> we spent the budget revealing and the map still offers nothing => NoPath
SolveStatus settle(const shm::RawPerception& p, SolverState& st, bool have_route) noexcept {
    const float dx = p.px - st.last_px, dy = p.py - st.last_py, dz = p.pz - st.last_pz;
    if ((dx * dx + dy * dy + dz * dz) >= (kProgressEps * kProgressEps)) {
        st.last_px = p.px; st.last_py = p.py; st.last_pz = p.pz;
        st.stall_ticks = 0u;
        return SolveStatus::Driving;
    }
    bump(st.stall_ticks);
    if (st.stall_ticks >= kStallTicks)
        return have_route ? SolveStatus::Stalled : SolveStatus::NoPath;
    return SolveStatus::Driving;
}

} // namespace

const char* status_name(SolveStatus s) noexcept {
    switch (s) {
        case SolveStatus::Driving: return "driving";
        case SolveStatus::Arrived: return "arrived";
        case SolveStatus::NoPath:  return "no_path";
        case SolveStatus::Stalled: return "stalled";
    }
    return "?";
}

SolveStatus solve_escape_up(const shm::RawPerception& p, const shm::LocalMapPayload& nav_map,
                            std::uint8_t pick_tier, NavArena& arena, SolverState& st,
                            shm::RawCommand& out) noexcept {
    prime(p, st);

    // OBJECTIVE FIRST — measured on perception, checked BEFORE commanding, so a step armed when the
    // objective already holds costs zero commands and reports the truth immediately.
    // (See the header's KNOWN LIMITATION on can_see_sky in a destapado shaft.)
    if (p.vitals.can_see_sky != 0 || (p.py - st.start_py) >= kEscapeYGain)
        return SolveStatus::Arrived;

    bump(st.total_ticks);
    local_nav_set_pick_tier(pick_tier);

    // Target: FAR overhead, biased forward so the dig-aware A* carves a STAIRCASE rather than a
    // vertical shaft — the exact target shape of the brain's dig-up drive (py + 64 at
    // phyriager_brain.cpp:1665 / :2123 / :2167; the forward bias at :1376-1377 / :2163-2168).
    const double yr  = static_cast<double>(p.yaw) * kPi / 180.0;
    const float  fdx = static_cast<float>(-std::sin(yr));
    const float  fdz = static_cast<float>(std::cos(yr));
    NavResult nr = local_nav_micro(nav_map, p.px, p.py, p.pz,
                                   p.px + fdx * kForwardBias,
                                   p.py + kUpTarget,
                                   p.pz + fdz * kForwardBias, arena);

    // Boxed with no micro-step -> the committed mine-out toward the brightest perceived opening
    // (phyriager_brain.cpp:2170-2171).
    //
    // TIER GATE (first-hand — see the header): local_nav_escape's Step-5 boxed fallback digs an
    // adjacent breakable wall WITHOUT consulting s_pick_tier (LocalNav.cpp:851-893 has no
    // s_pick_tier test). At tier 0 that would hand back a dig route a bare-handed agent cannot
    // execute, and this solver would then report Stalled — blaming the physics for a route that
    // was never real. Walk-only means walk-only: at tier 0 we keep the honest NoPath.
    if (!nr.has_path && pick_tier >= 1u)
        nr = local_nav_escape(nav_map, p.px, p.py, p.pz, arena);

    if (nr.has_path) {
        apply_route(nr, p, out);
    } else {
        // Sweep the gaze AND tilt up: the union of the brain's two reveal forms. A flat sweep never
        // discloses a vertical shaft (:2189-2192) and a fixed look-up never discloses a lateral
        // exit (:1391-1392); escape_up needs both, because it does not yet know which one it is in.
        reveal_look(/*up=*/true, p.yaw + kRevealYawStep, out);
    }
    return settle(p, st, nr.has_path);
}

SolveStatus solve_dig_to(float tx, float ty, float tz,
                         const shm::RawPerception& p, const shm::LocalMapPayload& nav_map,
                         std::uint8_t pick_tier, NavArena& arena, SolverState& st,
                         shm::RawCommand& out) noexcept {
    prime(p, st);

    const float hdx = tx - p.px, hdz = tz - p.pz;
    const float horiz = std::sqrt(hdx * hdx + hdz * hdz);
    if (horiz <= kArriveHoriz && std::fabs(p.py - ty) <= kArriveDy)
        return SolveStatus::Arrived;

    bump(st.total_ticks);
    local_nav_set_pick_tier(pick_tier);

    // Straight at the target. local_nav_micro IS the dig-through primitive: reach-bounded (dig only
    // an ADJACENT in-reach cell, then step into it = dig-and-advance), and its greedy branch allows
    // the down-diagonal dig that makes a descending staircase (LocalNav.cpp:1045, header :100-104).
    // local_nav_escape is deliberately NOT used here: its brightest-opening bias has no notion of
    // our target and would pull the agent away from it.
    const NavResult nr = local_nav_micro(nav_map, p.px, p.py, p.pz, tx, ty, tz, arena);

    if (nr.has_path) {
        apply_route(nr, p, out);
    } else {
        // Aim the reveal AT the target — an improvement over the brain's yaw-preserving sweep
        // (:1391-1392), which cannot aim because run_dig_nav's goal is only forward-biased, never
        // explicit. We know exactly where we are going, so we look there.
        const float yaw = static_cast<float>(
            std::atan2(-static_cast<double>(hdx), static_cast<double>(hdz)) * 180.0 / kPi);
        reveal_look(/*up=*/ty > p.py, yaw, out);
    }
    return settle(p, st, nr.has_path);
}

} // namespace phyriad::voyager::navsolve
// Made with my soul - Swately <3
