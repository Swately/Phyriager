// framework/holons/tests/test_late_join.cpp
// Late-join / spontaneous self-enrollment acceptance (STRATEGIES §8.2.2,
// FOUNDATION §8.2 — "individuals that are also one shared mind").
//
// THE PROPERTY UNDER TEST. A divisible unit is submitted with K = 1: exactly ONE
// armed claim-task. With the old fixed-K model that one worker would sweep the
// whole range alone (serial). With late-join, the unit publishes a "seeking help"
// pheromone on the pool's AssistBoard and the OTHER, idle workers spontaneously
// join the in-flight unit and donate compute — coordinated purely through the
// stigmergic field, with the lifetime gate living in the pool's stable memory so
// the latecomers cannot race the unit's destruction.
//
// HOW WE PROVE IT HONESTLY. Each thread that executes ≥1 fragment registers
// itself once (thread_local guard). Because only ONE claim-task was armed, any
// participant beyond the first MUST be a late-joiner. So:
//   participants >= 2   ⇔   spontaneous late-join happened.
// We also verify the reduced result equals an independent sequential reference —
// correctness must hold no matter how many hands joined (the claim_cursor still
// partitions the index space disjointly across armed + late-joining workers).
//
// This is a real behavioral test (TEST_AUDIT.md): the assertion measures actual
// late-join, not a mock. With the pool's default (spinning) workers, idle cores
// sniff the board within microseconds, so the >=2 outcome is reliable; if it ever
// regressed to serial, this test would fail — which is exactly its job.
//
// No asserts (NDEBUG strips them) — explicit checks set a failure count.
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

namespace {

struct Ctx { std::atomic<uint32_t> participants{0}; };

// Pure, deterministic per-item value. Same arithmetic on every path so the
// parallel reduce and the sequential reference agree bit-for-bit (uint64 wrap is
// fine — both sides wrap identically).
[[nodiscard]] inline uint64_t item_val(uint32_t i) noexcept {
    uint64_t x = static_cast<uint64_t>(i) * 2654435761ull + 1442695040888963407ull;
    return x >> 13;
}

// Fragment kernel: register this thread once (distinct-participant counter), then
// sum item_val over [lo, hi). Heavy enough (large M) that the single armed worker
// cannot finish before idle cores sniff the board and join.
void frag_work(uint32_t lo, uint32_t hi, void* ctx, uint64_t* out,
               std::span<std::byte> /*scratch*/) noexcept {
    thread_local bool counted = false;            // one unit per process → no stale reuse
    if (!counted) {
        counted = true;
        phyriad::hal::stat_fetch_add_relaxed(static_cast<Ctx*>(ctx)->participants, 1u);
    }
    uint64_t s = 0;
    for (uint32_t i = lo; i < hi; ++i) s += item_val(i);
    *out = s;
}

void reduce_sum(void* /*ctx*/, std::span<const uint64_t> parts, uint64_t* fin) noexcept {
    uint64_t s = 0;
    for (uint64_t p : parts) s += p;
    *fin = s;
}

} // namespace

int main() {
    PoolConfig cfg{};
    cfg.cpu_short_workers = 4u;
    cfg.cpu_long_workers  = 4u;
    cfg.io_workers        = 0u;

    auto rt = PoolRuntime::create(cfg);
    if (!rt) { std::printf("FAIL: PoolRuntime::create\n"); return 1; }
    auto& pool = **rt;

    const uint32_t workers = pool.cpu_worker_count();

    // Independent sequential reference for the SAME arithmetic.
    constexpr uint32_t M = 8'000'000u;
    uint64_t reference = 0;
    for (uint32_t i = 0; i < M; ++i) reference += item_val(i);

    // ── Submit with K = 1: ONE armed claim-task, all other workers idle ───────
    Ctx ctx{};
    holons::DivisibleUnit<uint64_t, 1024> unit;
    holons::make_divisible<uint64_t, 1024>(unit, M, &frag_work, &reduce_sum, &ctx);

    uint64_t id = 0;
    const SubmitOutcome so =
        holons::try_submit_divisible(pool, unit, id, /*max_par=*/1u, /*min_frag=*/1u);
    CHECK(so == SubmitOutcome::OK, "K=1 divisible submit");

    TaskResult r{};
    const WaitOutcome wo = pool.try_wait_result(id, r, 10s);
    CHECK(wo == WaitOutcome::OK, "K=1 unit resolves (no strand/hang)");
    CHECK(r.status == TaskStatus::SUCCESS, "K=1 unit status SUCCESS");
    CHECK(unit.result == reference, "reduced value correct under late-join");

    const uint32_t participants = phyriad::hal::stat_load_relaxed(ctx.participants);
    // The crux: only ONE claim-task was armed, so >1 distinct participant proves
    // idle workers spontaneously LATE-JOINED the in-flight unit.
    CHECK(participants >= 2u, "idle workers spontaneously late-joined (work-assist)");
    CHECK(participants <= workers, "no more participants than CPU workers");

    std::printf("  K=1 submit → %u/%u workers donated compute via late-join "
                "(result %s)\n",
                participants, workers,
                (unit.result == reference) ? "OK" : "MISMATCH");

    (void)pool.shutdown(3s);

    if (g_failures == 0) {
        std::printf("test_late_join: OK\n");
        return 0;
    }
    std::printf("test_late_join: %d failure(s)\n", g_failures);
    return 1;
}
// Made with my soul - Swately <3
