// framework/architecture/tests/ring_channel_test.cpp
// L2a (P1) — Publisher<T> / Subscriber<T> smoke + multi-subscriber +
// schema-mismatch + attach-missing + duplicate-create.
//
// Parity with railway_network's inproc_pubsub_test, but exercising the
// generalised Publisher<T> / Subscriber<T> over an arbitrary PodMessage
// type.
//
#include <phyriad/architecture/Publisher.hpp>
#include <phyriad/architecture/Subscriber.hpp>

#include <array>
#include <cstdint>
#include <cstdio>

namespace pa = phyriad::architecture;

// ── Test message types ───────────────────────────────────────────────────

struct TestMsg {
    uint64_t seq;
    uint32_t payload;
    uint32_t pad;
};
static_assert(phyriad::schema::PodMessage<TestMsg>);

struct AnotherMsg {
    uint64_t a;
    uint64_t b;
};
static_assert(phyriad::schema::PodMessage<AnotherMsg>);

// ── Test harness ─────────────────────────────────────────────────────────

static int failures = 0;
#define EXPECT(cond, msg)                                                  \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);  \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

// ── Test 1: round-trip with body equality + sequence preserved ──────────
static void test_round_trip() {
    auto pub_or = pa::Publisher<TestMsg>::create_named("rt-test");
    EXPECT(pub_or.has_value(), "Publisher::create_named");
    auto& pub = *pub_or;

    auto sub_or = pa::Subscriber<TestMsg>::attach_named("rt-test");
    EXPECT(sub_or.has_value(), "Subscriber::attach_named");
    auto& sub = *sub_or;

    EXPECT(pub.publish(TestMsg{1, 0xAA, 0}), "publish 1");
    EXPECT(pub.publish(TestMsg{2, 0xBB, 0}), "publish 2");
    EXPECT(pub.publish(TestMsg{3, 0xCC, 0}), "publish 3");

    std::array<TestMsg, 8> buf{};
    const std::size_t n = sub.drain(buf.data(), buf.size());
    EXPECT(n == 3, "drained exactly 3");
    EXPECT(buf[0].seq == 1 && buf[0].payload == 0xAA, "msg 0");
    EXPECT(buf[1].seq == 2 && buf[1].payload == 0xBB, "msg 1");
    EXPECT(buf[2].seq == 3 && buf[2].payload == 0xCC, "msg 2");

    EXPECT(pub.published_count() == 3, "published_count == 3");
    EXPECT(pub.drops_since_create() == 0, "no drops at low rate");

    // Empty drain returns 0.
    EXPECT(sub.drain(buf.data(), buf.size()) == 0, "drain again -> 0");
}

// ── Test 2: multi-subscriber (transport::Ring is SPMC) ──────────────────
static void test_multi_subscriber() {
    auto pub_or = pa::Publisher<TestMsg>::create_named("multi");
    EXPECT(pub_or.has_value(), "Publisher::create_named");
    auto& pub = *pub_or;

    auto sub1_or = pa::Subscriber<TestMsg>::attach_named("multi");
    auto sub2_or = pa::Subscriber<TestMsg>::attach_named("multi");
    EXPECT(sub1_or.has_value() && sub2_or.has_value(), "2 subscribers attach");

    EXPECT(pub.publish(TestMsg{42, 0xDEAD, 0}), "publish");

    std::array<TestMsg, 4> buf1{}, buf2{};
    const std::size_t n1 = sub1_or->drain(buf1.data(), buf1.size());
    const std::size_t n2 = sub2_or->drain(buf2.data(), buf2.size());
    EXPECT(n1 == 1 && n2 == 1, "both subs see the event independently");
    EXPECT(buf1[0].seq == 42 && buf2[0].seq == 42, "same payload");
}

// ── Test 3: duplicate Publisher::create_named fails ─────────────────────
static void test_duplicate_create() {
    auto first = pa::Publisher<TestMsg>::create_named("dup-test");
    EXPECT(first.has_value(), "first create OK");
    auto second = pa::Publisher<TestMsg>::create_named("dup-test");
    EXPECT(!second.has_value(), "second create fails");
    if (!second.has_value()) {
        EXPECT(second.error().code == phyriad::ErrorCode::AlreadyConnected,
               "error = AlreadyConnected");
    }
}

// ── Test 4: attach to missing channel fails ─────────────────────────────
static void test_attach_missing() {
    auto sub = pa::Subscriber<TestMsg>::attach_named("nonexistent-channel-name-9999");
    EXPECT(!sub.has_value(), "attach missing fails");
    if (!sub.has_value()) {
        EXPECT(sub.error().code == phyriad::ErrorCode::Unavailable,
               "error = Unavailable");
    }
}

// ── Test 5: schema mismatch — same name, different type ─────────────────
static void test_schema_mismatch() {
    auto pub_or = pa::Publisher<TestMsg>::create_named("schema-test");
    EXPECT(pub_or.has_value(), "publisher of TestMsg");

    // Try to attach as a Subscriber<AnotherMsg> — should fail SchemaMismatch.
    auto sub_wrong = pa::Subscriber<AnotherMsg>::attach_named("schema-test");
    EXPECT(!sub_wrong.has_value(), "attach with wrong type fails");
    if (!sub_wrong.has_value()) {
        EXPECT(sub_wrong.error().code == phyriad::ErrorCode::SchemaMismatch,
               "error = SchemaMismatch");
    }

    // Correct type still works.
    auto sub_right = pa::Subscriber<TestMsg>::attach_named("schema-test");
    EXPECT(sub_right.has_value(), "attach with right type works");
}

// ── Test 6: Capacity mismatch (same T, different Cap) → SchemaMismatch ──
static void test_capacity_mismatch() {
    auto pub_or = pa::Publisher<TestMsg, 1024>::create_named("cap-test");
    EXPECT(pub_or.has_value(), "publisher Cap=1024");

    // Different Cap → SchemaMismatch.
    auto sub_wrong = pa::Subscriber<TestMsg, 512>::attach_named("cap-test");
    EXPECT(!sub_wrong.has_value(), "different Cap fails");
    if (!sub_wrong.has_value()) {
        EXPECT(sub_wrong.error().code == phyriad::ErrorCode::SchemaMismatch,
               "error = SchemaMismatch");
    }
}

int main() {
    test_round_trip();
    test_multi_subscriber();
    test_duplicate_create();
    test_attach_missing();
    test_schema_mismatch();
    test_capacity_mismatch();

    if (failures == 0) {
        std::printf("architecture ring_channel_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "architecture ring_channel_test: %d FAILURES\n",
                 failures);
    return 1;
}
// Made with my soul - Swately <3
