// framework/architecture/tests/blackboard_test.cpp
// L2b (P2) — Blackboard correctness suite.
//
// Coverage matches BLACKBOARD_DESIGN.md §10 test plan:
//   §10.1  POD layout assertions (compile-time).
//   §10.2  Single-thread correctness:
//            - put / get round-trip
//            - overwrite (same key, new fact)
//            - remove → get returns nullopt
//            - TTL expiry → get returns nullopt
//            - ResourceExhausted when all slots taken
//            - kInvalidFactKey rejected on put
//   §10.4  Multi-attacher single-process: a second Category handle to
//            the same name reads the first handle's puts (in-process
//            stand-in for cross-process; ipc::ShmRegion is the same
//            mechanism either way).
//          Schema-mismatch: attaching with a different Fact type to the
//            same name returns SchemaMismatch.
//
// The heavy multi-thread / multi-reader stress validation (§10.3) is in
// blackboard_stress_test.cpp, gated by PHYRIAD_BUILD_STRESS_TESTS so CI
// stays fast.
//

#include <phyriad/architecture/Blackboard.hpp>
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/architecture/detail/BlackboardDetail.hpp>

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

namespace pa  = phyriad::architecture;
namespace pad = phyriad::architecture::detail;

// ─────────────────────────────────────────────────────────────────────────────
// Compile-time POD layout assertions per BLACKBOARD_DESIGN §10.1
// ─────────────────────────────────────────────────────────────────────────────
static_assert(sizeof(pad::BlackboardSlot)               == 256u);
static_assert(alignof(pad::BlackboardSlot)              == 128u);
static_assert(sizeof(pad::BlackboardCategoryHeader)     == 128u);
static_assert(alignof(pad::BlackboardCategoryHeader)    == 128u);
static_assert(sizeof(pad::BlackboardPayload<64>)        == 64u * 256u);
static_assert(alignof(pad::BlackboardPayload<64>)       == 128u);
static_assert(std::is_standard_layout_v<pad::BlackboardSlot>);
static_assert(std::is_standard_layout_v<pad::BlackboardCategoryHeader>);
static_assert(std::is_trivially_copyable_v<pad::BlackboardPayload<64>>);

// ─────────────────────────────────────────────────────────────────────────────
// Test fact types
// ─────────────────────────────────────────────────────────────────────────────
struct WorkspaceFsState {
    uint64_t dirty_files;
    uint64_t total_files;
    uint32_t branch_hash;
    uint32_t reserved;
};
static_assert(phyriad::schema::PodMessage<WorkspaceFsState>);
static_assert(sizeof(WorkspaceFsState) == 24);

struct AlternateFact {
    uint64_t a;
    uint64_t b;
    uint64_t c;
    uint64_t d;  // different layout from WorkspaceFsState → different schema_hash
};
static_assert(phyriad::schema::PodMessage<AlternateFact>);

// ─────────────────────────────────────────────────────────────────────────────
// Test harness
// ─────────────────────────────────────────────────────────────────────────────
static int failures = 0;
#define EXPECT(cond, msg)                                                  \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);  \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

// Give each test a unique namespace so SHM regions don't collide across
// repeated runs on the same machine (POSIX shm_unlink fires on owner
// drop, but Windows handle ref-counting can lag).
static std::string make_ns(const char* tag) {
    using namespace std::chrono;
    const auto ts = duration_cast<nanoseconds>(
        steady_clock::now().time_since_epoch()).count();
    char buf[64];
    std::snprintf(buf, sizeof(buf), "bbt-%s-%lld",
                  tag, static_cast<long long>(ts) & 0xFFFFFF);
    return buf;
}

// ── §10.2 put/get round-trip + overwrite ─────────────────────────────────────
static void test_put_get_roundtrip() {
    auto sub = pa::Substrate::create(make_ns("rt"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 64>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open should succeed");
    if (!cat) return;

    WorkspaceFsState f1{10, 100, 0xCAFEBABE, 0};
    EXPECT(cat->put(1, f1), "put(1, f1) should succeed");

    auto got = cat->get(1);
    EXPECT(got.has_value(), "get(1) returns a value");
    EXPECT(got && got->dirty_files == 10, "get(1).dirty_files == 10");
    EXPECT(got && got->branch_hash == 0xCAFEBABE, "get(1).branch_hash matches");

    // Overwrite same key.
    WorkspaceFsState f2{20, 200, 0xDEADBEEF, 0};
    EXPECT(cat->put(1, f2), "put(1, f2) overwrites");
    auto got2 = cat->get(1);
    EXPECT(got2 && got2->dirty_files == 20, "overwrite reflected");
    EXPECT(got2 && got2->branch_hash == 0xDEADBEEF, "overwrite branch_hash");

    // Different key coexists.
    WorkspaceFsState f3{30, 300, 0xAB12, 0};
    EXPECT(cat->put(2, f3), "put(2, f3) succeeds alongside");
    EXPECT(cat->get(2).has_value(), "get(2) still readable");
    EXPECT(cat->get(1).has_value(), "get(1) still readable after put(2)");
    EXPECT(cat->live_count() == 2, "live_count == 2");
}

// ── §10.2 remove → get returns nullopt ───────────────────────────────────────
static void test_remove() {
    auto sub = pa::Substrate::create(make_ns("rm"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 32>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open");

    EXPECT(cat->put(1, {1, 2, 0xA, 0}), "put before remove");
    EXPECT(cat->get(1).has_value(), "key present before remove");
    EXPECT(cat->remove(1), "remove returns true for present key");
    EXPECT(!cat->get(1).has_value(), "get(1) returns nullopt after remove");

    // Re-insert into a (now tombstoned) slot.
    EXPECT(cat->put(1, {3, 4, 0xB, 0}), "put(1) succeeds into tombstoned slot");
    auto got = cat->get(1);
    EXPECT(got && got->dirty_files == 3, "re-put visible after re-attach");

    // remove of a key never present returns false (no error).
    EXPECT(!cat->remove(42), "remove(non-existent) returns false");
}

// ── §10.2 TTL expiry ─────────────────────────────────────────────────────────
static void test_ttl_expiry() {
    auto sub = pa::Substrate::create(make_ns("ttl"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 16>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open");

    EXPECT(cat->put(7, {7, 7, 7, 0}, /*ttl=*/1), "put with TTL=1s");
    EXPECT(cat->get(7).has_value(), "get within TTL window returns value");
    EXPECT(cat->live_count() == 1, "live_count counts TTL-valid entry");

    // Wait past the TTL.
    std::this_thread::sleep_for(std::chrono::milliseconds(1100));

    EXPECT(!cat->get(7).has_value(), "get past TTL returns nullopt");
    EXPECT(cat->live_count() == 0, "live_count excludes expired entry");

    // Slot is now reusable.
    EXPECT(cat->put(7, {8, 8, 8, 0}, /*ttl=*/0), "put without TTL reuses expired slot");
    auto got = cat->get(7);
    EXPECT(got && got->dirty_files == 8, "fresh fact visible after expiry");
}

// ── §10.2 ResourceExhausted when full ────────────────────────────────────────
static void test_full_returns_resource_exhausted() {
    constexpr std::size_t kCap = 8;
    auto sub = pa::Substrate::create(make_ns("full"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, kCap>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open");

    for (uint64_t i = 1; i <= kCap; ++i) {
        EXPECT(cat->put(i, {i, i * 10, 0, 0}), "fills slot");
    }
    EXPECT(cat->live_count() == kCap, "live_count == capacity");

    // Next put should fail with ResourceExhausted.
    EXPECT(!cat->put(kCap + 1, {99, 99, 99, 0}),
           "put(extra) fails when full");
    EXPECT(cat->last_error() == phyriad::ErrorCode::ResourceExhausted,
           "last_error == ResourceExhausted");

    // Removing one frees a slot.
    EXPECT(cat->remove(1), "remove frees a slot");
    EXPECT(cat->put(kCap + 1, {99, 99, 99, 0}),
           "put succeeds after remove");
}

// ── §10.2 kInvalidFactKey rejected ───────────────────────────────────────────
static void test_invalid_fact_key_rejected() {
    auto sub = pa::Substrate::create(make_ns("ikey"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 16>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open");

    EXPECT(!cat->put(pa::kInvalidFactKey, {0, 0, 0, 0}),
           "put(kInvalidFactKey) is rejected");
    EXPECT(cat->last_error() == phyriad::ErrorCode::InvalidArgument,
           "last_error == InvalidArgument");

    // get / remove on kInvalidFactKey return nullopt / false without error.
    EXPECT(!cat->get(pa::kInvalidFactKey).has_value(),
           "get(kInvalidFactKey) returns nullopt");
    EXPECT(!cat->remove(pa::kInvalidFactKey),
           "remove(kInvalidFactKey) returns false");
}

// ── snapshot returns per-slot-consistent live entries ────────────────────────
static void test_snapshot() {
    auto sub = pa::Substrate::create(make_ns("snap"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 32>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open");

    for (uint64_t k = 1; k <= 5; ++k) {
        EXPECT(cat->put(k, {k, k * 10, static_cast<uint32_t>(k), 0}),
               "snapshot setup put");
    }
    EXPECT(cat->live_count() == 5, "live_count == 5");

    pa::FactKey      keys[16] = {};
    WorkspaceFsState facts[16] = {};
    const auto n = cat->snapshot(keys, facts, 16);
    EXPECT(n == 5, "snapshot returns 5 entries");

    // Spot-check: every returned (key, fact) pair must satisfy
    // facts[i].dirty_files == keys[i] (per the setup loop).
    for (std::size_t i = 0; i < n; ++i) {
        EXPECT(keys[i] >= 1 && keys[i] <= 5, "key in expected range");
        EXPECT(facts[i].dirty_files == keys[i],
               "fact.dirty_files matches setup invariant");
    }

    // Snapshot with a buffer smaller than the live count tops out at max.
    const auto n_small = cat->snapshot(keys, facts, 3);
    EXPECT(n_small == 3, "snapshot caps at max");
}

// ── for_each iterates every live (key, fact) ────────────────────────────────
// Same semantics as snapshot() but the consumer receives the live pairs via
// a callback (no pre-sized output buffer). Closes the IM_REAL §9 Entry -17
// open item for hash-keyed-fact iteration.
static void test_for_each() {
    auto sub = pa::Substrate::create(make_ns("foreach"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 32>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open (for_each)");

    // Publish 7 facts at non-sequential keys (mimic FNV1a-style sparseness).
    const uint64_t test_keys[7] = {
        1u, 42u, 1000u, 1234567u, 7u, 99u, 0xCAFEBABEull
    };
    for (uint64_t k : test_keys) {
        EXPECT(cat->put(k, {k, k * 10u,
                            static_cast<uint32_t>(k & 0xFFu), 0u}),
               "for_each setup put");
    }
    EXPECT(cat->live_count() == 7u, "live_count == 7 before for_each");

    // Accumulate observed keys + invariants. Lambda is explicitly noexcept
    // so the static_assert inside Category::for_each passes.
    pa::FactKey seen_keys[8] = {};
    uint64_t    seen_dirty[8] = {};
    std::size_t hits = 0;
    const auto n_visited = cat->for_each(
        [&](pa::FactKey k, const WorkspaceFsState& f) noexcept {
            if (hits < 8u) {
                seen_keys[hits]  = k;
                seen_dirty[hits] = f.dirty_files;
                ++hits;
            }
        });
    EXPECT(n_visited == 7u, "for_each visits all 7 live pairs");
    EXPECT(hits      == 7u, "callback invoked 7 times");

    // Each (key, fact) pair preserves the setup invariant: fact.dirty_files == key.
    for (std::size_t i = 0; i < hits; ++i) {
        EXPECT(seen_dirty[i] == seen_keys[i],
               "for_each: fact.dirty_files matches setup key");
        // Verify the key was in the published set.
        bool found = false;
        for (uint64_t k : test_keys) if (k == seen_keys[i]) { found = true; break; }
        EXPECT(found, "for_each: observed key is in published set");
    }

    // Removing a slot drops its entry from subsequent for_each.
    EXPECT(cat->remove(42u), "remove key=42");
    std::size_t post_remove_hits = 0;
    const auto n_after = cat->for_each(
        [&](pa::FactKey, const WorkspaceFsState&) noexcept {
            ++post_remove_hits;
        });
    EXPECT(n_after          == 6u, "for_each after remove: 6 pairs");
    EXPECT(post_remove_hits == 6u, "callback invoked 6 times after remove");

    // for_each on empty category: zero invocations, returns 0.
    auto empty_sub = pa::Substrate::create(make_ns("foreach-empty"), 1).value();
    auto empty_cat = pa::Category<WorkspaceFsState, 16>::create_or_open(
        empty_sub, "empty_fs");
    EXPECT(empty_cat.has_value(), "create empty category");
    std::size_t empty_hits = 0;
    const auto n_empty = empty_cat->for_each(
        [&](pa::FactKey, const WorkspaceFsState&) noexcept { ++empty_hits; });
    EXPECT(n_empty     == 0u, "for_each on empty category returns 0");
    EXPECT(empty_hits  == 0u, "callback not invoked on empty category");
}

// ── Multi-attacher: second handle sees first handle's puts ───────────────────
// In-process stand-in for the cross-process case (ipc::ShmRegion is the
// same SHM mechanism whether attachers share an address space or not).
static void test_multi_attacher_same_process() {
    auto sub = pa::Substrate::create(make_ns("multi"), 1).value();

    auto cat_a = pa::Category<WorkspaceFsState, 32>::create_or_open(sub, "fs");
    EXPECT(cat_a.has_value(), "first handle (creator)");

    EXPECT(cat_a->put(101, {1, 1, 0xAB, 0}), "first handle writes");

    auto cat_b = pa::Category<WorkspaceFsState, 32>::create_or_open(sub, "fs");
    EXPECT(cat_b.has_value(), "second handle (opener) attaches");

    auto got_b = cat_b->get(101);
    EXPECT(got_b.has_value() && got_b->dirty_files == 1,
           "second handle reads first handle's write");

    // Writes through the second handle are visible to the first.
    EXPECT(cat_b->put(202, {2, 2, 0xCD, 0}), "second handle writes");
    auto got_a = cat_a->get(202);
    EXPECT(got_a.has_value() && got_a->dirty_files == 2,
           "first handle reads second handle's write");

    EXPECT(cat_a->live_count() == 2, "both handles see 2 live");
    EXPECT(cat_b->live_count() == 2, "both handles see 2 live (b)");
}

// ── Schema-mismatch path: attaching with a different Fact type fails ─────────
static void test_schema_mismatch_on_attach() {
    auto sub = pa::Substrate::create(make_ns("schma"), 1).value();

    // Creator uses WorkspaceFsState.
    auto cat_a = pa::Category<WorkspaceFsState, 32>::create_or_open(sub, "fs");
    EXPECT(cat_a.has_value(), "creator handle");
    EXPECT(cat_a->put(1, {1, 1, 1, 0}), "creator writes");

    // Second attacher tries AlternateFact under the same category name +
    // namespace + abi → must fail with SchemaMismatch.
    auto cat_b = pa::Category<AlternateFact, 32>::create_or_open(sub, "fs");
    EXPECT(!cat_b.has_value(), "schema-mismatched attach fails");
    EXPECT(cat_b.error().code == phyriad::ErrorCode::SchemaMismatch,
           "error.code == SchemaMismatch");

    // Different SlotCount also counts as schema mismatch (the layout
    // size differs).
    auto cat_c = pa::Category<WorkspaceFsState, 64>::create_or_open(sub, "fs");
    EXPECT(!cat_c.has_value(), "different SlotCount fails attach");
}

// ── Region name composition + invalid argument handling ──────────────────────
static void test_invalid_category_name() {
    auto sub = pa::Substrate::create(make_ns("inv"), 1).value();

    auto bad_empty = pa::Category<WorkspaceFsState, 16>::create_or_open(sub, "");
    EXPECT(!bad_empty.has_value(), "empty category name fails");
    EXPECT(bad_empty.error().code == phyriad::ErrorCode::InvalidArgument,
           "empty name → InvalidArgument");

    auto bad_dot = pa::Category<WorkspaceFsState, 16>::create_or_open(sub, "a.b");
    EXPECT(!bad_dot.has_value(), "dotted category name fails");
}

// ── Observation: global_write_epoch increases on each successful put ─────────
static void test_global_write_epoch_advances() {
    auto sub = pa::Substrate::create(make_ns("epoch"), 1).value();
    auto cat = pa::Category<WorkspaceFsState, 16>::create_or_open(sub, "fs");
    EXPECT(cat.has_value(), "create_or_open");

    const auto e0 = cat->global_write_epoch();
    EXPECT(cat->put(1, {1, 1, 1, 0}), "put #1");
    const auto e1 = cat->global_write_epoch();
    EXPECT(e1 > e0, "epoch advances after put");

    EXPECT(cat->put(2, {2, 2, 2, 0}), "put #2");
    const auto e2 = cat->global_write_epoch();
    EXPECT(e2 > e1, "epoch advances again");

    // Failed put (kInvalidFactKey) must NOT advance the epoch.
    const auto e_before_failed = e2;
    EXPECT(!cat->put(pa::kInvalidFactKey, {0, 0, 0, 0}), "failed put");
    EXPECT(cat->global_write_epoch() == e_before_failed,
           "epoch unchanged after failed put");
}

int main() {
    test_put_get_roundtrip();
    test_remove();
    test_ttl_expiry();
    test_full_returns_resource_exhausted();
    test_invalid_fact_key_rejected();
    test_snapshot();
    test_for_each();
    test_multi_attacher_same_process();
    test_schema_mismatch_on_attach();
    test_invalid_category_name();
    test_global_write_epoch_advances();

    if (failures == 0) {
        std::printf("architecture blackboard_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "architecture blackboard_test: %d FAILURES\n",
                 failures);
    return 1;
}
// Made with my soul - Swately <3
