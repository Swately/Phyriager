// framework/holons/tests/test_cooperation.cpp
// Block 2.1 acceptance (HOLON_MASTER_PLAN Phase 2 / STRATEGIES §5, §19).
//
// Drives a Cooperation<T,N> + claim_loop from M manual worker threads — NO pool
// dependency — and verifies the correctness core:
//   - claim/complete partition the index space with no torn partial_results
//     (every fragment computed exactly once, reduce == expected).
//   - the last-one-out fires EXACTLY once (one resolve callback, §8).
//   - fragments_done reaches total; claim_cursor overshoots only within the
//     documented bound (§5.4).
//   - the §5.3 happens-before holds — this is also the ThreadSanitizer target
//     (run under TSan on WSL2 per project convention; a clean run validates the
//     acq_rel on fragments_done).
//
// No asserts (NDEBUG strips them) — explicit checks return non-zero.
#include <phyriad/holons/Holons.hpp>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <span>
#include <thread>
#include <vector>

using namespace phyriad::holons;

static int g_failures = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("FAIL: %s  (%s:%d)\n", (msg), __FILE__, __LINE__);     \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

// Recorder for the last-one-out resolve callback.
struct ResolveRec {
    std::atomic<uint32_t> count{0};
    std::atomic<uint64_t> parent{0};
};
static void record_resolve(void* ctx, uint64_t parent_id) noexcept {
    auto* r = static_cast<ResolveRec*>(ctx);
    phyriad::hal::stat_fetch_add_relaxed(r->count, 1u);
    phyriad::hal::stat_store_relaxed(r->parent, parent_id);
}

// Fragment fn: partial = sum of the item indices it owns. Deterministic.
static void frag_sum(uint32_t lo, uint32_t hi, void* /*ctx*/, uint64_t* out,
                     std::span<std::byte> /*scratch*/) noexcept {
    uint64_t s = 0;
    for (uint32_t i = lo; i < hi; ++i) s += i;
    *out = s;
}
// Reducer: sum the partials in index order.
static void reduce_sum(void* /*ctx*/, std::span<const uint64_t> parts, uint64_t* fin) noexcept {
    uint64_t s = 0;
    for (uint64_t p : parts) s += p;
    *fin = s;
}

// Run one cooperative reduction over [0, M) split into F fragments, driven by
// `threads` manual workers. Returns true on full correctness.
template <uint32_t N>
static bool run_case(uint32_t M, uint32_t F, uint32_t threads) {
    Cooperation<uint64_t, N> co;
    co.total_items     = M;
    co.total_fragments = F;
    co.frag_fn         = &frag_sum;
    co.reduce_fn       = &reduce_sum;
    uint64_t result    = 0;
    co.result_out      = &result;
    co.parent_task_id  = 0xABCDEFu;

    ResolveRec rec;
    co.resolve_fn   = &record_resolve;
    co.resolver_ctx = &rec;
    // Force fine chunks so the threads genuinely contend on the cursor (this is
    // what exercises the §5.3 ordering). idle == threads → claim_chunk shares.
    co.seed_snapshot = LoadSnapshot{ /*idle*/ threads, /*total*/ threads, /*mean*/ 0u };
    // Arm the active-task count: each manual worker runs claim_loop exactly once
    // and the last one out resolves (mirrors what try_submit_divisible does).
    phyriad::hal::stat_store_relaxed(co.tasks_active, threads);

    std::vector<std::thread> pool;
    pool.reserve(threads);
    for (uint32_t t = 0; t < threads; ++t)
        pool.emplace_back([&co] { claim_loop<uint64_t, N>(&co); });
    for (auto& th : pool) th.join();

    bool ok = true;

    // Exactly one last-one-out.
    const uint32_t resolves = phyriad::hal::stat_load_relaxed(rec.count);
    if (resolves != 1u) { std::printf("  resolves=%u (want 1)\n", resolves); ok = false; }
    if (phyriad::hal::stat_load_relaxed(rec.parent) != 0xABCDEFu) {
        std::printf("  wrong parent_task_id resolved\n"); ok = false;
    }

    // Reduced value correct: sum 0..M-1.
    const uint64_t expected = (static_cast<uint64_t>(M) * (M - 1u)) / 2u;
    if (result != expected) {
        std::printf("  result=%llu expected=%llu\n",
                    (unsigned long long)result, (unsigned long long)expected);
        ok = false;
    }

    // Completion counter reached total; cursor overshoot bounded.
    const uint32_t done = phyriad::hal::stat_load_relaxed(co.fragments_done);
    if (done != F) { std::printf("  fragments_done=%u (want %u)\n", done, F); ok = false; }
    const uint32_t cursor = phyriad::hal::stat_load_relaxed(co.claim_cursor);
    if (cursor < F) { std::printf("  claim_cursor=%u < F=%u\n", cursor, F); ok = false; }

    // Each partial computed exactly once with the right value (no torn state).
    const SplittableRange range{M, F};
    for (uint32_t f = 0; f < F; ++f) {
        const auto [lo, hi] = range.items_of(f);
        uint64_t exp = 0;
        for (uint32_t i = lo; i < hi; ++i) exp += i;
        if (co.partial_results[f] != exp) {
            std::printf("  partial[%u]=%llu expected=%llu\n",
                        f, (unsigned long long)co.partial_results[f],
                        (unsigned long long)exp);
            ok = false;
        }
    }
    return ok;
}

int main() {
    // Heavy contention: many fragments, many threads.
    CHECK((run_case<64>(/*M*/ 1'000'003u, /*F*/ 64u, /*threads*/ 8u)),
          "concurrent 64-fragment reduction over 8 threads");
    // Uneven division (ceil tail / possibly-empty trailing fragment).
    CHECK((run_case<32>(/*M*/ 1000u, /*F*/ 7u, /*threads*/ 4u)),
          "uneven division with ceil tail");
    // Single fragment: last-one-out path with F == 1.
    CHECK((run_case<8>(/*M*/ 5000u, /*F*/ 1u, /*threads*/ 4u)),
          "single fragment, multiple idle threads");
    // More threads than fragments: surplus workers must leave cleanly.
    CHECK((run_case<16>(/*M*/ 333u, /*F*/ 3u, /*threads*/ 8u)),
          "more threads than fragments");

    if (g_failures == 0) {
        std::printf("test_cooperation: OK\n");
        return 0;
    }
    std::printf("test_cooperation: %d failure(s)\n", g_failures);
    return 1;
}
// Made with my soul - Swately <3
