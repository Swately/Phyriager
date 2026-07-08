// framework/architecture/tests/holarchy_test.cpp
// L4 (P4) — Holarchy<Root, MaxHolons> unit tests per HOLARCHY_DESIGN §10.
//
// Coverage:
//   §10.1 — Construction / destruction correctness (root + children).
//   §10.2 — Address stability (pointers stable across add_child calls).
//   §10.3 — Resource-exhaustion paths (arena, slot table, depth, children).
//   §10.4 — Sweep order determinism (post-order DFS: children before parents).
//   §10.6 — Heterogeneous Logic types in the same holarchy.
//   Extra  — is_valid, parent_of, depth_of, children_of, holon_count.
//   Extra  — Destruction order (reverse insertion → children first).
//
#include <phyriad/architecture/Holarchy.hpp>
#include <phyriad/architecture/Substrate.hpp>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

namespace pa = phyriad::architecture;

// ── Test harness ─────────────────────────────────────────────────────────────
static int failures = 0;
#define EXPECT(cond, msg)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);       \
            ++failures;                                                         \
        }                                                                       \
    } while (0)

// ── Shared POD types ──────────────────────────────────────────────────────────
struct MsgA { std::uint64_t seq; };
struct MsgB { std::uint64_t seq; std::uint32_t val; std::uint32_t pad; };
static_assert(phyriad::schema::PodMessage<MsgA>);
static_assert(phyriad::schema::PodMessage<MsgB>);

// ── Logics ────────────────────────────────────────────────────────────────────

// EmptyLogic — minimal; zero channels; records tick calls + sweep indices.
struct EmptyLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t tick_count = 0;
    std::uint64_t last_sweep = 0;

    pa::TickResult tick(auto& ctx) noexcept {
        ++tick_count;
        last_sweep = ctx.sweep_index();
        return pa::TickResult::Done;
    }
};

// CountingLogic — records the order in which ticks arrive relative to a global
// counter. Used to verify post-order DFS sweep determinism.
struct CountingLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    static inline std::uint64_t global_counter = 0;
    std::uint64_t my_order = 0;  // set during first tick

    pa::TickResult tick(auto& /*ctx*/) noexcept {
        my_order = ++global_counter;
        return pa::TickResult::Done;
    }
};

// DestroyTracker — increments an external counter on destruction; used to
// verify destruction order (reverse insertion).
struct DestroyTracker {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    int* destroyed_count = nullptr;
    int  my_id           = 0;
    static inline std::array<int, 16> destroy_order{};
    static inline int destroy_seq = 0;

    // Move constructor: null the pointer so the moved-from object's destructor
    // doesn't count as a real destruction. Required for correct test accounting.
    DestroyTracker(DestroyTracker&& o) noexcept
        : destroyed_count(o.destroyed_count), my_id(o.my_id)
    { o.destroyed_count = nullptr; }
    DestroyTracker& operator=(DestroyTracker&&) = delete;
    DestroyTracker(const DestroyTracker&) = delete;
    DestroyTracker& operator=(const DestroyTracker&) = delete;
    DestroyTracker() noexcept = default;

    ~DestroyTracker() noexcept {
        if (destroyed_count) {
            destroy_order[static_cast<std::size_t>((*destroyed_count))] = my_id;
            ++(*destroyed_count);
        }
    }

    pa::TickResult tick(auto& /*ctx*/) noexcept { return pa::TickResult::Done; }
};

// LogicB — distinct type from EmptyLogic; used to test heterogeneous storage.
struct LogicB {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    std::uint64_t ticks = 0;
    pa::TickResult tick(auto& /*ctx*/) noexcept { ++ticks; return pa::TickResult::Done; }
};

static_assert(pa::HolonLogic<EmptyLogic>);
static_assert(pa::HolonLogic<CountingLogic>);
static_assert(pa::HolonLogic<LogicB>);

// ── Helpers ───────────────────────────────────────────────────────────────────
// Empty HolonConfig — no channels to wire.
static pa::HolonConfig empty_cfg() noexcept { return pa::HolonConfig{}; }

// Create a substrate for tests (unique name per call via __LINE__ / a counter).
// Returns a default-created substrate under namespace "holarchy_test".
static pa::Substrate make_substrate(const char* name) {
    return pa::Substrate::create(name, 1u).value();
}

// ── §10.1 — Construction / destruction correctness ───────────────────────────
static void test_construction() {
    auto sub = make_substrate("holarchy_t_construct");

    auto h_res = pa::Holarchy<EmptyLogic>::create(sub, empty_cfg(), EmptyLogic{},
                                                   /*arena_bytes=*/64 * 1024u);
    EXPECT(h_res.has_value(), "§10.1 create() succeeds");
    auto& h = *h_res;

    EXPECT(h.holon_count() == 1,          "§10.1 holon_count=1 after create");
    EXPECT(h.root() == 1u,                "§10.1 root == 1");
    EXPECT(h.depth_of(1u) == 0u,          "§10.1 root depth == 0");
    EXPECT(h.parent_of(1u) == pa::kInvalidHolonId, "§10.1 root has no parent");
    EXPECT(h.is_valid(1u),                "§10.1 root is_valid");
    EXPECT(!h.is_valid(0u),               "§10.1 slot 0 is not valid");
    EXPECT(h.children_of(1u).empty(),     "§10.1 root has no children yet");

    // Add two children.
    auto c1_res = h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});
    EXPECT(c1_res.has_value(),            "§10.1 add_child c1 succeeds");
    auto c1 = c1_res.value();
    EXPECT(c1 == 2u,                      "§10.1 c1 == 2");

    auto c2_res = h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});
    EXPECT(c2_res.has_value(),            "§10.1 add_child c2 succeeds");
    auto c2 = c2_res.value();
    EXPECT(c2 == 3u,                      "§10.1 c2 == 3");

    EXPECT(h.holon_count() == 3u,         "§10.1 holon_count == 3");
    EXPECT(h.depth_of(c1) == 1u,          "§10.1 c1 depth == 1");
    EXPECT(h.parent_of(c1) == 1u,         "§10.1 c1 parent == root");
    EXPECT(h.parent_of(c2) == 1u,         "§10.1 c2 parent == root");

    auto kids = h.children_of(1u);
    EXPECT(kids.size() == 2u,             "§10.1 root has 2 children");
    EXPECT(kids.begin()[0] == c1,         "§10.1 children_of[0] == c1 (insertion order)");
    EXPECT(kids.begin()[1] == c2,         "§10.1 children_of[1] == c2 (insertion order)");

    // Add a grandchild.
    auto gc_res = h.add_child<EmptyLogic>(c1, empty_cfg(), EmptyLogic{});
    EXPECT(gc_res.has_value(),            "§10.1 grandchild add_child succeeds");
    auto gc = gc_res.value();
    EXPECT(gc == 4u,                      "§10.1 grandchild id == 4");
    EXPECT(h.depth_of(gc) == 2u,          "§10.1 grandchild depth == 2");
    EXPECT(h.parent_of(gc) == c1,         "§10.1 grandchild parent == c1");
    EXPECT(h.children_of(c1).size() == 1u,"§10.1 c1 has 1 child");
}

// ── §10.2 — Address stability ─────────────────────────────────────────────────
static void test_address_stability() {
    auto sub = make_substrate("holarchy_t_addrst");
    auto h_res = pa::Holarchy<EmptyLogic>::create(sub, empty_cfg(), EmptyLogic{},
                                                   64 * 1024u);
    EXPECT(h_res.has_value(), "§10.2 create");
    auto& h = *h_res;

    auto c1 = h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{}).value();
    const pa::Holon<EmptyLogic>* p1_before = h.get_holon<EmptyLogic>(c1);
    EXPECT(p1_before != nullptr, "§10.2 get_holon returns non-null");

    // Add more children — arena cursor moves but existing holon must not.
    (void)h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});
    (void)h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});

    const pa::Holon<EmptyLogic>* p1_after = h.get_holon<EmptyLogic>(c1);
    EXPECT(p1_before == p1_after, "§10.2 holon address stable after more add_child calls");
}

// ── §10.3 — Resource-exhaustion paths ────────────────────────────────────────
static void test_resource_exhaustion() {
    auto sub = make_substrate("holarchy_t_exhaust");

    // Arena overflow: root already consumes sizeof(Holon<EmptyLogic>) rounded
    // up; give an arena just large enough for root but not a second holon.
    {
        const std::size_t tiny = sizeof(pa::Holon<EmptyLogic>);  // barely root
        auto h_res = pa::Holarchy<EmptyLogic>::create(sub, empty_cfg(), EmptyLogic{}, tiny);
        EXPECT(h_res.has_value(), "§10.3 create with tiny arena (just fits root)");
        auto& h = *h_res;
        auto res = h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});
        EXPECT(!res.has_value(), "§10.3 arena overflow → error");
        if (!res.has_value()) {
            EXPECT(res.error().code == phyriad::ErrorCode::ResourceExhausted,
                   "§10.3 arena overflow → ResourceExhausted");
        }
    }

    // Slot table overflow: Holarchy<EmptyLogic, 3> has MaxHolons=3 → slots 0,1,2 →
    // root=1, c1=2 use them all; c2 hits the limit.
    {
        auto h_res = pa::Holarchy<EmptyLogic, 3u>::create(sub, empty_cfg(), EmptyLogic{}, 64 * 1024u);
        EXPECT(h_res.has_value(), "§10.3 create MaxHolons=3");
        auto& h = *h_res;
        auto c1 = h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});
        EXPECT(c1.has_value(), "§10.3 c1 ok (slot 2)");
        auto c2 = h.add_child<EmptyLogic>(1u, empty_cfg(), EmptyLogic{});
        EXPECT(!c2.has_value(), "§10.3 slot overflow → error");
        if (!c2.has_value()) {
            EXPECT(c2.error().code == phyriad::ErrorCode::ResourceExhausted,
                   "§10.3 slot overflow → ResourceExhausted");
        }
    }

    // Depth overflow: chain 8 levels deep (kMaxHolarchyDepth=8 → depth 0..7 ok,
    // depth 8 must fail).
    {
        auto h_res = pa::Holarchy<EmptyLogic>::create(sub, empty_cfg(), EmptyLogic{}, 256 * 1024u);
        EXPECT(h_res.has_value(), "§10.3 create for depth test");
        auto& h = *h_res;
        pa::HolonId cur = 1u;
        for (std::size_t d = 0; d < pa::kMaxHolarchyDepth - 1u; ++d) {
            auto r = h.add_child<EmptyLogic>(cur, empty_cfg(), EmptyLogic{});
            EXPECT(r.has_value(), "§10.3 depth chain step ok");
            if (r.has_value()) cur = r.value();
        }
        // cur is now at depth kMaxHolarchyDepth-1; adding another child would be depth kMaxHolarchyDepth.
        auto overflow = h.add_child<EmptyLogic>(cur, empty_cfg(), EmptyLogic{});
        EXPECT(!overflow.has_value(), "§10.3 depth overflow → error");
        if (!overflow.has_value()) {
            EXPECT(overflow.error().code == phyriad::ErrorCode::ResourceExhausted,
                   "§10.3 depth overflow → ResourceExhausted");
        }
    }

    // Invalid parent_id.
    {
        auto h_res = pa::Holarchy<EmptyLogic>::create(sub, empty_cfg(), EmptyLogic{}, 64 * 1024u);
        EXPECT(h_res.has_value(), "§10.3 create for invalid parent test");
        auto& h = *h_res;
        auto r = h.add_child<EmptyLogic>(99u, empty_cfg(), EmptyLogic{});
        EXPECT(!r.has_value(), "§10.3 invalid parent_id → error");
        if (!r.has_value()) {
            EXPECT(r.error().code == phyriad::ErrorCode::InvalidArgument,
                   "§10.3 invalid parent_id → InvalidArgument");
        }
    }
}

// ── §10.4 — Sweep order determinism (post-order DFS) ─────────────────────────
//
// Tree:
//        1 (root)
//       / \
//      2   3
//     / \
//    4   5
//
// Post-order DFS: 4, 5, 2, 3, 1.
//
static void test_sweep_order() {
    auto sub = make_substrate("holarchy_t_sweep");
    CountingLogic::global_counter = 0;

    auto h_res = pa::Holarchy<CountingLogic>::create(sub, empty_cfg(), CountingLogic{},
                                                      256 * 1024u);
    EXPECT(h_res.has_value(), "§10.4 create");
    auto& h = *h_res;

    auto c2 = h.add_child<CountingLogic>(1u, empty_cfg(), CountingLogic{}).value();
    auto c3 = h.add_child<CountingLogic>(1u, empty_cfg(), CountingLogic{}).value();
    auto c4 = h.add_child<CountingLogic>(c2, empty_cfg(), CountingLogic{}).value();
    auto c5 = h.add_child<CountingLogic>(c2, empty_cfg(), CountingLogic{}).value();

    EXPECT(c2 == 2u, "§10.4 c2 id");
    EXPECT(c3 == 3u, "§10.4 c3 id");
    EXPECT(c4 == 4u, "§10.4 c4 id");
    EXPECT(c5 == 5u, "§10.4 c5 id");

    pa::Task t{};
    h.sweep(t);

    // Post-order DFS: 4, 5, 2, 3, 1.
    auto* h4 = h.get_holon<CountingLogic>(c4);
    auto* h5 = h.get_holon<CountingLogic>(c5);
    auto* h2 = h.get_holon<CountingLogic>(c2);
    auto* h3 = h.get_holon<CountingLogic>(c3);
    auto* h1 = h.get_holon<CountingLogic>(1u);

    EXPECT(h4 != nullptr && h5 != nullptr && h2 != nullptr && h3 != nullptr && h1 != nullptr,
           "§10.4 all get_holon succeed");
    if (h4 && h5 && h2 && h3 && h1) {
        EXPECT(h4->logic().my_order == 1u, "§10.4 node 4 ticked first");
        EXPECT(h5->logic().my_order == 2u, "§10.4 node 5 ticked second");
        EXPECT(h2->logic().my_order == 3u, "§10.4 node 2 ticked third");
        EXPECT(h3->logic().my_order == 4u, "§10.4 node 3 ticked fourth");
        EXPECT(h1->logic().my_order == 5u, "§10.4 node 1 (root) ticked last");
    }

    // Determinism: second sweep must follow the same order.
    CountingLogic::global_counter = 0;
    h.sweep(t);
    EXPECT(h.sweep_index() == 2u, "§10.4 sweep_index increments");
    if (h4 && h5 && h2 && h3 && h1) {
        EXPECT(h4->logic().my_order == 1u, "§10.4 sweep 2: node 4 first (deterministic)");
        EXPECT(h1->logic().my_order == 5u, "§10.4 sweep 2: root last (deterministic)");
    }
}

// ── §10.6 — Heterogeneous Logic types ────────────────────────────────────────
static void test_heterogeneous_logics() {
    auto sub = make_substrate("holarchy_t_hetero");
    auto h_res = pa::Holarchy<EmptyLogic>::create(sub, empty_cfg(), EmptyLogic{}, 256 * 1024u);
    EXPECT(h_res.has_value(), "§10.6 create with EmptyLogic root");
    auto& h = *h_res;

    // Add children of a different Logic type (LogicB).
    auto c_b1 = h.add_child<LogicB>(1u, empty_cfg(), LogicB{}).value();
    auto c_b2 = h.add_child<LogicB>(1u, empty_cfg(), LogicB{}).value();
    // Add a grandchild of yet another type (CountingLogic).
    CountingLogic::global_counter = 0;
    auto gc_c = h.add_child<CountingLogic>(c_b1, empty_cfg(), CountingLogic{}).value();

    EXPECT(h.holon_count() == 4u, "§10.6 holon_count == 4");

    // Typed lookup must return the right type and nullptr for wrong type.
    auto* root_empty = h.get_holon<EmptyLogic>(1u);
    auto* b1         = h.get_holon<LogicB>(c_b1);
    auto* b2         = h.get_holon<LogicB>(c_b2);
    auto* gc         = h.get_holon<CountingLogic>(gc_c);

    EXPECT(root_empty != nullptr, "§10.6 root is EmptyLogic");
    EXPECT(b1 != nullptr,         "§10.6 c_b1 is LogicB");
    EXPECT(b2 != nullptr,         "§10.6 c_b2 is LogicB");
    EXPECT(gc != nullptr,         "§10.6 gc_c is CountingLogic");

    // Wrong type lookup returns nullptr (debug build checks tag; release UB
    // — test relies on debug mode or function-pointer comparison).
#ifndef NDEBUG
    auto* bad = h.get_holon<LogicB>(1u);  // root is EmptyLogic, not LogicB
    EXPECT(bad == nullptr, "§10.6 get_holon<wrong type> returns nullptr in debug");
#endif

    // Sweep must tick all four via their respective adapters.
    pa::Task t{};
    h.sweep(t);

    EXPECT(root_empty && root_empty->logic().tick_count == 1u, "§10.6 root ticked");
    EXPECT(b1 && b1->logic().ticks == 1u, "§10.6 b1 ticked");
    EXPECT(b2 && b2->logic().ticks == 1u, "§10.6 b2 ticked");
    EXPECT(gc && gc->logic().my_order == 1u, "§10.6 grandchild ticked first (deepest leaf)");
}

// ── Extra — Destruction order ─────────────────────────────────────────────────
// Verify that the Holarchy destructor calls children before parents.
static void test_destruction_order() {
    int destroyed = 0;
    DestroyTracker::destroy_seq = 0;
    for (auto& v : DestroyTracker::destroy_order) v = 0;

    {
        auto sub = make_substrate("holarchy_t_destr");
        DestroyTracker root_t; root_t.destroyed_count = &destroyed; root_t.my_id = 1;
        auto h_res = pa::Holarchy<DestroyTracker>::create(sub, empty_cfg(),
                                                           std::move(root_t), 256 * 1024u);
        EXPECT(h_res.has_value(), "destroy_order: create");
        auto& h = *h_res;

        DestroyTracker c_t; c_t.destroyed_count = &destroyed; c_t.my_id = 2;
        auto c2 = h.add_child<DestroyTracker>(1u, empty_cfg(), std::move(c_t)).value();

        DestroyTracker gc_t; gc_t.destroyed_count = &destroyed; gc_t.my_id = 3;
        (void)h.add_child<DestroyTracker>(c2, empty_cfg(), std::move(gc_t));
        // At this point: root(1) -> c(2) -> gc(3).
    }  // ~Holarchy() here

    // Insertion order: root(1), child(2), grandchild(3) → IDs 1,2,3.
    // Reverse insertion order destruction: 3, 2, 1 (grandchild first, root last).
    EXPECT(destroyed == 3, "destroy_order: all 3 destroyed");
    if (destroyed == 3) {
        EXPECT(DestroyTracker::destroy_order[0] == 3, "destroy_order[0] == grandchild (3)");
        EXPECT(DestroyTracker::destroy_order[1] == 2, "destroy_order[1] == child (2)");
        EXPECT(DestroyTracker::destroy_order[2] == 1, "destroy_order[2] == root (1)");
    }
}

// ── Arc 9 (2026-05-28) — sweep dispatches emerge_default(task, props) ───────
// `Holarchy::sweep` no longer hardcodes `Role::Default`; instead it derives
// `HolonProps` per slot and passes `emerge_default(task, props)` to the tick
// adapter. This test verifies the dispatch path end-to-end.
//
// Tree:
//        1 (root)              ← multi-child interior, task.arg0 = 0  → Delegator
//       / \
//      2   3                   ← root has 2 kids; siblings (each other);
//     / \   \                    arg0 = 0 → 2 and 3 also multi-child? No:
//    4   5   6                   2 has 2 kids (4,5) → Delegator; 3 has 1 kid (6) → Leader
//                              ← 4, 5, 6 leaves → Autonomous

struct RoleCaptureLogic {
    using PublisherTypes  = pa::TypeList<>;
    using SubscriberTypes = pa::TypeList<>;
    using BlackboardTypes = pa::TypeList<>;
    using PheromoneTypes  = pa::TypeList<>;

    pa::Role        last_role = pa::Role::Default;  // sentinel; overwritten on first tick
    std::uint32_t   tick_count = 0;

    pa::TickResult tick(auto& ctx) noexcept {
        last_role = ctx.current_role();
        ++tick_count;
        return pa::TickResult::Done;
    }
};
static_assert(pa::HolonLogic<RoleCaptureLogic>);

static void test_sweep_role_dispatch() {
    auto sub = make_substrate("holarchy_t_role");

    auto h_res = pa::Holarchy<RoleCaptureLogic>::create(
        sub, empty_cfg(), RoleCaptureLogic{}, /*arena_bytes=*/256 * 1024u);
    EXPECT(h_res.has_value(), "arc9 create root");
    if (!h_res.has_value()) return;
    auto& h = *h_res;

    // Build the tree:  1 -> {2, 3};  2 -> {4, 5};  3 -> {6}.
    auto c2 = h.add_child<RoleCaptureLogic>(1u, empty_cfg(), RoleCaptureLogic{}).value();
    auto c3 = h.add_child<RoleCaptureLogic>(1u, empty_cfg(), RoleCaptureLogic{}).value();
    auto c4 = h.add_child<RoleCaptureLogic>(c2, empty_cfg(), RoleCaptureLogic{}).value();
    auto c5 = h.add_child<RoleCaptureLogic>(c2, empty_cfg(), RoleCaptureLogic{}).value();
    auto c6 = h.add_child<RoleCaptureLogic>(c3, empty_cfg(), RoleCaptureLogic{}).value();
    EXPECT(c2 == 2u && c3 == 3u && c4 == 4u && c5 == 5u && c6 == 6u,
           "arc9 child ids sequential");

    // ── Default Task — task.arg0 == 0, no role-flag bits ────────────────────
    pa::Task t_default{};
    h.sweep(t_default);

    auto* root_holon = h.get_holon<RoleCaptureLogic>(1u);
    auto* h2 = h.get_holon<RoleCaptureLogic>(c2);
    auto* h3 = h.get_holon<RoleCaptureLogic>(c3);
    auto* h4 = h.get_holon<RoleCaptureLogic>(c4);
    auto* h5 = h.get_holon<RoleCaptureLogic>(c5);
    auto* h6 = h.get_holon<RoleCaptureLogic>(c6);
    EXPECT(root_holon && h2 && h3 && h4 && h5 && h6,
           "arc9 all holons retrievable");
    if (!root_holon || !h2 || !h3 || !h4 || !h5 || !h6) return;

    // Per emerge_default rules:
    //   * Leaves (4, 5, 6): child_count = 0 → Autonomous.
    //   * Interior 2 (child_count = 2, arg0 = 0): Delegator.
    //   * Interior 3 (child_count = 1): Leader.
    //   * Root 1 (child_count = 2, arg0 = 0): Delegator.
    EXPECT(h4->logic().last_role == pa::Role::Autonomous, "arc9 leaf 4 -> Autonomous");
    EXPECT(h5->logic().last_role == pa::Role::Autonomous, "arc9 leaf 5 -> Autonomous");
    EXPECT(h6->logic().last_role == pa::Role::Autonomous, "arc9 leaf 6 -> Autonomous");
    EXPECT(h2->logic().last_role == pa::Role::Delegator,  "arc9 interior 2 -> Delegator");
    EXPECT(h3->logic().last_role == pa::Role::Leader,     "arc9 interior 3 -> Leader (single child)");
    EXPECT(root_holon->logic().last_role == pa::Role::Delegator,
           "arc9 root -> Delegator (2 kids, arg0 = 0)");

    // ── Task with Leader hint flag — overrides structural rule ─────────────
    pa::Task t_leader{};
    t_leader.flags = pa::kTaskFlagLeaderAssigned;
    h.sweep(t_leader);

    // Leaves stay Autonomous (rule 1 fires before flag rule).
    EXPECT(h4->logic().last_role == pa::Role::Autonomous,
           "arc9 leader-flag: leaf stays Autonomous (rule 1 first)");
    // Non-leaves get Leader by the flag rule.
    EXPECT(h2->logic().last_role == pa::Role::Leader, "arc9 leader-flag: 2 -> Leader");
    EXPECT(h3->logic().last_role == pa::Role::Leader, "arc9 leader-flag: 3 -> Leader");
    EXPECT(root_holon->logic().last_role == pa::Role::Leader,
           "arc9 leader-flag: root -> Leader");

    // ── Task with Cooperator structural hint (arg0 != 0) ────────────────────
    pa::Task t_coop{};
    t_coop.arg0 = 1u;
    h.sweep(t_coop);

    // Sibling-count threshold for Cooperator is >= 2. Among interior nodes,
    // only those with >= 2 siblings get Cooperator. In our tree:
    //   * 2 has sibling 3      → sibling_count = 1   → falls through to Delegator.
    //   * 3 has sibling 2      → sibling_count = 1   → falls through to Leader.
    //   * root has 0 siblings  → falls through to Delegator.
    // So the Cooperator rule doesn't trigger for THIS tree shape — but the
    // task.arg0 path is exercised (rule 4 evaluated; rule 5 fires).
    EXPECT(h2->logic().last_role == pa::Role::Delegator,
           "arc9 coop-arg0 + 1 sibling: 2 -> Delegator (not Cooperator)");
    EXPECT(h3->logic().last_role == pa::Role::Leader,
           "arc9 coop-arg0 + 1 sibling + 1 child: 3 -> Leader");

    // ── Build a peer-rich tree to actually exercise Cooperator ─────────────
    // Add 3 more kids to root so child 2 sees sibling_count = 4 (peers 3, 7, 8, 9).
    auto c7 = h.add_child<RoleCaptureLogic>(1u, empty_cfg(), RoleCaptureLogic{}).value();
    auto c8 = h.add_child<RoleCaptureLogic>(1u, empty_cfg(), RoleCaptureLogic{}).value();
    auto c9 = h.add_child<RoleCaptureLogic>(1u, empty_cfg(), RoleCaptureLogic{}).value();
    EXPECT(c7 == 7u && c8 == 8u && c9 == 9u, "arc9 peer-children created");

    h.sweep(t_coop);  // arg0 = 1, sibling_count for 2 is now 4

    // With sibling_count = 4 and arg0 != 0, rule 4 fires for interior 2 →
    // Cooperator. The new peer leaves 7, 8, 9 stay Autonomous.
    EXPECT(h2->logic().last_role == pa::Role::Cooperator,
           "arc9 peer-tree coop-arg0: 2 -> Cooperator (4 siblings, arg0 != 0)");

    // tick_count advances per sweep.
    EXPECT(root_holon->logic().tick_count == 4u,
           "arc9 root ticked exactly 4 times (4 sweeps)");
}

// ── main ──────────────────────────────────────────────────────────────────────
int main() {
    test_construction();
    test_address_stability();
    test_resource_exhaustion();
    test_sweep_order();
    test_heterogeneous_logics();
    test_destruction_order();
    test_sweep_role_dispatch();

    if (failures == 0) {
        std::fprintf(stdout, "holarchy_test: all tests PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "holarchy_test: %d FAILURE(S)\n", failures);
    return 1;
}
// Made with my soul - Swately <3
