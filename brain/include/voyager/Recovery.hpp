// apps/voyager_agent/include/voyager/Recovery.hpp
// Foundation B1b — the RECOVERY maneuver toolkit (PHYRIAGER_LOCOMOTION §2 / IMPL §3).
//
// When the pathfinder (B1a) reports there is NO path (`NavResult::has_path == false`), the agent
// must DIAGNOSE the geometry and apply the cheapest feasible HUMAN maneuver — staircase out of a
// pit, pillar up, bridge a gap, dig through a wall, re-route — instead of the old blind spin.
//
// `recovery_tick` CONSUMES B1a's `NavResult` (it does not re-shape it), the honest `RawPerception`
// (inventory / vitals / hotbar), and the perceived `LocalMapPayload` (LoS-culled, lit cells — never
// X-ray). It picks a `Maneuver` from the diagnosis → category → cheapest-feasible map, drives that
// maneuver's tiny per-tick FSM into the command, and escalates on repeated failure (a real trap).
//
// Dogma: zero heap (D-2) — pure branch + small-FSM logic over the caller's `RecoveryState`; noexcept
// (D-7). Honesty (D-13): maneuvers act ONLY on perceived localmap cells — never mine/place into an
// UNKNOWN or hazard (lava) cell; Water is a medium to swim THROUGH (toward the goal), not a trap.
#pragma once
#include <cstdint>
#include "voyager/LocalNav.hpp"      // NavResult + Obstruction (the pinned seam)
#include "voyager/ShmChannels.hpp"   // shm::RawPerception, shm::RawCommand, shm::LocalMapPayload

namespace phyriad::voyager {

// The complete maneuver set (IMPL §3) — NONE removed. B1b-advanced now DRIVES the four that
// shipped as v1 stubs (StaircaseDown / WaterBucketMLG / Scaffold / CobbleOverLava) as real
// per-tick FSMs, each behind a feasibility gate, plus DigUpToLight (the dark-pit escape that
// mines a staircase UP toward higher localmap light[]). ClimbLadder REMAINS an honest stub: the
// coarse localmap carries no ladder/vine category to detect one (a future mod change unlocks it).
enum class Maneuver : std::uint8_t {
    None = 0, StepUp, SprintJump, Swim, ClimbLadder,            // move    (ClimbLadder = honest stub)
    StaircaseUp, PillarUp, Scaffold, BuildStair,               // ascend  (BuildStair = place-stair to reach)
    StepDown, StaircaseDown, ControlledDrop, WaterBucketMLG,    // descend
    Bridge, CobbleOverLava,                                     // cross
    DigThrough,                                                 // barrier
    StaircaseOut, PillarOut, DigToOpening, DigUpToLight,        // pit / dark-pit escape
    Backtrack, ReRoute, AbandonGoal, FrontierExplore,          // retreat / re-plan
};

[[nodiscard]] const char* maneuver_name(Maneuver m) noexcept;

// Cross-tick FSM state for the recovery toolkit (lives in the brain process; one per agent).
// Plain fields only — no heap, default-constructible (the brain default-constructs it, like ReflexState).
struct RecoveryState {
    Maneuver     active     = Maneuver::None;       // maneuver chosen last tick (hysteresis + escalation)
    Obstruction  active_obs = Obstruction::None;    // the obstruction we were recovering from
    std::uint8_t escalation = 0u;                   // bumps when the active maneuver stalls → next-cost option
    std::uint8_t phase      = 0u;                   // sub-FSM phase (e.g. Bridge: place ↔ step)
    int          ticks      = 0;                    // ticks spent on the active maneuver
    // Stall detection: net displacement from a periodic checkpoint; no progress ⇒ escalate.
    float        cp_x = 0.0f, cp_y = 0.0f, cp_z = 0.0f;
    int          cp_age = 0;
    // Foundation C seam (the supervisor connects it to the place-book): AbandonGoal sets `abandon`
    // = true and the dead goal cell, so the planner stops re-issuing it. Cleared each tick first.
    bool         abandon = false;
    std::int32_t abandon_x = 0, abandon_y = 0, abandon_z = 0;
    // ── Closed-loop ASCEND state (pillar_up / BuildStair): NOT a timed replay. The base y of the
    // block we last placed under the feet — so a placement fires exactly ONCE per rise level (the
    // client de-dupes per seq, but the brain emits a fresh seq each tick, so the brain itself must
    // gate: place only when the feet have cleared the base AND we have not yet placed at this base).
    std::int32_t pillar_stand = INT32_MIN;        // feet-level captured while GROUNDED (the rise reference)
    std::int32_t pillar_base  = INT32_MIN;         // standing level a pillar block was last placed at (one/level)
    std::int8_t  build_dir_x = 0, build_dir_z = 0;// committed BuildStair cardinal (0,0 = not yet chosen)
};

// Pick + drive one maneuver from the diagnosis. Fills the locomotion command for THIS tick
// (walk/jump/attack/use/yaw/pitch/move_*/has_move + hold_slot for mining). Returns the chosen
// maneuver. Zero-alloc, noexcept. The survival ReflexHolon remains the top veto above this (the
// brain arbitrates: a hazard outranks any maneuver).
Maneuver recovery_tick(const NavResult& nr, const shm::RawPerception& perc,
                       const shm::LocalMapPayload& map, RecoveryState& st,
                       shm::RawCommand& out) noexcept;

// ── ACCESS · goal-directed BUILD-TO-REACH (the vertical-access branch) ──────────────────────────
// Fired ONLY by a COMMITTED target (an obtain gather/mine cell) that is 2..6 blocks ABOVE and that
// LocalNav reports unreachable — NEVER by exploration wander. It is a sibling of `recovery_tick`'s
// escape ladder (retreat/re-plan/abandon): instead of abandoning a target you simply cannot walk to,
// the agent BUILDS up to it. Drives a closed-loop pillar_up (straight up, head-clear) or BuildStair
// (place-ahead + step up, when a horizontal cell is open) toward `target_y`, selecting the cheapest
// placeable block (cobble before planks) into the hand. Honest aborts (returns Maneuver::None so the
// caller falls through — never a dead stand): no placeable block owned, a solid ceiling caps the rise,
// or the feet already reach `target_y - 1` (high enough to mine the target in place). `goal_dir_x/z`
// is the unit horizontal direction toward the target (≈0,0 = straight up → pillar; otherwise a
// BuildStair heads toward it). Fills the per-tick command (look/jump/use/hold_slot). Zero-alloc, noexcept.
Maneuver access_build_up(std::int32_t target_y, float goal_dir_x, float goal_dir_z,
                         const shm::RawPerception& perc, const shm::LocalMapPayload& map,
                         RecoveryState& st, shm::RawCommand& out) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
