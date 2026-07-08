// framework/holons/tests/test_scratch_arena.cpp
// FR-HOLONS-1 acceptance (docs/canon/FR_HOLONS_IMPL.md §1.9): the per-worker
// scratch arena lets an allocation-heavy fragment fn run with ZERO allocation
// inside the frag, hands each concurrent runner a DISJOINT slice, and is a pure
// addition — a unit with no scratch behaves exactly as before.
//
// Four checks (the §1.9 list):
//   A. Allocation elimination — the same kernel run via the scratch path
//      allocates nothing inside the frag (a global new/new[] counter armed
//      strictly around a single-threaded claim_loop), while the pre-FR path
//      (frag allocates its own buffer) allocates > 0; both produce the SAME
//      reduced value (D-13 correctness oracle).
//   B. Back-compat of semantics — make_divisible with scratch_per_worker == 0
//      reproduces the pre-FR result bit-for-bit (frags get an empty span).
//   C. Disjointness — under real pool contention each runner stamps its whole
//      slice with a per-thread tag and re-reads it; any overlap (two runners
//      sharing a slice) flips a global flag. This is also the ThreadSanitizer
//      target (WSL2, setarch -R): a clean run validates single-writer-per-slice.
//
// Method for A mirrors test_zero_alloc: override the basic global new/new[] with
// a counter armed ONLY around the single-threaded run, so unrelated startup /
// pool allocations are not counted. Part A runs BEFORE any pool exists.
//
// No asserts (NDEBUG strips them) — explicit checks return non-zero.
#include <phyriad/holons/Holons.hpp>
#include <phyriad/holons/Submit.hpp>
#include <phyriad/pool/PoolRuntime.hpp>
#include <phyriad/pool/types/PoolConfig.hpp>

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <new>
#include <span>
#include <vector>

using namespace phyriad::holons;
using namespace std::chrono_literals;
namespace pool = phyriad::pool;

namespace {
unsigned long long g_alloc_count = 0;
bool               g_alloc_armed = false;
}

void* operator new(std::size_t n) {
    if (g_alloc_armed) ++g_alloc_count;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void* operator new[](std::size_t n) {
    if (g_alloc_armed) ++g_alloc_count;
    void* p = std::malloc(n ? n : 1);
    if (!p) throw std::bad_alloc();
    return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

namespace {

constexpr uint32_t kScratchElems     = 256u;                       // staging buffer width
constexpr uint32_t kScratchPerWorker = kScratchElems * sizeof(uint64_t);

// Allocation-HEAVY kernel via the SCRATCH path: stage [lo, hi) into the
// caller-provided slice (zero allocation), then sum. Falls back to a direct sum
// when no scratch was provided (empty span) — same partial either way.
void frag_scratch(uint32_t lo, uint32_t hi, void* /*ctx*/, uint64_t* out,
                  std::span<std::byte> scratch) noexcept {
    const uint32_t cap = static_cast<uint32_t>(scratch.size() / sizeof(uint64_t));
    if (cap == 0u) {                                   // empty span ⇒ direct sum
        uint64_t s = 0; for (uint32_t i = lo; i < hi; ++i) s += i; *out = s; return;
    }
    auto* buf = reinterpret_cast<uint64_t*>(scratch.data());
    for (uint32_t k = 0; k < cap; ++k) buf[k] = 0;
    for (uint32_t i = lo; i < hi; ++i) buf[(i - lo) % cap] += i;    // bucket then fold
    uint64_t s = 0; for (uint32_t k = 0; k < cap; ++k) s += buf[k];
    *out = s;
}

// Heap alloc/free laundered through opaque (noinline) helpers: the counting
// operator-new override still fires, but the compiler cannot pair the new with
// the delete across the call boundary, so its new/delete provenance analysis
// (-Wmismatched-new-delete, which our malloc/free-backed operators would
// otherwise trip) has nothing to flag.
[[gnu::noinline]] void* counted_alloc(std::size_t n) { return ::operator new(n); }
[[gnu::noinline]] void  counted_free(void* p) noexcept { ::operator delete(p); }

// The PRE-FR workaround: the frag has no working memory, so it ALLOCATES its own
// buffer every call. Same arithmetic ⇒ same partial as frag_scratch.
void frag_alloc(uint32_t lo, uint32_t hi, void* /*ctx*/, uint64_t* out,
                std::span<std::byte> /*scratch*/) noexcept {
    auto* buf = static_cast<uint64_t*>(counted_alloc(kScratchElems * sizeof(uint64_t)));
    for (uint32_t k = 0; k < kScratchElems; ++k) buf[k] = 0;
    for (uint32_t i = lo; i < hi; ++i) buf[(i - lo) % kScratchElems] += i;
    uint64_t s = 0; for (uint32_t k = 0; k < kScratchElems; ++k) s += buf[k];
    *out = s;
    counted_free(buf);
}

void reduce_sum(void* /*ctx*/, std::span<const uint64_t> parts, uint64_t* fin) noexcept {
    uint64_t s = 0; for (uint64_t p : parts) s += p; *fin = s;
}

// ── Disjointness probe (Part C) ──────────────────────────────────────────────
std::atomic<uint32_t> g_next_tag{1};     // unique nonzero tag per worker thread
std::atomic<bool>     g_overlap{false};  // set if any runner's slice was clobbered
thread_local uint8_t  t_tag = 0;

void frag_stamp(uint32_t lo, uint32_t hi, void* /*ctx*/, uint64_t* out,
                std::span<std::byte> scratch) noexcept {
    if (!scratch.empty()) {
        if (t_tag == 0u) t_tag = static_cast<uint8_t>(g_next_tag.fetch_add(1u));
        const uint8_t tag = t_tag;
        for (std::byte& b : scratch) b = std::byte{tag};
        // Re-read the whole slice: if a second runner shared it, its (different)
        // tag would show up here. Single-writer-per-slice ⇒ always intact; this
        // is a coarse net, with ThreadSanitizer the authoritative disjointness
        // check (a real overlap is a cross-thread data race on these bytes).
        for (std::byte b : scratch)
            if (static_cast<uint8_t>(b) != tag) { g_overlap.store(true); break; }
    }
    uint64_t s = 0; for (uint32_t i = lo; i < hi; ++i) s += i; *out = s;
}

// ── A: allocation elimination + correctness (single-threaded, no pool) ───────
// Drives claim_loop by hand (like test_zero_alloc) so the new/new[] counter can
// be armed strictly around the artifact hot path. Returns failure count.
int part_a() {
    constexpr uint32_t N = 64, F = 64, M = 1'000'000u;
    const uint64_t expected = (static_cast<uint64_t>(M) * (M - 1u)) / 2u;
    int failures = 0;

    // Caller-owned backing for ONE runner (single thread ⇒ slice_cap = 1).
    std::vector<uint64_t> backing(kScratchElems, 0u);
    const std::span<std::byte> bytes{ reinterpret_cast<std::byte*>(backing.data()),
                                      backing.size() * sizeof(uint64_t) };

    // SCRATCH path — make_divisible wires the arena; we set the dynamic fields by
    // hand (no submit) and run one claim_loop on this thread.
    DivisibleUnit<uint64_t, N> us;
    make_divisible<uint64_t, N>(us, M, &frag_scratch, &reduce_sum, nullptr,
                                bytes, kScratchPerWorker);
    us.coop.total_fragments = F;
    us.range.total_fragments = F;
    us.coop.slice_cap        = 1u;        // resolved by submit normally; manual here
    us.coop.seed_snapshot    = LoadSnapshot{ /*idle*/ 0u, /*total*/ 1u, /*mean*/ 0u };
    phyriad::hal::stat_store_relaxed(us.coop.tasks_active, uint32_t{1});

    g_alloc_count = 0; g_alloc_armed = true;
    claim_loop<uint64_t, N>(&us.coop);
    g_alloc_armed = false;

    if (g_alloc_count != 0ull) {
        std::printf("FAIL[A]: scratch path made %llu heap alloc(s) in the frag (want 0)\n",
                    g_alloc_count);
        ++failures;
    }
    if (us.result != expected) {
        std::printf("FAIL[A]: scratch reduce wrong (%llu vs %llu)\n",
                    (unsigned long long)us.result, (unsigned long long)expected);
        ++failures;
    }

    // PRE-FR path — the frag allocates; counter must observe > 0 (proves the
    // counter is live AND that the scratch path's 0 is meaningful). Same result.
    DivisibleUnit<uint64_t, N> ua;
    make_divisible<uint64_t, N>(ua, M, &frag_alloc, &reduce_sum);
    ua.coop.total_fragments = F;
    ua.range.total_fragments = F;
    phyriad::hal::stat_store_relaxed(ua.coop.tasks_active, uint32_t{1});
    ua.coop.seed_snapshot = LoadSnapshot{ 0u, 1u, 0u };

    g_alloc_count = 0; g_alloc_armed = true;
    claim_loop<uint64_t, N>(&ua.coop);
    g_alloc_armed = false;

    if (g_alloc_count == 0ull) {
        std::printf("FAIL[A]: pre-FR path made 0 allocs — counter not exercising the frag\n");
        ++failures;
    }
    if (ua.result != expected || ua.result != us.result) {
        std::printf("FAIL[A]: pre-FR/scratch results differ (%llu vs %llu)\n",
                    (unsigned long long)ua.result, (unsigned long long)us.result);
        ++failures;
    }

    if (failures == 0)
        std::printf("  [A] alloc-elimination OK (scratch=0 allocs, pre-FR=%s, results equal)\n",
                    "alloc>0");
    return failures;
}

// ── B + C: back-compat + disjointness under real pool contention ─────────────
int part_bc() {
    int failures = 0;
    constexpr uint32_t N = 256, M = 4'000'000u;
    const uint64_t expected = (static_cast<uint64_t>(M) * (M - 1u)) / 2u;

    pool::PoolConfig cfg{};
    cfg.cpu_short_workers = 4u;
    cfg.cpu_long_workers  = 4u;
    cfg.io_workers        = 0u;
    auto rt = pool::PoolRuntime::create(cfg);
    if (!rt) { std::printf("FAIL[BC]: PoolRuntime::create\n"); return 1; }
    auto& p = **rt;

    // B — scratch_per_worker == 0 reproduces the pre-FR result bit-for-bit.
    {
        DivisibleUnit<uint64_t, N> unit;
        make_divisible<uint64_t, N>(unit, M, &frag_stamp, &reduce_sum);   // {} , 0 default
        uint64_t id = 0;
        const pool::SubmitOutcome so =
            try_submit_divisible(p, unit, id, /*max_par*/ p.cpu_worker_count());
        pool::TaskResult r{};
        const bool ok = so == pool::SubmitOutcome::OK
                     && p.try_wait_result(id, r, 10s) == pool::WaitOutcome::OK
                     && r.status == pool::TaskStatus::SUCCESS;
        if (!ok || unit.result != expected) {
            std::printf("FAIL[B]: scratch-off run wrong (ok=%d result=%llu want %llu)\n",
                        (int)ok, (unsigned long long)unit.result, (unsigned long long)expected);
            ++failures;
        } else {
            std::printf("  [B] scratch_per_worker=0 reproduces the reference result\n");
        }
    }

    // C — scratch ON: every concurrent runner gets a disjoint slice. Backing is
    // sized for the worst case (up to 64 concurrent runners).
    {
        const uint32_t per_worker = 512u;
        std::vector<std::byte> backing(static_cast<std::size_t>(per_worker) * 64u);
        DivisibleUnit<uint64_t, N> unit;
        make_divisible<uint64_t, N>(unit, M, &frag_stamp, &reduce_sum, nullptr,
                                    std::span<std::byte>{backing}, per_worker);
        g_overlap.store(false);
        uint64_t id = 0;
        const pool::SubmitOutcome so =
            try_submit_divisible(p, unit, id, /*max_par*/ p.cpu_worker_count());
        pool::TaskResult r{};
        const bool ok = so == pool::SubmitOutcome::OK
                     && p.try_wait_result(id, r, 10s) == pool::WaitOutcome::OK
                     && r.status == pool::TaskStatus::SUCCESS;
        if (!ok || unit.result != expected) {
            std::printf("FAIL[C]: scratch-on run wrong (ok=%d result=%llu want %llu)\n",
                        (int)ok, (unsigned long long)unit.result, (unsigned long long)expected);
            ++failures;
        }
        if (g_overlap.load()) {
            std::printf("FAIL[C]: slice overlap detected — two runners shared a scratch slice\n");
            ++failures;
        }
        if (failures == 0)
            std::printf("  [C] disjoint slices under contention (no overlap, reduce correct)\n");
    }

    (void)p.shutdown(3s);
    return failures;
}

} // namespace

int main() {
    int failures = 0;
    failures += part_a();      // must run first: arms the global alloc counter
    failures += part_bc();

    if (failures == 0) {
        std::printf("test_scratch_arena: OK\n");
        return 0;
    }
    std::printf("test_scratch_arena: %d failure(s)\n", failures);
    return 1;
}
// Made with my soul - Swately <3
