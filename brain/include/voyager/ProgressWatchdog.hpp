// apps/voyager_agent/include/voyager/ProgressWatchdog.hpp
// WD-A — Progress Watchdog: goal-agnostic stall detector for Phyriager's instrumental escalation.
// (PHYRIAGER_INSTRUMENTAL_ESCALATION_MASTER_PLAN §2 / IMPLEMENTATION_STRATEGIES §1)
//
// Reads ONLY perceived deltas (Δposition, Δdepth-toward-target-Y, Δgoal-count) against the
// agent's intent and emits an escalating StuckSignal{level, reason, escalated_urg}. Pure,
// noexcept, zero-alloc (D-2 measured in the test). The supervisor wires the signal into the
// homeostat (arb::URG_UNBLOCK) and dispatches the committed mine-out / reveal-sweep.
//
// WD-B (blind-spot fix, resolutor-7-flagged/auditor-confirmed 2026-07-09): the goal tracker above
// only accumulates stall while `intent_active` (a GOAL-intent proxy: have_obtain_plan/obtain_drove/
// det_move/build_drove) is true — a move commanded through some OTHER path (e.g. a hazard-detour
// nudging into a wall while none of those flags happen to be set) is invisible to it: has_move/walk
// is issued every tick, the position stays frozen, yet the watchdog never escalates because the
// GOAL-intent it reads says "not trying". WD-B adds a second, independent tracker keyed on the RAW
// `move_commanded` bit (has_move||walk from the caller's command this tick, NOT goal intent): if a
// move is commanded but net displacement over a ~60-tick window stays under kMoveIneffEps, it raises
// StallReason::MoveIneffective through the SAME escalation ladder (level/escalated_urg), so any
// steering bug that freezes the agent while still issuing commands gets caught — independent of
// whether the goal layer believes it is "trying". See watchdog_update()'s `move_commanded` param.
//
// HONESTY (D-13): reads ONLY perceived deltas from RawPerception (px/py/pz, inv goal_count).
// No omniscient "am I stuck" oracle — stall is inferred from what the agent actually perceived
// and intended each tick. The watchdog never decides behaviour; it only escalates urgency.
//
// Dogmas: D-2 zero-alloc (WatchdogState lives in caller's BSS; no heap on hot path — measured);
// D-4 fixed-cap (kMaxStuckLevel, kStallStep, kMoveIneffWindow); D-7 noexcept; D-8 standard-layout
// POD seams.
// Does NOT touch phyriager_brain.cpp, AgentBlackboard.hpp (supervisor wires those), LocalNav.*,
// or sibling modules. NOTE for whoever next holds phyriager_brain.cpp: wiring `move_commanded` at
// the watchdog_update() call site (pass `ctx.command.has_move != 0u || ctx.command.walk != 0u`) is
// what makes WD-B live; until then it defaults to false (inert, byte-for-byte the old behaviour).
// The `kStallName[]` telemetry table + its `sreason < 5u` bound (phyriager_brain.cpp) also need a
// 6th entry ("MoveIneffective") + `< 6u` for the new reason to show up by NAME in EventLog "stuck".
#pragma once
#include "voyager/ShmChannels.hpp"    // shm::RawPerception (px/py/pz, inv)
#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

// ── WD-A constants (D-4 fixed caps; pinned seam — supervisor codes against these) ──────────────
namespace wd {
inline constexpr std::uint8_t  kMaxStuckLevel = 4u;    // escalation cap (D-4)
inline constexpr std::uint32_t kStallStep     = 40u;   // ~2 s of no-progress per level (20 Hz)
inline constexpr float         kMoveEps       = 0.6f;  // <0.6 blocks net over the window = "didn't move"
inline constexpr int           kDepthEps      = 1;     // |Δ depth-to-target| ≤ 1 = "no depth progress"
inline constexpr float         kUrgBase       = 22.0f; // urgency base (added to level*kUrgPerLevel)
inline constexpr float         kUrgPerLevel   = 12.0f; // +12 per level → L1=34 L2=46 L3=58 L4=70(≈FALL)
// WD-B — move-effectiveness tracker (independent of goal intent; see StallReason::MoveIneffective).
inline constexpr std::uint32_t kMoveIneffWindow = 60u;  // ~3 s of commanded-but-frozen move per level (20 Hz)
inline constexpr float         kMoveIneffEps    = 0.5f; // <0.5 blocks net over the window = "ineffective move"
} // namespace wd

// ── Why the agent is stalled (v1: NoMove is the primary signal; Oscillating is a future refinement).
// MoveIneffective (WD-B) appended at the end — do not renumber the earlier values, the wire-name
// table + bound check in phyriager_brain.cpp key off the ordinal.
enum class StallReason : std::uint8_t { None, NoMove, NoDepth, NoYield, Oscillating, MoveIneffective };

// ── StuckSignal: the escalating stall report (POD, D-8) ─────────────────────────────────────────
struct StuckSignal {
    std::uint8_t  level         = 0u;            // 0 = progressing; 1..kMaxStuckLevel escalating
    StallReason   reason        = StallReason::None;
    float         escalated_urg = 0.0f;          // 0 when level==0; else kUrgBase + level*kUrgPerLevel
};
static_assert(std::is_standard_layout_v<StuckSignal>, "StuckSignal POD (D-8)");

// ── WatchdogState: persists across ticks (caller owns one; zero-init = fresh) ───────────────────
// D-4: fixed ring (no dynamic memory); D-8: standard-layout.
struct WatchdogState {
    bool          have_ref       = false;   // is the window anchor set?
    float         ref_px         = 0.f;    // anchor position
    float         ref_py         = 0.f;
    float         ref_pz         = 0.f;
    std::int32_t  ref_depth_err  = 0;      // |py - target_y| at the anchor (0 if no target)
    std::uint32_t ref_goal_count = 0u;     // goal_count at the anchor
    std::uint16_t ref_goal_item  = 0u;     // window is invalid if goal_item changes
    std::uint32_t window_ticks   = 0u;     // ticks since the anchor
    std::uint32_t stall_ticks    = 0u;     // accumulated no-progress ticks under intent
    std::uint8_t  level          = 0u;     // current escalation level (mirrors stall_ticks/kStallStep)

    // WD-B: move-effectiveness tracking (independent of the goal fields above — driven purely by
    // the caller's raw `move_commanded` bit, not goal intent). Catches a commanded-but-ineffective
    // move (e.g. a detour nudging into a wall) that the goal tracker misses whenever its own
    // intent_active proxy happens to read false for that tick. See StallReason::MoveIneffective.
    bool          have_move_ref    = false;  // is the move-window anchor set?
    float         move_ref_px      = 0.f;    // move-window anchor position
    float         move_ref_py      = 0.f;
    float         move_ref_pz      = 0.f;
    std::uint32_t move_stall_ticks = 0u;     // ticks since the move anchor with < kMoveIneffEps net displacement
    std::uint8_t  move_level       = 0u;     // current move-ineffective escalation level (mirrors goal `level`)
};
static_assert(std::is_standard_layout_v<WatchdogState>, "WatchdogState POD (D-8)");

// ── watchdog_update ───────────────────────────────────────────────────────────────────────────────
// Call ONCE per tick AFTER the goal/obtain decided this tick.
//   target_y      — the goal's descend/ascend target block Y (pass INT32_MIN when none → depth ignored).
//   goal_item     — the terminal item id (canonical item table index).
//   goal_count    — the item's CURRENT counted inventory (progress = count rose vs anchor).
//   intent_active — true when the agent is TRYING to make goal progress this tick
//                   (have_obtain_plan, or a deterministic move/dig was issued).
//   move_commanded — WD-B: true when THIS tick's outgoing command actually set has_move or walk
//                   (raw, NOT goal intent). Defaults to false so existing callers (positional,
//                   6-arg) keep compiling and behaving byte-for-byte as before — the MoveIneffective
//                   tracker stays inert until a caller passes the real has_move||walk bit.
// Returns {0, None, 0} when progressing; {level, reason, urg} when stalled and escalating. When
// BOTH trackers are stalled, the more-escalated one (higher level) wins the returned reason.
[[nodiscard]] StuckSignal watchdog_update(const shm::RawPerception& p,
                                          std::int32_t target_y,
                                          std::uint16_t goal_item,
                                          std::uint32_t goal_count,
                                          bool intent_active,
                                          WatchdogState& st,
                                          bool move_commanded = false) noexcept;

// Reset the watchdog (on goal change or successful escape). Equivalent to re-initialising st.
void watchdog_reset(WatchdogState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
