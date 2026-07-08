// framework/holons/tests/test_zero_alloc.cpp
// Performance proof (HOLON_MASTER_PLAN immovable rule §0.4.2 / STRATEGIES §14):
// the work-assist hot path is ZERO-ALLOC. The Cooperation lives in caller
// storage; claim → work → complete → reduce → resolve allocates nothing.
//
// Method: override the basic global operator new/new[] with a counter that is
// armed ONLY around a single-threaded claim_loop run (the artifact hot path),
// so unrelated startup allocations are not counted. The Cooperation is on the
// stack (no over-aligned heap allocation), so the basic-new override suffices —
// the aligned forms are intentionally left to the default library.
//
// No asserts (NDEBUG strips them) — explicit checks return non-zero.
#include <phyriad/holons/Holons.hpp>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <span>

using namespace phyriad::holons;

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

void frag_sum(uint32_t lo, uint32_t hi, void* /*ctx*/, uint64_t* out,
              std::span<std::byte> /*scratch*/) noexcept {
    uint64_t s = 0;
    for (uint32_t i = lo; i < hi; ++i) s += i;
    *out = s;
}
void reduce_sum(void* /*ctx*/, std::span<const uint64_t> parts, uint64_t* fin) noexcept {
    uint64_t s = 0;
    for (uint64_t p : parts) s += p;
    *fin = s;
}
unsigned g_resolves = 0;
void on_resolve(void* /*ctx*/, uint64_t /*pid*/) noexcept { ++g_resolves; }

} // namespace

int main() {
    constexpr uint32_t N = 64;
    constexpr uint32_t F = 64;
    constexpr uint32_t M = 1'000'000;

    // Caller-owned shared mind on the STACK — no heap for the artifact itself.
    Cooperation<uint64_t, N> co;
    co.total_items     = M;
    co.total_fragments = F;
    co.frag_fn         = &frag_sum;
    co.reduce_fn       = &reduce_sum;
    uint64_t result    = 0;
    co.result_out      = &result;
    co.resolve_fn      = &on_resolve;
    co.seed_snapshot   = LoadSnapshot{ /*idle*/ 0u, /*total*/ 1u, /*mean*/ 0u };
    phyriad::hal::stat_store_relaxed(co.tasks_active, uint32_t{1});

    // Arm the counter strictly around the hot path.
    g_alloc_armed = true;
    claim_loop<uint64_t, N>(&co);
    g_alloc_armed = false;

    int failures = 0;
    if (g_alloc_count != 0ull) {
        std::printf("FAIL: %llu heap allocation(s) on the claim_loop hot path (want 0)\n",
                    g_alloc_count);
        ++failures;
    }
    const uint64_t expected = (static_cast<uint64_t>(M) * (M - 1u)) / 2u;
    if (result != expected) {
        std::printf("FAIL: reduced value wrong (%llu vs %llu)\n",
                    (unsigned long long)result, (unsigned long long)expected);
        ++failures;
    }
    if (g_resolves != 1u) {
        std::printf("FAIL: resolves=%u (want 1)\n", g_resolves);
        ++failures;
    }

    if (failures == 0) {
        std::printf("test_zero_alloc: OK (0 allocs on hot path, reduce correct)\n");
        return 0;
    }
    return 1;
}
// Made with my soul - Swately <3
