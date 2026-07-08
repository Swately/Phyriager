// apps/voyager_agent/tests/voyager_watchdog_test.cpp
// WD-A — ProgressWatchdog unit tests (PHYRIAGER_INSTRUMENTAL_ESCALATION_IMPL §1 checks w1..w8).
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
    // (3D distance from anchor also triggers moved=true; both signals confirm progress.)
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
    (void)watchdog_update(p_still, INT32_MIN, 0u, 0u, true, st_stalling);  // anchor
    for (std::uint32_t i = 0; i < 2u * wd::kStallStep; ++i)                 // stall to level 2
        (void)watchdog_update(p_still, INT32_MIN, 0u, 0u, true, st_stalling);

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
    // Reset
    watchdog_reset(st_stalling);
    sink += static_cast<int>(st_stalling.level);

    g_count = false;
    (void)sink;

    std::printf("  heap allocations across 6 watchdog calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "w8: zero heap allocations across all watchdog_update/reset calls (D-2)");
}

int main() {
    std::puts("=== voyager_watchdog_test (WD-A — ProgressWatchdog: goal-agnostic stall detector) ===");

    test_w1_escalation_and_cap();
    test_w2_movement_resets();
    test_w3_depth_progress_resets();
    test_w4_yield_resets();
    test_w5_no_intent_no_escalation();
    test_w6_goal_change_reanchors();
    test_w7_urgency_curve();
    test_w8_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_watchdog_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_watchdog_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
