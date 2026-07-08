// apps/voyager_agent/src/ProgressWatchdog.cpp
// WD-A — Progress Watchdog implementation. See ProgressWatchdog.hpp +
// PHYRIAGER_INSTRUMENTAL_ESCALATION_IMPLEMENTATION_STRATEGIES.md §1.
//
// watchdog_update algorithm (steps 1–6):
//
//   1. If !have_ref OR goal_item changed → re-anchor (store ref pos/depth/count), reset all
//      counters and level, return {0,None,0}.
//   2. ++window_ticks. Compute vs anchor:
//        moved      = 3D dist(now, ref) ≥ kMoveEps
//        depth_prog = target_y valid AND |cur_depth_err| + kDepthEps < ref_depth_err
//        yield      = goal_count > ref_goal_count
//   3. If !intent_active → not trying; decay stall_ticks toward 0 (−2 per tick).
//   4. Else if (moved || depth_prog || yield) → progress: re-anchor to NOW, stall=0, level=0.
//   5. Else → no progress under intent: ++stall_ticks.
//   6. level = min(stall_ticks / kStallStep, kMaxStuckLevel).
//      escalated_urg = level==0 ? 0 : kUrgBase + level*kUrgPerLevel.
//      reason = NoMove if level>0 (v1 simplification), else None.
//      Return {level, reason, urg}.
//
// Honesty (D-13): reads ONLY perceived deltas from p (px/py/pz, goal_count passed by caller
// from honest inventory scan). No oracle. stall_ticks only accumulates when intent_active=true.
// Zero-alloc (D-2): WatchdogState lives in caller BSS — no heap on the hot path.
#include "voyager/ProgressWatchdog.hpp"

#include <climits>    // INT32_MIN sentinel check
#include <limits>     // std::numeric_limits

namespace phyriad::voyager {

namespace {

// Sentinel for "no target Y" (caller passes INT32_MIN from <climits>).
inline constexpr std::int32_t kNoTarget = std::numeric_limits<std::int32_t>::min();

// Signed absolute value for int32 (avoids std::abs to stay header-free).
inline std::int32_t iabs32(std::int32_t v) noexcept { return v < 0 ? -v : v; }

// Anchor: store the current state as the new reference window start.
// Resets window_ticks, stall_ticks, and level to 0.
void do_anchor(const shm::RawPerception& p, std::int32_t target_y,
               std::uint16_t goal_item, std::uint32_t goal_count,
               WatchdogState& st) noexcept {
    st.ref_px         = p.px;
    st.ref_py         = p.py;
    st.ref_pz         = p.pz;
    st.ref_depth_err  = (target_y == kNoTarget) ? 0
                        : iabs32(static_cast<std::int32_t>(p.py) - target_y);
    st.ref_goal_count = goal_count;
    st.ref_goal_item  = goal_item;
    st.window_ticks   = 0u;
    st.stall_ticks    = 0u;
    st.level          = 0u;
    st.have_ref       = true;
}

} // namespace

// ── watchdog_update ───────────────────────────────────────────────────────────────────────────────
StuckSignal watchdog_update(const shm::RawPerception& p, std::int32_t target_y,
                            std::uint16_t goal_item, std::uint32_t goal_count,
                            bool intent_active, WatchdogState& st) noexcept {
    // ── Step 1: anchor if needed (first call, or goal changed) ──────────────────────────────────
    if (!st.have_ref || goal_item != st.ref_goal_item) {
        do_anchor(p, target_y, goal_item, goal_count, st);
        return StuckSignal{};    // {level=0, None, urg=0}
    }

    // ── Step 2: compute perceived progress vs the anchor ────────────────────────────────────────
    ++st.window_ticks;

    // 3D distance from anchor position (squared to avoid sqrtf — compare vs kMoveEps²).
    const float dx = p.px - st.ref_px;
    const float dy = p.py - st.ref_py;
    const float dz = p.pz - st.ref_pz;
    constexpr float kMoveEps2 = wd::kMoveEps * wd::kMoveEps;   // 0.36f
    const bool moved = (dx*dx + dy*dy + dz*dz) >= kMoveEps2;

    // Depth progress: got closer to target_y by more than kDepthEps blocks.
    // cur_err + kDepthEps < ref_depth_err  ↔  we reduced |py − target_y| by >kDepthEps.
    bool depth_prog = false;
    if (target_y != kNoTarget) {
        const std::int32_t cur_err = iabs32(static_cast<std::int32_t>(p.py) - target_y);
        depth_prog = (cur_err + wd::kDepthEps < st.ref_depth_err);
    }

    // Yield: collected at least one more of the goal item since the anchor.
    const bool yield = (goal_count > st.ref_goal_count);

    // ── Steps 3–5: update stall_ticks based on intent and progress ──────────────────────────────
    if (!intent_active) {
        // Step 3 — not trying; decay stall_ticks toward 0 (2 ticks of effort "forgiven" per tick).
        // This prevents idle pauses (e.g. waiting for a cook) from escalating the watchdog.
        if (st.stall_ticks >= 2u) st.stall_ticks -= 2u;
        else                      st.stall_ticks  = 0u;
    } else if (moved || depth_prog || yield) {
        // Step 4 — real progress under intent: re-anchor to NOW and clear all stall state.
        do_anchor(p, target_y, goal_item, goal_count, st);
        return StuckSignal{};    // {level=0, None, urg=0}
    } else {
        // Step 5 — no progress under intent: accumulate stall ticks.
        ++st.stall_ticks;
    }

    // ── Step 6: compute level and urgency ────────────────────────────────────────────────────────
    // level = floor(stall_ticks / kStallStep) capped at kMaxStuckLevel.
    const std::uint32_t raw_lv = st.stall_ticks / wd::kStallStep;
    st.level = static_cast<std::uint8_t>(
        raw_lv < static_cast<std::uint32_t>(wd::kMaxStuckLevel)
            ? raw_lv : static_cast<std::uint32_t>(wd::kMaxStuckLevel));

    // Urgency: 0 when not stuck; kUrgBase + level*kUrgPerLevel when stuck.
    // L1=34  L2=46  L3=58  L4=70 (≈ FALL urgency — caps just below acute survival).
    const float urg = (st.level == 0u) ? 0.0f
                    : wd::kUrgBase + static_cast<float>(st.level) * wd::kUrgPerLevel;

    // Reason: NoMove for v1 (all three progress signals were false in step 5).
    // Future: Oscillating when the position repeatedly returns near a prior anchor.
    const StallReason reason = (st.level > 0u) ? StallReason::NoMove : StallReason::None;

    return StuckSignal{ st.level, reason, urg };
}

// ── watchdog_reset ────────────────────────────────────────────────────────────────────────────────
void watchdog_reset(WatchdogState& st) noexcept {
    st = WatchdogState{};    // default member initializers: have_ref=false, all counters=0
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
