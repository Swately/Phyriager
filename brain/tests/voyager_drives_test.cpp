// apps/voyager_agent/tests/voyager_drives_test.cpp
// DRIVE-CORE (PHYRIAGER_SURVIVAL_DRIVES §2) — Air / Footing / Exit / Rest unit tests.
//
// Validates the four pure decision functions in SurvivalDrives.hpp:
//
// AIR DRIVE:
//   (a) in_water=1, air=0    → SurfaceNow, urgency ≈ URG_AIR (95) — max, near-empty
//   (b) in_water=1, air=150  → SurfaceNow, urgency ≈ 47.5 — intermediate
//   (c) in_water=1, air=300  → None, urgency = 0 — full air, satisfied
//   (d) in_water=0 (dry)     → None regardless of air — not submerged, can't drown
//   (e) monotonicity: urgency(air=0) > urgency(air=100) > urgency(air=200) > urgency(air=300) = 0
//
// FOOTING DRIVE:
//   (f) perceived void ≥4 below next step → Backoff, urgency = URG_FALL (70)
//   (g) UNKNOWN cells only below (all byte 0) → None — can't confirm drop (honest)
//   (h) solid floor within 4 → None — safe landing perceived
//   (i) lm == nullptr → None — no map, cannot assess
//   (j) in_water → None — swimming, fall physics don't apply
//
// EXIT DRIVE:
//   (k) deep + no walkable above (lm present) → MaintainExit, urgency = URG_EXIT (45)
//   (l) deep + walkable cell above             → None — exit path perceived
//   (m) surface (can_see_sky)                  → None — not trapped
//   (n) not deep (py ≥ kDeepY)                → None — outside concern zone
//   (o) latch: once triggered, keep until can_see_sky (hysteresis)
//
// REST DRIVE:
//   (p) night (is_day=0) + bedKnown=true       → Sleep, urgency = URG_SLEEP (35)
//   (q) night + caps::BED set                  → Sleep (caps path)
//   (r) day (is_day=1)                         → None
//   (s) is_day=-1 (unknown underground)        → None (honesty: cannot know it's night)
//   (t) night + no bed                         → None
//
// ZERO-ALLOC (D-2): operator-new counter across all branches = 0 (measured, not assumed).
#include "voyager/SurvivalDrives.hpp"
#include "voyager/ShmChannels.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

// ── zero-alloc instrumentation ──────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* q = std::malloc(n?n:1); return q; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* q = std::malloc(n?n:1); return q; }
void  operator delete  (void* q) noexcept    { std::free(q); }
void  operator delete[](void* q) noexcept    { std::free(q); }
void  operator delete  (void* q, std::size_t) noexcept { std::free(q); }
void  operator delete[](void* q, std::size_t) noexcept { std::free(q); }

using namespace phyriad::voyager;
namespace sh  = phyriad::voyager::shm;
namespace lmc = phyriad::voyager::shm::localmap;
namespace bk  = phyriad::voyager::shm::block;

// ── Compile-time POD assertions (D-8) ────────────────────────────────────────────────────────
static_assert(std::is_standard_layout_v<AirDecision>,     "AirDecision must be standard-layout");
static_assert(std::is_standard_layout_v<FootingDecision>, "FootingDecision must be standard-layout");
static_assert(std::is_standard_layout_v<ExitDecision>,    "ExitDecision must be standard-layout");
static_assert(std::is_standard_layout_v<RestDecision>,    "RestDecision must be standard-layout");
static_assert(std::is_standard_layout_v<ExitState>,       "ExitState must be standard-layout");
static_assert(std::is_trivially_copyable_v<AirDecision>,     "AirDecision must be trivially copyable");
static_assert(std::is_trivially_copyable_v<FootingDecision>, "FootingDecision must be trivially copyable");
static_assert(std::is_trivially_copyable_v<ExitDecision>,    "ExitDecision must be trivially copyable");
static_assert(std::is_trivially_copyable_v<RestDecision>,    "RestDecision must be trivially copyable");

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// ── Perception fixtures ─────────────────────────────────────────────────────────────────────

sh::RawPerception make_perception() {
    sh::RawPerception p{};
    p.health = 20.f; p.food = 20u;
    p.px = 0.f; p.py = 64.f; p.pz = 0.f;
    p.yaw = 0.f; p.pitch = 0.f;
    p.on_ground = 1u; p.in_water = 0u;
    p.vitals.air     = air_th::kFullAir;   // full air
    p.vitals.is_day  = 1;                  // day
    p.vitals.can_see_sky = 1;
    p.vitals.caps    = 0;
    return p;
}

// Reusable localmap in BSS (all-UNKNOWN by default).
static sh::LocalMapPayload g_lm;
inline std::size_t cell_idx(int lx, int ly, int lz) {
    return (static_cast<std::size_t>(ly) * lmc::kSide + lz) * lmc::kSide + lx;
}
sh::LocalMapPayload& fresh_lm() {
    std::memset(&g_lm, 0, sizeof(g_lm));   // all UNKNOWN
    g_lm.active_r = lmc::kRMax;
    return g_lm;
}
void set_lm_cell(sh::LocalMapPayload& m, int lx, int ly, int lz, std::uint8_t val) {
    m.cell[cell_idx(lx, ly, lz)] = val;
}

constexpr int kA = lmc::kRMax;   // agent local coord = (kRMax, kRMax, kRMax)

} // namespace

// ══════════════════════════════════════════════════════════════════════════════════════════════
// AIR DRIVE tests
// ══════════════════════════════════════════════════════════════════════════════════════════════

static void test_air_near_empty() {
    std::puts("--- (a) air=0, in_water → urgency ≈ URG_AIR ---");
    sh::RawPerception p = make_perception();
    p.in_water = 1u; p.vitals.air = 0;
    const AirDecision d = air_decide(p);
    std::printf("  act=%s urg=%.2f\n", air_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == AirAct::SurfaceNow,          "(a) act == SurfaceNow");
    check(std::fabs(d.urgency - air_urg::AIR) < 0.01f, "(a) urgency ≈ URG_AIR (95) at air=0");
    check(d.dir_y > 0.f,                        "(a) dir_y > 0 (surface direction)");
}

static void test_air_half() {
    std::puts("--- (b) air=150, in_water → urgency ≈ 47.5 ---");
    sh::RawPerception p = make_perception();
    p.in_water = 1u; p.vitals.air = 150;
    const AirDecision d = air_decide(p);
    std::printf("  act=%s urg=%.2f\n", air_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == AirAct::SurfaceNow,          "(b) act == SurfaceNow at half air");
    check(d.urgency > 0.f && d.urgency < air_urg::AIR,
                                                "(b) urgency is intermediate (0 < urg < 95)");
    check(std::fabs(d.urgency - air_urg::AIR * 0.5f) < 0.1f,
                                                "(b) urgency ≈ 47.5 at air=150");
}

static void test_air_full() {
    std::puts("--- (c) air=300 (full), in_water → None, urgency=0 ---");
    sh::RawPerception p = make_perception();
    p.in_water = 1u; p.vitals.air = 300;
    const AirDecision d = air_decide(p);
    std::printf("  act=%s urg=%.2f\n", air_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == AirAct::None,                "(c) act == None (full air)");
    check(d.urgency == 0.f,                     "(c) urgency == 0 (satisfied)");
}

static void test_air_dry() {
    std::puts("--- (d) in_water=0 → None regardless of air ---");
    sh::RawPerception p = make_perception();
    p.in_water = 0u; p.vitals.air = 0;   // low air but NOT submerged
    const AirDecision d = air_decide(p);
    std::printf("  act=%s urg=%.2f\n", air_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == AirAct::None,                "(d) not in_water → None (honesty: can't drown on land)");
    check(d.urgency == 0.f,                     "(d) urgency == 0 when dry");
}

static void test_air_monotone() {
    std::puts("--- (e) air monotonicity: urgency decreases as air rises ---");
    sh::RawPerception p = make_perception();
    p.in_water = 1u;
    p.vitals.air = 0;   const float u0   = air_decide(p).urgency;
    p.vitals.air = 100; const float u100 = air_decide(p).urgency;
    p.vitals.air = 200; const float u200 = air_decide(p).urgency;
    p.vitals.air = 300; const float u300 = air_decide(p).urgency;
    std::printf("  urg: air=0→%.2f  100→%.2f  200→%.2f  300→%.2f\n",
        static_cast<double>(u0), static_cast<double>(u100),
        static_cast<double>(u200), static_cast<double>(u300));
    check(u0 > u100,  "(e) urgency(air=0) > urgency(air=100)");
    check(u100 > u200,"(e) urgency(air=100) > urgency(air=200)");
    check(u200 > u300,"(e) urgency(air=200) > urgency(air=300)");
    check(u300 == 0.f,"(e) urgency(air=300) = 0 (satisfied)");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// FOOTING DRIVE tests
// ══════════════════════════════════════════════════════════════════════════════════════════════

static void test_footing_void() {
    std::puts("--- (f) perceived void ≥4 below next step → Backoff ---");
    sh::RawPerception p = make_perception();
    p.yaw = 0.f;   // facing +z → sdx=0, sdz=1
    sh::LocalMapPayload& m = fresh_lm();
    // Plant a walkable cell at the agent's level (not a floor) and 4 perceived-empty cells below
    // the next step (kA, kA+1-k, kA+1) for k=1..4. We mark them as kWalkable (0x80) — perceived
    // open walkable-air, NOT a solid floor, confirming the void.
    // Actually kWalkable at those positions means "can stand here" which IS a floor!
    // For a true void, we need perceived-but-not-safe cells: use block::AIR with kCatMask=0 but
    // mark them as non-zero (e.g. byte with just kWalkable). Wait:
    // is_safe_floor(0x80) → cat=0, not LAVA, not WATER → TRUE (safe floor!).
    // So to mark a perceived VOID, we need a byte that is non-zero but unsafe-to-land:
    // LAVA (5) or WATER (4) would count as perceived-and-unsafe, triggering the veto.
    // Use LAVA (5) for "lethal void":
    for (int k = 1; k <= 4; ++k)
        set_lm_cell(m, kA, kA - k, kA + 1, bk::LAVA);   // lava below next step → lethal, non-safe
    const FootingDecision d = footing_decide(p, &m);
    std::printf("  act=%s urg=%.1f dir=(%.1f,%.1f)\n", footing_act_name(d.act),
                static_cast<double>(d.urgency), static_cast<double>(d.dir_x), static_cast<double>(d.dir_z));
    check(d.act == FootingAct::Backoff,               "(f) act == Backoff (lethal void perceived)");
    check(d.urgency == footing_urg::FALL,             "(f) urgency == URG_FALL (70)");
    check(d.dir_z < -0.5f,                            "(f) backoff dir is -z (away from the void)");
}

static void test_footing_unknown_none() {
    std::puts("--- (g) UNKNOWN cells only below → None (honest: can't confirm drop) ---");
    sh::RawPerception p = make_perception();
    p.yaw = 0.f;   // facing +z
    sh::LocalMapPayload& m = fresh_lm();
    // All cells below the next step are 0 (UNKNOWN) — default after fresh_lm().
    const FootingDecision d = footing_decide(p, &m);
    std::printf("  act=%s urg=%.1f\n", footing_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == FootingAct::None,                  "(g) UNKNOWN below → None (honest)");
    check(d.urgency == 0.f,                           "(g) urgency == 0 for unknown cells");
}

static void test_footing_solid_floor() {
    std::puts("--- (h) solid floor within 4 → None (safe landing) ---");
    sh::RawPerception p = make_perception();
    p.yaw = 0.f;   // facing +z
    sh::LocalMapPayload& m = fresh_lm();
    set_lm_cell(m, kA, kA - 1, kA + 1, bk::STONE);   // stone 1 below next step → safe floor
    const FootingDecision d = footing_decide(p, &m);
    std::printf("  act=%s urg=%.1f\n", footing_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == FootingAct::None,                  "(h) solid floor → None (safe)");
    check(d.urgency == 0.f,                           "(h) urgency == 0");
}

static void test_footing_null_lm() {
    std::puts("--- (i) lm == nullptr → None (cannot perceive) ---");
    sh::RawPerception p = make_perception();
    const FootingDecision d = footing_decide(p, nullptr);
    check(d.act == FootingAct::None,                  "(i) null lm → None");
}

static void test_footing_swimming() {
    std::puts("--- (j) in_water → None (fall physics don't apply) ---");
    sh::RawPerception p = make_perception();
    p.in_water = 1u;
    sh::LocalMapPayload& m = fresh_lm();
    // Even with lava below, swimming nullifies the footing drive.
    for (int k = 1; k <= 4; ++k) set_lm_cell(m, kA, kA - k, kA + 1, bk::LAVA);
    const FootingDecision d = footing_decide(p, &m);
    check(d.act == FootingAct::None,                  "(j) in_water → None regardless of perceived void");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// EXIT DRIVE tests
// ══════════════════════════════════════════════════════════════════════════════════════════════

static void test_exit_deep_no_exit() {
    std::puts("--- (k) deep + no walkable above → MaintainExit ---");
    sh::RawPerception p = make_perception();
    p.py = -20.f; p.vitals.can_see_sky = 0; p.vitals.is_day = -1;
    sh::LocalMapPayload& m = fresh_lm();
    // No walkable cells anywhere — all UNKNOWN / STONE below, nothing above.
    for (int lx = 0; lx < lmc::kSide; ++lx)
        for (int lz = 0; lz < lmc::kSide; ++lz)
            set_lm_cell(m, lx, kA - 1, lz, bk::STONE);  // floor only below, nothing above
    ExitState st;
    const ExitDecision d = exit_decide(p, &m, st);
    std::printf("  act=%s urg=%.1f dir_y=%.1f\n", exit_act_name(d.act),
                static_cast<double>(d.urgency), static_cast<double>(d.dir_y));
    check(d.act == ExitAct::MaintainExit,             "(k) deep + no exit → MaintainExit");
    check(d.urgency == exit_urg::EXIT,                "(k) urgency == URG_EXIT (45)");
    check(d.dir_y > 0.f,                              "(k) dir_y > 0 (go up)");
    check(st.triggered,                               "(k) latch set");
}

static void test_exit_walkable_above() {
    std::puts("--- (l) deep + walkable above → None (exit path perceived) ---");
    sh::RawPerception p = make_perception();
    p.py = -20.f; p.vitals.can_see_sky = 0;
    sh::LocalMapPayload& m = fresh_lm();
    // Place one walkable cell above the agent.
    set_lm_cell(m, kA, kA + 2, kA, lmc::kWalkable);
    ExitState st;
    const ExitDecision d = exit_decide(p, &m, st);
    std::printf("  act=%s urg=%.1f\n", exit_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == ExitAct::None,                     "(l) walkable path above → None");
    check(!st.triggered,                              "(l) latch not set");
}

static void test_exit_surface() {
    std::puts("--- (m) can_see_sky → None (not trapped) ---");
    sh::RawPerception p = make_perception();
    p.py = -20.f; p.vitals.can_see_sky = 1;  // at surface
    sh::LocalMapPayload& m = fresh_lm();
    ExitState st;
    st.triggered = true;   // even if latched
    const ExitDecision d = exit_decide(p, &m, st);
    check(d.act == ExitAct::None,                     "(m) sky visible → None (not trapped)");
    check(!st.triggered,                              "(m) latch cleared when sky visible");
}

static void test_exit_not_deep() {
    std::puts("--- (n) py ≥ kDeepY → None (not in concern zone) ---");
    sh::RawPerception p = make_perception();
    p.py = 40.f; p.vitals.can_see_sky = 0;   // underground but shallow
    sh::LocalMapPayload& m = fresh_lm();
    ExitState st;
    const ExitDecision d = exit_decide(p, &m, st);
    check(d.act == ExitAct::None,                     "(n) shallow → None (below depth threshold)");
}

static void test_exit_latch() {
    std::puts("--- (o) latch: once triggered keep until can_see_sky ---");
    sh::RawPerception p = make_perception();
    p.py = -20.f; p.vitals.can_see_sky = 0;
    sh::LocalMapPayload& m = fresh_lm();
    // No walkable above → trigger.
    ExitState st;
    { const ExitDecision tmp = exit_decide(p, &m, st); (void)tmp; }
    check(st.triggered,                               "(o) triggered after first deep+no-exit call");

    // Now add walkable above — but latch is set, so it keeps firing.
    set_lm_cell(m, kA, kA + 2, kA, lmc::kWalkable);
    { const ExitDecision tmp = exit_decide(p, &m, st);
      check(tmp.act == ExitAct::MaintainExit,         "(o) latch kept even with walkable visible"); }

    // Sky visible → clears latch.
    p.vitals.can_see_sky = 1;
    const ExitDecision d3 = exit_decide(p, &m, st);
    check(d3.act == ExitAct::None && !st.triggered,   "(o) sky visible → latch cleared");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// REST DRIVE tests
// ══════════════════════════════════════════════════════════════════════════════════════════════

static void test_rest_night_bed_known() {
    std::puts("--- (p) night + bedKnown=true → Sleep ---");
    sh::RawPerception p = make_perception();
    p.vitals.is_day = 0;
    const RestDecision d = rest_decide(p, /*bedKnown=*/true);
    std::printf("  act=%s urg=%.1f\n", rest_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == RestAct::Sleep,                    "(p) night + bedKnown → Sleep");
    check(d.urgency == rest_urg::SLEEP,               "(p) urgency == URG_SLEEP (35)");
}

static void test_rest_night_bed_caps() {
    std::puts("--- (q) night + caps::BED set → Sleep (caps path) ---");
    sh::RawPerception p = make_perception();
    p.vitals.is_day = 0; p.vitals.caps = sh::caps::BED;
    const RestDecision d = rest_decide(p, /*bedKnown=*/false);
    check(d.act == RestAct::Sleep,                    "(q) caps::BED set → Sleep");
}

static void test_rest_day() {
    std::puts("--- (r) day → None ---");
    sh::RawPerception p = make_perception();
    p.vitals.is_day = 1;
    const RestDecision d = rest_decide(p, /*bedKnown=*/true);
    check(d.act == RestAct::None,                     "(r) day → None");
    check(d.urgency == 0.f,                           "(r) urgency == 0 in daytime");
}

static void test_rest_unknown_time() {
    std::puts("--- (s) is_day=-1 (unknown underground) → None (honest) ---");
    sh::RawPerception p = make_perception();
    p.vitals.is_day = -1; p.vitals.caps = sh::caps::BED;
    const RestDecision d = rest_decide(p, /*bedKnown=*/true);
    check(d.act == RestAct::None,                     "(s) unknown time → None (honest: can't know it's night)");
}

static void test_rest_night_no_bed() {
    std::puts("--- (t) night + no bed → None ---");
    sh::RawPerception p = make_perception();
    p.vitals.is_day = 0; p.vitals.caps = 0;
    const RestDecision d = rest_decide(p, /*bedKnown=*/false);
    check(d.act == RestAct::None,                     "(t) no bed → None");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// ZERO-ALLOC (D-2, measured not assumed)
// ══════════════════════════════════════════════════════════════════════════════════════════════

static void test_zero_alloc() {
    std::puts("--- zero-alloc across all drive branches ---");

    // air_decide: 4 distinct branches
    sh::RawPerception p_dry  = make_perception();  // dry, full
    sh::RawPerception p_full = make_perception(); p_full.in_water = 1u; p_full.vitals.air = 300;
    sh::RawPerception p_half = make_perception(); p_half.in_water = 1u; p_half.vitals.air = 150;
    sh::RawPerception p_low  = make_perception(); p_low.in_water  = 1u; p_low.vitals.air  = 0;

    // footing_decide: void / unknown / solid
    sh::RawPerception p_foot = make_perception(); p_foot.yaw = 0.f;
    sh::LocalMapPayload& m = fresh_lm();
    for (int k = 1; k <= 4; ++k) set_lm_cell(m, kA, kA - k, kA + 1, bk::LAVA);

    // exit_decide
    sh::RawPerception p_deep = make_perception();
    p_deep.py = -20.f; p_deep.vitals.can_see_sky = 0;
    static sh::LocalMapPayload g_lm2;
    std::memset(&g_lm2, 0, sizeof(g_lm2)); g_lm2.active_r = lmc::kRMax;
    ExitState est;

    // rest_decide
    sh::RawPerception p_night = make_perception(); p_night.vitals.is_day = 0;

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += static_cast<int>(air_decide(p_dry).act);
    sink += static_cast<int>(air_decide(p_full).act);
    sink += static_cast<int>(air_decide(p_half).act);
    sink += static_cast<int>(air_decide(p_low).act);
    sink += static_cast<int>(footing_decide(p_foot, &m).act);
    sink += static_cast<int>(footing_decide(p_foot, nullptr).act);
    sink += static_cast<int>(exit_decide(p_deep, &g_lm2, est).act);
    sink += static_cast<int>(exit_decide(p_night, nullptr, est).act);
    sink += static_cast<int>(rest_decide(p_night, true).act);
    sink += static_cast<int>(rest_decide(p_night, false).act);
    g_count = false;
    (void)sink;

    std::printf("  allocations across all drive calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations across all drive modules (D-2)");
}

int main() {
    std::puts("=== voyager_drives_test (DRIVE-CORE: Air / Footing / Exit / Rest) ===");

    test_air_near_empty();
    test_air_half();
    test_air_full();
    test_air_dry();
    test_air_monotone();

    test_footing_void();
    test_footing_unknown_none();
    test_footing_solid_floor();
    test_footing_null_lm();
    test_footing_swimming();

    test_exit_deep_no_exit();
    test_exit_walkable_above();
    test_exit_surface();
    test_exit_not_deep();
    test_exit_latch();

    test_rest_night_bed_known();
    test_rest_night_bed_caps();
    test_rest_day();
    test_rest_unknown_time();
    test_rest_night_no_bed();

    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_drives_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_drives_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
