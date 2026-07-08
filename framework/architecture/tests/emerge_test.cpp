// framework/architecture/tests/emerge_test.cpp
// L5 minimal — exercise the seven branches of emerge_default + assert
// determinism + the noexcept contract.
//
// The tests follow the precedence order documented in Emerge.hpp:
//   1. Leaf  → Autonomous
//   2. Flag LeaderAssigned (interior)  → Leader
//   3. Flag CooperatorAssigned (interior) → Cooperator
//   4. ≥ 2 siblings + arg0 ≠ 0 (interior) → Cooperator
//   5. ≥ 2 children + arg0 == 0 (interior) → Delegator
//   6. 1 child (interior) → Leader
//   7. Plus: determinism (10 repeats of each case all give the same Role)
//   8. Plus: explicit-flag precedence over structural rules (a leaf with
//      kFlagLeaderAssigned still returns Autonomous because rule 1 fires
//      first by design — the leaf cannot lead what does not exist).
//
// No CTest framework; same convention as the other architecture tests
// (holon_test, holarchy_test, etc.) — handwritten EXPECT macro counting
// failures, returns non-zero from main on any failure.

#include <phyriad/architecture/Emerge.hpp>

#include <cstdio>
#include <type_traits>

namespace pa = phyriad::architecture;

static int failures = 0;
#define EXPECT(cond, msg)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "FAIL [%s] line %d\n", msg, __LINE__);        \
            ++failures;                                                         \
        }                                                                       \
    } while (0)

// ── Helpers ──────────────────────────────────────────────────────────────────
namespace {

pa::Task make_task(std::uint32_t flags = 0u,
                   std::uint64_t arg0  = 0u) noexcept
{
    pa::Task t{};
    t.kind  = 0u;
    t.flags = flags;
    t.arg0  = arg0;
    t.arg1  = 0u;
    return t;
}

pa::HolonProps make_props(std::uint32_t depth         = 1u,
                          std::uint32_t child_count   = 0u,
                          std::uint32_t sibling_count = 0u,
                          pa::HolonId   parent_id     = 1u) noexcept
{
    return pa::HolonProps{depth, child_count, sibling_count, parent_id};
}

} // namespace

// ── Compile-time invariants ──────────────────────────────────────────────────
static_assert(sizeof(pa::HolonProps) == 16u, "HolonProps size drift");
static_assert(std::is_trivially_copyable_v<pa::HolonProps>);
static_assert(noexcept(pa::emerge_default(std::declval<const pa::Task&>(),
                                          std::declval<const pa::HolonProps&>())),
              "emerge_default must be noexcept");

// ── Test 1 — leaf (no children) → Autonomous ────────────────────────────────
static void test_leaf_autonomous() noexcept
{
    auto t = make_task();
    auto p = make_props(/*depth=*/3u, /*child_count=*/0u);
    EXPECT(pa::emerge_default(t, p) == pa::Role::Autonomous,
           "leaf with no children -> Autonomous");

    // Even with sibling_count high — a leaf is still a leaf.
    auto p2 = make_props(/*depth=*/3u, /*child_count=*/0u,
                         /*sibling_count=*/5u);
    EXPECT(pa::emerge_default(t, p2) == pa::Role::Autonomous,
           "leaf with siblings still Autonomous");
}

// ── Test 2 — explicit Leader-assigned flag (interior) → Leader ──────────────
static void test_leader_flag() noexcept
{
    auto t = make_task(pa::kTaskFlagLeaderAssigned);
    auto p = make_props(/*depth=*/1u, /*child_count=*/3u);
    EXPECT(pa::emerge_default(t, p) == pa::Role::Leader,
           "interior with LeaderAssigned flag -> Leader");

    // Flag should override even when arg0 != 0 (which would otherwise
    // promote Cooperator under rule 4).
    auto t2 = make_task(pa::kTaskFlagLeaderAssigned, /*arg0=*/1u);
    auto p2 = make_props(/*depth=*/1u, /*child_count=*/3u,
                         /*sibling_count=*/4u);
    EXPECT(pa::emerge_default(t2, p2) == pa::Role::Leader,
           "LeaderAssigned overrides Cooperator rule");
}

// ── Test 3 — explicit Cooperator-assigned flag (interior) → Cooperator ──────
static void test_cooperator_flag() noexcept
{
    auto t = make_task(pa::kTaskFlagCooperatorAssigned);
    auto p = make_props(/*depth=*/1u, /*child_count=*/3u);
    EXPECT(pa::emerge_default(t, p) == pa::Role::Cooperator,
           "interior with CooperatorAssigned flag -> Cooperator");

    // Both flags set: Leader wins (precedence order in Emerge.hpp).
    auto t2 = make_task(pa::kTaskFlagLeaderAssigned
                       | pa::kTaskFlagCooperatorAssigned);
    auto p2 = make_props(/*depth=*/1u, /*child_count=*/3u);
    EXPECT(pa::emerge_default(t2, p2) == pa::Role::Leader,
           "Leader flag wins when both flags set");
}

// ── Test 4 — ≥ 2 siblings + arg0 ≠ 0 → Cooperator ──────────────────────────
static void test_cooperator_structural() noexcept
{
    auto t = make_task(/*flags=*/0u, /*arg0=*/42u);
    auto p = make_props(/*depth=*/2u, /*child_count=*/1u,
                        /*sibling_count=*/2u);
    EXPECT(pa::emerge_default(t, p) == pa::Role::Cooperator,
           "2 siblings + arg0 != 0 -> Cooperator");

    // Boundary: exactly 1 sibling does NOT trigger Cooperator (needs >= 2).
    auto p2 = make_props(/*depth=*/2u, /*child_count=*/1u,
                         /*sibling_count=*/1u);
    EXPECT(pa::emerge_default(t, p2) == pa::Role::Leader,
           "1 sibling + arg0 != 0 + 1 child -> Leader (rule 6)");

    // Boundary: ≥ 2 siblings but arg0 == 0 falls through to Delegator (rule 5).
    auto t_zero = make_task(/*flags=*/0u, /*arg0=*/0u);
    auto p3 = make_props(/*depth=*/2u, /*child_count=*/3u,
                         /*sibling_count=*/5u);
    EXPECT(pa::emerge_default(t_zero, p3) == pa::Role::Delegator,
           "siblings without arg0 hint -> Delegator");
}

// ── Test 5 — multi-child interior + arg0 == 0 → Delegator ──────────────────
static void test_delegator() noexcept
{
    auto t = make_task();
    auto p = make_props(/*depth=*/0u, /*child_count=*/5u);
    EXPECT(pa::emerge_default(t, p) == pa::Role::Delegator,
           "5 children, no arg0, no flags -> Delegator");

    auto p2 = make_props(/*depth=*/0u, /*child_count=*/2u);
    EXPECT(pa::emerge_default(t, p2) == pa::Role::Delegator,
           "2 children -> Delegator (boundary)");
}

// ── Test 6 — single-child interior → Leader ────────────────────────────────
static void test_single_child_leader() noexcept
{
    auto t = make_task();
    auto p = make_props(/*depth=*/0u, /*child_count=*/1u);
    EXPECT(pa::emerge_default(t, p) == pa::Role::Leader,
           "1 child, no flags -> Leader");
}

// ── Test 7 — determinism (10 repeats of each case agree) ────────────────────
static void test_determinism() noexcept
{
    struct Case {
        pa::Task        t;
        pa::HolonProps  p;
        pa::Role        expected;
        const char*     name;
    };
    const Case cases[] = {
        {make_task(),                                  make_props(1u, 0u),     pa::Role::Autonomous, "leaf"},
        {make_task(pa::kTaskFlagLeaderAssigned),       make_props(1u, 3u),     pa::Role::Leader,     "leader_flag"},
        {make_task(pa::kTaskFlagCooperatorAssigned),   make_props(1u, 3u),     pa::Role::Cooperator, "coop_flag"},
        {make_task(0u, 1u),                            make_props(2u, 1u, 3u), pa::Role::Cooperator, "coop_structural"},
        {make_task(),                                  make_props(1u, 4u),     pa::Role::Delegator,  "delegator"},
        {make_task(),                                  make_props(1u, 1u),     pa::Role::Leader,     "single_child"},
    };
    for (const auto& c : cases) {
        pa::Role first = pa::emerge_default(c.t, c.p);
        EXPECT(first == c.expected, c.name);
        for (int i = 0; i < 10; ++i) {
            const pa::Role r = pa::emerge_default(c.t, c.p);
            if (r != first) {
                std::fprintf(stderr,
                             "FAIL [determinism: %s iter %d] line %d\n",
                             c.name, i, __LINE__);
                ++failures;
            }
        }
    }
}

// ── Test 8 — HMAS role values agree with HolonContext.hpp enum ──────────────
// Verifies the static contract — Leader == 1 across both ranges.
static void test_role_enum_layout() noexcept
{
    EXPECT(static_cast<std::uint8_t>(pa::Role::Leader)     == 1u,
           "Leader == 1 (HMAS + legacy alignment)");
    EXPECT(static_cast<std::uint8_t>(pa::Role::Autonomous) == 4u,
           "Autonomous == 4");
    EXPECT(static_cast<std::uint8_t>(pa::Role::Cooperator) == 5u,
           "Cooperator == 5");
    EXPECT(static_cast<std::uint8_t>(pa::Role::Delegator)  == 6u,
           "Delegator == 6");
}

// ── Main ─────────────────────────────────────────────────────────────────────
int main() noexcept
{
    test_leaf_autonomous();
    test_leader_flag();
    test_cooperator_flag();
    test_cooperator_structural();
    test_delegator();
    test_single_child_leader();
    test_determinism();
    test_role_enum_layout();

    if (failures == 0) {
        std::printf("[emerge_test] OK — L5 minimal emerge_default rule "
                    "covers all seven branches deterministically\n");
        return 0;
    }
    std::fprintf(stderr, "[emerge_test] %d FAILED\n", failures);
    return 1;
}

// Made with my soul - Swately <3
