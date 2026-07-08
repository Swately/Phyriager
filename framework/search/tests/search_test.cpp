// framework/search/tests/search_test.cpp
// Unit tests for search P0 algorithms: BFS, DFS, topo_sort + the zero-alloc proof.
//
// Covers SEARCH_IMPLEMENTATION_STRATEGIES §5 (search_test): BFS/DFS visit order on a
// known graph; reachability matched against a brute O(N·E) reference; topo_sort order
// validity on a DAG + cycle → Error (with valid acyclic prefix); the SearchArena
// min-heap primitive; and the strongest D-2 proof — a global operator-new override
// asserting NO heap allocation happens inside any bfs/dfs/topo_sort call.
#include <phyriad/search/Search.hpp>
#include <phyriad/search/Plan.hpp>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>

// ── Global operator new/delete override — the zero-alloc sentinel (D-2) ────────
// When g_alloc_guard is armed, any heap allocation flips g_alloc_violation. We
// still satisfy the request via malloc so the process stays correct; the test
// arms the guard only around the search calls (after a warmup) and asserts the
// flag stayed false.
namespace { bool g_alloc_guard = false; bool g_alloc_violation = false; }

void* operator new(std::size_t n) {
    if (g_alloc_guard) g_alloc_violation = true;
    void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p;
}
void* operator new[](std::size_t n) {
    if (g_alloc_guard) g_alloc_violation = true;
    void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::search;

namespace {

struct TNode { std::uint32_t id; };
struct TEdge { std::uint32_t w; };

using TGraph = Graph<TNode, TEdge, 16, 32>;
using TArena = SearchArena<16>;

// Callbacks for the zero-alloc coverage of dijkstra/astar/plan_backward (Test 7).
float    ta_weight(EdgeId e, void* ctx) noexcept {
    return static_cast<float>(static_cast<const TGraph*>(ctx)->edge_payload(e).w);
}
float    ta_zero_h(NodeId, void*) noexcept { return 0.0f; }
bool     ta_sat   (NodeId n, void*) noexcept { return n == 0u; }                 // node 0 = "have it"
NodeKind ta_kind  (NodeId n, void*) noexcept {                                   // ids >= 3 are recipes
    return n >= 3u ? NodeKind::AndRecipe : NodeKind::OrItem;
}

int g_pass = 0;
int g_fail = 0;

#define SECTION(msg) std::printf("  § %s\n", (msg))
#define EXPECT(cond)                                                            \
    do {                                                                        \
        if (cond) { ++g_pass; }                                                 \
        else { ++g_fail; std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (false)

// Standard 6-node DAG used by BFS/DFS/reachability:
//   0->1, 0->2, 1->3, 2->3, 2->4, 3->5   (+ node 6 isolated, unreachable from 0)
void build_dag(TGraph& g) {
    for (std::uint32_t i = 0; i < 7; ++i) g.add_node(TNode{i});
    g.add_edge(0, 1, TEdge{1});
    g.add_edge(0, 2, TEdge{1});
    g.add_edge(1, 3, TEdge{1});
    g.add_edge(2, 3, TEdge{1});
    g.add_edge(2, 4, TEdge{1});
    g.add_edge(3, 5, TEdge{1});
    g.finalize();
}

bool order_eq(const NodeId* got, std::uint32_t n, const NodeId* want, std::uint32_t wn) {
    if (n != wn) return false;
    for (std::uint32_t i = 0; i < n; ++i) if (got[i] != want[i]) return false;
    return true;
}

// Brute-force reachability oracle: fixpoint over all edges, O(N·E) per pass.
template <class G>
void brute_reachable(const G& g, NodeId start, bool* out /*size node_count*/) {
    const std::uint32_t n = g.node_count();
    for (std::uint32_t i = 0; i < n; ++i) out[i] = false;
    out[start] = true;
    bool changed = true;
    while (changed) {
        changed = false;
        for (NodeId u = 0; u < n; ++u) {
            if (!out[u]) continue;
            const auto nbrs = g.neighbors(u);
            for (std::uint32_t i = 0; i < nbrs.size(); ++i) {
                const NodeId v = nbrs[i].to;
                if (!out[v]) { out[v] = true; changed = true; }
            }
        }
    }
}

// ── §1 BFS visit order ──────────────────────────────────────────────────────
void test_bfs_order() {
    SECTION("Test 1: BFS visit order from 0");
    TGraph g; build_dag(g);
    TArena a;
    NodeId order[16]; std::uint32_t n = 0;
    const bool hit = bfs(g, /*start=*/0u, /*goal=*/kInvalidNode, a, order, &n);
    const NodeId want[] = {0u, 1u, 2u, 3u, 4u, 5u};
    EXPECT(!hit);                       // full traversal: no goal "hit"
    EXPECT(order_eq(order, n, want, 6)); // node 6 is unreachable → not visited
    EXPECT(a.came_from_[3] == 1u);      // 3 discovered from 1 (BFS, 1 before 2's edge)
    EXPECT(a.came_from_[0] == kInvalidNode);
}

// ── §2 DFS visit order ──────────────────────────────────────────────────────
void test_dfs_order() {
    SECTION("Test 2: DFS preorder from 0");
    TGraph g; build_dag(g);
    TArena a;
    NodeId order[16]; std::uint32_t n = 0;
    const bool hit = dfs(g, 0u, kInvalidNode, a, order, &n);
    const NodeId want[] = {0u, 1u, 3u, 5u, 2u, 4u};
    EXPECT(!hit);
    EXPECT(order_eq(order, n, want, 6));
}

// ── §3 reachability vs brute-force reference ──────────────────────────────────
void test_reachability() {
    SECTION("Test 3: bfs(goal) reachability == brute O(N·E) reference");
    TGraph g; build_dag(g);
    bool ref[16];
    brute_reachable(g, 0u, ref);
    TArena a;
    NodeId order[16]; std::uint32_t n = 0;
    bool all_match = true;
    for (NodeId t = 0; t < g.node_count(); ++t) {
        const bool got = bfs(g, 0u, t, a, order, &n);
        // bfs(start, goal=start) returns true (start is trivially reachable).
        if (got != ref[t]) all_match = false;
    }
    EXPECT(all_match);
    EXPECT(ref[5] == true);    // 5 reachable
    EXPECT(ref[6] == false);   // 6 isolated
    // DFS reachability must agree with BFS reachability.
    EXPECT(dfs(g, 0u, 6u, a, order, &n) == false);
    EXPECT(dfs(g, 0u, 5u, a, order, &n) == true);
}

// ── §4 topo_sort on a DAG → valid ordering ───────────────────────────────────
void test_topo_dag() {
    SECTION("Test 4: topo_sort(DAG) → every edge u->v has pos[u] < pos[v]");
    TGraph g; build_dag(g);
    TArena a;
    NodeId order[16]; std::uint32_t n = 0;
    auto r = topo_sort(g, a, order, &n);
    EXPECT(r.has_value());
    EXPECT(n == g.node_count());   // all 7 nodes ordered
    // Build position map and verify the topological property over all edges.
    std::uint32_t pos[16];
    for (std::uint32_t i = 0; i < n; ++i) pos[order[i]] = i;
    bool valid = true;
    for (NodeId u = 0; u < g.node_count(); ++u) {
        const auto nbrs = g.neighbors(u);
        for (std::uint32_t i = 0; i < nbrs.size(); ++i)
            if (!(pos[u] < pos[nbrs[i].to])) valid = false;
    }
    EXPECT(valid);
}

// ── §5 topo_sort cycle → Error + valid acyclic prefix ─────────────────────────
void test_topo_cycle() {
    SECTION("Test 5: topo_sort(cyclic) → Error{InvalidArgument}, partial prefix");
    TGraph g;
    for (std::uint32_t i = 0; i < 3; ++i) g.add_node(TNode{i});
    g.add_edge(0, 1, TEdge{1});   // 0 has indegree 0 → emittable
    g.add_edge(1, 2, TEdge{1});
    g.add_edge(2, 1, TEdge{1});   // 1<->2 cycle
    g.finalize();

    TArena a;
    NodeId order[16]; std::uint32_t n = 99;
    auto r = topo_sort(g, a, order, &n);
    EXPECT(!r.has_value());
    EXPECT(r.error().code == phyriad::ErrorCode::InvalidArgument);
    EXPECT(n == 1u);          // only node 0 emittable before the cycle
    EXPECT(order[0] == 0u);

    // A pure 3-cycle emits nothing.
    TGraph g2;
    for (std::uint32_t i = 0; i < 3; ++i) g2.add_node(TNode{i});
    g2.add_edge(0, 1, TEdge{1});
    g2.add_edge(1, 2, TEdge{1});
    g2.add_edge(2, 0, TEdge{1});
    g2.finalize();
    std::uint32_t n2 = 99;
    auto r2 = topo_sort(g2, a, order, &n2);
    EXPECT(!r2.has_value());
    EXPECT(n2 == 0u);
}

// ── §6 SearchArena min-heap primitive ─────────────────────────────────────────
void test_heap() {
    SECTION("Test 6: SearchArena min-heap pops in ascending key order");
    TArena a;
    a.reset(0u);
    a.heap_push(3.0f, 30u);
    a.heap_push(1.0f, 10u);
    a.heap_push(2.0f, 20u);
    a.heap_push(0.5f, 5u);
    EXPECT(!a.heap_empty());
    auto i0 = a.heap_pop_min(); EXPECT(i0.node == 5u  && i0.key == 0.5f);
    auto i1 = a.heap_pop_min(); EXPECT(i1.node == 10u && i1.key == 1.0f);
    a.heap_push(1.5f, 15u);     // interleave a push between pops
    auto i2 = a.heap_pop_min(); EXPECT(i2.node == 15u && i2.key == 1.5f);
    auto i3 = a.heap_pop_min(); EXPECT(i3.node == 20u);
    auto i4 = a.heap_pop_min(); EXPECT(i4.node == 30u);
    EXPECT(a.heap_empty());
}

// ── §7 zero-alloc proof (D-2) ─────────────────────────────────────────────────
void test_zero_alloc() {
    SECTION("Test 7: NO heap allocation inside bfs/dfs/topo/dijkstra/astar/plan (D-2)");
    TGraph g; build_dag(g);                  // weights = 1 (TEdge{1})
    TArena a;
    NodeId order[16]; std::uint32_t n = 0;
    NodeId path[16];  std::uint32_t plen = 0;

    // A small AND-OR graph for plan_backward: 0 log(have) →3→1 planks →4→2 table.
    TGraph pg;
    for (std::uint32_t i = 0; i < 5; ++i) pg.add_node(TNode{i});
    pg.add_edge(1, 3, TEdge{1}); pg.add_edge(3, 0, TEdge{1});
    pg.add_edge(2, 4, TEdge{1}); pg.add_edge(4, 1, TEdge{1});
    pg.finalize();
    PlanStep psteps[16]; std::uint32_t pn = 0;

    // Warmup OUTSIDE the guard so any one-time libc allocation is excluded.
    (void)bfs(g, 0u, kInvalidNode, a, order, &n);
    (void)dfs(g, 0u, kInvalidNode, a, order, &n);
    (void)topo_sort(g, a, order, &n);
    (void)dijkstra(g, 0u, 5u, ta_weight, &g, a, path, &plen);
    (void)astar(g, 0u, 5u, ta_weight, ta_zero_h, &g, a, path, &plen);
    (void)plan_backward(pg, 2u, ta_sat, ta_kind, nullptr, a, psteps, &pn);
    (void)plan_backward_cost(pg, 2u, ta_sat, ta_kind, ta_weight, &pg, a, psteps, &pn);

    g_alloc_violation = false;
    g_alloc_guard = true;
    (void)bfs(g, 0u, 5u, a, order, &n);
    (void)dfs(g, 0u, 5u, a, order, &n);
    (void)topo_sort(g, a, order, &n);
    (void)dijkstra(g, 0u, 5u, ta_weight, &g, a, path, &plen);
    (void)astar(g, 0u, 5u, ta_weight, ta_zero_h, &g, a, path, &plen);
    (void)plan_backward(pg, 2u, ta_sat, ta_kind, nullptr, a, psteps, &pn);
    (void)plan_backward_cost(pg, 2u, ta_sat, ta_kind, ta_weight, &pg, a, psteps, &pn);
    g_alloc_guard = false;

    EXPECT(!g_alloc_violation);
}

} // namespace

int main() {
    std::printf("[search_test] phyriad_search — BFS/DFS/topo_sort + zero-alloc P0\n");
    std::printf("----------------------------------------------------------------\n");
    test_bfs_order();
    test_dfs_order();
    test_reachability();
    test_topo_dag();
    test_topo_cycle();
    test_heap();
    test_zero_alloc();
    std::printf("----------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
