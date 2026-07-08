// framework/architecture/tests/infrastructure_holon_test.cpp
// L5 (§7.6) — `Substrate::register_infrastructure_holon` boot-time primitive.
// Tests live under `framework/architecture/` per ARCHITECTURE_IMPLEMENTATION_
// STRATEGIES §10 (test layout matches public-API surface).
//
// Coverage (per the closing instructions of arc 7 / commit a4f4ab8):
//   1. Round-trip — register one holon, lookup returns the same handle,
//      finalize_boot freezes the namespace, re-registration returns
//      InvalidArgument.
//   2. Name collision — registering twice under the same name returns
//      AlreadyConnected on the second call.
//   3. Sweep participation — sweep_infrastructure() ticks every registered
//      holon exactly once per call (substrate-level sweep, distinct from
//      Holarchy::sweep).
//
// Additional coverage that falls out of the same harness:
//   4. Lookup-miss returns Unavailable; lookup of a malformed name returns
//      InvalidArgument.
//   5. Capacity exhaustion (kMaxInfrastructureHolons) returns
//      ResourceExhausted.
//   6. is_boot_finalized() reflects finalize_boot() state.
//   7. The handle's HolonHandle::tick can be invoked directly (the
//      "accessed directly via lookup_infrastructure" path from the design).
//   8. Sorted-name lookup invariant — registration in non-sorted order
//      still resolves correctly (binary-search-friendly invariant).
//
// Each test uses its OWN substrate namespace so the process-static
// registry's stateful side-effects (slot_count, finalized flag) do not
// leak across tests. Cleanup happens at process exit via the
// RegistryTable destructor in Substrate.cpp.
//
#include <phyriad/architecture/Blackboard.hpp>     // SlotSpec for the per-type test
#include <phyriad/architecture/Holon.hpp>
#include <phyriad/architecture/HolonTiming.hpp>   // for the per-type SlotSpec test
#include <phyriad/architecture/Substrate.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <tuple>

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

// ── Test logic types ─────────────────────────────────────────────────────
struct TickCounterLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks      = 0;
    std::uint64_t last_sweep = 0;
    pa::Role      last_role  = pa::Role::Default;

    pa::TickResult tick(pa::HolonContext<TickCounterLogic>& ctx) noexcept {
        ++ticks;
        last_sweep = ctx.sweep_index();
        last_role  = ctx.current_role();
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<TickCounterLogic>);

// Distinct Logic type — exercises that the type-erased adapters in the
// registry stay unique per Logic (different specialisations →
// different function-pointer addresses).
struct OtherLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks = 0;
    std::uint64_t magic = 0xC0FFEEu;

    pa::TickResult tick(pa::HolonContext<OtherLogic>&) noexcept {
        ++ticks;
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<OtherLogic>);

// ── Test 1 — round-trip register → lookup → finalize → re-register fails ─
static void test_register_lookup_finalize() {
    auto sub_or = pa::Substrate::create("infra-test-rt", 1u);
    EXPECT(sub_or.has_value(), "create substrate");
    auto& sub = sub_or.value();

    EXPECT(!sub.is_boot_finalized(),       "fresh ns is not finalized");
    EXPECT(sub.infrastructure_count() == 0u, "fresh ns has 0 infra holons");

    TickCounterLogic logic{};
    auto h_or = sub.register_infrastructure_holon("vitals", std::move(logic));
    EXPECT(h_or.has_value(),                 "register succeeded");
    EXPECT(sub.infrastructure_count() == 1u, "infra count == 1 after register");

    if (!h_or.has_value()) {
        std::fprintf(stderr, "  early-out: register failed with code %u\n",
                     static_cast<unsigned>(h_or.error().code));
        return;
    }
    auto first_handle = h_or.value();
    EXPECT(first_handle.valid(),                        "handle is valid");
    EXPECT(first_handle.holon_ptr != nullptr,           "handle has non-null holon_ptr");
    EXPECT(first_handle.tick_adapter != nullptr,        "handle has non-null tick_adapter");
    EXPECT(first_handle.destroy_adapter != nullptr,     "handle has non-null destroy_adapter");

    // Lookup returns a handle pointing at the same storage + same adapter.
    auto lookup_or = sub.lookup_infrastructure("vitals");
    EXPECT(lookup_or.has_value(),                       "lookup found the holon");
    if (lookup_or.has_value()) {
        EXPECT(lookup_or->holon_ptr      == first_handle.holon_ptr,
               "lookup handle.holon_ptr matches register handle");
        EXPECT(lookup_or->tick_adapter   == first_handle.tick_adapter,
               "lookup handle.tick_adapter matches register handle");
        EXPECT(lookup_or->destroy_adapter == first_handle.destroy_adapter,
               "lookup handle.destroy_adapter matches register handle");
    }

    // finalize_boot freezes the namespace.
    sub.finalize_boot();
    EXPECT(sub.is_boot_finalized(), "is_boot_finalized true after finalize_boot");

    // Idempotent — calling again does nothing surprising.
    sub.finalize_boot();
    EXPECT(sub.is_boot_finalized(), "is_boot_finalized still true after second finalize_boot");

    // Post-finalize: new registrations must fail with InvalidArgument.
    TickCounterLogic spare{};
    auto after_or = sub.register_infrastructure_holon("voice", std::move(spare));
    EXPECT(!after_or.has_value(), "register after finalize_boot fails");
    if (!after_or.has_value()) {
        EXPECT(after_or.error().code == phyriad::ErrorCode::InvalidArgument,
               "post-finalize register returns InvalidArgument");
    }
    EXPECT(sub.infrastructure_count() == 1u,
           "infra count unchanged after refused post-finalize register");

    // Lookup is still allowed post-finalize.
    auto lookup_after = sub.lookup_infrastructure("vitals");
    EXPECT(lookup_after.has_value(),
           "lookup after finalize_boot still works");
}

// ── Test 2 — name collision returns AlreadyConnected ────────────────────
static void test_name_collision() {
    auto sub_or = pa::Substrate::create("infra-test-collision", 1u);
    EXPECT(sub_or.has_value(), "create substrate");
    auto& sub = sub_or.value();

    auto first = sub.register_infrastructure_holon("vitals", TickCounterLogic{});
    EXPECT(first.has_value(), "first register succeeded");

    auto second = sub.register_infrastructure_holon("vitals", TickCounterLogic{});
    EXPECT(!second.has_value(), "second register (same name) failed");
    if (!second.has_value()) {
        EXPECT(second.error().code == phyriad::ErrorCode::AlreadyConnected,
               "collision returns AlreadyConnected");
    }
    EXPECT(sub.infrastructure_count() == 1u,
           "infra count unchanged after refused collision");

    // A different Logic type but the same name is STILL a collision —
    // names are unique per substrate-namespace regardless of Logic.
    auto third = sub.register_infrastructure_holon("vitals", OtherLogic{});
    EXPECT(!third.has_value(), "different-Logic same-name still a collision");
    if (!third.has_value()) {
        EXPECT(third.error().code == phyriad::ErrorCode::AlreadyConnected,
               "different-Logic collision still AlreadyConnected");
    }
}

// ── Test 3 — sweep_infrastructure ticks every registered holon ──────────
static void test_sweep_participation() {
    auto sub_or = pa::Substrate::create("infra-test-sweep", 1u);
    EXPECT(sub_or.has_value(), "create substrate");
    auto& sub = sub_or.value();

    auto a_or = sub.register_infrastructure_holon("alpha", TickCounterLogic{});
    auto b_or = sub.register_infrastructure_holon("bravo", TickCounterLogic{});
    auto c_or = sub.register_infrastructure_holon("charlie", OtherLogic{});
    EXPECT(a_or.has_value() && b_or.has_value() && c_or.has_value(),
           "all three registrations succeeded");
    EXPECT(sub.infrastructure_count() == 3u, "infra count == 3");

    if (!a_or || !b_or || !c_or) return;

    // Reach into each holon's Logic via the handle's holon_ptr.
    auto* alpha   = static_cast<pa::Holon<TickCounterLogic>*>(a_or->holon_ptr);
    auto* bravo   = static_cast<pa::Holon<TickCounterLogic>*>(b_or->holon_ptr);
    auto* charlie = static_cast<pa::Holon<OtherLogic>*>(c_or->holon_ptr);
    EXPECT(alpha != nullptr,   "alpha typed handle non-null");
    EXPECT(bravo != nullptr,   "bravo typed handle non-null");
    EXPECT(charlie != nullptr, "charlie typed handle non-null");

    EXPECT(alpha->logic().ticks == 0u,   "alpha ticks start at 0");
    EXPECT(bravo->logic().ticks == 0u,   "bravo ticks start at 0");
    EXPECT(charlie->logic().ticks == 0u, "charlie ticks start at 0");

    pa::Task t{};
    sub.sweep_infrastructure(t);

    EXPECT(alpha->logic().ticks == 1u,   "alpha ticked once by sweep");
    EXPECT(bravo->logic().ticks == 1u,   "bravo ticked once by sweep");
    EXPECT(charlie->logic().ticks == 1u, "charlie ticked once by sweep");

    // Sweep index propagates — each holon's ctx.sweep_index() observed in
    // the first sweep should be 0 (the substrate's sweep counter starts at
    // 0 and increments AFTER each call).
    EXPECT(alpha->logic().last_sweep == 0u, "alpha saw sweep_index=0");
    EXPECT(bravo->logic().last_sweep == 0u, "bravo saw sweep_index=0");

    // Second sweep — counter advances.
    sub.sweep_infrastructure(t);
    EXPECT(alpha->logic().ticks == 2u,        "alpha ticked twice total");
    EXPECT(alpha->logic().last_sweep == 1u,   "alpha saw sweep_index=1 on 2nd sweep");

    // OtherLogic's Role tracking isn't exposed, but TickCounterLogic captures
    // it. sweep_infrastructure dispatches with Role::Default.
    EXPECT(alpha->logic().last_role == pa::Role::Default,
           "sweep_infrastructure dispatches Role::Default");

    // Direct invocation through HolonHandle::tick — the "accessed directly
    // via lookup_infrastructure" path from §7.6. Ticking via the handle
    // bypasses sweep_infrastructure entirely.
    auto h = sub.lookup_infrastructure("alpha").value();
    h.tick(t, pa::Role::Worker, /*sweep_index=*/99u);
    EXPECT(alpha->logic().ticks == 3u,        "alpha direct-tick increments");
    EXPECT(alpha->logic().last_sweep == 99u,  "direct-tick passes through sweep_index");
    EXPECT(alpha->logic().last_role == pa::Role::Worker,
           "direct-tick passes through Role");
}

// ── Test 4 — lookup-miss + malformed name ───────────────────────────────
static void test_lookup_negative_paths() {
    auto sub_or = pa::Substrate::create("infra-test-lookupneg", 1u);
    EXPECT(sub_or.has_value(), "create substrate");
    auto& sub = sub_or.value();

    // Registry doesn't exist yet — lookup returns Unavailable.
    auto miss_or = sub.lookup_infrastructure("nothing-here");
    EXPECT(!miss_or.has_value(), "lookup on empty registry fails");
    if (!miss_or.has_value()) {
        EXPECT(miss_or.error().code == phyriad::ErrorCode::Unavailable,
               "empty-registry lookup returns Unavailable");
    }

    // Register something so the registry exists; then look up a missing name.
    EXPECT(sub.register_infrastructure_holon("present", TickCounterLogic{}).has_value(),
           "register a present holon");

    auto absent_or = sub.lookup_infrastructure("absent");
    EXPECT(!absent_or.has_value(), "lookup of absent name fails");
    if (!absent_or.has_value()) {
        EXPECT(absent_or.error().code == phyriad::ErrorCode::Unavailable,
               "absent-name lookup returns Unavailable");
    }

    // Malformed names: nullptr, empty, dot, too long, control char.
    EXPECT(!sub.lookup_infrastructure(nullptr).has_value(),
           "lookup(nullptr) fails");
    if (auto e = sub.lookup_infrastructure(nullptr); !e.has_value()) {
        EXPECT(e.error().code == phyriad::ErrorCode::InvalidArgument,
               "lookup(nullptr) → InvalidArgument");
    }
    EXPECT(!sub.lookup_infrastructure("").has_value(),
           "lookup(empty) fails");
    EXPECT(!sub.lookup_infrastructure("has.dot").has_value(),
           "lookup with `.` fails");
    if (auto e = sub.lookup_infrastructure("has.dot"); !e.has_value()) {
        EXPECT(e.error().code == phyriad::ErrorCode::InvalidArgument,
               "lookup with `.` → InvalidArgument");
    }

    // Register with malformed name: same error path on the registration side.
    auto bad_or = sub.register_infrastructure_holon("has.dot", TickCounterLogic{});
    EXPECT(!bad_or.has_value(), "register with `.` fails");
    if (!bad_or.has_value()) {
        EXPECT(bad_or.error().code == phyriad::ErrorCode::InvalidArgument,
               "register with `.` → InvalidArgument");
    }
}

// ── Test 5 — capacity exhaustion ────────────────────────────────────────
static void test_capacity_exhaustion() {
    auto sub_or = pa::Substrate::create("infra-test-capacity", 1u);
    EXPECT(sub_or.has_value(), "create substrate");
    auto& sub = sub_or.value();

    char namebuf[8] = "h0";
    for (std::size_t i = 0; i < pa::kMaxInfrastructureHolons; ++i) {
        namebuf[1] = static_cast<char>('0' + static_cast<char>(i));
        auto r = sub.register_infrastructure_holon(namebuf, TickCounterLogic{});
        EXPECT(r.has_value(), "fill-to-capacity register ok");
    }
    EXPECT(sub.infrastructure_count() == pa::kMaxInfrastructureHolons,
           "registry full at kMaxInfrastructureHolons");

    auto overflow = sub.register_infrastructure_holon("overflow", TickCounterLogic{});
    EXPECT(!overflow.has_value(), "register beyond capacity fails");
    if (!overflow.has_value()) {
        EXPECT(overflow.error().code == phyriad::ErrorCode::ResourceExhausted,
               "over-capacity register returns ResourceExhausted");
    }
}

// ── Test 6 — sorted invariant — out-of-order registration still resolves ─
static void test_sorted_invariant() {
    auto sub_or = pa::Substrate::create("infra-test-sorted", 1u);
    EXPECT(sub_or.has_value(), "create substrate");
    auto& sub = sub_or.value();

    // Register in reverse-alphabetical order; lookup should still find each
    // (the registry stores them sorted by name).
    EXPECT(sub.register_infrastructure_holon("zulu",  TickCounterLogic{}).has_value(), "reg zulu");
    EXPECT(sub.register_infrastructure_holon("mike",  TickCounterLogic{}).has_value(), "reg mike");
    EXPECT(sub.register_infrastructure_holon("alpha", TickCounterLogic{}).has_value(), "reg alpha");

    EXPECT(sub.lookup_infrastructure("alpha").has_value(), "lookup alpha");
    EXPECT(sub.lookup_infrastructure("mike").has_value(),  "lookup mike");
    EXPECT(sub.lookup_infrastructure("zulu").has_value(),  "lookup zulu");

    // sweep ticks all three.
    pa::Task t{};
    sub.sweep_infrastructure(t);

    auto a = sub.lookup_infrastructure("alpha").value();
    auto m = sub.lookup_infrastructure("mike").value();
    auto z = sub.lookup_infrastructure("zulu").value();
    auto* ap = static_cast<pa::Holon<TickCounterLogic>*>(a.holon_ptr);
    auto* mp = static_cast<pa::Holon<TickCounterLogic>*>(m.holon_ptr);
    auto* zp = static_cast<pa::Holon<TickCounterLogic>*>(z.holon_ptr);
    EXPECT(ap && ap->logic().ticks == 1u, "alpha ticked once via sweep");
    EXPECT(mp && mp->logic().ticks == 1u, "mike  ticked once via sweep");
    EXPECT(zp && zp->logic().ticks == 1u, "zulu  ticked once via sweep");
}

// ── Test 7 — SlotSpec<F, N> override produces a Category with custom SlotCount ─
//
// Arc 25 ships per-type SlotCount override in BlackboardTypes. This test
// proves the wire path: a Logic whose BlackboardTypes declares
// `SlotSpec<HolonTiming, 256>` ends up wiring a Category<HolonTiming, 256>,
// not the default Category<HolonTiming, 64>. The proof is two-pronged:
//   (a) compile-time — `std::tuple_element_t<0, BlackboardStorage>::slot_count`
//                       equals 256.
//   (b) runtime      — the test-side handle attaches via
//                       `Category<HolonTiming, 256>::create_or_open(...)`
//                       (which would fail SchemaMismatch if the Logic's
//                       BlackboardStorage actually wired 64-slot).
struct SlotSpecLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<
        pa::SlotSpec<pa::HolonTiming, 256>   // slot 0 — 256-slot override
    >;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks = 0;

    pa::TickResult tick(pa::HolonContext<SlotSpecLogic>&) noexcept {
        ++ticks;
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<SlotSpecLogic>);

// Compile-time proof: the wired Category is the 256-slot variant.
using SlotSpecBBStorage =
    pa::HolonContext<SlotSpecLogic>::BlackboardStorage;
static_assert(std::tuple_element_t<0, SlotSpecBBStorage>::slot_count == 256u,
              "SlotSpec<HolonTiming, 256> must produce Category<_, 256>");
static_assert(std::is_same_v<
                  std::tuple_element_t<0, SlotSpecBBStorage>::fact_type,
                  pa::HolonTiming>,
              "SlotSpec<HolonTiming, 256> fact_type must be HolonTiming");

// Also verify the FactsOnly projection: get_fact<HolonTiming> resolves
// to slot index 0 even though the TypeList entry is `SlotSpec<HolonTiming, 256>`.
using SlotSpecFactsTL =
    pa::detail::FactsOnly<typename SlotSpecLogic::BlackboardTypes>;
static_assert(pa::contains_v<pa::HolonTiming, SlotSpecFactsTL>,
              "FactsOnly: HolonTiming is found via fact_type_of projection");
static_assert(pa::index_of_v<pa::HolonTiming, SlotSpecFactsTL> == 0u,
              "FactsOnly: HolonTiming is at index 0");

// Compile-time check: bare-fact-types still produce the default 64-slot.
struct BareLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<pa::HolonTiming>;  // bare, no SlotSpec
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks = 0;
    pa::TickResult tick(pa::HolonContext<BareLogic>&) noexcept {
        ++ticks; return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<BareLogic>);

using BareBBStorage = pa::HolonContext<BareLogic>::BlackboardStorage;
static_assert(std::tuple_element_t<0, BareBBStorage>::slot_count
              == pa::kDefaultBlackboardSlotCount,
              "Bare BlackboardTypes entry must produce the default-64-slot Category "
              "(backward compatibility check)");

static void test_slotspec_override() {
    auto sub = pa::Substrate::create("slotspec-test", /*abi=*/1u).value();

    auto handle_or = sub.register_infrastructure_holon(
        "ssl", SlotSpecLogic{});
    EXPECT(handle_or.has_value(), "register SlotSpecLogic via §7.6");
    if (!handle_or.has_value()) return;

    auto* holon = static_cast<pa::Holon<SlotSpecLogic>*>(handle_or->holon_ptr);
    EXPECT(holon != nullptr, "holon ptr non-null");
    if (!holon) return;

    // Wire slot 0 → "holon_timings_256". wire_blackboards opens the Category
    // at the BlackboardStorage's compile-time SlotCount (256, not 64).
    pa::HolonConfig cfg{};
    pa::HolonConfig::ChannelSpec& spec = cfg.blackboards[0];
    const char* name = "holon_timings_256";
    const std::size_t n = std::strlen(name);
    std::memcpy(spec.name, name, n);
    spec.name[n]  = '\0';
    spec.capacity = 0u;
    EXPECT(holon->wire_blackboards(sub, cfg),
           "wire_blackboards opens Category<HolonTiming, 256>");

    // External-publisher attach as 256-slot Category. If the wire path had
    // opened a 64-slot Category, this open would fail SchemaMismatch (the
    // SlotCount is part of the region-magic). Success here proves the
    // SlotSpec override took effect at runtime.
    auto cat_256 = pa::Category<pa::HolonTiming, 256>::create_or_open(
        sub, "holon_timings_256");
    EXPECT(cat_256.has_value(),
           "external attach as Category<HolonTiming, 256> succeeds — proves "
           "the §7.6 wire path opened the 256-slot variant");

    // Conversely, an attempt to attach as a 64-slot Category MUST fail with
    // SchemaMismatch (different SlotCount → different schema hash). This
    // pins the open-item-closure documented in IM_REAL §9 Entry -20.
    auto cat_64 = pa::Category<pa::HolonTiming, 64>::create_or_open(
        sub, "holon_timings_256");
    EXPECT(!cat_64.has_value(),
           "external attach as Category<HolonTiming, 64> FAILS — different "
           "SlotCount produces a schema-hash mismatch (by-design)");
    if (!cat_64.has_value()) {
        EXPECT(cat_64.error().code == phyriad::ErrorCode::SchemaMismatch,
               "64-slot attach failure reason == SchemaMismatch");
    }
}

// ────────────────────────────────────────────────────────────────────────────
// test_unregister_infrastructure_holon  (arc 43)
// ────────────────────────────────────────────────────────────────────────────
// Closes IM_REAL §9 Entry -36 structural bug: pre-arc-43 the only path to
// destroy an infrastructure holon was `~RegistryTable()` at process exit
// (Meyers singleton). Test-local Publishers/Subscribers backing the holon's
// channels could be destroyed BEFORE that exit, leaving the holon's stored
// channel pointers dangling → segfault. With explicit unregister, tests can
// tear down infrastructure holons before their channels disappear.
//
// Coverage:
//   1. Register 3 holons. unregister middle name. count drops 3→2.
//      Remaining 2 still sweep correctly; their tick_counter advances.
//   2. lookup_infrastructure on the unregistered name returns Unavailable.
//   3. Re-registering the unregistered name succeeds (slot reusable).
//   4. unregister twice on same name: second returns Unavailable.
//   5. unregister with NULL / empty / illegal name returns InvalidArgument.
//   6. unregister after finalize_boot returns InvalidArgument (registry frozen).
//   7. Sorted-by-name invariant preserved after unregister (insertion of a
//      new name lexicographically between remaining slots lands at the right
//      position).
static void test_unregister_infrastructure_holon() {
    auto sub_or = pa::Substrate::create("phyriad-arc43-unregister", /*abi=*/1u);
    EXPECT(sub_or.has_value(), "Substrate::create arc43");
    if (!sub_or.has_value()) return;
    auto& sub = sub_or.value();

    // ── 1. Register 3, unregister middle ─────────────────────────────────────
    auto a_or = sub.register_infrastructure_holon("alpha",   TickCounterLogic{});
    auto b_or = sub.register_infrastructure_holon("bravo",   TickCounterLogic{});
    auto c_or = sub.register_infrastructure_holon("charlie", TickCounterLogic{});
    EXPECT(a_or && b_or && c_or, "register 3 holons (alpha/bravo/charlie)");
    EXPECT(sub.infrastructure_count() == 3u, "count == 3 post-register");

    auto u_res = sub.unregister_infrastructure_holon("bravo");
    EXPECT(u_res.has_value(), "unregister bravo succeeds");
    EXPECT(sub.infrastructure_count() == 2u, "count drops to 2 after unregister");

    // ── 2. lookup the unregistered name → Unavailable ───────────────────────
    auto miss = sub.lookup_infrastructure("bravo");
    EXPECT(!miss.has_value(), "lookup unregistered name fails");
    if (!miss.has_value()) {
        EXPECT(miss.error().code == phyriad::ErrorCode::Unavailable,
               "lookup post-unregister → Unavailable");
    }
    // Remaining names still lookupable + their pointers unchanged.
    auto alpha_look   = sub.lookup_infrastructure("alpha");
    auto charlie_look = sub.lookup_infrastructure("charlie");
    EXPECT(alpha_look.has_value() && charlie_look.has_value(),
           "alpha + charlie still lookupable");
    if (alpha_look && charlie_look) {
        EXPECT(alpha_look->holon_ptr   == a_or->holon_ptr,
               "alpha holon_ptr unchanged after unregister(bravo)");
        EXPECT(charlie_look->holon_ptr == c_or->holon_ptr,
               "charlie holon_ptr unchanged after unregister(bravo)");
    }

    // Sweep — only alpha + charlie tick now (bravo's storage was freed).
    auto* alpha_holon =
        static_cast<pa::Holon<TickCounterLogic>*>(a_or->holon_ptr);
    auto* charlie_holon =
        static_cast<pa::Holon<TickCounterLogic>*>(c_or->holon_ptr);
    sub.sweep_infrastructure(pa::Task{});
    EXPECT(alpha_holon->logic().ticks   == 1u,
           "alpha ticked after sweep");
    EXPECT(charlie_holon->logic().ticks == 1u,
           "charlie ticked after sweep");

    // ── 3. Re-register the unregistered name (slot is now free) ──────────────
    auto rereg = sub.register_infrastructure_holon("bravo", TickCounterLogic{});
    EXPECT(rereg.has_value(), "re-register bravo after unregister succeeds");
    EXPECT(sub.infrastructure_count() == 3u, "count back to 3 after re-register");

    // ── 4. Double-unregister → second call returns Unavailable ───────────────
    EXPECT(sub.unregister_infrastructure_holon("alpha").has_value(),
           "unregister alpha succeeds");
    auto dup = sub.unregister_infrastructure_holon("alpha");
    EXPECT(!dup.has_value(), "double-unregister alpha fails");
    if (!dup.has_value()) {
        EXPECT(dup.error().code == phyriad::ErrorCode::Unavailable,
               "double-unregister → Unavailable");
    }

    // ── 5. Bad name input → InvalidArgument ──────────────────────────────────
    auto null_in = sub.unregister_infrastructure_holon(nullptr);
    EXPECT(!null_in.has_value(), "unregister(nullptr) fails");
    if (!null_in.has_value()) {
        EXPECT(null_in.error().code == phyriad::ErrorCode::InvalidArgument,
               "unregister(nullptr) → InvalidArgument");
    }
    auto empty_in = sub.unregister_infrastructure_holon("");
    EXPECT(!empty_in.has_value(), "unregister(empty) fails");
    if (!empty_in.has_value()) {
        EXPECT(empty_in.error().code == phyriad::ErrorCode::InvalidArgument,
               "unregister(\"\") → InvalidArgument");
    }
    auto dot_in = sub.unregister_infrastructure_holon("has.dot");
    EXPECT(!dot_in.has_value(), "unregister(\"has.dot\") fails (illegal char)");
    if (!dot_in.has_value()) {
        EXPECT(dot_in.error().code == phyriad::ErrorCode::InvalidArgument,
               "unregister with illegal char → InvalidArgument");
    }

    // ── 6. Post-finalize: unregister forbidden ───────────────────────────────
    sub.finalize_boot();
    EXPECT(sub.is_boot_finalized(), "finalize_boot applied");
    auto post_fin = sub.unregister_infrastructure_holon("bravo");
    EXPECT(!post_fin.has_value(), "unregister post-finalize fails");
    if (!post_fin.has_value()) {
        EXPECT(post_fin.error().code == phyriad::ErrorCode::InvalidArgument,
               "post-finalize unregister → InvalidArgument (registry frozen)");
    }
    // Registry state preserved: counts unchanged after the refused unregister.
    EXPECT(sub.infrastructure_count() == 2u,
           "infra count unchanged after refused post-finalize unregister");
}

// ────────────────────────────────────────────────────────────────────────────
// test_unregister_sorted_invariant  (arc 43)
// ────────────────────────────────────────────────────────────────────────────
// Verifies the sorted-by-name invariant of the registry slot table survives
// an unregister + later re-insertion at a different position. Catches off-by-
// one bugs in the shift-down loop inside Substrate::unregister.
static void test_unregister_sorted_invariant() {
    auto sub_or = pa::Substrate::create("phyriad-arc43-sortinv", /*abi=*/1u);
    EXPECT(sub_or.has_value(), "Substrate::create sortinv");
    if (!sub_or.has_value()) return;
    auto& sub = sub_or.value();

    // Insert out-of-order: registry sorts internally.
    auto z_or = sub.register_infrastructure_holon("zebra",  TickCounterLogic{});
    auto a_or = sub.register_infrastructure_holon("apple",  TickCounterLogic{});
    auto m_or = sub.register_infrastructure_holon("mango",  TickCounterLogic{});
    EXPECT(a_or && m_or && z_or, "register 3 in non-sorted order");

    // After unregister middle ("mango"), inserting "kiwi" should sort
    // between "apple" and "zebra" (i.e. land at index 1, not append).
    EXPECT(sub.unregister_infrastructure_holon("mango").has_value(),
           "unregister mango succeeds");
    auto k_or = sub.register_infrastructure_holon("kiwi", TickCounterLogic{});
    EXPECT(k_or.has_value(), "register kiwi post-unregister(mango)");

    // Sweep — all 3 should tick. tick_counter advances uniformly.
    auto* apple   = static_cast<pa::Holon<TickCounterLogic>*>(a_or->holon_ptr);
    auto* zebra   = static_cast<pa::Holon<TickCounterLogic>*>(z_or->holon_ptr);
    auto* kiwi    = static_cast<pa::Holon<TickCounterLogic>*>(k_or->holon_ptr);
    sub.sweep_infrastructure(pa::Task{});
    EXPECT(apple->logic().ticks == 1u, "apple ticked");
    EXPECT(zebra->logic().ticks == 1u, "zebra ticked");
    EXPECT(kiwi->logic().ticks  == 1u, "kiwi ticked (sorted between)");
    EXPECT(sub.infrastructure_count() == 3u, "count == 3 final");
}

int main() {
    test_register_lookup_finalize();
    test_name_collision();
    test_sweep_participation();
    test_lookup_negative_paths();
    test_capacity_exhaustion();
    test_sorted_invariant();
    test_slotspec_override();           // arc 25 — per-type SlotCount override
    test_unregister_infrastructure_holon();  // arc 43 — explicit teardown
    test_unregister_sorted_invariant();      // arc 43 — sorted-invariant under shift

    if (failures == 0) {
        std::fprintf(stderr,
            "OK - architecture L5 §7.6 infrastructure-holon registration tests passed\n");
        return 0;
    }
    std::fprintf(stderr, "FAILED - %d failure(s)\n", failures);
    return 1;
}
// Made with my soul - Swately <3
