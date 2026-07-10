// apps/voyager_agent/src/ProgressWatchdog.cpp
// WD-A — Progress Watchdog implementation. See ProgressWatchdog.hpp +
// PHYRIAGER_INSTRUMENTAL_ESCALATION_IMPLEMENTATION_STRATEGIES.md §1.
//
// goal_track (the original WD-A algorithm, unchanged, steps 1–6):
//
//   1. If !have_ref OR goal_item changed → re-anchor (store ref pos/depth/count), reset all
//      counters and level, return {0,None,0}.
//   2. ++window_ticks. Compute vs anchor:
//        moved      = HORIZONTAL dist(now, ref) ≥ kMoveEps (dx,dz only — a vertical bounce in
//                     place is not relocation; genuine vertical progress is depth_prog below)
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
// move_track (WD-B, new — see ProgressWatchdog.hpp header comment for the blind-spot it closes):
//
//   7. Independent of intent_active/goal_item. If !move_commanded → drop the move anchor and
//      clear move_stall_ticks/move_level (inert; nothing to report while nothing is commanded).
//      Else: anchor on first commanded tick; else compare HORIZONTAL dist(now, move anchor)
//      to kMoveIneffEps (dx,dz only — a vertical bounce is not the move landing).
//      ≥eps → real displacement: re-anchor to NOW, move_stall_ticks=0,
//      move_level=0. <eps → ++move_stall_ticks; move_level = min(move_stall_ticks /
//      kMoveIneffWindow, kMaxStuckLevel).
//   8. Combine: if move_level>0 and move_level >= (goal) level → return
//      {move_level, MoveIneffective, urg(move_level)} (the more-escalated tracker wins the
//      reported reason). Otherwise return the goal tracker's own {level, NoMove/None, urg}.
//
// Honesty (D-13): reads ONLY perceived deltas from p (px/py/pz, goal_count passed by caller
// from honest inventory scan) plus the caller's own raw move_commanded bit (WD-B) — no oracle.
// stall_ticks only accumulates when intent_active=true; move_stall_ticks only accumulates when
// move_commanded=true. Zero-alloc (D-2): WatchdogState lives in caller BSS — no heap on the hot path.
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

// goal_track — the original WD-A goal-intent tracker (steps 1–6), byte-for-byte the pre-WD-B
// algorithm. Updates st's goal fields (ref_*/window_ticks/stall_ticks/level) and returns the
// goal-only StuckSignal (reason is always NoMove or None — never MoveIneffective).
StuckSignal goal_track(const shm::RawPerception& p, std::int32_t target_y,
                       std::uint16_t goal_item, std::uint32_t goal_count,
                       bool intent_active, WatchdogState& st) noexcept {
    // ── Step 1: anchor if needed (first call, or goal changed) ──────────────────────────────────
    if (!st.have_ref || goal_item != st.ref_goal_item) {
        do_anchor(p, target_y, goal_item, goal_count, st);
        return StuckSignal{};    // {level=0, None, urg=0}
    }

    // ── Step 2: compute perceived progress vs the anchor ────────────────────────────────────────
    ++st.window_ticks;

    // HORIZONTAL distance from the anchor (squared to avoid sqrtf — compare vs kMoveEps²).
    // Escape-trap fix: a vertical auto-jump/physics-settle bounce in place (e.g. y 81<->82.25
    // against a low ceiling, dy² alone > kMoveEps²) is NOT goal progress — counting it re-anchored
    // the window every tick so the watchdog never escalated a genuinely boxed agent (the "stucks
    // total = 7" blind spot). Real relocation always carries a horizontal component; legitimate
    // vertical progress (a descend/ascend toward target_y) is captured by depth_prog below.
    const float dx = p.px - st.ref_px;
    const float dz = p.pz - st.ref_pz;
    constexpr float kMoveEps2 = wd::kMoveEps * wd::kMoveEps;   // 0.36f
    const bool moved = (dx*dx + dz*dz) >= kMoveEps2;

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

// move_track — WD-B: raw move-effectiveness tracker, independent of goal intent (step 7).
// Updates st's move_* fields and returns just the escalation level (the caller combines it
// with goal_track's level/reason at step 8; MoveIneffective urgency reuses the same formula).
std::uint8_t move_track(const shm::RawPerception& p, bool move_commanded,
                        WatchdogState& st) noexcept {
    if (!move_commanded) {
        // Nothing commanded this tick — no ineffective-move claim to make. Drop the anchor so a
        // future commanded move starts a fresh window rather than comparing against a stale one.
        st.have_move_ref    = false;
        st.move_stall_ticks = 0u;
        st.move_level       = 0u;
        return 0u;
    }

    if (!st.have_move_ref) {
        // First commanded-move tick (or the tick right after a gap/reset): anchor here.
        st.move_ref_px      = p.px;
        st.move_ref_py      = p.py;
        st.move_ref_pz      = p.pz;
        st.have_move_ref     = true;
        st.move_stall_ticks = 0u;
        st.move_level       = 0u;
        return 0u;
    }

    // HORIZONTAL distance from the move anchor (squared to avoid sqrtf — vs kMoveIneffEps²).
    // Escape-trap fix: commanded-move effectiveness is LATERAL travel — a vertical bounce in place
    // (client jump / physics settle against a 2-high ceiling, dy² > kMoveIneffEps² on its own) is
    // not the move landing. Measuring 3D let the y 81<->82.25 oscillation re-anchor every tick so
    // MoveIneffective never fired while the agent walked-in-place into a wall (detour-into-wall /
    // boxed-tunnel freeze).
    const float dx = p.px - st.move_ref_px;
    const float dz = p.pz - st.move_ref_pz;
    constexpr float kMoveIneffEps2 = wd::kMoveIneffEps * wd::kMoveIneffEps;
    const bool moved = (dx*dx + dz*dz) >= kMoveIneffEps2;

    if (moved) {
        // The commanded move IS producing displacement: re-anchor to NOW, clear the stall.
        st.move_ref_px      = p.px;
        st.move_ref_py      = p.py;
        st.move_ref_pz      = p.pz;
        st.move_stall_ticks = 0u;
        st.move_level       = 0u;
        return 0u;
    }

    // Commanded every tick, but net displacement since the anchor stays under eps: ineffective.
    ++st.move_stall_ticks;
    const std::uint32_t raw_lv = st.move_stall_ticks / wd::kMoveIneffWindow;
    st.move_level = static_cast<std::uint8_t>(
        raw_lv < static_cast<std::uint32_t>(wd::kMaxStuckLevel)
            ? raw_lv : static_cast<std::uint32_t>(wd::kMaxStuckLevel));
    return st.move_level;
}

// pos_track — WD-C: tolerant position-stall tracker → NoDisplacement (step 7b). Sibling of move_track
// but IMMUNE to a single non-move tick (the masking WD-B succumbs to): it accumulates only the
// commanded-move ticks that fail to relocate and only drops the anchor after kPosIdleReset SUSTAINED
// idle ticks (a genuine pause). Horizontal-only (a vertical bounce is not the move landing). Because
// kPosWindow == kMoveIneffWindow, in a CONTINUOUS freeze pos_level tracks move_level exactly (the
// combine reports MoveIneffective on that tie); pos_level only OUTRUNS move_level when a non-move
// tick reset WD-B's anchor while WD-C held — precisely the scan/reveal-interleaved stall.
std::uint8_t pos_track(const shm::RawPerception& p, bool move_commanded,
                       WatchdogState& st) noexcept {
    constexpr float kPosEps2 = wd::kPosEps * wd::kPosEps;
    constexpr std::uint32_t kMax = static_cast<std::uint32_t>(wd::kMaxStuckLevel);

    if (move_commanded) {
        st.pos_idle_run = 0u;
        if (!st.have_pos_ref) {                       // first commanded-move tick → anchor here
            st.pos_ref_px = p.px; st.pos_ref_pz = p.pz;
            st.have_pos_ref = true; st.pos_move_ticks = 0u; st.pos_level = 0u;
            return 0u;
        }
        const float dx = p.px - st.pos_ref_px, dz = p.pz - st.pos_ref_pz;
        if (dx*dx + dz*dz >= kPosEps2) {              // relocated → re-anchor, clear
            st.pos_ref_px = p.px; st.pos_ref_pz = p.pz;
            st.pos_move_ticks = 0u; st.pos_level = 0u;
            return 0u;
        }
        ++st.pos_move_ticks;                          // commanded-but-frozen
        const std::uint32_t raw_lv = st.pos_move_ticks / wd::kPosWindow;
        st.pos_level = static_cast<std::uint8_t>(raw_lv < kMax ? raw_lv : kMax);
        return st.pos_level;
    }

    // Not commanded this tick — TOLERATE a brief gap (a look-only scan / reveal-sweep). Do NOT drop
    // the anchor on a single non-move tick; only a SUSTAINED idle run counts as a legit pause.
    if (!st.have_pos_ref) return 0u;                  // never armed
    ++st.pos_idle_run;
    if (st.pos_idle_run >= wd::kPosIdleReset) {       // sustained idle → legit pause → reset
        st.have_pos_ref = false; st.pos_move_ticks = 0u; st.pos_level = 0u; st.pos_idle_run = 0u;
        return 0u;
    }
    // Brief gap: honour a real relocation during it, otherwise HOLD the accumulated level so the next
    // commanded-move tick resumes (this is the immunity that survives the has_move masking).
    const float dx = p.px - st.pos_ref_px, dz = p.pz - st.pos_ref_pz;
    if (dx*dx + dz*dz >= kPosEps2) {
        st.pos_ref_px = p.px; st.pos_ref_pz = p.pz; st.pos_move_ticks = 0u; st.pos_level = 0u;
    }
    return st.pos_level;
}

} // namespace

// ── watchdog_update ───────────────────────────────────────────────────────────────────────────────
StuckSignal watchdog_update(const shm::RawPerception& p, std::int32_t target_y,
                            std::uint16_t goal_item, std::uint32_t goal_count,
                            bool intent_active, WatchdogState& st,
                            bool move_commanded) noexcept {
    // Step 1–6: the original goal-intent tracker, unchanged (always updates st's goal fields).
    const StuckSignal goal_sig = goal_track(p, target_y, goal_item, goal_count, intent_active, st);

    // Step 7: the independent move-effectiveness tracker (WD-B; always updates st's move fields).
    const std::uint8_t move_lv = move_track(p, move_commanded, st);
    // Step 7b: the tolerant position-stall tracker (WD-C; always updates st's pos fields).
    const std::uint8_t pos_lv = pos_track(p, move_commanded, st);

    // Step 8: combine — the most-escalated tracker wins the reported reason. Tie-break order:
    // NoDisplacement leads ONLY when it STRICTLY outruns MoveIneffective (the interleaved-reset case
    // WD-B loses — that is the whole point of WD-C); otherwise MoveIneffective wins ties over goal
    // NoMove (preserving WD-B semantics); the non-stalled tick (all 0) falls through to {0,None,0}.
    // (Both NoDisplacement and MoveIneffective un-mask recovery in the brain, so this tie-break only
    // selects the reported NAME, never whether recovery runs.)
    if (pos_lv > 0u && pos_lv > move_lv && pos_lv >= goal_sig.level) {
        const float urg = wd::kUrgBase + static_cast<float>(pos_lv) * wd::kUrgPerLevel;
        return StuckSignal{ pos_lv, StallReason::NoDisplacement, urg };
    }
    if (move_lv > 0u && move_lv >= goal_sig.level) {
        const float urg = wd::kUrgBase + static_cast<float>(move_lv) * wd::kUrgPerLevel;
        return StuckSignal{ move_lv, StallReason::MoveIneffective, urg };
    }
    return goal_sig;
}

// ── watchdog_reset ────────────────────────────────────────────────────────────────────────────────
void watchdog_reset(WatchdogState& st) noexcept {
    st = WatchdogState{};    // default member initializers: have_ref=false, all counters=0
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
