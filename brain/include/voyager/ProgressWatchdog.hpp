// apps/voyager_agent/include/voyager/ProgressWatchdog.hpp
// WD-A — Progress Watchdog: goal-agnostic stall detector for Phyriager's instrumental escalation.
// (PHYRIAGER_INSTRUMENTAL_ESCALATION_MASTER_PLAN §2 / IMPLEMENTATION_STRATEGIES §1)
//
// Reads ONLY perceived deltas (Δposition, Δdepth-toward-target-Y, Δgoal-count) against the
// agent's intent and emits an escalating StuckSignal{level, reason, escalated_urg}. Pure,
// noexcept, zero-alloc (D-2 measured in the test). The supervisor wires the signal into the
// homeostat (arb::URG_UNBLOCK) and dispatches the committed mine-out / reveal-sweep.
//
// HONESTY (D-13): reads ONLY perceived deltas from RawPerception (px/py/pz, inv goal_count).
// No omniscient "am I stuck" oracle — stall is inferred from what the agent actually perceived
// and intended each tick. The watchdog never decides behaviour; it only escalates urgency.
//
// Dogmas: D-2 zero-alloc (WatchdogState lives in caller's BSS; no heap on hot path — measured);
// D-4 fixed-cap (kMaxStuckLevel, kStallStep); D-7 noexcept; D-8 standard-layout POD seams.
// Does NOT touch phyriager_brain.cpp, AgentBlackboard.hpp (supervisor wires those), LocalNav.*,
// or sibling modules.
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
} // namespace wd

// ── Why the agent is stalled (v1: NoMove is the primary signal; Oscillating is a future refinement) ─
enum class StallReason : std::uint8_t { None, NoMove, NoDepth, NoYield, Oscillating };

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
};
static_assert(std::is_standard_layout_v<WatchdogState>, "WatchdogState POD (D-8)");

// ── watchdog_update ───────────────────────────────────────────────────────────────────────────────
// Call ONCE per tick AFTER the goal/obtain decided this tick.
//   target_y      — the goal's descend/ascend target block Y (pass INT32_MIN when none → depth ignored).
//   goal_item     — the terminal item id (canonical item table index).
//   goal_count    — the item's CURRENT counted inventory (progress = count rose vs anchor).
//   intent_active — true when the agent is TRYING to make goal progress this tick
//                   (have_obtain_plan, or a deterministic move/dig was issued).
// Returns {0, None, 0} when progressing; {level, reason, urg} when stalled and escalating.
[[nodiscard]] StuckSignal watchdog_update(const shm::RawPerception& p,
                                          std::int32_t target_y,
                                          std::uint16_t goal_item,
                                          std::uint32_t goal_count,
                                          bool intent_active,
                                          WatchdogState& st) noexcept;

// Reset the watchdog (on goal change or successful escape). Equivalent to re-initialising st.
void watchdog_reset(WatchdogState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
