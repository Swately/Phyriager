// brain/include/voyager/NavSolvers.hpp
// PF1 v2 — the INVOCABLE STALL-BREAKERS (PATHFINDING_MASTER_PLAN PF3 + ROUTINE_LIBRARY §4.9 layer 2).
//
// The gap this closes, stated by §4.9's table verbatim: "today the solvers are autonomous drives,
// NOT routines; a stuck bot in manual has no button. Covers the operator's cave example in ONE
// call." A routine step declares `solver: escape_up` / `solver: dig_to`; the MACHINE picks the
// blocks at 20 Hz with a fresh localmap. The LLM decides at turn cadence WHAT to solve; it never
// picks individual blocks (that is the TAS hatch, the LAST resort — §4.9's correction).
//
// THIS MODULE IS A PROGRAM OVER THE EXISTING ENGINE — there is NO new A* here (D-16, one owner).
// Every route comes from LocalNav's frozen entry points, which the brain already drives live:
//   • local_nav_micro  — the reach-bounded dig-and-advance staircase (the run_dig_nav path,
//                        phyriager_brain.cpp:1382-1383; the boxed "open above" path, :2165-2168)
//   • local_nav_escape — the committed escape toward the brightest perceived opening (:2170-2171)
//   • follow_step      — NavResult → RawCommand (LocalNav.cpp:1080-1099)
// and the two corrections the brain applies at EVERY such call site, replicated here because they
// are properties of follow_step, not of the caller:
//   (1) THE JUMP BUG (PF0.3, a REAL defect, known and uncorrected inside follow_step): follow_step
//       compares an ABSOLUTE step_y > 0.4 (LocalNav.cpp:1097) — always true in the overworld — so
//       every walk step hops. The world-y override (`jump = step_y > py + 0.4`) is applied at
//       phyriager_brain.cpp:1402, :1430 and :2177; this module applies the same one.
//   (2) THE DIG AIM: follow_step deliberately does NOT set yaw/pitch on a dig step ("The brain
//       (Piece B) sets yaw/pitch from step_* − agent_eye", LocalNav.cpp:1085-1086). The eye-height
//       1.6 aim math is copied verbatim from the boxed-escape block, phyriager_brain.cpp:2178-2184.
//
// ── THE OUTCOME CONTRACT (read this before wiring the supervisor hook) ────────────────────────
// The executor's gate vocabulary CANNOT express either objective: there is no sky gate and no
// dig-arrival gate in MotionScript::GateKind (verified first-hand against MotionScript.hpp:75-120
// and brain/data/routines/perception_fields.json — `can_see_sky` is a perception field but NO
// GateKind reads it). A `timeout_only` success gate would therefore report SUCCESS on the timeout
// even when the agent never escaped — the exact dishonesty this codebase exists to make impossible.
//
// So the REAL outcome comes from the SOLVER, not from the gate. The routine's success gate is
// `timeout_only` with the timeout as the HARD CAP only; the brain hook TRANSLATES SolveStatus:
//     Arrived            => force-SUCCESS the step (the objective is perception-verified here)
//     NoPath | Stalled   => force-FAIL  the step (honest: the map offers nothing / no displacement)
//     Driving            => let the step run; the timeout remains the outer bound
// If the timeout expires with the solver still Driving, the timeout_only gate fires and the step
// succeeds VACUOUSLY — that is why the hook must translate, and why both routines document it.
// The same contract is restated in brain/data/routines/escape_to_surface.routine.json and
// dig_to.routine.json so an LLM author reading only the routine still learns it.
//
// Dogmas: D-2 zero-alloc per tick (all state in the caller's SolverState + NavArena); D-7 noexcept;
// D-13 honesty (only perceived cells; UNKNOWN/LAVA are never targeted — LocalNav enforces it).
#pragma once
#include <cstdint>
#include <type_traits>

#include "voyager/LocalNav.hpp"      // NavArena, NavResult, local_nav_micro/_escape, follow_step
#include "voyager/ShmChannels.hpp"   // shm::RawPerception, shm::LocalMapPayload, shm::RawCommand

namespace phyriad::voyager::navsolve {

namespace shm = phyriad::voyager::shm;

// Honest statuses. Driving is the ONLY non-terminal one.
enum class SolveStatus : std::uint8_t {
    Driving = 0,   // working: a route exists and a command was written this tick
    Arrived,       // the objective is MET, measured on perception (never assumed)
    NoPath,        // the map offers nothing: no route AND the reveal budget is spent
    Stalled,       // commanding a real route for ~3 s with no displacement (stuck-in-effect)
};

[[nodiscard]] const char* status_name(SolveStatus s) noexcept;

// Cross-tick solver state. POD; RESET (value-initialise) when the owning routine step ARMS —
// `primed` is what makes a zeroed struct self-arming, so `SolverState st{};` is the whole reset.
struct SolverState {
    float         last_px = 0.0f, last_py = 0.0f, last_pz = 0.0f;  // last position with real progress
    std::uint16_t stall_ticks = 0u;   // consecutive ticks with no displacement since last_p*
    std::uint16_t total_ticks = 0u;   // ticks this solver has been driving (telemetry / saturating)
    bool          primed      = false;// false => the next call captures the anchors
    // DEVIATION FROM THE HANDED CONTRACT, declared: the spec's field list has no arm-time anchor,
    // but its own escape_up objective ("y gained >= 8") is unmeasurable without one — last_py
    // cannot serve, because the stall detector must RE-ANCHOR it on every real displacement or it
    // stops detecting a freeze after the first block of travel. One float, additive, POD-preserving;
    // the supervisor's wiring (declare, reset on arm, pass by ref) is unchanged by it.
    float         start_py = 0.0f;    // p.py captured at prime — the y-gain baseline
};
static_assert(std::is_standard_layout_v<SolverState> && std::is_trivially_copyable_v<SolverState>,
              "SolverState is a POD the supervisor stores across ticks");

// ── Tunables (documented, not magic) ──────────────────────────────────────────────────────────
inline constexpr float         kEscapeYGain    = 8.0f;   // escape_up objective: y gained since arm
inline constexpr float         kArriveHoriz    = 1.5f;   // dig_to objective: horizontal distance
inline constexpr float         kArriveDy       = 1.0f;   // dig_to objective: |dy|
inline constexpr float         kProgressEps    = 0.25f;  // displacement that counts as real progress
inline constexpr std::uint16_t kStallTicks     = 60u;    // ~3 s @ 20 Hz with no displacement
inline constexpr float         kUpTarget       = 64.0f;  // escape_up drives toward py + this — the
                                                         // SAME far-overhead target the brain's
                                                         // dig-up drive uses (phyriager_brain.cpp
                                                         // :1665, :2123, :2167)
inline constexpr float         kForwardBias    = 6.0f;   // horizontal lead on the up-target so the
                                                         // A* carves a STAIRCASE, not a vertical
                                                         // shaft (phyriager_brain.cpp:1376-1377)
inline constexpr float         kEyeHeight      = 1.6f;   // dig-aim eye offset (:2179)
inline constexpr float         kRevealPitchUp  = -55.0f; // reveal-look pitch, ascending  (:1392)
inline constexpr float         kRevealPitchDn  =  55.0f; // reveal-look pitch, descending (:1392)
inline constexpr float         kRevealYawStep  =  45.0f; // reveal-sweep yaw increment    (:2188)

// ── THE SOLVERS ───────────────────────────────────────────────────────────────────────────────
// Called by the brain EVERY TICK while the owning routine step is active. Each writes ONLY the
// command fields it drives: has_move/move_x/move_z/walk (the move channel), jump, attack, yaw,
// pitch, hold_slot (0x40 = "mod, equip the best pickaxe" — obtain::kHoldBestPickaxe). It does NOT
// touch `seq`, `say`, or any by-result channel: the CALLER owns the seq bump, exactly as it does
// for motionscript::step (phyriager_brain.cpp:2453).
//
// `pick_tier`: 0 = walk-only (NO dig edges anywhere), >= 1 enables them. The caller passes the
// REAL tier (lmwire::best_pickaxe_tier). See the tier note on solve_escape_up — it is load-bearing.
//
// `nav_map`: the union payload (live localmap + SeenMap memory) the caller already synthesizes for
// NAV-ASSIST (phyriager_brain.cpp:2479-2480). Passing the raw live localmap also works; the union
// only fills live-UNKNOWN cells with previously OBSERVED ones (PF0.2 — "honesty cost zero").

// ESCAPE_UP — get to the surface. Objective (perception-measured, checked BEFORE commanding):
//     p.vitals.can_see_sky != 0   OR   (p.py - st.start_py) >= kEscapeYGain
// Strategy, in order: drive local_nav_micro toward a far forward-biased overhead target (the
// staircase-up the brain's dig-up drive uses); if that finds nothing AND pick_tier >= 1, fall back
// to local_nav_escape (the committed mine-out toward the brightest opening); if still nothing,
// reveal-look and spend the budget, then report NoPath.
//
// TIER NOTE (first-hand, load-bearing): local_nav_escape's Step-5 boxed fallback commits to DIG an
// adjacent breakable wall WITHOUT consulting s_pick_tier — LocalNav.cpp:851-893 contains no
// s_pick_tier test (verified by grepping every s_pick_tier site: :85, :261, :377, :402, :985,
// :1045 — none inside that fallback). Calling it at tier 0 would therefore command a bare-handed
// agent to mine stone and report a route that does not exist for it. So this solver calls
// local_nav_escape ONLY at pick_tier >= 1; at tier 0 it stays walk-only via local_nav_micro and
// reports NoPath honestly. The gap is LocalNav's, not fixed here (out of scope, D-16 one owner).
//
// KNOWN LIMITATION (declared, not hidden): `can_see_sky != 0` is a WEAK surface proxy. The brain
// documents the counter-case first-hand — a "destapado-but-laterally-boxed shaft (can_see_sky==1,
// no walkable exit)" (phyriager_brain.cpp:2075-2077). In that geometry this solver reports Arrived
// while the agent is still trapped. It is the objective the module contract specifies; the honest
// upgrade (AND-ing !lmwire::agent_enclosed) is left to the supervisor, which owns the gate policy.
SolveStatus solve_escape_up(const shm::RawPerception& p, const shm::LocalMapPayload& nav_map,
                            std::uint8_t pick_tier, NavArena& arena, SolverState& st,
                            shm::RawCommand& out) noexcept;

// DIG_TO — reach an explicit world target, mining through what is in the way. Objective:
//     horizontal distance to (tx,tz) <= kArriveHoriz   AND   |p.py - ty| <= kArriveDy
// Strategy: local_nav_micro straight at (tx,ty,tz) with dig edges at pick_tier >= 1 — that IS the
// dig-through primitive (its greedy step allows the down-diagonal staircase, LocalNav.cpp:1045).
// No route => reveal-look aimed AT the target (better than the brain's yaw-preserving sweep at
// :1391-1392, which cannot aim because run_dig_nav's target is only forward-biased, not explicit),
// then NoPath once the budget is spent.
//
// The target rides the ROUTINE's own fields — see dig_to.routine.json: tx/tz come from the step's
// `move {dx,dz,absolute:true}` ($x/$z params, captured at arm) and ty is the routine's p2 ($y) BY
// CONVENTION. The step's F_MOVE therefore carries data, not intent: the solver overrides the
// command after motionscript::step() has written it.
SolveStatus solve_dig_to(float tx, float ty, float tz,
                         const shm::RawPerception& p, const shm::LocalMapPayload& nav_map,
                         std::uint8_t pick_tier, NavArena& arena, SolverState& st,
                         shm::RawCommand& out) noexcept;

} // namespace phyriad::voyager::navsolve
// Made with my soul - Swately <3
