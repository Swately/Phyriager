// framework/search/tests/graph_test.cpp
// Unit tests for search::Graph — CSR build/finalize, neighbor correctness, caps.
//
// Covers SEARCH_IMPLEMENTATION_STRATEGIES §5 (graph_test): build + finalize, CSR
// `neighbors()` correctness (to + edge payload, per-source insertion order), cap
// overflow → kInvalidNode (node cap, edge cap, out-of-range endpoint), empty-range
// for a 0-out-degree node, and the compile-time POD constraints on Node/Edge.
#include <phyriad/search/Graph.hpp>

#include <cstdint>
#include <cstdio>

using namespace phyriad::search;

namespace {

struct TNode { std::uint32_t id; };
struct TEdge { std::uint32_t w; };

// POD constraints the Graph enforces (D-8) — assert them here too, explicitly.
static_assert(std::is_trivially_copyable_v<TNode> && std::is_standard_layout_v<TNode>);
static_assert(std::is_trivially_copyable_v<TEdge> && std::is_standard_layout_v<TEdge>);

int g_pass = 0;
int g_fail = 0;

#define SECTION(msg) std::printf("  § %s\n", (msg))
#define EXPECT(cond)                                                            \
    do {                                                                        \
        if (cond) { ++g_pass; }                                                 \
        else { ++g_fail; std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
    } while (false)

// ── §1 build + finalize + counts ──────────────────────────────────────────────
void test_build_counts() {
    SECTION("Test 1: add_node/add_edge + finalize + counts");
    Graph<TNode, TEdge, 8, 16> g;
    EXPECT(g.node_count() == 0u);
    EXPECT(g.edge_count() == 0u);
    EXPECT(!g.finalized());

    const NodeId a = g.add_node(TNode{100});
    const NodeId b = g.add_node(TNode{200});
    const NodeId c = g.add_node(TNode{300});
    EXPECT(a == 0u && b == 1u && c == 2u);
    EXPECT(g.node_count() == 3u);
    EXPECT(g.node(b).id == 200u);

    EXPECT(g.add_edge(a, b, TEdge{10}) == 0u);
    EXPECT(g.add_edge(a, c, TEdge{20}) == 1u);
    EXPECT(g.edge_count() == 2u);

    g.finalize();
    EXPECT(g.finalized());
}

// ── §2 CSR neighbor correctness ────────────────────────────────────────────────
void test_neighbors() {
    SECTION("Test 2: CSR neighbors() — to + payload, per-source insertion order");
    Graph<TNode, TEdge, 8, 16> g;
    const NodeId n0 = g.add_node(TNode{0});
    const NodeId n1 = g.add_node(TNode{1});
    const NodeId n2 = g.add_node(TNode{2});
    const NodeId n3 = g.add_node(TNode{3});
    g.add_edge(n0, n1, TEdge{10});
    g.add_edge(n0, n2, TEdge{20});
    g.add_edge(n2, n3, TEdge{30});
    g.finalize();

    const auto e0 = g.neighbors(n0);
    EXPECT(e0.size() == 2u);
    EXPECT(e0[0].to == n1 && e0[0].edge->w == 10u);   // insertion order preserved
    EXPECT(e0[1].to == n2 && e0[1].edge->w == 20u);

    const auto e2 = g.neighbors(n2);
    EXPECT(e2.size() == 1u);
    EXPECT(e2[0].to == n3 && e2[0].edge->w == 30u);

    // §4 — a 0-out-degree node yields an empty range.
    EXPECT(g.neighbors(n1).empty());
    EXPECT(g.neighbors(n3).size() == 0u);
}

// ── §3 cap overflow → kInvalidNode ──────────────────────────────────────────────
void test_overflow() {
    SECTION("Test 3: cap overflow + bad endpoints → kInvalidNode");
    Graph<TNode, TEdge, 3, 2> g;   // MaxN=3, MaxE=2
    EXPECT(g.add_node(TNode{0}) == 0u);
    EXPECT(g.add_node(TNode{1}) == 1u);
    EXPECT(g.add_node(TNode{2}) == 2u);
    EXPECT(g.add_node(TNode{3}) == kInvalidNode);   // node cap hit
    EXPECT(g.node_count() == 3u);                   // count not bumped past cap

    EXPECT(g.add_edge(0, 1, TEdge{1}) == 0u);
    EXPECT(g.add_edge(1, 2, TEdge{1}) == 1u);
    EXPECT(g.add_edge(0, 2, TEdge{1}) == kInvalidNode);   // edge cap hit
    EXPECT(g.edge_count() == 2u);

    // Out-of-range endpoints rejected (uses a fresh graph with edge headroom).
    Graph<TNode, TEdge, 3, 4> h;
    h.add_node(TNode{0});
    h.add_node(TNode{1});
    EXPECT(h.add_edge(0, 5, TEdge{1}) == kInvalidNode);   // to >= node_count
    EXPECT(h.add_edge(9, 0, TEdge{1}) == kInvalidNode);   // from >= node_count
    EXPECT(h.edge_count() == 0u);
}

} // namespace

int main() {
    std::printf("[graph_test] phyriad_search — Graph (CSR) P0\n");
    std::printf("----------------------------------------------------------------\n");
    test_build_counts();
    test_neighbors();
    test_overflow();
    std::printf("----------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
