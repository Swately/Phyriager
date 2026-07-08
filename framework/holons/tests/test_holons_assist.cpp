// framework/holons/tests/test_holons_assist.cpp
// Block 4.4 acceptance (HOLON_MASTER_PLAN Phase 4 / STRATEGIES §4, §11).
//
// Injects worker imbalance (half the CPU workers tied up on long busy tasks),
// then submits a large divisible unit and verifies it COMPLETES CORRECTLY and
// promptly — i.e. the free workers self-enroll and assist the live unit, and
// the busy workers join at a fragment boundary once their long task finishes,
// rather than the unit stranding on one worker.
//
// This is a deterministic CORRECTNESS test (TEST_AUDIT.md: unit-test stable,
// not a stress test). The QUANTITATIVE imbalance-ratio improvement vs an
// assist-disabled run is a benchmark concern (Phase 5 / pool_vs_taskflow_divisible),
// not a CI gate — measuring a ratio here would be flaky.
//
// No asserts (NDEBUG strips them) — explicit checks return non-zero.
#include <phyriad/pool/PoolRuntime.hpp>
#include <phyriad/pool/types/PoolConfig.hpp>
#include <phyriad/holons/Submit.hpp>
#include <phyriad/holons/Holons_make.hpp>
#include <phyriad/holons/DivisibleUnit.hpp>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <span>
#include <vector>

using namespace phyriad::pool;
using namespace std::chrono_literals;
namespace holons = phyriad::holons;

static int g_failures = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("FAIL: %s  (%s:%d)\n", (msg), __FILE__, __LINE__);     \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

static std::atomic<uint64_t> g_sink{0};   // DCE sink; atomic so concurrent hogs are race-free

// A long busy task (~30 ms) that ties up a worker — the imbalance injector.
static void hog_fn(void* /*ctx*/) noexcept {
    const auto deadline = std::chrono::steady_clock::now() + 30ms;
    uint64_t acc = 0;
    while (std::chrono::steady_clock::now() < deadline) {
        for (int i = 0; i < 1024; ++i) acc += static_cast<uint64_t>(i) * 2654435761u;
    }
    phyriad::hal::stat_fetch_add_relaxed(g_sink, acc);
}

static void frag_sum(uint32_t lo, uint32_t hi, void* /*ctx*/, uint64_t* out,
                     std::span<std::byte> /*scratch*/) noexcept {
    uint64_t s = 0;
    for (uint32_t i = lo; i < hi; ++i) s += i;
    *out = s;
}
static void reduce_sum(void* /*ctx*/, std::span<const uint64_t> parts, uint64_t* fin) noexcept {
    uint64_t s = 0;
    for (uint64_t p : parts) s += p;
    *fin = s;
}

int main() {
    PoolConfig cfg{};
    cfg.cpu_short_workers = 4u;
    cfg.cpu_long_workers  = 4u;
    cfg.io_workers        = 0u;
    // Exercise the opt-in occupancy-aware spillover path (the CPU_LONG hogs can
    // spill to idle short workers) — so the in-flight counter machinery is
    // covered under the sanitizers and concurrent contention.
    cfg.enable_cross_group_spillover = true;

    auto rt = PoolRuntime::create(cfg);
    if (!rt) { std::printf("FAIL: PoolRuntime::create\n"); return 1; }
    auto& pool = **rt;

    const uint32_t workers = pool.cpu_worker_count();
    const uint32_t hogs    = workers / 2u;   // tie up half the workers

    // ── Inject imbalance: occupy half the workers with long busy tasks ───────
    std::vector<uint64_t> hog_ids;
    hog_ids.reserve(hogs);
    for (uint32_t i = 0; i < hogs; ++i) {
        Task t{};
        t.fn = &hog_fn;
        t.kind = TaskKind::CPU_LONG;
        uint64_t id = 0;
        if (pool.try_submit(t, id) == SubmitOutcome::OK) hog_ids.push_back(id);
    }

    // ── Submit a large divisible unit asking for all hands ───────────────────
    holons::DivisibleUnit<uint64_t, 64> unit;
    holons::make_divisible<uint64_t, 64>(unit, /*items*/ 4'000'000u, &frag_sum, &reduce_sum);

    uint64_t id = 0;
    const SubmitOutcome so =
        holons::try_submit_divisible(pool, unit, id, /*max_par*/ workers, /*min_frag*/ 1u);
    CHECK(so == SubmitOutcome::OK, "divisible submit under imbalance");

    // The free hands sweep most of the range immediately; the busy workers join
    // their claim-task at a fragment boundary after the hog finishes. Either
    // way it must complete well within this generous deadline (the hog is 30 ms).
    TaskResult r{};
    const auto t0 = std::chrono::steady_clock::now();
    const WaitOutcome wo = pool.try_wait_result(id, r, 10s);
    const auto elapsed = std::chrono::steady_clock::now() - t0;

    CHECK(wo == WaitOutcome::OK, "unit resolves under imbalance (no strand/hang)");
    CHECK(r.status == TaskStatus::SUCCESS, "unit status SUCCESS under imbalance");

    const uint64_t M = 4'000'000u;
    const uint64_t expected = (M * (M - 1u)) / 2u;
    CHECK(unit.result == expected, "reduced value correct under imbalance");

    std::printf("  unit completed in %lld ms under %u/%u busy workers\n",
                (long long)std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(),
                hogs, workers);

    // Drain the hogs so shutdown is clean.
    for (uint64_t hid : hog_ids) { TaskResult hr{}; (void)pool.try_wait_result(hid, hr, 2s); }

    (void)pool.shutdown(3s);

    if (g_failures == 0) {
        std::printf("test_holons_assist: OK\n");
        return 0;
    }
    std::printf("test_holons_assist: %d failure(s)\n", g_failures);
    return 1;
}
// Made with my soul - Swately <3
