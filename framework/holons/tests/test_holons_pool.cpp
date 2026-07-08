// framework/holons/tests/test_holons_pool.cpp
// Block 4.2/4.3 acceptance (HOLON_MASTER_PLAN Phase 4 / STRATEGIES §7, §8, §9).
//
// End-to-end through a real PoolRuntime:
//   - try_submit_divisible → wait_result(parent) returns exactly ONE reduced
//     result; the K internal claim-tasks resolve no waiter (the parent resolves
//     once — observed via divisible_units_completed incrementing by exactly 1).
//   - reduced value correct (deterministic index-order reduce, §6.1).
//   - edge cases: M == 0 (identity), M below threshold (single fragment),
//     K > total_fragments (clamp), all complete without hanging (§9).
//
// No asserts (NDEBUG strips them) — explicit checks return non-zero.
#include <phyriad/pool/PoolRuntime.hpp>
#include <phyriad/pool/types/PoolConfig.hpp>
#include <phyriad/holons/Submit.hpp>
#include <phyriad/holons/Holons_make.hpp>
#include <phyriad/holons/DivisibleUnit.hpp>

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

// Submit one divisible unit, wait for it, check the reduced value + that the
// divisible-unit counter advanced by exactly one. Templated on N to exercise
// the partial_results[N] storage-bound clamp.
template <uint32_t N>
static bool run_unit_n(PoolRuntime& pool, uint32_t M, uint32_t max_par,
                       uint32_t min_frag, const char* what) {
    holons::DivisibleUnit<uint64_t, N> unit;
    holons::make_divisible<uint64_t, N>(unit, M, &frag_sum, &reduce_sum);

    const uint64_t before = pool.divisible_units_completed();

    uint64_t id = 0;
    const SubmitOutcome so =
        holons::try_submit_divisible(pool, unit, id, max_par, min_frag);
    if (so != SubmitOutcome::OK) {
        std::printf("FAIL: %s — submit outcome=%d\n", what, static_cast<int>(so));
        return false;
    }

    TaskResult r{};
    const WaitOutcome wo = pool.try_wait_result(id, r, 5s);
    if (wo != WaitOutcome::OK) {
        std::printf("FAIL: %s — wait outcome=%d (parent never resolved?)\n",
                    what, static_cast<int>(wo));
        return false;
    }
    if (r.status != TaskStatus::SUCCESS) {
        std::printf("FAIL: %s — status=%d\n", what, static_cast<int>(r.status));
        return false;
    }

    const uint64_t expected = (M == 0u) ? 0u
                            : (static_cast<uint64_t>(M) * (M - 1u)) / 2u;
    if (unit.result != expected) {
        std::printf("FAIL: %s — result=%llu expected=%llu\n", what,
                    (unsigned long long)unit.result, (unsigned long long)expected);
        return false;
    }

    const uint64_t after = pool.divisible_units_completed();
    if (after != before + 1u) {
        std::printf("FAIL: %s — divisible_units_completed advanced by %llu (want 1)\n",
                    what, (unsigned long long)(after - before));
        return false;
    }
    return true;
}

// Default N=64 convenience.
static bool run_unit(PoolRuntime& pool, uint32_t M, uint32_t max_par,
                     uint32_t min_frag, const char* what) {
    return run_unit_n<64>(pool, M, max_par, min_frag, what);
}

int main() {
    PoolConfig cfg{};
    cfg.cpu_short_workers = 4u;
    cfg.cpu_long_workers  = 2u;
    cfg.io_workers        = 0u;

    auto rt = PoolRuntime::create(cfg);
    if (!rt) { std::printf("FAIL: PoolRuntime::create\n"); return 1; }
    auto& pool = **rt;

    // Headline: a large divisible reduction, K = 4 hands.
    CHECK(run_unit(pool, /*M*/ 1'000'000u, /*max_par*/ 4u, /*min_frag*/ 1u,
                   "1M-element reduce, K=4"),
          "1M-element reduce");

    // K > fragments: tiny M below the useful-work threshold → one fragment,
    // K clamped; must still complete and reduce correctly (§9).
    CHECK(run_unit(pool, /*M*/ 500u, /*max_par*/ 8u, /*min_frag*/ 4096u,
                   "below-threshold single fragment, K clamped"),
          "single fragment K-clamp");

    // Empty range: identity reduce, resolves immediately (§9).
    CHECK(run_unit(pool, /*M*/ 0u, /*max_par*/ 4u, /*min_frag*/ 1u, "M==0 identity"),
          "M==0 identity");

    // Storage-bound clamp: tiny N with huge max_parallelism + min_frag=1 would
    // ask for far more fragments than N — must clamp to N (no overflow) and
    // still reduce correctly. (Scalability / safety at high parallelism.)
    CHECK((run_unit_n<8>(pool, /*M*/ 1'000'000u, /*max_par*/ 4096u, /*min_frag*/ 1u,
                         "frags clamped to small N=8")),
          "N-clamp at high parallelism");

    // Many small units back-to-back: each resolves exactly one waiter, counter
    // advances one-per-unit (no spurious claim-task resolutions).
    bool many_ok = true;
    for (int i = 0; i < 32 && many_ok; ++i)
        many_ok = run_unit(pool, /*M*/ 50'000u + static_cast<uint32_t>(i),
                           /*max_par*/ 6u, /*min_frag*/ 1u, "batch unit");
    CHECK(many_ok, "32 back-to-back units each resolve exactly one waiter");

    (void)pool.shutdown(2s);

    if (g_failures == 0) {
        std::printf("test_holons_pool: OK\n");
        return 0;
    }
    std::printf("test_holons_pool: %d failure(s)\n", g_failures);
    return 1;
}
// Made with my soul - Swately <3
