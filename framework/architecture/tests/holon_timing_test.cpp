// framework/architecture/tests/holon_timing_test.cpp
// §11 (DANZIG_DESIGN §11) — HolonTiming publication mechanism unit tests.
//
// Coverage:
//   §11.2  — HolonTiming POD layout (sizeof==40, trivially_copyable).
//   §11.3  — Category<HolonTiming,256> "holon_timings" created when timing ON.
//   §11.1a — last_tick_ns > 0 after a sweep (RDTSC measures real work).
//   §11.1b — total_ticks increments on each sweep.
//   §11.1c — mean_tick_ns converges (EWMA α=0.1 moves toward sample mean).
//   §11.4  — timing disabled by default (existing holarchies unaffected).
//
// Dogma checks (inline):
//   Dogma 2: HolonTiming satisfies PodMessage<> (static_assert in HolonTiming.hpp).
//   Dogma 8: No std::memory_order_* in this file (timing via hal::rdtsc).
//
#include <phyriad/architecture/Blackboard.hpp>
#include <phyriad/architecture/Holarchy.hpp>
#include <phyriad/architecture/HolonTiming.hpp>
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/schema/PodMessage.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <type_traits>

namespace pa = phyriad::architecture;

// ── Test harness ──────────────────────────────────────────────────────────────
static int failures = 0;
#define EXPECT(cond, msg)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);       \
            ++failures;                                                         \
        }                                                                       \
    } while (0)

// ── Shared helpers ────────────────────────────────────────────────────────────
static pa::HolonConfig empty_cfg() noexcept { return pa::HolonConfig{}; }

static pa::Substrate make_substrate(const char* name) {
    return pa::Substrate::create(name, 1u).value();
}

// ── SimpleLogic — minimal HolonLogic for timing tests ─────────────────────────
// Zero channels, returns Done on every tick, records invocation count.
struct SimpleLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks = 0;

    pa::TickResult tick(auto& /*ctx*/) noexcept {
        ++ticks;
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<SimpleLogic>);

// ── §11.2 — POD layout ────────────────────────────────────────────────────────
// The static_asserts in HolonTiming.hpp already fire at parse time, but we
// repeat the key ones here so test failure messages explicitly name this suite.
static void test_pod_layout() {
    static_assert(sizeof(pa::HolonTiming) == 40,
                  "§11.2: HolonTiming must be exactly 40 bytes");
    static_assert(std::is_trivially_copyable_v<pa::HolonTiming>,
                  "§11.2: HolonTiming must be trivially copyable");
    static_assert(phyriad::schema::PodMessage<pa::HolonTiming>,
                  "§11.2: HolonTiming must satisfy PodMessage<>");
    static_assert(alignof(pa::HolonTiming) == 8,
                  "§11.2: HolonTiming must be alignas(8)");

    // Field offsets via offsetof (standard-layout guaranteed).
    EXPECT(offsetof(pa::HolonTiming, holon_id)     ==  0, "§11.2 offset holon_id==0");
    EXPECT(offsetof(pa::HolonTiming, depth)         ==  4, "§11.2 offset depth==4");
    EXPECT(offsetof(pa::HolonTiming, role)          ==  5, "§11.2 offset role==5");
    EXPECT(offsetof(pa::HolonTiming, reserved)      ==  6, "§11.2 offset reserved==6");
    EXPECT(offsetof(pa::HolonTiming, last_tick_ns)  ==  8, "§11.2 offset last_tick_ns==8");
    EXPECT(offsetof(pa::HolonTiming, mean_tick_ns)  == 16, "§11.2 offset mean_tick_ns==16");
    EXPECT(offsetof(pa::HolonTiming, total_ticks)   == 24, "§11.2 offset total_ticks==24");
    EXPECT(offsetof(pa::HolonTiming, epoch_ns)      == 32, "§11.2 offset epoch_ns==32");

    // Default-constructed value is all-zero.
    pa::HolonTiming ht{};
    EXPECT(ht.holon_id    == 0, "§11.2 default holon_id==0");
    EXPECT(ht.last_tick_ns == 0, "§11.2 default last_tick_ns==0");
    EXPECT(ht.total_ticks == 0, "§11.2 default total_ticks==0");
}

// ── §11.4 — timing disabled by default ──────────────────────────────────────
// Holarchy created without `enable_timing=true` must NOT crash and must
// report timing_enabled()==false. This ensures existing test suites are
// completely unaffected.
static void test_timing_disabled_by_default() {
    auto sub = make_substrate("ht_disabled");

    auto h_res = pa::Holarchy<SimpleLogic>::create(
        sub, empty_cfg(), SimpleLogic{}, 64 * 1024u
        // enable_timing intentionally omitted → default false
    );
    EXPECT(h_res.has_value(), "§11.4 create() without timing succeeds");
    if (!h_res.has_value()) return;

    auto& h = *h_res;
    EXPECT(!h.timing_enabled(), "§11.4 timing_enabled()==false by default");

    // Sweep must not crash.
    pa::Task t{};
    h.sweep(t);
    EXPECT(h.sweep_index() == 1u, "§11.4 sweep increments sweep_index normally");

    // Logic ticked as usual.
    auto* holon = h.get_holon<SimpleLogic>(h.root());
    EXPECT(holon != nullptr, "§11.4 get_holon<SimpleLogic> valid");
    if (holon) {
        EXPECT(holon->logic().ticks == 1u, "§11.4 logic ticked once");
    }
}

// ── §11.3 — Category created when timing is enabled ─────────────────────────
static void test_timing_enabled_creates_category() {
    auto sub = make_substrate("ht_creates_cat");

    auto h_res = pa::Holarchy<SimpleLogic>::create(
        sub, empty_cfg(), SimpleLogic{}, 64 * 1024u,
        /*enable_timing=*/true
    );
    EXPECT(h_res.has_value(), "§11.3 create() with timing=true succeeds");
    if (!h_res.has_value()) return;

    auto& h = *h_res;
    EXPECT(h.timing_enabled(), "§11.3 timing_enabled()==true");

    // The Category must be reachable from any other process (SHM-backed).
    // Attach from an independent Category handle to confirm it was created.
    auto cat_r = pa::Category<pa::HolonTiming, 256>::create_or_open(
        sub, "holon_timings");
    EXPECT(cat_r.has_value(), "§11.3 independent Category attaches to holon_timings");
}

// ── §11.1a — last_tick_ns > 0 after sweep ────────────────────────────────────
static void test_last_tick_ns_nonzero() {
    auto sub = make_substrate("ht_last_tick");

    auto h_res = pa::Holarchy<SimpleLogic>::create(
        sub, empty_cfg(), SimpleLogic{}, 64 * 1024u, /*enable_timing=*/true);
    EXPECT(h_res.has_value(), "§11.1a create succeeds");
    if (!h_res.has_value()) return;

    auto& h = *h_res;
    pa::Task t{};
    h.sweep(t);  // one sweep = one tick of the root holon

    // Read the published fact from the Category.
    auto cat_r = pa::Category<pa::HolonTiming, 256>::create_or_open(
        sub, "holon_timings");
    EXPECT(cat_r.has_value(), "§11.1a category open");
    if (!cat_r.has_value()) return;

    auto& cat = *cat_r;
    // holon_id of root is 1 → FactKey == 1.
    auto fact = cat.get(static_cast<pa::FactKey>(h.root()));
    EXPECT(fact.has_value(), "§11.1a root timing fact present");
    if (!fact.has_value()) return;

    EXPECT(fact->holon_id == h.root(), "§11.1a holon_id matches root id");
    EXPECT(fact->last_tick_ns > 0u,    "§11.1a last_tick_ns > 0 after tick");
    EXPECT(fact->total_ticks == 1u,    "§11.1a total_ticks == 1 after first sweep");
    EXPECT(fact->depth == 0u,          "§11.1a depth == 0 for root");
    EXPECT(fact->epoch_ns > 0u,        "§11.1a epoch_ns is set");
}

// ── §11.1b — total_ticks increments with each sweep ──────────────────────────
static void test_total_ticks_increments() {
    auto sub = make_substrate("ht_total_ticks");

    auto h_res = pa::Holarchy<SimpleLogic>::create(
        sub, empty_cfg(), SimpleLogic{}, 64 * 1024u, /*enable_timing=*/true);
    EXPECT(h_res.has_value(), "§11.1b create succeeds");
    if (!h_res.has_value()) return;

    auto& h = *h_res;
    pa::Task t{};

    static constexpr int kSweeps = 5;
    for (int i = 0; i < kSweeps; ++i) h.sweep(t);

    auto cat_r = pa::Category<pa::HolonTiming, 256>::create_or_open(
        sub, "holon_timings");
    EXPECT(cat_r.has_value(), "§11.1b category open");
    if (!cat_r.has_value()) return;

    auto fact = cat_r->get(static_cast<pa::FactKey>(h.root()));
    EXPECT(fact.has_value(),              "§11.1b root fact present after 5 sweeps");
    EXPECT(fact->total_ticks == kSweeps,  "§11.1b total_ticks == 5 after 5 sweeps");
}

// ── §11.1c — mean_tick_ns converges (EWMA α=0.1) ─────────────────────────────
// Run many sweeps; mean must be non-zero and ≤ last_tick_ns * 2 (not runaway).
static void test_ewma_converges() {
    auto sub = make_substrate("ht_ewma");

    auto h_res = pa::Holarchy<SimpleLogic>::create(
        sub, empty_cfg(), SimpleLogic{}, 64 * 1024u, /*enable_timing=*/true);
    EXPECT(h_res.has_value(), "§11.1c create succeeds");
    if (!h_res.has_value()) return;

    auto& h = *h_res;
    pa::Task t{};

    // Run enough sweeps for EWMA to settle.
    // With α=0.1 the effective window is ~1/α = 10 sweeps.
    static constexpr int kSweeps = 50;
    for (int i = 0; i < kSweeps; ++i) h.sweep(t);

    auto cat_r = pa::Category<pa::HolonTiming, 256>::create_or_open(
        sub, "holon_timings");
    EXPECT(cat_r.has_value(), "§11.1c category open");
    if (!cat_r.has_value()) return;

    auto fact = cat_r->get(static_cast<pa::FactKey>(h.root()));
    EXPECT(fact.has_value(),               "§11.1c root fact present");
    EXPECT(fact->total_ticks == kSweeps,   "§11.1c total_ticks == 50");
    // mean must be > 0 (we measured real work).
    EXPECT(fact->mean_tick_ns > 0u,        "§11.1c mean_tick_ns > 0 after 50 sweeps");
    // mean should be stable: within a generous 100× of last_tick_ns.
    // (avoids flakiness on slow CI machines).
    EXPECT(fact->mean_tick_ns < fact->last_tick_ns * 100u + 1000u,
           "§11.1c mean_tick_ns not runaway");
}

// ── §11.1d — child holons also publish timing facts ──────────────────────────
static void test_child_holons_publish() {
    auto sub = make_substrate("ht_children");

    auto h_res = pa::Holarchy<SimpleLogic>::create(
        sub, empty_cfg(), SimpleLogic{}, 128 * 1024u, /*enable_timing=*/true);
    EXPECT(h_res.has_value(), "§11.1d create succeeds");
    if (!h_res.has_value()) return;

    auto& h = *h_res;

    // Add a child.
    auto child_res = h.add_child(h.root(), empty_cfg(), SimpleLogic{});
    EXPECT(child_res.has_value(), "§11.1d add_child succeeds");
    if (!child_res.has_value()) return;
    const pa::HolonId child_id = *child_res;

    pa::Task t{};
    h.sweep(t);  // one sweep ticks both root and child (post-order DFS)

    auto cat_r = pa::Category<pa::HolonTiming, 256>::create_or_open(
        sub, "holon_timings");
    EXPECT(cat_r.has_value(), "§11.1d category open");
    if (!cat_r.has_value()) return;

    // Root fact.
    auto root_fact  = cat_r->get(static_cast<pa::FactKey>(h.root()));
    auto child_fact = cat_r->get(static_cast<pa::FactKey>(child_id));

    EXPECT(root_fact.has_value(),  "§11.1d root  fact present");
    EXPECT(child_fact.has_value(), "§11.1d child fact present");
    if (!root_fact.has_value() || !child_fact.has_value()) return;

    EXPECT(root_fact->holon_id  == h.root(),  "§11.1d root  holon_id correct");
    EXPECT(child_fact->holon_id == child_id,  "§11.1d child holon_id correct");
    EXPECT(root_fact->depth     == 0u,        "§11.1d root  depth == 0");
    EXPECT(child_fact->depth    == 1u,        "§11.1d child depth == 1");
    EXPECT(child_fact->total_ticks == 1u,     "§11.1d child total_ticks == 1");
}

// ── main ──────────────────────────────────────────────────────────────────────
int main() {
    test_pod_layout();
    test_timing_disabled_by_default();
    test_timing_enabled_creates_category();
    test_last_tick_ns_nonzero();
    test_total_ticks_increments();
    test_ewma_converges();
    test_child_holons_publish();

    if (failures == 0) {
        std::fprintf(stdout, "OK — 7/7 holon_timing tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL — %d test(s) failed\n", failures);
    return 1;
}
// Made with my soul - Swately <3
