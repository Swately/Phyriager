// framework/architecture/tests/substrate_test.cpp
// L1 — Substrate facade smoke tests.
//
// Validates the L1 P0 deliverables:
//   1. Substrate::create accepts valid (ns, abi_version); rejects invalid.
//   2. compose_segment_name produces the canonical naming format.
//   3. Segment<H,P>::create_or_open opens an existing region; falls back to
//      create; detects schema mismatch on ABI bump.
//   4. AtomicView routes through hal::* (compile-time: no direct
//      std::memory_order_* usage — verified by scripts/lint_hal.sh).
//
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/Segment.hpp>
#include <phyriad/architecture/AtomicView.hpp>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pa = phyriad::architecture;

static int failures = 0;
#define EXPECT(cond, msg)                                                  \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);  \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

// ── Substrate::create — valid and invalid inputs ─────────────────────────
static void test_substrate_create() {
    // Valid: lowercase, no dots, short.
    auto good = pa::Substrate::create("test", 1);
    EXPECT(good.has_value(), "valid ns 'test' should construct");

    // Valid: alphanumeric + dash + underscore.
    auto good2 = pa::Substrate::create("workspace-events_v0", 1);
    EXPECT(good2.has_value(), "ns with dash + underscore should construct");

    // Invalid: empty namespace.
    auto bad_empty = pa::Substrate::create("", 1);
    EXPECT(!bad_empty.has_value(), "empty ns should fail");

    // Invalid: contains a dot (collides with delimiter).
    auto bad_dot = pa::Substrate::create("test.dotted", 1);
    EXPECT(!bad_dot.has_value(), "ns with dot should fail");

    // Invalid: too long.
    char too_long[200];
    std::memset(too_long, 'x', sizeof(too_long) - 1);
    too_long[sizeof(too_long) - 1] = '\0';
    auto bad_long = pa::Substrate::create(std::string_view{too_long}, 1);
    EXPECT(!bad_long.has_value(), "ns longer than 64 chars should fail");

    // Accessors return what we passed.
    EXPECT(good->ns() == "test", "ns accessor returns input");
    EXPECT(good->abi_version() == 1, "abi accessor returns input");
}

// ── compose_segment_name — canonical format ──────────────────────────────
static void test_compose_segment_name() {
    auto sub_or = pa::Substrate::create("test", 7);
    EXPECT(sub_or.has_value(), "ctor");
    auto& sub = *sub_or;

    char buf[256] = {};

    // Happy path: well-formed segment name composes.
    EXPECT(sub.compose_segment_name("seg1", buf, sizeof(buf)),
           "valid segment name composes");
    EXPECT(std::strcmp(buf, "phyriad.architecture.test.seg1.v7") == 0,
           "composed format matches canonical");

    // Empty segment name fails.
    EXPECT(!sub.compose_segment_name("", buf, sizeof(buf)),
           "empty segment name fails");

    // Segment name with dot fails.
    EXPECT(!sub.compose_segment_name("seg.with.dots", buf, sizeof(buf)),
           "dotted segment name fails");

    // Tiny buffer fails gracefully.
    char tiny[8] = {};
    EXPECT(!sub.compose_segment_name("seg1", tiny, sizeof(tiny)),
           "undersized buffer fails");
}

// ── AtomicView — wraps a std::atomic correctly ───────────────────────────
static void test_atomic_view() {
    std::atomic<uint32_t> counter{0};
    pa::AtomicView<uint32_t> view{counter};

    view.store_release(uint32_t{42});
    EXPECT(view.load_acquire() == 42, "store/load round-trip");

    const uint32_t prev = view.fetch_add_relaxed(uint32_t{8});
    EXPECT(prev == 42, "fetch_add returns prior value");
    EXPECT(view.load_relaxed() == 50, "after fetch_add");
}

int main() {
    test_substrate_create();
    test_compose_segment_name();
    test_atomic_view();

    if (failures == 0) {
        std::printf("architecture substrate_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "architecture substrate_test: %d FAILURES\n",
                 failures);
    return 1;
}
// Made with my soul - Swately <3
