// brain/src/MotionScript.cpp
// MotionScript executor — see MotionScript.hpp for the contract (MOVEMENT_CATALOG P0 / S1).
//
// Zero-alloc steady state (D-2): the tick path (step / descent_guard / gate eval) allocates
// nothing. The catalog builds cold; load_cooldowns malloc's the file buffer ONCE (cold). noexcept
// hot path (D-7). Honesty (D-13): every gate reads ONLY perceived state (RawPerception / vitals).
// ABI v4 ([ABI] §2): jump@9 is now HONORED by the mod (F_JUMP live), and the sneak@29 / sprint@30
// writer bytes are named (F_SNEAK / F_SPRINT) — available for P2 techniques, inert unless a step sets them.
#include "voyager/MotionScript.hpp"
#include "voyager/EventLog.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
// §4.7 runtime routine loader ONLY (cold path: startup + a ~30 s cadence rescan). Nothing in the
// tick path touches these — the executor stays zero-alloc/noexcept (D-2 / D-7).
#include <filesystem>
#include <string>
#include <system_error>

namespace phyriad::voyager {
namespace motionscript {

// ── name helpers ─────────────────────────────────────────────────────────────────────────────
const char* gate_name(GateKind k) noexcept {
    switch (k) {
        case GateKind::None:              return "None";
        case GateKind::TimeoutOnly:       return "TimeoutOnly";
        case GateKind::FallDistAbove:     return "FallDistAbove";
        case GateKind::FallDistBelow:     return "FallDistBelow";
        case GateKind::GroundBelowWithin: return "GroundBelowWithin";
        case GateKind::OnGroundInferred:  return "OnGroundInferred";
        case GateKind::SpeedBelow:        return "SpeedBelow";
        case GateKind::ArrivedWithin:     return "ArrivedWithin";
        case GateKind::InWater:           return "InWater";
        case GateKind::NotInWater:        return "NotInWater";
        case GateKind::YAbove:            return "YAbove";
        case GateKind::YBelow:            return "YBelow";
        case GateKind::AirBelow:          return "AirBelow";
        case GateKind::HealthBelow:       return "HealthBelow";
        case GateKind::FoodAbove:         return "FoodAbove";
        case GateKind::InvHas:            return "InvHas";
        case GateKind::InvLacks:          return "InvLacks";
        case GateKind::HoldingItem:       return "HoldingItem";
        case GateKind::ScreenIs:          return "ScreenIs";
        case GateKind::ScreenNot:         return "ScreenNot";
        case GateKind::ScreenAny:         return "ScreenAny";
        case GateKind::ScreenNone:        return "ScreenNone";
        case GateKind::MilestoneHolds:    return "MilestoneHolds";
        case GateKind::MilestoneLost:     return "MilestoneLost";
    }
    return "?";
}

const char* outcome_name(ScriptOutcome o) noexcept {
    switch (o) {
        case ScriptOutcome::Idle:      return "idle";
        case ScriptOutcome::Running:   return "running";
        case ScriptOutcome::Succeeded: return "success";
        case ScriptOutcome::Aborted:   return "aborted";
        case ScriptOutcome::Preempted: return "preempted";
    }
    return "?";
}

// ── catalog lookup ───────────────────────────────────────────────────────────────────────────
const MotionScriptDef* MotionCatalog::find(std::uint16_t id) const noexcept {
    for (std::uint8_t i = 0; i < n; ++i)
        if (defs[static_cast<std::size_t>(i)].id == id) return &defs[static_cast<std::size_t>(i)];
    return nullptr;
}

const MotionScriptDef* MotionCatalog::find_by_name(const char* name) const noexcept {
    if (!name || !name[0]) return nullptr;
    for (std::uint8_t i = 0; i < n; ++i)
        if (std::strcmp(defs[static_cast<std::size_t>(i)].name, name) == 0)
            return &defs[static_cast<std::size_t>(i)];
    return nullptr;
}

// ── honest-perception readers ────────────────────────────────────────────────────────────────
namespace {

// The centre vision ray (straight along the look direction). With pitch=+90 it points straight
// DOWN, so its dist == blocks to the ground below (finite when < kRayMax). Verified first-hand:
// RawPerception.vision is a kVisCols×kVisRows LoS fan around (yaw,pitch), row/col centre = ahead
// (ShmChannels.hpp:203-216). Honest ground-distance ONLY while looking down.
constexpr int kCentreRay = (shm::RawPerception::kVisRows / 2) * shm::RawPerception::kVisCols
                         + (shm::RawPerception::kVisCols / 2);

[[nodiscard]] std::uint32_t inv_count_of(const shm::RawPerception& p, std::uint16_t item) noexcept {
    std::uint32_t total = 0u;
    const int n = (p.inv_count < shm::RawPerception::kMaxInv) ? p.inv_count
                                                              : shm::RawPerception::kMaxInv;
    for (int i = 0; i < n; ++i)
        if (p.inv[i].item_id == item) total += p.inv[i].count;
    return total;
}

[[nodiscard]] std::uint16_t held_item_of(const shm::RawPerception& p) noexcept {
    return p.gear[0].item_id;   // gear[0] = mainhand (own HUD, no discern gate)
}

[[nodiscard]] float horiz_speed(const shm::RawPerception& p) noexcept {
    const float vx = p.vitals.vx, vz = p.vitals.vz;
    return std::sqrt(vx * vx + vz * vz);
}

[[nodiscard]] float ground_ray_dist(const shm::RawPerception& p) noexcept {
    return p.vision[kCentreRay].dist;   // == kRayMax when nothing hit (open)
}

// Resolve a routine param by index (RoutineScript v1 parameterized routines): 0→p0, 1→p1, 2→p2, else 0.
[[nodiscard]] float param_at(const MotionScriptState& st, std::int8_t idx) noexcept {
    switch (idx) { case 0: return st.p0; case 1: return st.p1; case 2: return st.p2; default: return 0.0f; }
}

// Evaluate a gate against perception + the live executor state (for delta/inference gates + the
// target captured at arm, used by ArrivedWithin). Returns true = the predicate holds. `a`/`item` are
// param-resolved first (a_param/item_param >= 0 → read from p0/p1/p2), else the literal (parameterized routines).
[[nodiscard]] bool gate_holds(const GateSpec& g, const shm::RawPerception& p,
                              const MotionScriptState& st,
                              [[maybe_unused]] const MotionStep& step) noexcept {   // `step` reserved (PosWithin retired; ArrivedWithin reads st)
    const float        a_eff    = (g.a_param    >= 0) ? param_at(st, g.a_param) : g.a;
    const std::uint16_t item_eff = (g.item_param >= 0)
                                 ? static_cast<std::uint16_t>(param_at(st, g.item_param)) : g.item;
    switch (g.kind) {
        case GateKind::None:          return false;   // "no gate" never fires on its own
        case GateKind::TimeoutOnly:   return false;   // handled by the timeout path, not here
        case GateKind::FallDistAbove: return p.vitals.fall_distance >  a_eff;
        case GateKind::FallDistBelow: return p.vitals.fall_distance <  a_eff;
        case GateKind::GroundBelowWithin: {
            const float d = ground_ray_dist(p);
            return (d < shm::RawPerception::kRayMax) && (d <= a_eff);
        }
        case GateKind::OnGroundInferred:
            // First-hand correction to [ABI]: RawPerception DOES carry on_ground (ShmChannels.hpp:173),
            // so use it directly; keep the delta-y inference (MASTER_PLAN §1.1) as the fallback. Does
            // NOT count in_water (a swimmer is not "on ground" — swim_out needs NotInWater instead).
            return (p.on_ground != 0u) || (st.ground_ticks >= kGroundTicks);
        case GateKind::SpeedBelow:  return horiz_speed(p) < a_eff;
        case GateKind::ArrivedWithin: {
            // Honest arrival: distance to the target CAPTURED ONCE at step arm (st.move_tx/tz), NOT a
            // re-based offset. Until the step arms + captures (capture_move), there is no target → not arrived.
            if (!st.move_captured) return false;
            const float dx = p.px - st.move_tx;
            const float dz = p.pz - st.move_tz;
            return std::sqrt(dx * dx + dz * dz) <= a_eff;
        }
        case GateKind::InWater:     return p.in_water != 0u;
        case GateKind::NotInWater:  return p.in_water == 0u;
        case GateKind::YAbove:      return p.py > a_eff;
        case GateKind::YBelow:      return p.py < a_eff;
        case GateKind::AirBelow:    return p.vitals.air < static_cast<std::int32_t>(a_eff);
        case GateKind::HealthBelow: return p.health < a_eff;
        case GateKind::FoodAbove:   return static_cast<float>(p.food) > a_eff;
        case GateKind::InvHas:      return inv_count_of(p, item_eff) >= static_cast<std::uint32_t>(a_eff);
        case GateKind::InvLacks:    return inv_count_of(p, item_eff) <  static_cast<std::uint32_t>(a_eff);
        case GateKind::HoldingItem: return held_item_of(p) == item_eff;
        // Screen gates: read the agent's OWN open screen. item_eff carries the screen kind (item_param is
        // never set for screen gates → item_eff == the literal g.item).
        case GateKind::ScreenIs:    return p.open_screen == static_cast<std::uint8_t>(item_eff);
        case GateKind::ScreenNot:   return p.open_screen != static_cast<std::uint8_t>(item_eff);
        case GateKind::ScreenAny:   return p.open_screen != shm::screen::NONE;
        case GateKind::ScreenNone:  return p.open_screen == shm::screen::NONE;
        // Milestone bits are pre-computed once per tick in step() (item_eff = the milestone index).
        case GateKind::MilestoneHolds: return (item_eff < kMaxMilestones) && st.ms_holds_now[item_eff];
        case GateKind::MilestoneLost:  return (item_eff < kMaxMilestones) && st.ms_lost[item_eff];
    }
    return false;
}

// Drive the step's owned fields into `out`. Returns true if any field was written (owns the wheel
// this tick). `pulse_now` is set when a de-duped attack pulse fired this tick.
bool apply_fields(const MotionStep& s, const shm::RawPerception& p, MotionScriptState& st,
                  shm::RawCommand& out, bool& pulse_now) noexcept {
    pulse_now = false;
    const std::uint16_t m = s.field_mask;
    if (m == 0u) return false;
    if (m & F_YAW)   out.yaw   = s.yaw;
    if (m & F_PITCH) out.pitch = s.pitch;
    if (m & F_MOVE) {
        out.has_move = s.has_move;
        if (s.capture_move && st.move_captured) {
            out.move_x = st.move_tx;      // walk toward the FIXED target snapshotted at arm (ArrivedWithin)
            out.move_z = st.move_tz;
        } else {
            const float mdx = (s.move_x_param >= 0) ? param_at(st, s.move_x_param) : s.move_x;
            const float mdz = (s.move_z_param >= 0) ? param_at(st, s.move_z_param) : s.move_z;
            out.move_x = p.px + mdx; // RELATIVE offset re-based each tick (kite/push — the default)
            out.move_z = p.pz + mdz;
        }
    }
    if (m & F_HOLD) {
        out.hold_item = (s.hold_item_param >= 0) ? static_cast<std::uint16_t>(param_at(st, s.hold_item_param)) : s.hold_item;
        out.hold_slot = s.hold_slot_bits;
    }
    if (m & F_JUMP)   out.jump   = s.jump;    // HONORED since ABI v4 (jump@9 applied by the mod)
    if (m & F_SNEAK)  out.sneak  = s.sneak;   // ABI v4 @29 (hold sneak); inert unless a step sets F_SNEAK
    if (m & F_SPRINT) out.sprint = s.sprint;  // ABI v4 @30 (sprint mode); inert unless a step sets F_SPRINT
    if (m & F_INSPECT) out.inspect = s.inspect; // FR-6 hi-res capture flag, HELD while the step is armed
    // ── de-duped PULSE decision (the PLACE pattern), shared by whichever action field the step
    //    pulses. Gap = the weapon cooldown (st.p0) when set, else the channel-wall minimum of 2
    //    brain ticks ([ABI] §3 / MASTER_PLAN §1.4b: >=2 ticks between pulse emissions). ──
    bool fire = false;
    if (s.pulse != 0u) {   // 1 = PULSE (repeated), 2 = ONCE (first edge only)
        std::uint32_t gap = 2u;
        // The p0-as-weapon-cooldown override is an ATTACK-pulse convention (swing spacing).
        // A use-pulse routine whose param 0 is anything else must NOT inherit it: pillar_up's
        // p0 is the BLOCK ID (447) -> gap 447 ticks = one place attempt per 22 s (found live,
        // obstacle course 1). F_USE pulses always space at the 2-tick channel minimum.
        if ((m & F_ATTACK) && st.p0 >= 2.0f) gap = static_cast<std::uint32_t>(std::lround(st.p0));
        if (gap < 2u) gap = 2u;
        const bool first  = !st.have_pulsed;
        const bool spaced = (st.brain_tick - st.last_pulse_tick) >= gap;
        if (first || (s.pulse == 1u && spaced)) {   // ONCE fires only on `first`; PULSE also re-fires every gap
            fire = true;
            st.last_pulse_tick = st.brain_tick;
            st.have_pulsed     = true;
            if (st.swing_count < 0xFFu) ++st.swing_count;
            pulse_now          = true;
        }
    }
    if (m & F_USE)    out.use    = s.pulse ? (fire ? s.use    : 0u) : s.use;      // pulsed place / interact
    if (m & F_ATTACK) out.attack = s.pulse ? (fire ? s.attack : 0u) : s.attack;   // spaced press-edge
    if (m & F_MENU) {
        // ABI v5 menu verb (MENU_PRIMITIVE_MASTER_PLAN) — a single discrete click. Emit menu_op ONLY on
        // the pulse edge (NONE otherwise) so the mod fires exactly once per seq-bump; slot/button/click/arg
        // ride along for CLICK. A step that sets F_MENU without pulse leaves fire=false → menu_op=NONE
        // every tick (harmless no-op) — F_MENU is ALWAYS pulsed by contract.
        out.menu_op     = fire ? s.menu_op : shm::menu_op::NONE;
        out.menu_slot   = static_cast<std::uint8_t>(s.menu_slot + st.repeat_iter * s.slot_stride);   // multi-slot sweep
        out.menu_button = s.menu_button;
        out.menu_click  = s.menu_click;
        out.menu_arg    = (s.menu_arg_param >= 0)                                   // MOVE_ITEM $item binding
                        ? static_cast<std::uint16_t>(param_at(st, s.menu_arg_param)) : s.menu_arg;
    }
    if (m & F_BYRESULT) {   // by-result actuation — written ONLY on the pulse edge (mod de-dupes by seq), 0 otherwise
        const std::uint16_t craft  = (s.craft_item_param  >= 0) ? static_cast<std::uint16_t>(param_at(st, s.craft_item_param))  : s.craft_item;
        const std::uint16_t smelt  = (s.smelt_item_param  >= 0) ? static_cast<std::uint16_t>(param_at(st, s.smelt_item_param))  : s.smelt_item;
        const std::uint16_t curate = (s.curate_item_param >= 0) ? static_cast<std::uint16_t>(param_at(st, s.curate_item_param)) : s.curate_item;
        const std::uint16_t drop   = (s.drop_item_param   >= 0) ? static_cast<std::uint16_t>(param_at(st, s.drop_item_param))   : s.drop_item;
        out.craft_item  = fire ? craft  : 0u;
        out.smelt_item  = fire ? smelt  : 0u;
        out.curate_item = fire ? curate : 0u;
        out.drop_item   = fire ? drop   : 0u;
    }
    return true;
}

// Emit prim_e telemetry (why = "<tag>@step<N>"), then reset the state to idle.
void end_script(MotionScriptState& st, const char* prim, bool ok, const char* tag,
                std::uint8_t at_step, EventLog* log, std::uint64_t tick) noexcept {
    if (log) {
        char why[48];
        std::snprintf(why, sizeof(why), "%s@step%u", tag ? tag : "end",
                      static_cast<unsigned>(at_step));
        log->prim_end(tick, prim, ok, why);
    }
    st.active_id = 0u;
    st.step = 0u;
    st.entered = false;
}

// RoutineScript v1 routing after a step ENDS (success or fail). Advances / jumps / ends the script and
// fills `res`. Returns true when the script ENDED (Succeeded/Aborted); false when it jumped to another
// step (Running). A BACKWARD goto (target <= source) spends a per-activation budget → deadlock-abort at 0.
bool route_step(MotionScriptState& st, const MotionScriptDef* def, bool is_success,
                const char* prim, EventLog* log, std::uint64_t tick, StepResult& res) noexcept {
    const MotionStep& cur = def->steps[st.step];
    const std::uint8_t verb   = is_success ? cur.on_success : cur.on_fail;
    const std::uint8_t target = is_success ? cur.on_succ_to : cur.on_fail_to;
    const std::uint8_t src    = st.step;
    res.end_step = src;

    // Fail side: anything that is not a recovery-goto is an honest Abort (on_fail ∈ {ABORT, GOTO}).
    if (!is_success && verb != routing::GOTO) {
        end_script(st, prim, false, "abort", src, log, tick);
        res.outcome = ScriptOutcome::Aborted; return true;
    }
    switch (verb) {
        case routing::DONE:                                    // success → whole script Succeeded
            end_script(st, prim, true, "done", src, log, tick);
            res.outcome = ScriptOutcome::Succeeded; return true;
        case routing::FAIL:                                    // success-then-fail (cleanup-then-Abort idiom)
            end_script(st, prim, false, "fail", src, log, tick);
            res.outcome = ScriptOutcome::Aborted; return true;
        case routing::GOTO: {
            if (target >= def->n_steps) {                      // malformed (the loader/validator prevents this)
                end_script(st, prim, false, "goto-oob", src, log, tick);
                res.outcome = ScriptOutcome::Aborted; return true;
            }
            if (target <= src) {                               // BACKWARD → spend a per-activation budget
                std::uint8_t& budget = is_success ? st.succ_budget_left[src] : st.fail_budget_left[src];
                if (budget == 0u) {
                    end_script(st, prim, false, "deadlock", src, log, tick);
                    res.outcome = ScriptOutcome::Aborted; return true;
                }
                --budget;
            }
            st.step = target;                                  // jump; reset the step-local state
            st.entered = false; st.enter_wait = 0u; st.ticks_in_step = 0u; st.move_captured = false; st.repeat_iter = 0u;
            res.outcome = ScriptOutcome::Running; return false;
        }
        case routing::NEXT:
        default:                                               // success NEXT: advance; past the last = Succeeded
            ++st.step;
            st.entered = false; st.enter_wait = 0u; st.ticks_in_step = 0u; st.move_captured = false; st.repeat_iter = 0u;
            if (st.step >= def->n_steps) {
                end_script(st, prim, true, "success", src, log, tick);
                res.outcome = ScriptOutcome::Succeeded; return true;
            }
            res.outcome = ScriptOutcome::Running; return false;
    }
}

} // namespace

// ── activation ───────────────────────────────────────────────────────────────────────────────
bool activate(const MotionCatalog& cat, std::uint16_t id, float urgency_lease,
              float p0, float p1, float p2, MotionScriptState& st) noexcept {
    const MotionScriptDef* def = cat.find(id);
    if (!def || def->n_steps == 0u || def->n_steps > kMaxScriptSteps) return false;
    st = MotionScriptState{};                 // reset ALL cross-tick state
    st.active_id     = id;
    st.step          = 0u;
    st.urgency_lease = urgency_lease;
    st.p0 = p0; st.p1 = p1; st.p2 = p2;
    for (std::uint8_t i = 0u; i < def->n_steps; ++i) {   // per-activation goto budgets, never reset mid-run
        st.succ_budget_left[i] = def->steps[i].succ_budget;
        st.fail_budget_left[i] = def->steps[i].fail_budget;
    }
    for (std::uint8_t g = 0u; g < def->n_guards; ++g)    // per-activation guard GOTO budgets
        st.guard_budget_left[g] = def->guards[g].budget;
    return true;
}

// ── the executor tick ────────────────────────────────────────────────────────────────────────
StepResult step(const MotionCatalog& cat, const shm::RawPerception& perc, float preempt_urgency,
                MotionScriptState& st, shm::RawCommand& out, EventLog* log) noexcept {
    StepResult res{};
    if (st.active_id == 0u) { res.outcome = ScriptOutcome::Idle; return res; }

    const MotionScriptDef* def = cat.find(st.active_id);
    if (!def || st.step >= def->n_steps) {          // corrupt state → honest abort, no drive
        st.active_id = 0u; st.entered = false;
        res.outcome = ScriptOutcome::Aborted; return res;
    }

    ++st.brain_tick;
    const std::uint64_t tick = perc.game_tick;

    // prim_s on the first executor tick after activation.
    char prim[32];
    std::snprintf(prim, sizeof(prim), "ms:%s", def->name);
    if (st.brain_tick == 1u && log) log->prim_start(tick, prim, st.active_id);

    // ── PREEMPTION: the survival veto ALWAYS wins (MASTER_PLAN §1.3). Do NOT touch `out` —
    //    the preempting driver already owns the wheel this tick.
    if (preempt_urgency > st.urgency_lease) {
        end_script(st, prim, /*ok=*/false, "preempt", st.step, log, tick);
        res.outcome = ScriptOutcome::Preempted;
        return res;
    }

    // ── vertical-motion inference (for OnGroundInferred fallback) ──
    const float dy = perc.py - st.last_y;
    if (st.brain_tick > 1u) {
        if (std::fabs(dy) < kGroundEps) { if (st.ground_ticks < 0xFFFFu) ++st.ground_ticks; }
        else                            { st.ground_ticks = 0u; }
    }
    st.last_y = perc.py;

    const MotionStep& cur = def->steps[st.step];

    // ── MILESTONES (RoutineScript v1): audit each perception bit ONCE per tick, before guards + step gates
    //    (so a guard can watch MilestoneLost). Latch was_held on first hold; lost = was_held AND !holds_now.
    for (std::uint8_t mi = 0u; mi < def->n_milestones; ++mi) {
        const bool h = (def->milestones[mi].holds_when.kind != GateKind::None)
                     && gate_holds(def->milestones[mi].holds_when, perc, st, cur);
        st.ms_holds_now[mi] = h;
        if (h) st.ms_was_held[mi] = true;
        st.ms_lost[mi] = st.ms_was_held[mi] && !h;
    }

    // ── ROUTINE-LEVEL GUARDS (RoutineScript v1): evaluated EVERY tick, in order, BEFORE this step's gates,
    //    under the same lease. A held guard preempts the step: ABORT the whole script, or GOTO a recovery
    //    step (spends a per-activation budget → deadlock-abort at 0). Does NOT drive `out` on the fire tick.
    for (std::uint8_t gi = 0u; gi < def->n_guards; ++gi) {
        const Guard& gu = def->guards[gi];
        if (gu.when.kind == GateKind::None || !gate_holds(gu.when, perc, st, cur)) continue;
        if (gu.do_goto == 0u) {                                 // ABORT
            end_script(st, prim, false, "guard", st.step, log, tick);
            res.outcome = ScriptOutcome::Aborted; res.end_step = st.step; return res;
        }
        if (gu.do_to >= def->n_steps || st.guard_budget_left[gi] == 0u) {   // OOB target / budget exhausted
            end_script(st, prim, false, (st.guard_budget_left[gi] == 0u) ? "guard-deadlock" : "guard-oob",
                       st.step, log, tick);
            res.outcome = ScriptOutcome::Aborted; res.end_step = st.step; return res;
        }
        --st.guard_budget_left[gi];                             // GOTO recovery
        st.step = gu.do_to;
        st.entered = false; st.enter_wait = 0u; st.ticks_in_step = 0u; st.move_captured = false; st.repeat_iter = 0u;
        res.outcome = ScriptOutcome::Running; return res;
    }

    // ── ARM: wait (bounded) for the enter gate; drive PREP fields meanwhile ──
    if (!st.entered) {
        // satisfied_when: if the step's goal ALREADY holds when reached, SKIP it as done (checked idempotence —
        // the honest resume mechanism; not an assumed no-op). Routes via on_success like a normal success.
        if (cur.satisfied_when.kind != GateKind::None && gate_holds(cur.satisfied_when, perc, st, cur)) {
            route_step(st, def, /*is_success=*/true, prim, log, tick, res);
            return res;
        }
        if (gate_holds(cur.abort, perc, st, cur)) {   // honest abort even during the wait → on_fail routing
            res.end_gate = cur.abort.kind;
            route_step(st, def, /*is_success=*/false, prim, log, tick, res);
            return res;
        }
        const bool enter_ok = (cur.enter.kind == GateKind::None) || gate_holds(cur.enter, perc, st, cur);
        if (enter_ok) {
            st.entered = true; st.ticks_in_step = 0u; st.ref_y = perc.py;
            if ((cur.field_mask & F_MOVE) && cur.capture_move) {   // snapshot the target ONCE at arm
                const float mdx = (cur.move_x_param >= 0) ? param_at(st, cur.move_x_param) : cur.move_x;
                const float mdz = (cur.move_z_param >= 0) ? param_at(st, cur.move_z_param) : cur.move_z;
                if (cur.capture_move == 2u) {           // mode 2: values ARE the absolute world target (goto)
                    st.move_tx = mdx;           st.move_tz = mdz;
                } else {                                // mode 1: relative offset captured against arm position
                    st.move_tx = perc.px + mdx; st.move_tz = perc.pz + mdz;
                }
                st.move_captured = true;
            }
        } else {
            if (++st.enter_wait >= cur.max_ticks) {    // enter never fired within the step budget → on_fail routing
                route_step(st, def, /*is_success=*/false, prim, log, tick, res);
                return res;
            }
            bool pn = false;
            res.wrote_command = apply_fields(cur, perc, st, out, pn);
            res.bumped_seq = res.wrote_command; res.emitted_pulse = pn;
            res.outcome = ScriptOutcome::Running;
            return res;
        }
    }

    // ── ARMED: drive this tick's command, then evaluate end conditions ──
    ++st.ticks_in_step;
    bool pn = false;
    res.wrote_command = apply_fields(cur, perc, st, out, pn);
    res.bumped_seq = res.wrote_command; res.emitted_pulse = pn;

    // Honest abort has priority over success → on_fail routing (ABORT default, or a recovery goto).
    if (gate_holds(cur.abort, perc, st, cur)) {
        res.end_gate = cur.abort.kind;
        route_step(st, def, /*is_success=*/false, prim, log, tick, res);
        return res;
    }

    const bool success_now = gate_holds(cur.success, perc, st, cur);
    const bool timed_out   = st.ticks_in_step >= cur.max_ticks;
    if (success_now || (timed_out && cur.success.kind == GateKind::TimeoutOnly)) {
        // repeat: re-arm the SAME step up to repeat_max iterations, unless repeat_until says done early
        // (e.g. inv_lacks = nothing left to deposit). Each iteration slot_stride-shifts the menu slot.
        if (cur.repeat_max > 0u) {
            const std::uint8_t reps = (cur.repeat_count > 0u && cur.repeat_count <= cur.repeat_max)
                                    ? cur.repeat_count : cur.repeat_max;
            const bool until_hit = (cur.repeat_until.kind != GateKind::None)
                                 && gate_holds(cur.repeat_until, perc, st, cur);
            if (!until_hit && static_cast<std::uint8_t>(st.repeat_iter + 1u) < reps) {
                ++st.repeat_iter;                    // next iteration re-arms the same step next tick
                st.entered = false; st.enter_wait = 0u; st.ticks_in_step = 0u; st.move_captured = false;
                res.outcome = ScriptOutcome::Running; res.end_step = st.step;
                return res;
            }
        }
        res.end_gate = cur.success.kind;            // iterations done → on_success routing (NEXT/DONE/FAIL/GOTO)
        route_step(st, def, /*is_success=*/true, prim, log, tick, res);
        return res;
    }
    if (timed_out) {                                 // mandatory timeout with no success → on_fail routing
        route_step(st, def, /*is_success=*/false, prim, log, tick, res);
        return res;
    }

    res.outcome = ScriptOutcome::Running;
    return res;
}

void abort_active(MotionScriptState& st, EventLog* log, std::uint64_t tick, const char* why) noexcept {
    if (st.active_id == 0u) return;
    if (log) log->prim_end(tick, "ms:active", false, why ? why : "abort");
    st.active_id = 0u; st.step = 0u; st.entered = false;
}

void end_active(MotionScriptState& st, bool ok, EventLog* log, std::uint64_t tick, const char* why) noexcept {
    // PF1 v2 (NavSolvers hook): a SOLVER's verdict ends the script with the HONEST ok — Arrived is
    // a success the step's gates could not express (no sky/dig-arrival gate exists), so the brain
    // translates SolveStatus here instead of letting timeout_only report a vacuous outcome.
    if (st.active_id == 0u) return;
    if (log) log->prim_end(tick, "ms:active", ok, why ? why : (ok ? "solver-done" : "solver-fail"));
    st.active_id = 0u; st.step = 0u; st.entered = false;
}

// ── S3.3 safe-descent guard ──────────────────────────────────────────────────────────────────
DescentSignal descent_guard(const shm::RawPerception& perc, bool mlg_active,
                            DescentGuardState& st) noexcept {
    DescentSignal sig{};
    const float y = perc.py;
    if (!st.have_last) { st.last_y = y; st.have_last = true; st.accum_drop = 0.0f;
                         sig.accum_drop = 0.0f; return sig; }
    const float dy = y - st.last_y;
    if (perc.on_ground != 0u || dy > kGroundEps) {
        st.accum_drop = 0.0f;                       // landed / rose → a controlled step reset the descent
    } else if (dy < -kGroundEps) {
        st.accum_drop += -dy;                       // still descending with no floor → accumulate
    }
    st.last_y = y;
    sig.accum_drop = st.accum_drop;
    sig.hazard = (!mlg_active) && (st.accum_drop > kSafeDrop);
    return sig;
}

// ── cooldown table ───────────────────────────────────────────────────────────────────────────
std::uint16_t CooldownTable::lookup(std::uint16_t item_id) const noexcept {
    if (item_id != 0u)
        for (std::uint8_t i = 0; i < n; ++i)
            if (rows[static_cast<std::size_t>(i)].item_id == item_id)
                return rows[static_cast<std::size_t>(i)].gap_ticks;
    return hand_ticks;
}

namespace {
// Read the integer that follows `key` (the first ':' after it) starting at/after `from`. Returns
// the value + advances `*after` past the number; returns false when the key is not found.
[[nodiscard]] bool read_int_after(const char* from, const char* key, long& val,
                                  const char** after) noexcept {
    const char* k = std::strstr(from, key);
    if (!k) return false;
    const char* c = std::strchr(k, ':');
    if (!c) return false;
    char* end = nullptr;
    val = std::strtol(c + 1, &end, 10);
    *after = end ? end : (c + 1);
    return true;
}
} // namespace

bool load_cooldowns(const char* path, CooldownTable& out) noexcept {
    out.n = 0u;
    if (!path || !*path) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    std::fseek(f, 0, SEEK_END);
    long sz = std::ftell(f);
    std::fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > (1 << 20)) { std::fclose(f); return false; }
    char* buf = static_cast<char*>(std::malloc(static_cast<std::size_t>(sz) + 1u));  // ONE cold alloc
    if (!buf) { std::fclose(f); return false; }
    const std::size_t rd = std::fread(buf, 1u, static_cast<std::size_t>(sz), f);
    std::fclose(f);
    buf[rd] = '\0';

    // Scan for successive ("item_id" -> value) then ("recommended_gap_ticks" -> value) pairs. The
    // file emits item_id BEFORE recommended_gap_ticks in every object (verified). id 0 = hand.
    const char* p = buf;
    long pending_id = -1;
    for (;;) {
        const char* a = std::strstr(p, "\"item_id\"");
        const char* b = std::strstr(p, "\"recommended_gap_ticks\"");
        if (!a && !b) break;
        const bool take_id = (a && (!b || a < b));
        long v = 0; const char* after = nullptr;
        if (take_id) {
            if (!read_int_after(a, "\"item_id\"", v, &after)) break;
            pending_id = v; p = after;
        } else {
            if (!read_int_after(b, "\"recommended_gap_ticks\"", v, &after)) break;
            if (pending_id == 0) {
                out.hand_ticks = static_cast<std::uint16_t>(v);
            } else if (pending_id > 0 && out.n < kMaxWeapons) {
                out.rows[out.n].item_id   = static_cast<std::uint16_t>(pending_id);
                out.rows[out.n].gap_ticks = static_cast<std::uint16_t>(v);
                ++out.n;
            }
            pending_id = -1; p = after;
        }
    }
    std::free(buf);
    return out.n > 0u;
}

// ── P0 catalog ───────────────────────────────────────────────────────────────────────────────
namespace {
void set_name(MotionScriptDef& d, const char* nm) noexcept {
    std::snprintf(d.name, sizeof(d.name), "%s", nm);
}
} // namespace

void build_p0_catalog(MotionCatalog& cat) noexcept {
    cat.n = 0u;

    // ── ms:mlg_bucket ── anti fall-death. HONEST abort if no water bucket in inventory.
    {
        MotionScriptDef& d = cat.defs[cat.n];
        d = MotionScriptDef{};
        d.id = script_id::kMlgBucket; set_name(d, "mlg_bucket"); d.n_steps = 3u;

        // step0 — PREP+FALL: hold the water bucket, look straight down; ride the fall until the
        // down-ray shows ground in range. Abort immediately if there is no water bucket.
        MotionStep& s0 = d.steps[0];
        s0.max_ticks  = 200u;
        s0.field_mask = F_HOLD | F_PITCH;
        s0.pitch      = 90.0f;                 // straight down (the down-ray = ground distance)
        s0.hold_item  = item_id::kWaterBucket;
        s0.hold_slot_bits = 0x10u;             // equip-by-id — without it the mod never swaps the bucket in
        s0.enter      = { GateKind::None, 0, 0, 0 };
        s0.success    = { GateKind::GroundBelowWithin, kMlgRange, 0, 0 };
        s0.abort      = { GateKind::InvLacks, 1.0f, 0, item_id::kWaterBucket };  // no bucket → honest abort

        // step1 — PLACE: ONE de-duped `use` pulse (the "UN click de use antes del impacto",
        // MASTER_PLAN P0.2) that places the water below, + keep the bucket + look down. max_ticks=2
        // so exactly ONE use pulse fires (arming tick), then TimeoutOnly advances — the single-place
        // contract the S2 gate asserts. Robustness note: a single de-duped use is one place; the
        // >=2-tick channel guarantee (§1.4b) is what protects its delivery (proven in the harness).
        MotionStep& s1 = d.steps[1];
        s1.max_ticks  = 2u;
        s1.field_mask = F_USE | F_HOLD | F_PITCH;
        s1.use        = 1u;
        s1.pulse      = 1u;                    // ONE de-duped use pulse (not a hold) → exactly one place
        s1.pitch      = 90.0f;
        s1.hold_item  = item_id::kWaterBucket;
        s1.hold_slot_bits = 0x10u;
        s1.enter      = { GateKind::None, 0, 0, 0 };
        s1.success    = { GateKind::TimeoutOnly, 0, 0, 0 };
        s1.abort      = { GateKind::None, 0, 0, 0 };

        // step2 — SETTLE + RECOLLECT: wait to land (enter=OnGroundInferred, holding the now-empty
        // bucket + looking down), then ONE `use` pulse to pick the water back up. TimeoutOnly success
        // — the MLG (surviving the fall) already succeeded; recollection is best-effort in the window.
        MotionStep& s2 = d.steps[2];
        s2.max_ticks  = 15u;
        s2.field_mask = F_USE | F_HOLD | F_PITCH;
        s2.use        = 1u;
        s2.pulse      = 1u;                    // ONE de-duped use pulse to recollect
        s2.pitch      = 90.0f;
        s2.hold_item  = item_id::kEmptyBucket;
        s2.hold_slot_bits = 0x10u;
        s2.enter      = { GateKind::OnGroundInferred, 0, 0, 0 };
        s2.success    = { GateKind::TimeoutOnly, 0, 0, 0 };
        s2.abort      = { GateKind::None, 0, 0, 0 };
        ++cat.n;
    }

    // ── ms:melee_chain ── press-edges spaced to the weapon cooldown (p0 = gap ticks). Kites while
    // not swinging (relative move_z backward). HONEST abort if health drops critical (disengage).
    {
        MotionScriptDef& d = cat.defs[cat.n];
        d = MotionScriptDef{};
        d.id = script_id::kMeleeChain; set_name(d, "melee_chain"); d.n_steps = 1u;
        d.p0 = 14.0f;   // DEFAULT gap (sword full-charge+1); the requester overrides with the held weapon

        MotionStep& s0 = d.steps[0];
        s0.max_ticks  = 100u;                  // a bounded fight window (the requester re-arms per enemy)
        s0.field_mask = F_ATTACK | F_MOVE;
        s0.attack     = 1u;
        s0.pulse      = 1u;                    // attack is a spaced press-edge (gap = st.p0)
        s0.has_move   = 1u;
        s0.move_z     = -1.0f;                 // kite: relative backstep (DEGRADED — no enemy bearing here)
        s0.enter      = { GateKind::None, 0, 0, 0 };
        s0.success    = { GateKind::TimeoutOnly, 0, 0, 0 };   // window elapsed = chain complete
        s0.abort      = { GateKind::HealthBelow, 6.0f, 0, 0 }; // health < 6 → disengage (honest)
        ++cat.n;
    }

    // ── ms:swim_out (DEGRADED until P1) ── head toward land + trust the CLIENT auto-jump in water
    // ([ABI] §2: the auto-jump is not the brain's; in P1 a commanded jump=1 makes this real). Marked
    // degraded; success = out of the water and settled.
    {
        MotionScriptDef& d = cat.defs[cat.n];
        d = MotionScriptDef{};
        d.id = script_id::kSwimOut; set_name(d, "swim_out"); d.n_steps = 1u;

        MotionStep& s0 = d.steps[0];
        s0.max_ticks  = 200u;
        s0.field_mask = F_MOVE;
        s0.has_move   = 1u;
        s0.move_z     = 4.0f;                  // push forward toward land (requester aims yaw; DEGRADED)
        s0.enter      = { GateKind::InWater, 0, 0, 0 };
        // DEVIATION from STRATEGIES §S3.4 (documented): success = NotInWater, not OnGroundInferred.
        // On a calm water surface the vertical bob stops (|delta-y|<eps) so OnGroundInferred would
        // FALSE-succeed while still swimming; NotInWater is the honest "climbed out of the water"
        // signal for a DEGRADED swim-out. P1 (commanded jump=1) makes the ascent real.
        s0.success    = { GateKind::NotInWater, 0, 0, 0 };
        s0.abort      = { GateKind::HealthBelow, 4.0f, 0, 0 };
        ++cat.n;
    }

    // ── ms:respawn (ABI v5, MENU_PRIMITIVE_MASTER_PLAN P1) ── the DEATH screen swallows all movement
    // input, so a dead agent is not a navigation problem; it has exactly one meaningful act. ONE F_MENU
    // pulse → mc.player.respawn() (what the DeathScreen "Respawn" button calls). Success = the screen is
    // gone (respawned); on timeout it Aborts and the brain's dead-gate re-requests it → self-healing retry.
    {
        MotionScriptDef& d = cat.defs[cat.n];
        d = MotionScriptDef{};
        d.id = script_id::kRespawn; set_name(d, "respawn"); d.n_steps = 1u;

        MotionStep& s0 = d.steps[0];
        s0.max_ticks  = 40u;                    // ~2 s; timeout → Aborted → re-requested while still dead
        s0.field_mask = F_MENU;
        s0.menu_op    = shm::menu_op::RESPAWN;   // → mc.player.respawn()
        s0.pulse      = 1u;                     // ONE de-duped respawn edge (menu_op emitted only on the pulse)
        s0.enter      = { GateKind::ScreenIs,   0.0f, 0.0f, shm::screen::DEATH };  // arm only while actually dead
        s0.success    = { GateKind::ScreenNone, 0.0f, 0.0f, 0u };                  // screen gone = respawned
        s0.abort      = { GateKind::None,       0.0f, 0.0f, 0u };                  // timeout is the only other end
        ++cat.n;
    }
}

// ── RUNTIME ROUTINE LOADER (ROUTINE_LIBRARY_MASTER_PLAN §4.7 point 4) ────────────────────────────
// See MotionScript.hpp for the contract. Cold path: fread the POD behind a refuse-loud header.
// Every rejection is LOGGED and total — the loader never partial-loads, never repairs, never
// half-updates the catalog. A routine that is wrong on disk simply does not exist to the brain,
// which is the only failure mode an operator can diagnose from a log line.
bool load_routine_bin(const char* path, MotionCatalog& cat) noexcept {
    if (!path || !*path) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;   // not an error worth shouting about: the file may have just been removed

    RoutineBinHeader h{};
    if (std::fread(&h, 1u, sizeof h, f) != sizeof h) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: shorter than the %u-byte header\n",
                     path, static_cast<unsigned>(sizeof h));
        std::fclose(f);
        return false;
    }
    if (h.magic != kRoutineBinMagic) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: bad magic 0x%08X (expected 0x%08X 'BNTR')\n",
                     path, static_cast<unsigned>(h.magic), static_cast<unsigned>(kRoutineBinMagic));
        std::fclose(f);
        return false;
    }
    if (h.version != kRoutineBinVersion) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: version %u, this brain speaks %u\n",
                     path, static_cast<unsigned>(h.version), static_cast<unsigned>(kRoutineBinVersion));
        std::fclose(f);
        return false;
    }
    // THE drift check. The .bin is a build artifact of one MotionScript.hpp layout; a mismatch means
    // the fields moved, so the bytes are NOT this def. Refuse — do not reinterpret, do not truncate.
    if (h.def_size != static_cast<std::uint32_t>(sizeof(MotionScriptDef))) {
        std::fprintf(stderr,
                     "[motionscript] REFUSED %s: def_size %u != sizeof(MotionScriptDef) %u — the .bin "
                     "was compiled against a DIFFERENT brain layout. Recompile it: "
                     "python tools/routine_compile.py (regenerate tools/gen_routine_offsets.cpp first "
                     "if MotionScript.hpp changed shape).\n",
                     path, static_cast<unsigned>(h.def_size),
                     static_cast<unsigned>(sizeof(MotionScriptDef)));
        std::fclose(f);
        return false;
    }

    MotionScriptDef def{};
    const std::size_t rd = std::fread(&def, 1u, sizeof def, f);
    std::fclose(f);
    if (rd != sizeof def) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: truncated body (%u of %u bytes)\n",
                     path, static_cast<unsigned>(rd), static_cast<unsigned>(sizeof def));
        return false;
    }

    // The P0 ids are survival machinery compiled into this binary; disk never redefines them.
    if (def.id < kFirstRuntimeRoutineId) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: id %u is below %u (ids 1-4 are the "
                             "hand-written P0 scripts and are not replaceable from disk)\n",
                     path, static_cast<unsigned>(def.id),
                     static_cast<unsigned>(kFirstRuntimeRoutineId));
        return false;
    }
    // Malformed shape — the same bounds activate() enforces, checked BEFORE the def enters the
    // catalog so a bad file can never be dispatched at all.
    if (def.n_steps == 0u || def.n_steps > kMaxScriptSteps) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: n_steps %u out of range 1..%u\n",
                     path, static_cast<unsigned>(def.n_steps),
                     static_cast<unsigned>(kMaxScriptSteps));
        return false;
    }
    if (def.n_guards > kMaxGuards || def.n_milestones > kMaxMilestones) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: n_guards %u (max %u) / n_milestones %u (max %u)\n",
                     path, static_cast<unsigned>(def.n_guards), static_cast<unsigned>(kMaxGuards),
                     static_cast<unsigned>(def.n_milestones), static_cast<unsigned>(kMaxMilestones));
        return false;
    }

    // REPLACE by id (the hot-reload), else APPEND. Same id = same routine, newer definition.
    for (std::uint8_t i = 0u; i < cat.n; ++i) {
        if (cat.defs[i].id == def.id) {
            cat.defs[i] = def;
            return true;
        }
    }
    if (cat.n >= kMaxScripts) {
        std::fprintf(stderr, "[motionscript] REFUSED %s: catalog full (%u/%u scripts)\n",
                     path, static_cast<unsigned>(cat.n), static_cast<unsigned>(kMaxScripts));
        return false;
    }
    cat.defs[cat.n] = def;
    ++cat.n;
    return true;
}

int scan_routine_bins(const char* dir, MotionCatalog& cat) noexcept {
    if (!dir || !*dir) return 0;
    int loaded = 0;
    // std::filesystem allocates and can throw (bad_alloc, and the non-ec ctors); this is a COLD
    // path but it is called from the brain loop, so the whole body is contained. Whatever loaded
    // before a throw stays loaded — the catalog is only ever mutated by a fully-verified def.
    try {
        std::error_code ec;
        std::filesystem::directory_iterator it(std::filesystem::path(dir), ec);
        if (ec) return 0;   // no directory = no runtime routines; the normal state, not an error
        const std::filesystem::directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            const std::filesystem::path& p = it->path();
            const std::string fn = p.filename().string();
            static constexpr char kSuffix[] = ".routine.bin";
            static constexpr std::size_t kSufLen = sizeof(kSuffix) - 1u;
            if (fn.size() <= kSufLen || fn.compare(fn.size() - kSufLen, kSufLen, kSuffix) != 0) continue;
            std::error_code fec;
            if (!std::filesystem::is_regular_file(p, fec) || fec) continue;
            if (load_routine_bin(p.string().c_str(), cat)) ++loaded;
        }
    } catch (...) {
        return loaded;
    }
    return loaded;   // directory iteration order is unspecified; `find` keys on id, so order is inert
}

} // namespace motionscript
} // namespace phyriad::voyager
// Made with my soul - Swately <3
