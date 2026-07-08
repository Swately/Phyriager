// framework/holons/tests/test_granularity.cpp
// Block 3.1 acceptance (HOLON_MASTER_PLAN Phase 3 / STRATEGIES §3, §19).
//
// The dynamic granularity controller is a pure function — tested here against a
// MOCK LoadSnapshot, no pool dependency. The model is GUIDED SELF-SCHEDULING
// (Polychronopoulos & Kuck):
//   - seed_fragments OVER-DECOMPOSES: it returns the finest split the
//     useful-work threshold (min_fragment_items) allows. Fine fragments are
//     cheap for holons (a fragment is a fetch_add claim, not a pool task), and
//     fine seeding is what lets the shared cursor balance a clustered hot region.
//   - claim_chunk shrinks geometrically with the remainder: coarse early (low
//     coordination overhead), fine in the tail (good load balance). Never 0,
//     never above the remainder.
//
// No asserts (NDEBUG strips them) — explicit checks return non-zero.
#include <phyriad/holons/Granularity.hpp>
#include <cstdint>
#include <cstdio>

using namespace phyriad::holons;

static int g_failures = 0;
#define CHECK(cond, msg)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            std::printf("FAIL: %s  (%s:%d)\n", (msg), __FILE__, __LINE__);     \
            ++g_failures;                                                      \
        }                                                                      \
    } while (0)

int main() {
    // ── seed_fragments OVER-DECOMPOSES to the useful-work threshold ──────────
    {
        GranularityPolicy p{ /*min_fragment_items*/ 4096u, /*max_parallelism*/ 0u };
        LoadSnapshot s{ 0u, 16u, 0u };
        // ceil(1e6 / 4096) = 245 — finest split that keeps each fragment >= 4096 items.
        CHECK(seed_fragments(1'000'000u, p, s) == 245u,
              "seed_fragments over-decomposes to ceil(M/min_fragment_items)");
    }
    // The load snapshot must NOT change the fragment count (it only affects the
    // claim chunk); the seed is purely the useful-work-threshold split.
    {
        GranularityPolicy p{ 4096u, 0u };
        const uint32_t a = seed_fragments(1'000'000u, p, LoadSnapshot{ 0u, 16u, 50u });
        const uint32_t b = seed_fragments(1'000'000u, p, LoadSnapshot{ 8u, 16u, 10u });
        CHECK(a == b, "seed is independent of the load snapshot (guided chunking adapts, not the seed)");
    }
    // Below the threshold → a single fragment (holons adds nothing — honesty §0.3.1).
    {
        GranularityPolicy p{ 4096u, 0u };
        CHECK(seed_fragments(2000u, p, LoadSnapshot{}) == 1u,
              "tiny M below threshold → a single fragment");
    }
    // Empty range → 0.
    CHECK(seed_fragments(0u, GranularityPolicy{1u,0u}, LoadSnapshot{}) == 0u,
          "M==0 must seed 0 fragments");
    // min_fragment_items == 0/1 → finest possible (one fragment per item).
    CHECK(seed_fragments(500u, GranularityPolicy{1u,0u}, LoadSnapshot{}) == 500u,
          "min_fragment_items<=1 → one fragment per item");
    CHECK(seed_fragments(500u, GranularityPolicy{100u,0u}, LoadSnapshot{}) == 5u,
          "ceil(500/100) = 5 fragments");

    // ── claim_chunk: guided self-scheduling ──────────────────────────────────
    // ceil(remaining / (P * kGuidedFactor)).
    {
        LoadSnapshot s{ /*idle*/ 0u, /*total*/ 8u, 0u };  // P=8, G=8 → denom 64
        CHECK(claim_chunk(256u, s) == 4u, "ceil(256/64) = 4");
        CHECK(claim_chunk(64u,  s) == 1u, "ceil(64/64) = 1");
        CHECK(claim_chunk(1u,   s) == 1u, "ceil(1/64) = 1");
        CHECK(claim_chunk(0u,   s) == 1u, "claim_chunk never returns 0");
    }
    // Guided property: the chunk is non-increasing as the remainder shrinks, and
    // never exceeds the remainder.
    {
        LoadSnapshot s{ 0u, 8u, 0u };
        uint32_t prev = claim_chunk(10000u, s);
        for (uint32_t rem = 9000u; rem >= 1u; rem = (rem > 100u ? rem - 100u : rem - 1u)) {
            const uint32_t c = claim_chunk(rem, s);
            CHECK(c >= 1u, "chunk >= 1 while work remains");
            CHECK(c <= rem, "chunk never exceeds the remainder");
            CHECK(c <= prev, "chunk is non-increasing as the remainder shrinks (guided)");
            prev = c;
            if (rem == 1u) break;
        }
    }
    // More workers → finer chunks (more hands share the same remainder).
    {
        const uint32_t few = claim_chunk(1024u, LoadSnapshot{ 0u, 4u, 0u });
        const uint32_t many = claim_chunk(1024u, LoadSnapshot{ 0u, 16u, 0u });
        CHECK(many <= few, "more workers → finer (or equal) chunks");
    }

    if (g_failures == 0) {
        std::printf("test_granularity: OK\n");
        return 0;
    }
    std::printf("test_granularity: %d failure(s)\n", g_failures);
    return 1;
}
// Made with my soul - Swately <3
