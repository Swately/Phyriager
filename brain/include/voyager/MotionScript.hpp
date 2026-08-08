// brain/include/voyager/MotionScript.hpp
// MotionScript — the tick-precise movement-technique executor (MOVEMENT_CATALOG P0 / S1).
//
// ONE sequencer, N scripts-as-data. A brain-side module that runs parameterised input
// scripts: each script = a bounded sequence of POD steps; each step = { a MANDATORY
// per-step timeout + the RawCommand fields the step OWNS (a field_mask) + an enter gate +
// a success gate + an honest-abort gate }. Gates are predicates over HONEST perception
// (delta-y / fall_distance, on_ground, velocity, vitals air/health/food, inventory, the
// down-looking vision ray). A failed gate => HONEST ABORT: the script ends outcome=Aborted,
// stops driving the fields it owned (the brain zeroes the per-tick action flags each tick,
// so release is automatic — phyriager_brain.cpp:615-619), and the outcome goes to telemetry
// (prim_s / prim_e — the PINNED EventLog kinds, EventLog.hpp:18-19). NEVER a blind timed
// replay where a perceptual predicate is possible (MASTER_PLAN §1.1).
//
// It is a DRIVE, not a parallel framework (D-12): a script runs with the requesting drive's
// urgency (the lease) and is PREEMPTIBLE — the survival veto (arb::URG_AIR=95 …) aborts the
// script, NEVER the other way. The brain arbitration hosts it exactly like the other drives.
//
// Channel discipline (the central wall — MASTER_PLAN §1.4, [ABI] §3): the SHM is latest-value
// with no queue, brain+mod at ~20 Hz with no phase sync. The executor's HARD rules:
//   (a) at most ONE seq-bump per brain tick (step() writes `out` once — StepResult::bumped_seq
//       is a single bool the caller turns into ONE ++seq);
//   (b) a de-duped PULSE (pulse==1 — the proven PLACE pattern) is spaced >= 2 brain ticks from
//       the last pulse, so the mod polls the SHM at least once between writes and never loses
//       the pulse to a <50 ms overwrite. For ms:melee_chain the spacing is the weapon's
//       full-charge cooldown (passed in as p0), so no press-edge is wasted under-charged.
// "tick-precise" here means precise w.r.t. BRAIN ticks with feedback gates — never game-tick
// exactness the channel cannot give (MASTER_PLAN §1.4 / §6).
//
// Dogmas: D-2 zero-alloc steady state (the tick allocates nothing; the catalog + cooldown
// table load cold); D-4 fixed caps (kMaxScripts / kMaxScriptSteps / kMaxWeapons, std::array);
// D-7 noexcept hot path; D-8 POD scripts/steps/state. Honesty (D-13): gates read ONLY
// perceived state. ABI v4 ([ABI] §2): jump@9 is now HONORED by the mod (F_JUMP live); the
// sneak@29 / sprint@30 writer bytes are named (F_SNEAK/F_SPRINT), available for P2 techniques.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

#include "voyager/ShmChannels.hpp"   // shm::RawPerception, shm::RawCommand

namespace phyriad::voyager {

class EventLog;   // consumed (prim_s/prim_e); the executor never edits EventLog

namespace shm = phyriad::voyager::shm;

namespace motionscript {

// ── field_mask bits — which RawCommand fields a step OWNS (applies) this tick ─────────────────
// Fields not in the mask are left untouched (the brain's per-tick clear releases them).
enum FieldBit : std::uint16_t {
    F_ATTACK = 1u << 0,   // out.attack
    F_USE    = 1u << 1,   // out.use
    F_MOVE   = 1u << 2,   // out.has_move + out.move_x + out.move_z
    F_JUMP   = 1u << 3,   // out.jump — HONORED since ABI v4 (jump@9 now applied by the mod, [ABI] §2)
    F_YAW    = 1u << 4,   // out.yaw
    F_PITCH  = 1u << 5,   // out.pitch
    F_HOLD   = 1u << 6,   // out.hold_item + out.hold_slot
    F_SNEAK  = 1u << 7,   // out.sneak  — ABI v4 @29 (writer side available for P2 techniques)
    F_SPRINT = 1u << 8,   // out.sprint — ABI v4 @30 (00 heuristic / 01 force ON / 10 veto OFF)
    F_MENU   = 1u << 9,   // out.menu_op + menu_slot/menu_button/menu_click/menu_arg — ABI v5 menu-verb
                          // channel (MENU_PRIMITIVE_MASTER_PLAN). ALWAYS pulsed (pulse=1): a menu click is a
                          // single discrete edge; menu_op is written ONLY on the pulse tick, 0 otherwise.
    F_BYRESULT = 1u << 10,// out.craft_item / smelt_item / curate_item / drop_item — by-result actuation channels
                          // (RawCommand @100/@104/@106/@108). Pulse-edge only (mod de-dupes by seq); ALWAYS pulsed.
    F_INSPECT  = 1u << 11,// out.inspect — hold the hi-res INSPECT capture flag (RawCommand @98, FR-PHYRIAGER-6)
                          // while the step is armed. HOLD level like sneak (the mod captures while it sees 1);
                          // pairs with F_YAW headings for a commanded panorama (COCKPIT: inspect as a routine).
};

// ── Gate predicates over HONEST perception (MASTER_PLAN §1.1). `a`/`b` are raw thresholds;
// `item` an item-table id for inventory/holding gates. None = no gate; TimeoutOnly advances on
// the step's max_ticks. Every predicate is derivable from RawPerception first-hand (verified). ─
enum class GateKind : std::uint8_t {
    None = 0,
    TimeoutOnly,        // advance/end purely on the step timeout
    FallDistAbove,      // vitals.fall_distance > a  (a REAL fall — dormant on a 1-block hop, [DAG])
    FallDistBelow,      // vitals.fall_distance < a  (landed / not falling)
    GroundBelowWithin,  // the centre-down vision ray dist <= a AND finite (< kRayMax): ground in place-range
    OnGroundInferred,   // on_ground!=0 OR |delta-y| < eps sustained (M ticks) — landed
    SpeedBelow,         // horizontal speed sqrt(vx^2+vz^2) < a
    ArrivedWithin,      // horiz dist from (px,pz) to the target CAPTURED at step arm <= a (arrival).
                        // Fixes the retired PosWithin bug (it compared a CONSTANT offset, never real arrival,
                        // while apply_fields re-based the target every tick — a moving carrot). Needs a step
                        // with F_MOVE + capture_move=1 (the executor snapshots px+move_x,pz+move_z once at arm).
    InWater,            // in_water != 0
    NotInWater,         // in_water == 0
    AirBelow,           // vitals.air < a  (drowning self-check)
    HealthBelow,        // health < a
    FoodAbove,          // food > a
    InvHas,             // inventory count(item) >= a
    InvLacks,           // inventory count(item) <  a   (HONEST abort: no bucket → abort)
    HoldingItem,        // held item (gear[0]/held_cat) == item

    // ── screen gates (2026-08-06) ────────────────────────────────────────────────────────────
    // MotionScript could express "walk until you land" but had no way to say "wait until the menu
    // is actually open" or "you are dead — stop pretending this is a movement problem". Every gate
    // above reads the world; these read the AGENT'S OWN SCREEN, which the perception contract has
    // carried since ABI v4 and which no gate consumed.
    //
    // They are what makes a whole class of routine expressible: a screen that is open swallows ALL
    // movement input, so any script that ignores screen state is one orphaned GUI away from looking
    // like a navigation failure. That conflation is measured, not hypothetical -- the first live
    // 26.2 session logged 2 deaths and 64 NoMove stucks, and the 2026-07-10 run lost hours to a
    // stuck crafting GUI that every machine channel reported as "not moving".
    //
    // `item` carries the screen kind (shm::screen::*) so no new field is needed.
    ScreenIs,           // open_screen == item  (e.g. screen::DEATH, screen::CRAFTING)
    ScreenNot,          // open_screen != item  (e.g. "wait until nothing is open" with NONE)
    ScreenAny,          // open_screen != screen::NONE — SOMETHING is open, kind unknown
    ScreenNone,         // open_screen == screen::NONE — the agent has its hands back

    // ── milestone gates (RoutineScript v1) — the routine's perception-audited progress bits ──────────
    // `item` carries the milestone INDEX (the loader resolves the schema's milestone name → index). The
    // bits are computed ONCE per tick in step() (never recursively): a milestone holds when its holds_when
    // gate holds now; it is LOST when it was held earlier this activation but no longer holds (divergence).
    MilestoneHolds,     // milestone[item] currently holds
    MilestoneLost,      // milestone[item] was held this activation AND does not hold now (edge-free recovery signal)

    // ── ENUM APPEND RULE (2026-08-09, learned the hard way): these byte values are BAKED into
    // every installed .routine.bin (routine_compile.py's gate_kind table). New kinds are APPENDED
    // here at the END, never inserted mid-enum — an insertion silently re-means every later byte
    // of every already-compiled routine. (YAbove/YBelow were briefly mid-enum; moved here.)
    YAbove,             // py > a — absolute-height gate (environment-as-tool: pillar_up's success)
    YBelow,             // py < a — the descent twin
};

[[nodiscard]] const char* gate_name(GateKind k) noexcept;

struct GateSpec {
    GateKind      kind = GateKind::None;
    float         a    = 0.0f;
    float         b    = 0.0f;
    std::uint16_t item = 0u;
    // RoutineScript v1 param binding: if >=0, resolve the value at runtime from the routine's params
    // (index 0/1/2 → p0/p1/p2) instead of the literal above. -1 = use the literal. (parameterized routines.)
    std::int8_t   a_param    = -1;   // a    = params[a_param]    when >= 0
    std::int8_t   item_param = -1;   // item = (u16)params[item_param] when >= 0 (inv/holding gates only)
};

struct MotionStep {
    std::uint16_t max_ticks  = 0u;   // MANDATORY per-step timeout in brain ticks (0 is INVALID — validated)
    std::uint16_t field_mask = 0u;   // FieldBit OR — the fields this step drives
    std::uint8_t  attack = 0u, use = 0u, has_move = 0u, jump = 0u;   // commanded values (masked)
    std::uint8_t  sneak = 0u, sprint = 0u;   // ABI v4 masked values (F_SNEAK/F_SPRINT; default 0 = inert)
    std::uint8_t  inspect = 0u;              // F_INSPECT held value (RawCommand.inspect @98; 0 = inert)
    std::uint8_t  capture_move = 0u;         // F_MOVE mode: 0 = re-base relative each tick (kite/push; default);
                                             // 1 = capture px+move_x ONCE at arm and drive it FIXED (walk-to-a-
                                             // point; pairs with ArrivedWithin); 2 = move_x/z ARE the ABSOLUTE
                                             // world target, captured at arm (goto — pairs with $param binding).
    std::int8_t   move_x_param = -1;         // move_x = params[move_x_param] when >= 0 (resolved at arm/tick)
    std::int8_t   move_z_param = -1;         // move_z = params[move_z_param] when >= 0
    // ── PF1 v2 SOLVER (NavSolvers.hpp) — this step is driven by a NAV SOLVER, not by field_mask ──
    // solver::* (NONE/ESCAPE_UP/DIG_TO). Non-zero => the brain, AFTER step() has written `out`,
    // hands the tick to navsolve::solve_* which OVERRIDES the motion/aim channels and returns a
    // SolveStatus the hook translates into the step's real outcome. It contributes NOTHING to
    // field_mask: the solver drives the command itself, so there is no field for the step to "own".
    // dig_to reads its target from this step's move_x/move_z (capture_move=2) + the routine's p2.
    // Placed HERE on purpose: it fills the existing padding byte between move_z_param and the
    // 4-aligned `yaw`, so sizeof(MotionStep) and every later offset are UNCHANGED (172 / 4464) —
    // the .bin layout does not drift, and pre-existing .bin files (whose padding is guaranteed zero
    // by the parity gate) load with solver == NONE, which is exactly right for them.
    std::uint8_t  solver = 0u;
    float         yaw = 0.0f, pitch = 0.0f, move_x = 0.0f, move_z = 0.0f;
    std::uint16_t hold_item      = 0u;   // item-table id to hold (F_HOLD)
    std::uint8_t  hold_slot_bits = 0u;   // RawCommand.hold_slot bits (F_HOLD; 0 = none)
    // ── F_MENU (ABI v5) commanded values — the atomic menu verb this step emits on its pulse edge ──
    std::uint8_t  menu_op     = 0u;   // shm::menu_op::* (RESPAWN / CLICK / CLOSE); 0 = none
    std::uint8_t  menu_slot   = 0u;   // CLICK: target slot in the open menu (0..53)
    std::uint8_t  menu_button = 0u;   // CLICK: mouse button (0 left / 1 right)
    std::uint8_t  menu_click  = 0u;   // CLICK: shm::menu_click::* (QUICK_MOVE = shift-click stack)
    std::uint16_t menu_arg    = 0u;   // CLICK/SWAP: secondary arg (SWAP hotbar source); MOVE_ITEM: item id
    std::int8_t   menu_arg_param = -1; // menu_arg = (u16)params[menu_arg_param] when >= 0 (MOVE_ITEM $item)
    // ── repeat (RoutineScript v1 bounded loop) — the step re-arms up to repeat_max iterations ──
    std::uint8_t  repeat_max   = 0u;  // 0 = no repeat; else the STATIC iteration cap (the tick-bound charges it)
    std::uint8_t  repeat_count = 0u;  // runtime iterations (<= max; 0 = max). Clamped to max.
    std::uint8_t  slot_stride  = 0u;  // menu_slot += iter*stride per iteration (multi-slot chest sweep)
    GateSpec      repeat_until{};      // early-exit-AS-SUCCESS between iterations (e.g. inv_lacks = nothing left)
    // ── F_BYRESULT (RoutineScript v1) — by-result actuation this step emits on its pulse edge ──
    std::uint16_t craft_item  = 0u;   // craft-by-result (RawCommand.craft_item@100)
    std::uint16_t smelt_item  = 0u;   // smelt-by-result (RawCommand.smelt_item@104)
    std::uint16_t curate_item = 0u;   // ensure-in-hotbar (RawCommand.curate_item@106)
    std::uint16_t drop_item   = 0u;   // drop one stack (RawCommand.drop_item@108)
    // RoutineScript v1 param binding for the item-id channels: if >=0, take the id from params[idx] (0/1/2
    // → p0/p1/p2) instead of the literal above — e.g. "craft $result", "deposit $item". -1 = use the literal.
    std::int8_t   hold_item_param   = -1;
    std::int8_t   craft_item_param  = -1;
    std::int8_t   smelt_item_param  = -1;
    std::int8_t   curate_item_param = -1;
    std::int8_t   drop_item_param   = -1;
    std::uint8_t  pulse = 0u;            // emit mode: 0 = HOLD (drive every tick) / 1 = PULSE (de-duped edge,
                                         // repeated every >=2-tick gap) / 2 = ONCE (exactly ONE edge, then never
                                         // until re-arm). F_MENU / F_BYRESULT require 1 or 2 (a single seq per act).
    // ── RoutineScript v1 control flow (ROUTINE_AUTOMATA §9) — routing after success / fail(abort|timeout) ──
    // Targets are STEP INDICES (the loader resolves the schema's label gotos to indices). A BACKWARD goto
    // (target <= this step) needs a per-activation budget that never resets; exhaustion = deadlock-abort.
    char          label[24] = {};        // unique step label (author/telemetry; loader key for goto targets)
    std::uint8_t  on_success = 0u;       // routing::NEXT(0) / DONE(1) / FAIL(2, cleanup-then-Abort) / GOTO(3 → on_succ_to)
    std::uint8_t  on_fail    = 0u;       // routing::ABORT(0, default) / GOTO(3 → on_fail_to)
    std::uint8_t  on_succ_to = 0u;       // GOTO target step index (when on_success == GOTO)
    std::uint8_t  on_fail_to = 0u;       // GOTO target step index (when on_fail == GOTO)
    std::uint8_t  succ_budget = 0u;      // per-activation fire budget for a BACKWARD success-goto (0 = forward/none)
    std::uint8_t  fail_budget = 0u;      // per-activation fire budget for a BACKWARD fail-goto
    GateSpec      satisfied_when{};      // RoutineScript v1: if it HOLDS when the step is reached, SKIP the step
                                         // as already-done (route via on_success). Checked idempotence — the
                                         // honest re-entry/resume mechanism (not an assumed no-op).
    GateSpec      enter{};               // bounded wait before the step "arms"
    GateSpec      success{};             // step done → route per on_success
    GateSpec      abort{};               // HONEST abort → route per on_fail
};

// RoutineScript v1 step-routing verbs (MotionStep.on_success / on_fail). NEXT/DONE/FAIL/GOTO.
namespace routing {
inline constexpr std::uint8_t NEXT  = 0u;   // fallthrough to the next step (last step → Succeeded)
inline constexpr std::uint8_t DONE  = 1u;   // the whole script Succeeded
inline constexpr std::uint8_t FAIL  = 2u;   // the whole script Aborted (on_success only: cleanup-then-fail idiom)
inline constexpr std::uint8_t GOTO  = 3u;   // jump to on_*_to (backward spends a budget → deadlock-abort at 0)
} // namespace routing

// PF1 v2 nav-solver ids (MotionStep.solver). The routine's `act: { "solver": "escape_up" }` names
// one; the brain dispatches to the matching navsolve::solve_* every tick the step is active, and
// translates its SolveStatus into the step outcome (Arrived => success, NoPath/Stalled => fail).
// The ids are the WIRE VALUE in .routine.bin — append only, never renumber.
namespace solver {
inline constexpr std::uint8_t NONE      = 0u;   // ordinary step: field_mask alone drives the command
inline constexpr std::uint8_t ESCAPE_UP = 1u;   // navsolve::solve_escape_up — get to the surface
inline constexpr std::uint8_t DIG_TO    = 2u;   // navsolve::solve_dig_to  — reach (x,y,z), mining through
} // namespace solver

inline constexpr std::size_t kMaxScriptSteps = 24;   // RoutineScript v1 cap (was 8 at MotionScript P0; existing scripts fit)
inline constexpr std::size_t kMaxScripts     = 32;

// RoutineScript v1 routine-level GUARD (ROUTINE_AUTOMATA §9): an orthogonal concern evaluated EVERY tick,
// before the current step's gates, under the same lease. `when` holds → fire: ABORT (do_goto=0) or a GOTO
// recovery (do_goto=1 → do_to, spends a per-activation budget → deadlock-abort at 0). This is hierarchy's
// group-transition payoff kept FLAT and O(1) — one guard covers every step in its scope with no edge duplication.
struct Guard {
    GateSpec      when{};          // predicate over honest perception (a milestone_lost / low-health / screen guard)
    std::uint8_t  do_goto = 0u;    // 0 = ABORT the whole script; 1 = GOTO do_to (recovery)
    std::uint8_t  do_to   = 0u;    // GOTO target step index (do_goto == 1)
    std::uint8_t  budget  = 0u;    // per-activation fire budget for the GOTO (never reset mid-run)
};
inline constexpr std::size_t kMaxGuards = 8;

// RoutineScript v1 MILESTONE (ROUTINE_AUTOMATA §9): a named perception-audited progress bit. `holds_when`
// is evaluated every tick; the bit LATCHES (was_held) the first time it holds this activation. The
// MilestoneLost gate (was_held AND not-holding-now) is the edge-free divergence signal a guard watches to
// recover (e.g. the server closed the chest mid-deposit). The name is authoring-only → the loader maps
// each milestone_* gate's name to this array INDEX; the executor keys on index (GateSpec.item).
struct Milestone {
    GateSpec holds_when{};    // must NOT be a milestone_* gate (validator: no milestone-on-milestone)
};
inline constexpr std::size_t kMaxMilestones = 8;

struct MotionScriptDef {
    std::uint16_t id = 0u;
    char          name[24] = {};
    std::uint8_t  n_steps = 0u;
    std::array<MotionStep, kMaxScriptSteps> steps{};
    std::uint8_t  n_guards = 0u;                     // RoutineScript v1: routine-level guards (0 = none)
    std::array<Guard, kMaxGuards> guards{};
    std::uint8_t  n_milestones = 0u;                 // RoutineScript v1: perception-audited progress bits
    std::array<Milestone, kMaxMilestones> milestones{};
    float         p0 = 0.0f, p1 = 0.0f, p2 = 0.0f;   // formal-parameter DEFAULTS (N2: height/dir/length)
};

// Cross-tick executor state (one per agent; default-constructible like RecoveryState).
struct MotionScriptState {
    std::uint16_t active_id     = 0u;    // 0 = idle
    std::uint8_t  step          = 0u;
    std::uint8_t  _pad0         = 0u;
    std::uint16_t ticks_in_step = 0u;    // ticks the current step has been ARMED
    std::uint16_t enter_wait    = 0u;    // ticks spent waiting for the enter gate
    float         urgency_lease = 0.0f;  // the requester's urgency while the script runs
    float         p0 = 0.0f, p1 = 0.0f, p2 = 0.0f;   // active params (melee: p0 = cooldown ticks)
    // delta / inference references (captured at step entry):
    float         ref_y = 0.0f;          // y when the step armed (delta-y gates)
    float         last_y = 0.0f;         // previous tick y (OnGroundInferred inference)
    float         move_tx = 0.0f;        // ABSOLUTE move target x captured at arm (capture_move steps)
    float         move_tz = 0.0f;        // ABSOLUTE move target z captured at arm
    bool          move_captured = false; // a target has been captured for the CURRENT step (reset on step change)
    std::uint16_t ground_ticks = 0u;     // consecutive ticks with |delta-y| < eps
    bool          entered = false;       // the enter gate has fired for this step
    // pulse spacing (the channel wall):
    std::uint32_t brain_tick      = 0u;  // increments once per step() call
    std::uint32_t last_pulse_tick = 0u;  // brain_tick of the last emitted pulse
    bool          have_pulsed = false;   // false → first pulse always allowed
    std::uint8_t  swing_count = 0u;      // melee: emitted press-edges (telemetry / success)
    // RoutineScript v1 per-activation goto budgets (filled from the def at activate; NEVER reset mid-run).
    // Indexed by SOURCE step; a backward success/fail-goto from step i decrements [i]; 0 → deadlock-abort.
    std::array<std::uint8_t, kMaxScriptSteps> succ_budget_left{};
    std::array<std::uint8_t, kMaxScriptSteps> fail_budget_left{};
    std::array<std::uint8_t, kMaxGuards>      guard_budget_left{};   // per-guard GOTO budget (from the def)
    // RoutineScript v1 milestone tracking (computed once per tick in step(); MilestoneHolds/Lost read these):
    std::array<bool, kMaxMilestones> ms_was_held{};    // latched: held at least once this activation
    std::array<bool, kMaxMilestones> ms_holds_now{};   // holds_when held THIS tick
    std::array<bool, kMaxMilestones> ms_lost{};        // ms_was_held && !ms_holds_now (divergence)
    std::uint8_t  repeat_iter = 0u;                    // current repeat iteration of the active step (0-based)
};

enum class ScriptOutcome : std::uint8_t { Idle = 0, Running, Succeeded, Aborted, Preempted };

[[nodiscard]] const char* outcome_name(ScriptOutcome o) noexcept;

struct StepResult {
    ScriptOutcome outcome       = ScriptOutcome::Idle;
    bool          wrote_command = false;  // touched `out` this tick (owns the wheel)
    bool          bumped_seq    = false;  // caller must ++seq exactly once when true (<=1/tick)
    bool          emitted_pulse = false;  // a de-duped pulse fired this tick
    GateKind      end_gate      = GateKind::None;  // the gate that ended the script (why)
    std::uint8_t  end_step      = 0u;
};

// ── The catalog (fixed table, populated cold) ─────────────────────────────────────────────────
struct MotionCatalog {
    std::array<MotionScriptDef, kMaxScripts> defs{};
    std::uint8_t n = 0u;
    [[nodiscard]] const MotionScriptDef* find(std::uint16_t id) const noexcept;
    // By routine name (exact match) — the operator channel addresses routines by name, not id.
    [[nodiscard]] const MotionScriptDef* find_by_name(const char* name) const noexcept;
};

// Stable P0 script ids.
namespace script_id {
inline constexpr std::uint16_t kNone       = 0u;
inline constexpr std::uint16_t kMlgBucket  = 1u;   // MLG water bucket (anti fall-death)
inline constexpr std::uint16_t kMeleeChain = 2u;   // critical-chain melee (edges spaced to cooldown)
inline constexpr std::uint16_t kSwimOut    = 3u;   // swim-out (DEGRADED until P1 — client auto-jump)
inline constexpr std::uint16_t kRespawn    = 4u;   // ABI v5: DEATH screen → mc.player.respawn() (F_MENU pulse)
} // namespace script_id

// P0 item ids the scripts key on (verified first-hand vs item_table_26.1.2.json).
namespace item_id {
inline constexpr std::uint16_t kWaterBucket = 1369u;
inline constexpr std::uint16_t kEmptyBucket = 184u;
} // namespace item_id

// Thresholds (documented; the descent guard mirrors footing_th::kDropDepth intent).
inline constexpr float kMlgArmFall   = 3.0f;   // fall_distance to ARM the MLG (a real fall, not a hop)
inline constexpr float kMlgRange     = 3.0f;   // ground within this many blocks (down-ray) → place water
inline constexpr float kSafeDrop     = 3.0f;   // >3 accumulated blocks of descent = potential damage
inline constexpr float kGroundEps    = 0.02f;  // |delta-y| below this = "not moving vertically"
inline constexpr std::uint16_t kGroundTicks = 3u;  // sustained ticks for the delta-y OnGroundInferred fallback

// Build the P0 catalog cold (MLG / melee / swim-out).
void build_p0_catalog(MotionCatalog& cat) noexcept;

// Append the codegen'd JSON routines (brain/data/routines/*.routine.json — ids >= 100, hand-written
// keep 1-4). Defined in routine_catalog.gen.cpp, emitted by tools/routine_codegen.py at build time;
// each routine passes validate_routine.py before emission. Does NOT reset cat.n — call after
// build_p0_catalog. Stops appending (no overflow) if the fixed table fills.
void build_routine_catalog(MotionCatalog& cat) noexcept;

// ── RUNTIME ROUTINE LOADER (ROUTINE_LIBRARY_MASTER_PLAN §4.7 point 4) ─────────────────────────
// The brain stays JSON-free. tools/routine_compile.py is the ONLY compiler: it validates a routine
// JSON (validate_routine.py — the admission gate) and emits `<name>.routine.bin` = this header +
// the raw MotionScriptDef POD bytes. The loader freads them into the catalog. That is why the POD
// is static_asserted standard-layout + trivially-copyable: the file IS the struct, so no parser
// lands in the executor and a runtime-authored routine costs the brain nothing at tick time.
//
// The .bin is a BUILD ARTIFACT of a specific brain build, NOT a portable format: def_size pins it
// to one MotionScript.hpp layout. A mismatch is REFUSED loudly and never partial-loaded — reading
// a 4464-byte def with moved fields would produce a plausible-looking routine that acts wrong,
// which is the failure mode this whole design exists to make impossible (the SeenMap persistence
// pattern: magic + version + size, refuse rather than reinterpret).
inline constexpr std::uint32_t kRoutineBinMagic   = 0x52544E42u;  // 'BNTR' when the LE u32 hits disk
inline constexpr std::uint32_t kRoutineBinVersion = 1u;
// Hand-written P0 scripts (ids 1-4) are UNTOUCHABLE from disk: they are survival machinery
// (mlg_bucket / melee_chain / swim_out / respawn) and a runtime file must never redefine them.
inline constexpr std::uint16_t kFirstRuntimeRoutineId = 100u;

struct RoutineBinHeader {
    std::uint32_t magic;      // kRoutineBinMagic
    std::uint32_t version;    // kRoutineBinVersion
    std::uint32_t def_size;   // MUST equal sizeof(MotionScriptDef) — the layout-drift tripwire
    std::uint32_t reserved;   // 0
};

// Load ONE `<name>.routine.bin` into the catalog. Refuses (returns false, logs why, changes NOTHING)
// on: unreadable file, short read, bad magic/version, def_size != sizeof(MotionScriptDef), id < 100,
// n_steps 0 or > kMaxScriptSteps, or counts past kMaxGuards/kMaxMilestones. On success: REPLACES the
// existing catalog entry with the same id (that is the hot-reload), else APPENDS (kMaxScripts guard).
// Cold path only — never call from the tick. Caller must ensure no script is ACTIVE (a replace under
// a running def would swap the steps out from under the executor's step index).
bool load_routine_bin(const char* path, MotionCatalog& cat) noexcept;

// Load every `*.routine.bin` in `dir` (non-recursive) via load_routine_bin. Returns how many loaded;
// a refused file is skipped, never fatal. std::filesystem is fine here — this is COLD (startup +
// a ~30 s cadence rescan), not the noexcept tick path. Missing dir => 0, silently (the normal state
// of a brain with no runtime-installed routines).
int scan_routine_bins(const char* dir, MotionCatalog& cat) noexcept;

// Activate a script by id with the requester's lease + params; resets `st`.
// Returns false (and leaves st idle) if the id is unknown or the def is malformed.
bool activate(const MotionCatalog& cat, std::uint16_t id, float urgency_lease,
              float p0, float p1, float p2, MotionScriptState& st) noexcept;

// One executor tick. Evaluates gates on `perc`, applies the active step's owned fields to `out`,
// advances / succeeds / aborts. Zero-alloc, noexcept. `preempt_urgency` = the highest survival
// urgency that wants the wheel this tick; if it > urgency_lease the script is PREEMPTED (survival
// always wins) — it stops driving and does NOT touch `out`. `log` may be nullptr (tests): when
// non-null, prim_s fires on activation's first step and prim_e on end (why = "<gate>@step<N>").
StepResult step(const MotionCatalog& cat, const shm::RawPerception& perc, float preempt_urgency,
                MotionScriptState& st, shm::RawCommand& out, EventLog* log) noexcept;

// Force-abort the active script (preemption from the brain): resets `st`, emits prim_e via `log`
// (why supplied). Does NOT write `out` (the preempting driver already owns it this tick).
void abort_active(MotionScriptState& st, EventLog* log, std::uint64_t tick, const char* why) noexcept;

// PF1 v2: end the active script with an EXPLICIT ok (the NavSolvers hook's verdict translation —
// Arrived => success the gates could not express). Emits prim_e with the honest ok, resets to idle.
void end_active(MotionScriptState& st, bool ok, EventLog* log, std::uint64_t tick, const char* why) noexcept;

// ── S3.3 — SAFE-DESCENT GUARD (transversal; does NOT touch Recovery — D-16, one owner) ────────
// Accumulates PERCEIVED descent (fall_distance while airborne + downward delta-y while grounded/
// digging) and raises a hazard SIGNAL when a controlled descent would exceed kSafeDrop without a
// staircase — while ms:mlg_bucket is NOT covering the fall. It writes ONLY the signal (surfaced to
// the blackboard, consumed by Recovery/task#7 later — this plan coordinates, never duplicates the
// StaircaseDown/ControlledDrop preference). Pure, noexcept, zero-alloc.
struct DescentGuardState {
    float last_y     = 0.0f;
    float accum_drop = 0.0f;   // accumulated downward travel since the last grounded reset
    bool  have_last  = false;
};
struct DescentSignal {
    bool  hazard     = false;  // accum_drop > kSafeDrop (and MLG not active)
    float accum_drop = 0.0f;
};
[[nodiscard]] DescentSignal descent_guard(const shm::RawPerception& perc, bool mlg_active,
                                          DescentGuardState& st) noexcept;

// ── S6 — weapon cooldown table (loaded cold from brain/data/weapon_cooldowns_<ver>.json) ──────
struct WeaponCooldown { std::uint16_t item_id; std::uint16_t gap_ticks; };
inline constexpr std::size_t kMaxWeapons = 48;
struct CooldownTable {
    std::array<WeaponCooldown, kMaxWeapons> rows{};
    std::uint8_t  n = 0u;
    std::uint16_t hand_ticks = 6u;   // bare-hand recommended_gap_ticks (attack_speed 4.0) [V2]
    // The recommended press-edge spacing for a weapon (its full-charge cooldown + 1 margin);
    // returns hand_ticks for an unknown/empty item id.
    [[nodiscard]] std::uint16_t lookup(std::uint16_t item_id) const noexcept;
};
// Parse the JSON table cold (minimal hand parser, no third-party dep). Returns false and leaves
// the defaults (hand only) on a missing/malformed file — an honest silent degrade. `path`
// nullptr / empty → false. NOT on the hot path.
[[nodiscard]] bool load_cooldowns(const char* path, CooldownTable& out) noexcept;

} // namespace motionscript
} // namespace phyriad::voyager
// Made with my soul - Swately <3
