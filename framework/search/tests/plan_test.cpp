// framework/search/tests/plan_test.cpp
// Correctness oracle for AND-OR backward planning (P2): plan_backward[_cost].
//
// D-13/14 gate. Covers SEARCH_IMPLEMENTATION_STRATEGIES §5 (plan_test):
//  §1 logs→planks→table → expected post-order plan (have logs ⇒ log emits no step);
//  §2 unreachable goal (no logs, no producer) → false, honest no-plan;
//  §3 cheapest-recipe: an item with an expensive (inserted first) and a cheap recipe
//     → plan_backward picks the FIRST (expensive), plan_backward_cost picks the CHEAP
//     one — demonstrating both cost-awareness and the first-obtainable default.
#include <phyriad/search/Plan.hpp>

#include <cstdint>
#include <cstdio>

using namespace phyriad::search;

namespace {

struct PNode { std::uint8_t kind; };   // 0 = OR item, 1 = AND recipe
struct PEdge { float w; };             // producer-edge cost (cost-aware)
using PGraph = Graph<PNode, PEdge, 16, 32>;

// One shared ctx for all three callbacks (each casts + uses what it needs).
struct TestCtx { const PGraph* g; std::uint64_t have; };   // have: bit n ⇒ node n satisfied

bool     sat_fn (NodeId n, void* c) noexcept { return ((static_cast<TestCtx*>(c)->have >> n) & 1ull) != 0ull; }
NodeKind kind_fn(NodeId n, void* c) noexcept {
    return static_cast<TestCtx*>(c)->g->node(n).kind ? NodeKind::AndRecipe : NodeKind::OrItem;
}
float    w_fn   (EdgeId e, void* c) noexcept { return static_cast<TestCtx*>(c)->g->edge_payload(e).w; }

int g_pass = 0;
int g_fail = 0;
#define SECTION(msg) std::printf("  § %s\n", (msg))
#define EXPECT(cond)                                                            \
    do { if (cond) { ++g_pass; }                                                \
         else { ++g_fail; std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (false)

// ── §1 logs→planks→table ──────────────────────────────────────────────────────
void test_linear_plan() {
    SECTION("Test 1: logs(have)→planks→table → [make planks, make table]");
    PGraph g;
    const NodeId log   = g.add_node(PNode{0});   // 0 item
    const NodeId plank = g.add_node(PNode{0});   // 1 item
    const NodeId table = g.add_node(PNode{0});   // 2 item
    const NodeId r_pl  = g.add_node(PNode{1});   // 3 recipe (planks from log)
    const NodeId r_tb  = g.add_node(PNode{1});   // 4 recipe (table from planks)
    g.add_edge(plank, r_pl, PEdge{1.0f});        // planks produced by r_pl
    g.add_edge(r_pl,  log,  PEdge{0.0f});        // r_pl needs log
    g.add_edge(table, r_tb, PEdge{1.0f});        // table produced by r_tb
    g.add_edge(r_tb,  plank, PEdge{0.0f});       // r_tb needs planks
    g.finalize();

    TestCtx ctx{&g, 1ull << log};                // we have logs
    SearchArena<16> a;
    PlanStep steps[16]; std::uint32_t n = 0;

    const bool ok = plan_backward(g, table, sat_fn, kind_fn, &ctx, a, steps, &n);
    EXPECT(ok);
    EXPECT(n == 2u);                             // log already had → no step for it
    EXPECT(steps[0].make == plank && steps[0].via_recipe == r_pl);   // ingredients first
    EXPECT(steps[1].make == table && steps[1].via_recipe == r_tb);   // result last

    // Cost-aware variant yields the same plan here (single recipe per item).
    std::uint32_t nc = 0;
    const bool okc = plan_backward_cost(g, table, sat_fn, kind_fn, w_fn, &ctx, a, steps, &nc);
    EXPECT(okc && nc == 2u && steps[1].make == table);
}

// ── §2 unreachable → false ────────────────────────────────────────────────────
void test_unreachable() {
    SECTION("Test 2: no logs + log has no producer → unreachable → false");
    PGraph g;
    const NodeId log   = g.add_node(PNode{0});
    const NodeId plank = g.add_node(PNode{0});
    const NodeId r_pl  = g.add_node(PNode{1});
    g.add_edge(plank, r_pl, PEdge{1.0f});
    g.add_edge(r_pl,  log,  PEdge{0.0f});
    g.finalize();

    TestCtx ctx{&g, 0ull};                       // we have NOTHING (no log)
    SearchArena<16> a;
    PlanStep steps[16]; std::uint32_t n = 99;
    const bool ok = plan_backward(g, plank, sat_fn, kind_fn, &ctx, a, steps, &n);
    EXPECT(!ok);
    EXPECT(n == 0u);                             // honest no-plan, not partial
}

// ── §3 cheapest recipe vs first-obtainable ────────────────────────────────────
void test_cheapest_recipe() {
    SECTION("Test 3: two recipes — plan_backward picks first, _cost picks cheapest");
    PGraph g;
    const NodeId log   = g.add_node(PNode{0});   // 0
    const NodeId plank = g.add_node(PNode{0});   // 1
    const NodeId r_exp = g.add_node(PNode{1});   // 2 expensive recipe (inserted FIRST)
    const NodeId r_chp = g.add_node(PNode{1});   // 3 cheap recipe (inserted SECOND)
    g.add_edge(plank, r_exp, PEdge{5.0f});       // producer edge cost 5 (first)
    g.add_edge(plank, r_chp, PEdge{1.0f});       // producer edge cost 1 (second)
    g.add_edge(r_exp, log,   PEdge{0.0f});
    g.add_edge(r_chp, log,   PEdge{0.0f});
    g.finalize();

    TestCtx ctx{&g, 1ull << log};
    SearchArena<16> a;
    PlanStep steps[16]; std::uint32_t n = 0;

    // First-obtainable: picks r_exp (the first producer in insertion order).
    const bool ok1 = plan_backward(g, plank, sat_fn, kind_fn, &ctx, a, steps, &n);
    EXPECT(ok1 && n == 1u);
    EXPECT(steps[0].make == plank && steps[0].via_recipe == r_exp);

    // Cost-aware: picks r_chp (producer edge 1 < 5).
    const bool ok2 = plan_backward_cost(g, plank, sat_fn, kind_fn, w_fn, &ctx, a, steps, &n);
    EXPECT(ok2 && n == 1u);
    EXPECT(steps[0].make == plank && steps[0].via_recipe == r_chp);
}

} // namespace

int main() {
    std::printf("[plan_test] phyriad_search — AND-OR backward planning P2\n");
    std::printf("----------------------------------------------------------------\n");
    test_linear_plan();
    test_unreachable();
    test_cheapest_recipe();
    std::printf("----------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
