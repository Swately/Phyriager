// framework/architecture/tests/holon_test.cpp
// L3 (P3) — Holon<Logic> unit tests per HOLON_INTERFACE_DESIGN §10.
//
// Coverage:
//   1. Concept conformance (positive + 3 negative static_asserts).
//   2. Tick dispatch — Logic::tick is invoked; TickResult propagates.
//   3. Address stability — &holon and &logic don't move across ops.
//   4. Channel resolution — multi-type Publisher tuple; ctx.publisher<T>()
//      resolves to the right slot for each declared T.
//   5. End-to-end composition — wire Publisher<A> + Subscriber<A> via
//      HolonConfig; a tick publishes; an external subscriber drains.
//   6. Blackboard wiring through Substrate — wire a Category<F>; tick
//      puts a fact; external get() returns it.
//   7. Identity propagation — self_id, parent_id, depth, sweep_index,
//      role, Task all reach Logic::tick via ctx.
//
#include <phyriad/architecture/Holon.hpp>
#include <phyriad/architecture/HolonContext.hpp>
#include <phyriad/architecture/Subscriber.hpp>
#include <phyriad/architecture/Substrate.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pa = phyriad::architecture;

// ── Test harness ─────────────────────────────────────────────────────────
static int failures = 0;
#define EXPECT(cond, msg)                                                  \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);  \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

// ── Test message + fact types ────────────────────────────────────────────
struct EventA { std::uint64_t seq; std::uint64_t payload; };
struct EventB { std::uint64_t seq; std::uint32_t code; std::uint32_t pad; };
struct EventC { std::uint64_t seq; };
struct FactA  { std::uint64_t value; std::uint64_t epoch; };

static_assert(phyriad::schema::PodMessage<EventA>);
static_assert(phyriad::schema::PodMessage<EventB>);
static_assert(phyriad::schema::PodMessage<EventC>);
static_assert(phyriad::schema::PodMessage<FactA>);

// ── Logics ───────────────────────────────────────────────────────────────

// Empty logic — minimal compliant Logic. Used for overhead + address tests.
struct EmptyLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks = 0;

    pa::TickResult tick(pa::HolonContext<EmptyLogic>&) noexcept {
        ++ticks;
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<EmptyLogic>);

// Multi-channel logic — exercises tuple index resolution.
struct MultiLogic {
    using PublisherTypes  = pa::TypeList<EventA, EventB>;
    using SubscriberTypes = pa::TypeList<EventC>;
    using BlackboardTypes = pa::TypeList<FactA>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t pub_a_ok = 0;
    std::uint64_t pub_b_ok = 0;
    std::uint64_t recv_c   = 0;
    std::uint64_t put_ok   = 0;
    pa::HolonId   saw_self = 0;
    pa::HolonId   saw_parent = 0;
    std::uint64_t saw_sweep = 0;
    EventA        next_a{0, 0};
    FactA         next_fact{0, 0};

    pa::TickResult tick(pa::HolonContext<MultiLogic>& ctx) noexcept {
        saw_self   = ctx.self_id();
        saw_parent = ctx.parent_id();
        saw_sweep  = ctx.sweep_index();

        // Publish on A and B.
        if (ctx.publish<EventA>(next_a))         ++pub_a_ok;
        EventB b{next_a.seq, 0xCAFEu, 0};
        if (ctx.publish<EventB>(b))              ++pub_b_ok;

        // Drain whatever C arrived.
        EventC c{};
        while (ctx.try_receive<EventC>(&c))      ++recv_c;

        // Put a fact under key=1.
        if (ctx.put_fact<FactA>(1ull, next_fact)) ++put_ok;

        ++next_a.seq;
        ++next_fact.value;
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<MultiLogic>);

// ── Negative concept cases ───────────────────────────────────────────────
struct BadLogic_NoTick {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;
};
static_assert(!pa::HolonLogic<BadLogic_NoTick>,
              "BadLogic_NoTick must not satisfy HolonLogic");

struct BadLogic_NoTypeLists {
    pa::TickResult tick(int&) noexcept { return pa::TickResult::Done; }
};
static_assert(!pa::HolonLogic<BadLogic_NoTypeLists>,
              "BadLogic_NoTypeLists must not satisfy HolonLogic");

struct BadLogic_ThrowingTick {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;
    pa::TickResult tick(pa::HolonContext<BadLogic_ThrowingTick>&) /* not noexcept */ {
        return pa::TickResult::Done;
    }
};
static_assert(!pa::HolonLogic<BadLogic_ThrowingTick>,
              "BadLogic_ThrowingTick must not satisfy HolonLogic");

// ── Test 1: empty-logic round-trip + tick dispatch ──────────────────────
static void test_empty_logic_tick() {
    pa::Holon<EmptyLogic> h{/*self=*/1u, /*parent=*/pa::kInvalidHolonId,
                            /*depth=*/0u, EmptyLogic{}};
    EXPECT(h.id() == 1u, "self id");
    EXPECT(h.parent_id() == pa::kInvalidHolonId, "parent id");
    EXPECT(h.depth() == 0u, "depth");
    EXPECT(h.logic().ticks == 0u, "ticks start at 0");

    pa::Task t{};
    for (int i = 0; i < 5; ++i) {
        auto r = h.tick_once(t, pa::Role::Default,
                             /*sweep_index=*/static_cast<std::uint64_t>(i));
        EXPECT(r == pa::TickResult::Done, "tick returned Done");
    }
    EXPECT(h.logic().ticks == 5u, "Logic::tick invoked 5 times");
}

// ── Test 2: address stability across many ticks ─────────────────────────
static void test_address_stability() {
    pa::Holon<EmptyLogic> h{1u, 0u, 0u, EmptyLogic{}};

    const auto* h_before     = &h;
    const auto* logic_before = &h.logic();

    pa::Task t{};
    for (int i = 0; i < 1000; ++i) {
        (void)h.tick_once(t, pa::Role::Default, static_cast<std::uint64_t>(i));
    }

    const auto* h_after     = &h;
    const auto* logic_after = &h.logic();
    EXPECT(h_before == h_after, "Holon address stable across 1000 ticks");
    EXPECT(logic_before == logic_after, "Logic address stable across 1000 ticks");
}

// ── Test 3: channel-tuple index resolution (compile-time) ───────────────
static void test_channel_index_resolution() {
    // Compile-time-only checks: indices align with TypeList order.
    using MLPub = MultiLogic::PublisherTypes;
    static_assert(pa::index_of_v<EventA, MLPub> == 0u, "EventA at idx 0");
    static_assert(pa::index_of_v<EventB, MLPub> == 1u, "EventB at idx 1");
    static_assert(pa::contains_v<EventA, MLPub>, "contains EventA");
    static_assert(pa::contains_v<EventB, MLPub>, "contains EventB");
    static_assert(!pa::contains_v<EventC, MLPub>, "does NOT contain EventC");

    // Runtime: storage tuple sizes match the type-lists.
    using H = pa::Holon<MultiLogic>;
    static_assert(std::tuple_size_v<H::PublisherStorage>  == 2u);
    static_assert(std::tuple_size_v<H::SubscriberStorage> == 1u);
    static_assert(std::tuple_size_v<H::BlackboardStorage> == 1u);
    static_assert(std::tuple_size_v<H::PheromoneStorage>  == 0u);

    EXPECT(true, "static_asserts above are the test");
}

// ── Test 4: end-to-end publish / subscribe through wired channels ───────
static void test_end_to_end_publish_subscribe() {
    pa::Holon<MultiLogic> h{42u, 1u, 1u, MultiLogic{}};

    pa::HolonConfig cfg{};
    std::memcpy(cfg.publishers[0].name,  "holon-test-A", 13);
    std::memcpy(cfg.publishers[1].name,  "holon-test-B", 13);
    std::memcpy(cfg.subscribers[0].name, "holon-test-C", 13);

    // First we need an external Publisher<EventC> to exist before the Holon
    // can attach a Subscriber<EventC> to it.
    auto ext_pub_c = pa::Publisher<EventC>::create_named("holon-test-C");
    EXPECT(ext_pub_c.has_value(), "create external Publisher<EventC>");

    EXPECT(h.wire_publishers(cfg),  "wire publishers (A, B)");
    EXPECT(h.wire_subscribers(cfg), "wire subscribers (C)");

    // External subscribers to read what the Holon publishes.
    auto ext_sub_a = pa::Subscriber<EventA>::attach_named("holon-test-A");
    auto ext_sub_b = pa::Subscriber<EventB>::attach_named("holon-test-B");
    EXPECT(ext_sub_a.has_value(), "attach external Sub<A>");
    EXPECT(ext_sub_b.has_value(), "attach external Sub<B>");

    // Feed EventC into the external publisher BEFORE the tick.
    for (int i = 0; i < 3; ++i) {
        EXPECT(ext_pub_c->publish(EventC{static_cast<std::uint64_t>(i)}),
               "ext publish C");
    }

    // Tick once.
    pa::Task t{};
    auto r = h.tick_once(t, pa::Role::Worker, /*sweep_index=*/7u);
    EXPECT(r == pa::TickResult::Done, "tick returned Done");

    // Logic saw the right identity.
    EXPECT(h.logic().saw_self == 42u, "tick saw self_id=42");
    EXPECT(h.logic().saw_parent == 1u, "tick saw parent_id=1");
    EXPECT(h.logic().saw_sweep == 7u, "tick saw sweep_index=7");

    // Logic should have published 1 A and 1 B, and drained 3 Cs.
    EXPECT(h.logic().pub_a_ok == 1u, "1 publish on A");
    EXPECT(h.logic().pub_b_ok == 1u, "1 publish on B");
    EXPECT(h.logic().recv_c   == 3u, "drained 3 Cs");

    // External subscribers should each see exactly 1 message.
    std::array<EventA, 4> bufA{};
    std::array<EventB, 4> bufB{};
    EXPECT(ext_sub_a->drain(bufA.data(), bufA.size()) == 1u, "ext sub A drained 1");
    EXPECT(ext_sub_b->drain(bufB.data(), bufB.size()) == 1u, "ext sub B drained 1");
    EXPECT(bufA[0].seq == 0u, "ext A seq == 0");
    EXPECT(bufB[0].code == 0xCAFEu, "ext B code == 0xCAFE");
}

// ── Test 5: blackboard wiring through Substrate ─────────────────────────
static void test_blackboard_wiring() {
    auto sub = pa::Substrate::create("holon-test", 1u);
    EXPECT(sub.has_value(), "Substrate::create");

    pa::Holon<MultiLogic> h{100u, 1u, 1u, MultiLogic{}};

    pa::HolonConfig cfg{};
    std::memcpy(cfg.blackboards[0].name, "facts", 6);

    EXPECT(h.wire_blackboards(*sub, cfg), "wire blackboards");

    // Tick: Logic puts FactA under key=1.
    pa::Task t{};
    EXPECT(h.tick_once(t, pa::Role::Default, 1u) == pa::TickResult::Done, "tick ok");
    EXPECT(h.logic().put_ok == 1u, "Logic recorded successful put");

    // Externally attach to the same category and read.
    auto cat_or = pa::Category<FactA>::create_or_open(*sub, "facts");
    EXPECT(cat_or.has_value(), "external attach to category");
    auto got = cat_or->get(1ull);
    EXPECT(got.has_value(), "external get(1)");
    EXPECT(got->value == 0u, "fact value == 0 (next_fact starts at 0)");
}

// ── Test 6: Holon construction is in-place; addresses survive container-free use ──
static void test_in_place_construction_addresses() {
    // Per dogma 10 + design §3.5: Holon is non-movable. Construct one
    // directly and verify the Logic is at a stable offset within it.
    pa::Holon<MultiLogic> h{1u, 0u, 0u, MultiLogic{}};
    const auto* logic_addr = &h.logic();
    pa::Task t{};
    for (int i = 0; i < 100; ++i) {
        (void)h.tick_once(t, pa::Role::Default, static_cast<std::uint64_t>(i));
    }
    EXPECT(&h.logic() == logic_addr, "Logic address stable inside Holon");
    // Verify Holon is alignas(128) per dogma 3.
    EXPECT(reinterpret_cast<std::uintptr_t>(&h) % 128u == 0u,
           "Holon aligned to kDestructivePad (128 B)");
}

int main() {
    test_empty_logic_tick();
    test_address_stability();
    test_channel_index_resolution();
    test_end_to_end_publish_subscribe();
    test_blackboard_wiring();
    test_in_place_construction_addresses();

    if (failures == 0) {
        std::fprintf(stderr, "OK - architecture L3 Holon tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED - %d failure(s)\n", failures);
    return 1;
}
// Made with my soul - Swately <3
