// apps/voyager_agent/tests/voyager_odc_test.cpp
// FR-PHYRIAGER-7 — OBSERVE→DECIDE→COMMIT cycle unit tests (the wandering fix).
//
// T1 — OBSERVE halts (halt_and_mark) AND triggers an INSPECT, staying in OBSERVE until the
//      inspect finishes (it does NOT transition the same tick it triggers — race guard).
// T2 — DECIDE fires request_plan EXACTLY ONCE on the fresh digest, then latches the planner's
//      emitted command (seq advanced) → COMMIT.
// T3 — COMMIT holds the target with NO re-observe / NO re-plan until it is reached.
// T4 — COMMIT exits on the commitment timeout when the target is never reached.
// T5 — K consecutive no-progress cycles → the next OBSERVE is DEEP (panorama).
// T6 — a survival reflex interrupts ANY phase; on stand-down the cycle restarts at OBSERVE.
//
// Pure FSM — no Ollama, no SHM, no Minecraft. Drives ObserveDecideCommit::step() directly.
#include "voyager/ObserveDecideCommit.hpp"

#include <cstdio>

using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// A default tick: have_perception, no hazard, at origin, nothing in flight.
OdcTick mk(float px = 0.0f, float pz = 0.0f, std::uint64_t gt = 0u) {
    OdcTick t{};
    t.have_perception = true;
    t.px = px; t.pz = pz;
    t.game_tick = gt;
    return t;
}

// Drive OBSERVE→DECIDE→COMMIT(reached at the same pos = no progress) once. Returns the
// `deep` flag the OBSERVE used (so a caller can detect the QUICK→DEEP escalation).
// seq starts at *seq and is advanced to simulate the planner emitting a command.
bool run_no_progress_cycle(ObserveDecideCommit& odc, std::uint64_t* seq) {
    // OBSERVE: trigger (sampled inspect_active=false BEFORE trigger).
    OdcTick t = mk(0, 0, 0);
    t.command_seq = *seq;
    OdcAction a = odc.step(t);          // halt + trigger
    const bool deep = a.deep;
    // OBSERVE: inspect now running.
    t.inspect_active = true;
    (void)odc.step(t);
    // OBSERVE → DECIDE: inspect finished.
    t.inspect_active = false;
    a = odc.step(t);                    // request_plan, phase=Decide
    // DECIDE: plan in flight.
    t.is_planning = true;
    (void)odc.step(t);
    // DECIDE → COMMIT: plan done, planner emitted a command (seq advanced), target = origin.
    t.is_planning = false;
    *seq += 1u; t.command_seq = *seq;
    t.emitted_has_move = true; t.emitted_move_x = 0.0f; t.emitted_move_z = 0.0f;
    (void)odc.step(t);                        // latch, phase=Commit
    // COMMIT: target is the origin (0,0) and we are at (0,0) → reached → exit, NO progress.
    a = odc.step(t);                    // reached
    return deep;
}
} // namespace

// T1 — OBSERVE halts + triggers inspect; no same-tick transition.
static void test_T1_observe_halts_and_inspects() {
    ObserveDecideCommit odc;
    OdcTick t = mk(5, 7, 100);
    t.inspect_active = false;           // sampled before the brain fires trigger_inspect

    OdcAction a = odc.step(t);
    check(a.halt_and_mark,   "T1a: OBSERVE writes a STOP (halt_and_mark)");
    check(a.trigger_inspect, "T1b: OBSERVE triggers an INSPECT");
    check(!a.deep,           "T1c: first OBSERVE is QUICK (no prior no-progress)");
    check(a.phase == ObsPhase::Observe,
          "T1d: stays in OBSERVE the tick it triggers (no same-tick decide — race guard)");
    check(!a.request_plan,   "T1e: does NOT request a plan on the trigger tick");

    // Next tick: inspect now active → still OBSERVE, no new trigger.
    t.inspect_active = true;
    a = odc.step(t);
    check(a.phase == ObsPhase::Observe && !a.trigger_inspect && !a.request_plan,
          "T1f: while inspect_active, OBSERVE waits (no re-trigger, no plan)");
}

// T2 — DECIDE requests one plan on the fresh digest, then latches → COMMIT.
static void test_T2_decide_plans_once() {
    ObserveDecideCommit odc;
    std::uint64_t seq = 1000u;
    OdcTick t = mk(0, 0, 0); t.command_seq = seq;

    (void)odc.step(t);                        // OBSERVE trigger
    t.inspect_active = true; (void)odc.step(t);
    t.inspect_active = false;
    OdcAction a = odc.step(t);          // OBSERVE → DECIDE
    check(a.request_plan, "T2a: DECIDE fires request_plan once (fresh digest)");
    check(a.phase == ObsPhase::Decide, "T2b: phase advances to DECIDE");

    // Plan in flight, then completes with an emitted command.
    t.is_planning = true;  a = odc.step(t);
    check(!a.request_plan && a.phase == ObsPhase::Decide,
          "T2c: while planning, NO second request_plan");
    t.is_planning = false;
    seq += 1u; t.command_seq = seq;     // planner emitted (seq advanced)
    t.emitted_has_move = true; t.emitted_move_x = 20.0f; t.emitted_move_z = 0.0f;
    a = odc.step(t);
    check(a.phase == ObsPhase::Commit, "T2d: emitted command → latch → COMMIT");
    check(odc.committing_move(), "T2e: a move target was latched");
}

// T3 — COMMIT holds the target (no re-observe/re-plan) until reached.
static void test_T3_commit_holds_until_reached() {
    ObserveDecideCommit odc;
    std::uint64_t seq = 1u;
    // Set up a COMMIT toward (20,0) from (0,0).
    OdcTick t = mk(0, 0, 0); t.command_seq = seq;
    (void)odc.step(t); t.inspect_active = true; (void)odc.step(t);
    t.inspect_active = false; (void)odc.step(t);                 // → DECIDE, request_plan
    t.is_planning = true; (void)odc.step(t);
    t.is_planning = false; seq += 1u; t.command_seq = seq;
    t.emitted_has_move = true; t.emitted_move_x = 20.0f; t.emitted_move_z = 0.0f;
    (void)odc.step(t);                                           // latch → COMMIT

    // Walk partway: still committing, NO re-observe / NO re-plan.
    bool any_reobserve = false, any_replan = false;
    for (int step = 1; step <= 5; ++step) {
        OdcTick m = mk(static_cast<float>(step * 2), 0.0f, static_cast<std::uint64_t>(step));
        m.command_seq = seq;
        OdcAction a = odc.step(m);
        if (a.trigger_inspect) any_reobserve = true;
        if (a.request_plan)    any_replan    = true;
        check(a.phase == ObsPhase::Commit, "T3a: stays in COMMIT while en route");
    }
    check(!any_reobserve, "T3b: COMMIT does NOT re-observe (no trigger_inspect mid-commit)");
    check(!any_replan,    "T3c: COMMIT does NOT re-plan (no request_plan mid-commit)");

    // Arrive within tolerance → exit to OBSERVE.
    OdcTick arr = mk(20.0f, 0.0f, 10u); arr.command_seq = seq;
    OdcAction a = odc.step(arr);
    check(a.phase == ObsPhase::Observe, "T3d: reaching the target exits COMMIT → OBSERVE");
}

// T4 — COMMIT exits on the commitment timeout (~6 s @ 20 Hz = 120 ticks).
static void test_T4_commit_timeout() {
    ObserveDecideCommit odc;
    std::uint64_t seq = 1u;
    OdcTick t = mk(0, 0, 0); t.command_seq = seq;
    (void)odc.step(t); t.inspect_active = true; (void)odc.step(t);
    t.inspect_active = false; (void)odc.step(t);
    t.is_planning = true; (void)odc.step(t);
    t.is_planning = false; seq += 1u; t.command_seq = seq;
    t.emitted_has_move = true; t.emitted_move_x = 999.0f; t.emitted_move_z = 0.0f;  // unreachable
    const std::uint64_t commit_tick = 5u;
    OdcTick latch = mk(0, 0, commit_tick); latch.command_seq = seq;
    latch.is_planning = false; latch.emitted_has_move = true;
    latch.emitted_move_x = 999.0f; latch.emitted_move_z = 0.0f;
    (void)odc.step(latch);   // COMMIT begins at game_tick=5

    // Hold just under the timeout: still COMMIT.
    OdcTick mid = mk(1.0f, 0.0f, commit_tick + 100u); mid.command_seq = seq;
    check(odc.step(mid).phase == ObsPhase::Commit, "T4a: still COMMIT before timeout (100 ticks)");
    // Cross the timeout (>120 ticks elapsed): exit.
    OdcTick over = mk(1.0f, 0.0f, commit_tick + 130u); over.command_seq = seq;
    check(odc.step(over).phase == ObsPhase::Observe, "T4b: COMMIT exits on the ~6 s timeout");
}

// T5 — K consecutive no-progress cycles → the next OBSERVE is DEEP.
static void test_T5_no_progress_to_deep() {
    ObserveDecideCommit odc;
    std::uint64_t seq = 1u;
    bool deep_seen = false;
    // kNoProgressToDeep = 3 → cycles 1..3 are QUICK, the 4th OBSERVE escalates to DEEP.
    for (int c = 0; c < 4; ++c) {
        const bool deep = run_no_progress_cycle(odc, &seq);
        if (c < 3) check(!deep, "T5a: early no-progress cycles use QUICK observe");
        if (deep)  deep_seen = true;
    }
    check(deep_seen, "T5b: after kNoProgressToDeep no-progress cycles, OBSERVE escalates to DEEP");
    check(odc.no_progress() >= ObserveDecideCommit::kNoProgressToDeep,
          "T5c: the no-progress counter reached the DEEP threshold");
}

// T6 — a survival reflex interrupts ANY phase; resume → fresh OBSERVE.
static void test_T6_reflex_interrupts() {
    ObserveDecideCommit odc;
    std::uint64_t seq = 1u;
    // Drive into COMMIT.
    OdcTick t = mk(0, 0, 0); t.command_seq = seq;
    (void)odc.step(t); t.inspect_active = true; (void)odc.step(t);
    t.inspect_active = false; (void)odc.step(t);
    t.is_planning = true; (void)odc.step(t);
    t.is_planning = false; seq += 1u; t.command_seq = seq;
    t.emitted_has_move = true; t.emitted_move_x = 50.0f; t.emitted_move_z = 0.0f;
    (void)odc.step(t);
    check(odc.phase() == ObsPhase::Commit, "T6a: set up — in COMMIT");

    // Hazard takes over: reflex_overriding interrupts; phase frozen, no FSM side effects.
    OdcTick hz = mk(5.0f, 0.0f, 50u); hz.command_seq = seq; hz.reflex_overriding = true;
    OdcAction a = odc.step(hz);
    check(!a.halt_and_mark && !a.trigger_inspect && !a.request_plan,
          "T6b: under reflex, the cycle yields (no halt/inspect/plan side effects)");

    // Stand-down: the very next tick restarts at OBSERVE (a fresh look) — halt + trigger.
    OdcTick sd = mk(5.0f, 0.0f, 51u); sd.command_seq = seq; sd.reflex_overriding = false;
    a = odc.step(sd);
    check(a.phase == ObsPhase::Observe, "T6c: reflex stand-down restarts the cycle at OBSERVE");
    check(a.halt_and_mark && a.trigger_inspect,
          "T6d: the fresh OBSERVE halts + triggers a new INSPECT (fresh look after danger)");
}

int main() {
    std::puts("=== voyager_odc_test (FR-PHYRIAGER-7 OBSERVE→DECIDE→COMMIT) ===");
    test_T1_observe_halts_and_inspects();
    test_T2_decide_plans_once();
    test_T3_commit_holds_until_reached();
    test_T4_commit_timeout();
    test_T5_no_progress_to_deep();
    test_T6_reflex_interrupts();
    if (failures == 0) {
        std::puts("\nvoyager_odc_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_odc_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
