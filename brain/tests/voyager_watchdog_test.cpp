// apps/voyager_agent/tests/voyager_watchdog_test.cpp
// WD-A/WD-B — ProgressWatchdog unit tests (PHYRIAGER_INSTRUMENTAL_ESCALATION_IMPL §1 checks
// w1..w8; WD-B blind-spot fix checks w9..w12).
//
// Validates the pure watchdog_update / watchdog_reset functions:
//   (w1) intent + zero Δ for kStallStep ticks → level 1; for 4*kStallStep → level 4 (capped)
//   (w2) movement ≥ kMoveEps mid-stall → level resets to 0 (re-anchors)
//   (w3) depth progress (|err| shrinks by > kDepthEps) → resets even without goal yield
//   (w4) goal_count rising resets stall (yield signal)
//   (w5) !intent_active → no escalation (idle ≠ stuck); stall_ticks decays toward 0
//   (w6) goal_item changes → re-anchor, level reset to 0
//   (w7) escalated_urg curve: L1=34 L2=46 L3=58 L4=70 (matches wd:: constants)
//   (w8) zero-alloc across N update/reset calls (D-2, measured); D-8 static_asserts compile
//   -- WD-B: the blind spot (resolutor-7-flagged/auditor-confirmed) — a move IS commanded
//      (has_move/walk) every tick but position stays frozen, and intent_active (a GOAL-intent
//      proxy) reads false for that tick, so the pre-WD-B watchdog stayed silent forever --
//   (w9)  move_commanded=true + frozen position for kMoveIneffWindow(+) ticks, WITH
//         intent_active=false throughout (the actual blind-spot shape) → StallReason::
//         MoveIneffective raised, level escalates the same 1..kMaxStuckLevel ladder
//   (w10) move_commanded=true + real per-tick displacement ≥ kMoveIneffEps → MoveIneffective
//         never fires, move_level never rises above 0 (no false positives on normal walking)
//   (w11) move_commanded=false → WD-B stays fully inert; existing NoMove escalation (w1-shape)
//         and existing idle-decay (w5-shape) behaviour is unchanged bit-for-bit
//   (w12) combine: when both trackers are stalled, the more-escalated one wins the reported
//         reason (a tie at equal level favours MoveIneffective, the raw safety-net signal)
//   -- ESCAPE-TRAP fix (boxed-tunnel freeze, 2026-07-10): displacement is HORIZONTAL-only so a
//      vertical bounce in place cannot mask a stall --
//   (w13) move/goal stalled with the position oscillating ONLY in Y (the live y 81<->82.25 bounce,
//         |dy|>eps) still escalates MoveIneffective (a) and NoMove (b); a real horizontal step with
//         a simultaneous y-bounce still reads as progress (c, no over-correction)
//
// No Ollama, no SHM, no Minecraft — pure logic over POD state.
#include "voyager/ProgressWatchdog.hpp"
#include "voyager/ShmChannels.hpp"

#include <climits>      // INT32_MIN
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

// ── zero-alloc instrumentation (D-2, measured not assumed) ─────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* q = std::malloc(n?n:1); return q; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* q = std::malloc(n?n:1); return q; }
void  operator delete  (void* q) noexcept    { std::free(q); }
void  operator delete[](void* q) noexcept    { std::free(q); }
void  operator delete  (void* q, std::size_t) noexcept { std::free(q); }
void  operator delete[](void* q, std::size_t) noexcept { std::free(q); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;

// ── D-8 compile-time POD assertions ───────────────────────────────────────────────────────────
static_assert(std::is_standard_layout_v<StuckSignal>,   "StuckSignal must be standard-layout (D-8)");
static_assert(std::is_standard_layout_v<WatchdogState>, "WatchdogState must be standard-layout (D-8)");

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Make a flat perception with the agent at a fixed world position.
sh::RawPerception make_perception(float x = 0.f, float y = 64.f, float z = 0.f) {
    sh::RawPerception p{};
    p.px = x; p.py = y; p.pz = z;
    p.health = 20.f; p.food = 20u;
    p.vitals.is_day = 1;
    p.vitals.can_see_sky = 1;
    return p;
}

// Anchor the watchdog (step 1 early-return path) — intentionally discards the result.
void do_anchor_call(sh::RawPerception& p, std::int32_t tgt,
                    std::uint16_t item, std::uint32_t cnt,
                    WatchdogState& st) {
    (void)watchdog_update(p, tgt, item, cnt, true, st);
}

// Run N ticks with the given perception and intent; returns last signal.
StuckSignal stall_n(sh::RawPerception& p, std::uint32_t n, bool intent,
                    WatchdogState& st, std::int32_t tgt = INT32_MIN,
                    std::uint16_t item = 0u, std::uint32_t cnt = 0u) {
    StuckSignal sig{};
    for (std::uint32_t i = 0; i < n; ++i)
        sig = watchdog_update(p, tgt, item, cnt, intent, st);
    return sig;
}

} // namespace

// ── (w1) level escalates in kStallStep increments, capped at kMaxStuckLevel ──────────────────
static void test_w1_escalation_and_cap() {
    std::puts("--- w1: level escalates kStallStep/tick, capped at kMaxStuckLevel ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // First call anchors (step 1 early-return). Capture and verify level=0.
    const StuckSignal anchor = watchdog_update(p, INT32_MIN, 0u, 0u, true, st);
    check(anchor.level == 0u,              "w1 anchor: level 0 on first call");
    check(anchor.escalated_urg == 0.f,     "w1 anchor: urg 0 on first call");

    // kStallStep intent ticks with no change → level 1.
    const StuckSignal at1 = stall_n(p, wd::kStallStep, true, st);
    std::printf("  after kStallStep ticks: level=%u urg=%.1f\n",
                at1.level, static_cast<double>(at1.escalated_urg));
    check(at1.level == 1u,                   "w1a: level 1 after kStallStep no-progress ticks");
    check(at1.reason == StallReason::NoMove, "w1a: reason is NoMove");
    check(at1.escalated_urg > 0.f,           "w1a: urgency > 0 when stuck");

    // 3 more kStallStep increments → level 4 (capped at kMaxStuckLevel).
    const StuckSignal at4 = stall_n(p, 3u * wd::kStallStep, true, st);
    std::printf("  after 4*kStallStep ticks: level=%u urg=%.1f\n",
                at4.level, static_cast<double>(at4.escalated_urg));
    check(at4.level == wd::kMaxStuckLevel,   "w1b: level caps at kMaxStuckLevel (4)");

    // Extra ticks must NOT raise level above the cap.
    const StuckSignal overflow = stall_n(p, wd::kStallStep, true, st);
    check(overflow.level == wd::kMaxStuckLevel, "w1c: level stays at cap after further stall");
}

// ── (w2) movement ≥ kMoveEps resets level to 0 and re-anchors ────────────────────────────────
static void test_w2_movement_resets() {
    std::puts("--- w2: movement >= kMoveEps resets stall ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // Anchor + stall to level 1.
    do_anchor_call(p, INT32_MIN, 0u, 0u, st);
    stall_n(p, wd::kStallStep, true, st);
    check(st.level == 1u, "w2 precondition: level 1 before move");

    // Move px by more than kMoveEps (0.6f) → progress fires.
    p.px += wd::kMoveEps + 0.1f;   // 0.7f > 0.6f
    const StuckSignal sig = watchdog_update(p, INT32_MIN, 0u, 0u, true, st);
    std::printf("  after move: level=%u urg=%.1f reason=%d\n",
                sig.level, static_cast<double>(sig.escalated_urg), static_cast<int>(sig.reason));
    check(sig.level == 0u,                 "w2a: level resets to 0 after movement");
    check(sig.escalated_urg == 0.f,        "w2b: urgency 0 after movement reset");
    check(sig.reason == StallReason::None, "w2c: reason clears to None on progress");

    // Verify re-anchor: the very next tick starts a fresh window from the new position.
    const StuckSignal after = watchdog_update(p, INT32_MIN, 0u, 0u, true, st);
    check(after.level == 0u, "w2d: re-anchored; no instant re-stall after reset");
}

// ── (w3) depth progress resets stall (target_y tracking) ─────────────────────────────────────
static void test_w3_depth_progress_resets() {
    std::puts("--- w3: depth progress (|err| shrinks > kDepthEps) resets stall ---");
    sh::RawPerception p = make_perception(0.f, 20.f, 0.f);   // py=20
    WatchdogState st;
    const std::int32_t tgt = 0;  // descending toward Y=0

    // Anchor at py=20: ref_depth_err = |20-0| = 20.
    do_anchor_call(p, tgt, 0u, 0u, st);

    // Stall to level 1 at fixed position (same py=20).
    stall_n(p, wd::kStallStep, true, st, tgt);
    check(st.level == 1u, "w3 precondition: level 1 before depth progress");

    // Move py toward target_y: cur_err = |15-0|=15; 15+1=16 < 20=ref_depth_err → depth_prog.
    // (This is a PURE-VERTICAL move, so `moved` — now horizontal-only, escape-trap fix — does NOT
    // fire; depth_prog alone carries the reset, which is exactly the point: legitimate vertical
    // progress is scored by depth_prog, not by a vertical bounce masquerading as displacement.)
    p.py = 15.f;
    const StuckSignal sig = watchdog_update(p, tgt, 0u, 0u, true, st);
    std::printf("  after descent to py=15: level=%u urg=%.1f\n",
                sig.level, static_cast<double>(sig.escalated_urg));
    check(sig.level == 0u,          "w3a: depth progress resets level to 0");
    check(sig.escalated_urg == 0.f, "w3b: urgency 0 after depth progress reset");
}

// ── (w4) goal_count rising resets stall (yield signal) ───────────────────────────────────────
static void test_w4_yield_resets() {
    std::puts("--- w4: goal_count rising resets stall ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // Anchor with goal_count=5, stall to level 1.
    do_anchor_call(p, INT32_MIN, 1u, 5u, st);
    stall_n(p, wd::kStallStep, true, st, INT32_MIN, 1u, 5u);
    check(st.level == 1u, "w4 precondition: level 1 before yield");

    // Inventory count rises (mined one ore): goal_count=6 > ref_goal_count=5 → yield.
    const StuckSignal sig = watchdog_update(p, INT32_MIN, 1u, 6u, true, st);
    std::printf("  after yield (count 5→6): level=%u urg=%.1f\n",
                sig.level, static_cast<double>(sig.escalated_urg));
    check(sig.level == 0u,          "w4a: yield resets level to 0");
    check(sig.escalated_urg == 0.f, "w4b: urgency 0 after yield reset");
}

// ── (w5) !intent_active: stall decays, level never escalates ─────────────────────────────────
static void test_w5_no_intent_no_escalation() {
    std::puts("--- w5: !intent_active → stall decays, no escalation ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // Anchor + stall to level 1 under intent.
    do_anchor_call(p, INT32_MIN, 0u, 0u, st);
    stall_n(p, wd::kStallStep, true, st);
    check(st.level == 1u, "w5 precondition: level 1 from intent stall");

    // kStallStep no-intent ticks: stall_ticks decays by 2/tick.
    // 40 initial − 2×40 = −40 → clamped 0; level = 0/40 = 0.
    StuckSignal sig{};
    for (std::uint32_t i = 0; i < wd::kStallStep; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st);

    std::printf("  after kStallStep no-intent ticks: level=%u stall_ticks=%u\n",
                sig.level, st.stall_ticks);
    check(sig.level == 0u,          "w5a: level decays to 0 during !intent phase");
    check(sig.escalated_urg == 0.f, "w5b: urgency 0 when idle (idle ≠ stuck)");
    check(st.stall_ticks == 0u,     "w5c: stall_ticks drained to 0 by decay");
}

// ── (w6) goal_item changes → re-anchor, level resets to 0 ────────────────────────────────────
static void test_w6_goal_change_reanchors() {
    std::puts("--- w6: goal_item changes → re-anchor + level 0 ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // Anchor + stall to level 2 on item=1.
    do_anchor_call(p, INT32_MIN, 1u, 0u, st);
    stall_n(p, 2u * wd::kStallStep, true, st, INT32_MIN, 1u, 0u);
    check(st.level == 2u, "w6 precondition: level 2 on item=1");

    // Switch to a different goal (item=2) → step 1 triggers re-anchor (goal_item changed).
    const StuckSignal sig = watchdog_update(p, INT32_MIN, 2u, 0u, true, st);
    std::printf("  after goal change (item 1→2): level=%u urg=%.1f item=%u\n",
                sig.level, static_cast<double>(sig.escalated_urg), st.ref_goal_item);
    check(sig.level == 0u,          "w6a: level resets to 0 on goal change");
    check(sig.escalated_urg == 0.f, "w6b: urgency 0 after goal change re-anchor");
    check(st.ref_goal_item == 2u,   "w6c: ref_goal_item updated to new goal");
    check(st.stall_ticks == 0u,     "w6d: stall_ticks reset on goal change");
}

// ── (w7) urgency curve: L0=0, L1=34, L2=46, L3=58, L4=70 ────────────────────────────────────
static void test_w7_urgency_curve() {
    std::puts("--- w7: escalated_urg matches kUrgBase + level*kUrgPerLevel ---");
    sh::RawPerception p = make_perception();

    // Verify each level 1..kMaxStuckLevel by running exactly lv*kStallStep stall ticks.
    for (std::uint8_t lv = 1u; lv <= wd::kMaxStuckLevel; ++lv) {
        WatchdogState st;
        do_anchor_call(p, INT32_MIN, 0u, 0u, st);
        const StuckSignal sig = stall_n(p, static_cast<std::uint32_t>(lv) * wd::kStallStep, true, st);
        const float expected = wd::kUrgBase + static_cast<float>(lv) * wd::kUrgPerLevel;
        std::printf("  L%u: level=%u urg=%.1f expected=%.1f\n",
                    lv, sig.level, static_cast<double>(sig.escalated_urg),
                    static_cast<double>(expected));
        check(sig.level == lv, "w7: level matches expected");
        check(std::fabs(sig.escalated_urg - expected) < 0.01f, "w7: urgency matches formula");
    }

    // Level 0 → urgency 0 (not yet stalled a full kStallStep).
    WatchdogState st0;
    const StuckSignal anch = watchdog_update(p, INT32_MIN, 0u, 0u, true, st0);
    check(anch.level == 0u,              "w7: level 0 on anchor call");
    check(anch.escalated_urg == 0.f,     "w7: L0 urgency == 0 immediately after anchor");

    // One tick of stall (stall_ticks=1 < kStallStep=40 → level still 0).
    const StuckSignal s1 = watchdog_update(p, INT32_MIN, 0u, 0u, true, st0);
    check(s1.escalated_urg == 0.f,       "w7: L0 urgency == 0 before kStallStep ticks elapse");

    // Spot-check the exact L1..L4 values from the constants.
    constexpr float kBase = wd::kUrgBase, kPer = wd::kUrgPerLevel;
    check(std::fabs(kBase + 1.f*kPer - 34.f) < 0.01f, "w7: L1 = 34");
    check(std::fabs(kBase + 2.f*kPer - 46.f) < 0.01f, "w7: L2 = 46");
    check(std::fabs(kBase + 3.f*kPer - 58.f) < 0.01f, "w7: L3 = 58");
    check(std::fabs(kBase + 4.f*kPer - 70.f) < 0.01f, "w7: L4 = 70");
}

// ── (w8) zero-alloc and D-8 (static_asserts compile-time; heap count runtime) ───────────────
static void test_w8_zero_alloc() {
    std::puts("--- w8: zero-alloc across N watchdog_update / watchdog_reset calls (D-2) ---");

    sh::RawPerception p_still = make_perception();
    sh::RawPerception p_move  = make_perception();
    p_move.px += wd::kMoveEps + 0.2f;   // definitely moved

    // Build state fixtures BEFORE arming the counter (allocations here don't count).
    WatchdogState st_fresh;
    WatchdogState st_stalling;
    WatchdogState st_move;               // WD-B fixture: move-tracker stalled to level 1
    (void)watchdog_update(p_still, INT32_MIN, 0u, 0u, true, st_stalling);  // anchor
    for (std::uint32_t i = 0; i < 2u * wd::kStallStep; ++i)                 // stall to level 2
        (void)watchdog_update(p_still, INT32_MIN, 0u, 0u, true, st_stalling);
    (void)watchdog_update(p_still, INT32_MIN, 0u, 0u, false, st_move, true);   // arm move anchor
    for (std::uint32_t i = 0; i < wd::kMoveIneffWindow; ++i)                  // WD-B stall to level 1
        (void)watchdog_update(p_still, INT32_MIN, 0u, 0u, false, st_move, true);

    g_allocs = 0; g_count = true;
    volatile int sink = 0;

    // Fresh anchor
    sink += static_cast<int>(watchdog_update(p_still, INT32_MIN, 0u, 0u, true, st_fresh).level);
    // Intent stall tick
    sink += static_cast<int>(watchdog_update(p_still, INT32_MIN, 0u, 0u, true, st_fresh).level);
    // No-intent decay tick
    sink += static_cast<int>(watchdog_update(p_still, INT32_MIN, 0u, 0u, false, st_fresh).level);
    // Progress (movement) re-anchor
    sink += static_cast<int>(watchdog_update(p_move, INT32_MIN, 0u, 0u, true, st_stalling).level);
    // Goal change re-anchor
    sink += static_cast<int>(watchdog_update(p_still, INT32_MIN, 99u, 0u, true, st_stalling).level);
    // WD-B: move-commanded ineffective tick (grows st_move's stall further)
    sink += static_cast<int>(watchdog_update(p_still, INT32_MIN, 0u, 0u, false, st_move, true).level);
    // WD-B: move-commanded effective tick (re-anchors the move tracker)
    sink += static_cast<int>(watchdog_update(p_move, INT32_MIN, 0u, 0u, false, st_move, true).level);
    // WD-B: move_commanded drops to false (tracker goes inert)
    sink += static_cast<int>(watchdog_update(p_still, INT32_MIN, 0u, 0u, false, st_move, false).level);
    // Reset
    watchdog_reset(st_stalling);
    sink += static_cast<int>(st_stalling.level);
    watchdog_reset(st_move);
    sink += static_cast<int>(st_move.level);

    g_count = false;
    (void)sink;

    std::printf("  heap allocations across 9 watchdog calls (incl. WD-B move-tracker paths) = %zu\n", g_allocs);
    check(g_allocs == 0u, "w8: zero heap allocations across all watchdog_update/reset calls (D-2)");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// WD-B — the blind-spot fix (resolutor-7-flagged, auditor-confirmed 2026-07-09): the agent was
// boxed in a quarry pit, a detour heading nudging into a wall — move=1(...) walk=1 commanded
// EVERY tick but pos frozen ~90s — and the pre-WD-B watchdog never tripped: its only progress
// signal was intent_active (a GOAL-intent proxy: have_obtain_plan/obtain_drove/det_move/
// build_drove), which read false for that tick, so stall_ticks just decayed forever (see w5).
// A commanded-but-INEFFECTIVE move was invisible to it. w9-w12 below exercise the new,
// independent tracker that closes that gap.
// ══════════════════════════════════════════════════════════════════════════════════════════════

// ── (w9) blind-spot fixture: move_commanded + frozen position, intent_active=false throughout ──
static void test_w9_move_ineffective_escalates() {
    std::puts("--- w9: move_commanded + frozen position (intent_active=false) -> MoveIneffective escalates ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // The blind-spot shape exactly: NO goal-intent flag is ever true (mirrors a steering/detour
    // path that doesn't happen to raise have_obtain_plan/obtain_drove/det_move/build_drove), yet
    // move_commanded=true every tick (has_move||walk issued) and the position never changes
    // (nudging into a wall). Pre-WD-B this stalled the goal tracker's decay branch forever (w5) —
    // WD-B must catch it independently of intent_active.
    const StuckSignal pre = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);
    check(pre.level == 0u, "w9 precondition: first commanded tick just arms the move anchor");

    StuckSignal sig{};
    for (std::uint32_t i = 0; i < wd::kMoveIneffWindow; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);
    std::printf("  after kMoveIneffWindow commanded-but-frozen ticks: level=%u reason=%d urg=%.1f\n",
                sig.level, static_cast<int>(sig.reason), static_cast<double>(sig.escalated_urg));
    check(sig.level == 1u,                            "w9a: level 1 after kMoveIneffWindow ineffective ticks");
    check(sig.reason == StallReason::MoveIneffective, "w9b: reason is MoveIneffective");
    check(sig.escalated_urg > 0.f,                    "w9c: urgency > 0 when move-ineffective");
    check(std::fabs(sig.escalated_urg - (wd::kUrgBase + wd::kUrgPerLevel)) < 0.01f,
          "w9d: urgency matches L1 of the shared kUrgBase/kUrgPerLevel formula");

    // 3 more windows -> caps at kMaxStuckLevel, same escalation ladder as the goal tracker (so
    // the existing consumer, which only reads level/escalated_urg, engages identically).
    for (std::uint32_t i = 0; i < 3u * wd::kMoveIneffWindow; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, false, st, true);
    std::printf("  after 4*kMoveIneffWindow ticks: level=%u urg=%.1f\n",
                sig.level, static_cast<double>(sig.escalated_urg));
    check(sig.level == wd::kMaxStuckLevel,            "w9e: level caps at kMaxStuckLevel");
    check(sig.reason == StallReason::MoveIneffective, "w9f: reason stays MoveIneffective at cap");
    const float expected = wd::kUrgBase + static_cast<float>(wd::kMaxStuckLevel) * wd::kUrgPerLevel;
    check(std::fabs(sig.escalated_urg - expected) < 0.01f, "w9g: urgency matches the shared formula at cap");

    // Overflow guard, mirroring w1c.
    for (std::uint32_t i = 0; i < wd::kMoveIneffWindow; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, false, st, true);
    check(sig.level == wd::kMaxStuckLevel, "w9h: level stays at cap after further ineffective ticks");
}

// ── (w10) move_commanded + real displacement every tick → MoveIneffective never fires ───────────
static void test_w10_move_ineffective_never_fires_on_real_movement() {
    std::puts("--- w10: move_commanded + real per-tick displacement -> MoveIneffective never fires ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // A typical walking pace clears kMoveIneffEps (0.5 blocks) well within a single tick — advance
    // px by kMoveIneffEps + margin EVERY tick (re-anchoring the move window continuously) for many
    // windows' worth of ticks. No false positive on ordinary, effective locomotion.
    bool ever_ineffective = false;
    std::uint8_t max_move_level = 0u;
    StuckSignal sig{};
    for (std::uint32_t i = 0; i < 5u * wd::kMoveIneffWindow; ++i) {
        p.px += (wd::kMoveIneffEps + 0.1f);   // > kMoveIneffEps every single tick
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);
        if (sig.reason == StallReason::MoveIneffective) ever_ineffective = true;
        if (st.move_level > max_move_level) max_move_level = st.move_level;
    }
    std::printf("  after 5*kMoveIneffWindow real-motion ticks: ever_ineffective=%d max_move_level=%u\n",
                ever_ineffective ? 1 : 0, static_cast<unsigned>(max_move_level));
    check(!ever_ineffective,     "w10a: MoveIneffective never raised while genuinely displacing each tick");
    check(max_move_level == 0u,  "w10b: move_level never rises above 0 under real displacement");
    check(sig.level == 0u,       "w10c: final returned level 0 (no false-positive escalation)");
}

// ── (w11) move_commanded=false → WD-B inert; existing NoMove/idle behaviour unchanged ───────────
static void test_w11_no_move_commanded_leaves_existing_behaviour_unchanged() {
    std::puts("--- w11: move_commanded=false -> WD-B inert, existing NoMove/idle behaviour unchanged (gate iii) ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // (a) Goal-intent stall (mirrors w1) with move_commanded explicitly false: NoMove must
    // escalate EXACTLY as before — WD-B must not add, subtract, or relabel anything.
    do_anchor_call(p, INT32_MIN, 0u, 0u, st);
    StuckSignal sig{};
    for (std::uint32_t i = 0; i < wd::kStallStep; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/true, st, /*move=*/false);
    check(sig.level == 1u,                   "w11a: NoMove still escalates to level 1 (unchanged)");
    check(sig.reason == StallReason::NoMove, "w11b: reason is still NoMove, not MoveIneffective");
    check(st.move_level == 0u,               "w11c: move_level stays 0 -- WD-B never engaged");
    check(!st.have_move_ref,                 "w11d: move anchor never armed without move_commanded");

    // (b) Fully idle (no command at all): the pre-existing "idle != stuck" contract (w5) holds
    // bit-for-bit through the new 7-arg signature — stall decays to 0, urgency 0, reason None.
    WatchdogState st2;
    do_anchor_call(p, INT32_MIN, 0u, 0u, st2);
    stall_n(p, wd::kStallStep, true, st2);      // stall to level 1 under intent (as w5 does)
    check(st2.level == 1u, "w11 precondition: level 1 before the idle/no-command phase");
    StuckSignal idle{};
    for (std::uint32_t i = 0; i < wd::kStallStep; ++i)
        idle = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st2, /*move=*/false);
    check(idle.level == 0u,                 "w11e: idle decay to level 0 unchanged");
    check(idle.escalated_urg == 0.f,        "w11f: idle urgency 0 unchanged");
    check(idle.reason == StallReason::None, "w11g: idle reason None unchanged");
    check(st2.move_level == 0u,             "w11h: move_level stays 0 through the idle phase too");
}

// ── (w12) combine: the more-escalated tracker wins the reported reason ───────────────────────────
static void test_w12_combine_move_dominates_when_more_escalated() {
    std::puts("--- w12: combine -- MoveIneffective wins the reported reason once it's the more-escalated tracker ---");
    sh::RawPerception p = make_perception();
    WatchdogState st;

    // Drive BOTH trackers simultaneously (intent_active=true AND move_commanded=true, frozen
    // position). The goal tracker escalates every kStallStep(40) ticks; the move tracker every
    // kMoveIneffWindow(60) ticks. 40 < 60, so the goal tracker (NoMove) leads first.
    const StuckSignal anchor = watchdog_update(p, INT32_MIN, 0u, 0u, true, st, true);
    check(anchor.level == 0u, "w12 precondition: the shared anchor tick returns level 0");

    StuckSignal sig{};
    for (std::uint32_t i = 0; i < wd::kStallStep; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, true, st, true);
    check(sig.level == 1u,                   "w12a: goal tracker leads at kStallStep(40) ticks");
    check(sig.reason == StallReason::NoMove, "w12b: NoMove reported first (goal escalates faster)");

    // Continue to kMoveIneffWindow(60) total stall ticks: goal raw_lv=60/40=1 (int div, still L1);
    // move raw_lv=60/60=1 -> both at level 1 -> MoveIneffective wins the tie (step 8, ProgressWatchdog.cpp).
    for (std::uint32_t i = wd::kStallStep; i < wd::kMoveIneffWindow; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, true, st, true);
    std::printf("  at %u total stall ticks: level=%u reason=%d\n",
                wd::kMoveIneffWindow, sig.level, static_cast<int>(sig.reason));
    check(sig.level == 1u,                            "w12c: still level 1 (both trackers at L1)");
    check(sig.reason == StallReason::MoveIneffective, "w12d: MoveIneffective wins the tie at equal level");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// ESCAPE-TRAP fix (2026-07-10): the boxed-tunnel freeze. The agent wedged ~(1008,81,-1186) with y
// oscillating 81<->82.25 while a move was commanded EVERY tick. The pre-fix trackers measured 3D
// displacement, so the ~1.25-block VERTICAL bounce (dy² alone > kMoveEps²/kMoveIneffEps²) re-anchored
// the window every tick and NEITHER NoMove (WD-A) nor MoveIneffective (WD-B) ever escalated ("stucks
// total = 7"). Horizontal-only displacement (dx,dz) closes it; vertical progress stays scored by
// depth_prog. w13 exercises the exact live oscillation.
// ══════════════════════════════════════════════════════════════════════════════════════════════

// ── (w13) a vertical-only bounce in place must NOT mask a stall (horizontal displacement) ────────
static void test_w13_vertical_bounce_does_not_mask_stall() {
    std::puts("--- w13: vertical-only bounce (y 81<->82.25) still escalates -- horizontal displacement ---");

    // (a) WD-B: move commanded every tick, position bounces ONLY in Y, no horizontal travel.
    {
        sh::RawPerception p = make_perception(1008.3f, 81.0f, -1185.7f);
        WatchdogState st;
        (void)watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);  // arm anchor
        StuckSignal sig{};
        for (std::uint32_t i = 0; i < 2u * wd::kMoveIneffWindow; ++i) {
            p.py = (i & 1u) ? 82.25f : 81.0f;   // the exact live oscillation, |dy|=1.25 > kMoveIneffEps
            sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);
        }
        std::printf("  WD-B after 2*window of pure-Y bounce: level=%u reason=%d urg=%.1f\n",
                    sig.level, static_cast<int>(sig.reason), static_cast<double>(sig.escalated_urg));
        check(sig.level >= 1u,                            "w13a: MoveIneffective escalates despite the y-bounce (was masked)");
        check(sig.reason == StallReason::MoveIneffective, "w13b: reason is MoveIneffective (WD-B)");
    }

    // (b) WD-A: the same bounce under goal intent (no move_commanded) — NoMove must escalate too.
    {
        sh::RawPerception p = make_perception(1008.3f, 81.0f, -1185.7f);
        WatchdogState st;
        (void)watchdog_update(p, INT32_MIN, 1u, 0u, /*intent=*/true, st);   // anchor on a goal
        StuckSignal sig{};
        for (std::uint32_t i = 0; i < wd::kStallStep; ++i) {
            p.py = (i & 1u) ? 82.25f : 81.0f;
            sig = watchdog_update(p, INT32_MIN, 1u, 0u, /*intent=*/true, st);
        }
        std::printf("  WD-A after kStallStep of pure-Y bounce: level=%u reason=%d\n",
                    sig.level, static_cast<int>(sig.reason));
        check(sig.level >= 1u,                   "w13c: goal-tracker NoMove escalates despite the y-bounce");
        check(sig.reason == StallReason::NoMove, "w13d: reason is NoMove (WD-A)");
    }

    // (c) Guard against over-correction: a real HORIZONTAL step (even with a simultaneous vertical
    // bounce, i.e. walking up a slope) still reads as progress — reset, never escalate.
    {
        sh::RawPerception p = make_perception(1008.3f, 81.0f, -1185.7f);
        WatchdogState st;
        (void)watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);
        StuckSignal sig{};
        for (std::uint32_t i = 0; i < 2u * wd::kMoveIneffWindow; ++i) {
            p.px += (wd::kMoveIneffEps + 0.1f);          // genuine horizontal travel each tick
            p.py = (i & 1u) ? 82.0f : 81.0f;             // plus a vertical bounce
            sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, /*move=*/true);
        }
        check(sig.level == 0u, "w13e: real horizontal travel (with a y-bounce) still reads as progress");
    }
}

// ── (w14) WD-C NoDisplacement — the has_move MASKING fix ─────────────────────────────────────────
// The live dripstone stall interleaved walk attempts (move_commanded=1) with look-only scan / reveal
// ticks (move_commanded=0). WD-B (move_track) drops its anchor on EACH non-move tick → move_level
// never climbs (masked). WD-C (pos_track) TOLERATES the brief gaps → NoDisplacement escalates while
// the position stays frozen, so recovery finally gets an honest stall to act on.
static void test_w14_no_displacement_survives_interleaved_gaps() {
    std::puts("--- w14: interleaved move/non-move with a FROZEN position → NoDisplacement (WD-B masked) ---");
    sh::RawPerception p = make_perception(0.f, 64.f, 0.f);   // position never changes
    WatchdogState st;
    StuckSignal sig{};
    // Alternate a commanded move (frozen) with a look-only tick (no move) — the scan-before-commit shape.
    for (std::uint32_t i = 0; i < 4u * wd::kPosWindow; ++i) {
        const bool move_cmd = (i % 2u == 0u);   // every other tick is a walk-in-place; the rest are scans
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, /*intent=*/false, st, move_cmd);
    }
    std::printf("  w14: reason=%u level=%u move_level=%u pos_level=%u\n",
                static_cast<unsigned>(sig.reason), sig.level, st.move_level, st.pos_level);
    check(sig.reason == StallReason::NoDisplacement, "w14a: NoDisplacement raised despite the interleaved gaps");
    check(sig.level >= 1u,                           "w14b: it escalates (position frozen while trying)");
    check(st.move_level == 0u,                       "w14c: WD-B (move_level) stayed MASKED — reset by each non-move tick");
    check(st.pos_level  >= 1u,                        "w14d: WD-C (pos_level) accumulated across the gaps");
    check(std::fabs(sig.escalated_urg - (wd::kUrgBase + static_cast<float>(sig.level) * wd::kUrgPerLevel)) < 0.01f,
                                                     "w14e: urgency matches the shared kUrgBase/kUrgPerLevel formula");
}

// ── (w15) WD-C resets on a SUSTAINED idle run (a legit pause is not a stall) ─────────────────────
static void test_w15_pos_track_resets_on_sustained_idle() {
    std::puts("--- w15: sustained idle (no move commanded) resets WD-C — a legit pause is not NoDisplacement ---");
    sh::RawPerception p = make_perception(0.f, 64.f, 0.f);
    WatchdogState st;
    // Arm WD-C with a continuous commanded-but-frozen run (also lights WD-B; both escalate together).
    StuckSignal sig{};
    for (std::uint32_t i = 0; i < wd::kPosWindow + 10u; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, false, st, /*move=*/true);
    check(st.pos_level >= 1u && st.have_pos_ref, "w15a: WD-C armed + escalated by the frozen commanded run");

    // Now a SUSTAINED idle run (kPosIdleReset non-move ticks) — the agent legitimately paused.
    for (std::uint32_t i = 0; i < wd::kPosIdleReset; ++i)
        sig = watchdog_update(p, INT32_MIN, 0u, 0u, false, st, /*move=*/false);
    std::printf("  w15: reason=%u level=%u pos_level=%u have_pos_ref=%d move_level=%u\n",
                static_cast<unsigned>(sig.reason), sig.level, st.pos_level,
                st.have_pos_ref ? 1 : 0, st.move_level);
    check(st.pos_level == 0u,          "w15b: WD-C level cleared after the sustained idle");
    check(!st.have_pos_ref,            "w15c: WD-C anchor dropped (fresh window next time it moves)");
    check(sig.reason != StallReason::NoDisplacement, "w15d: no NoDisplacement claim on a legit pause");
    check(sig.level == 0u,             "w15e: nothing stalled after the pause (WD-B also cleared)");
}

int main() {
    std::puts("=== voyager_watchdog_test (WD-A/WD-B/WD-C — ProgressWatchdog: goal-agnostic + move-effectiveness + no-displacement stall detector) ===");

    test_w1_escalation_and_cap();
    test_w2_movement_resets();
    test_w3_depth_progress_resets();
    test_w4_yield_resets();
    test_w5_no_intent_no_escalation();
    test_w6_goal_change_reanchors();
    test_w7_urgency_curve();
    test_w8_zero_alloc();
    test_w9_move_ineffective_escalates();
    test_w10_move_ineffective_never_fires_on_real_movement();
    test_w11_no_move_commanded_leaves_existing_behaviour_unchanged();
    test_w12_combine_move_dominates_when_more_escalated();
    test_w13_vertical_bounce_does_not_mask_stall();
    test_w14_no_displacement_survives_interleaved_gaps();
    test_w15_pos_track_resets_on_sustained_idle();

    if (failures == 0) { std::puts("\nvoyager_watchdog_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_watchdog_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
