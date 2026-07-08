// framework/search/tests/astar_test.cpp
// Correctness oracle for the weighted-search P1 algorithms (Dijkstra + A*).
//
// D-13/D-14 gate: every algorithm ships a correctness oracle. Here:
//  §1 unit weights → A*(admissible Manhattan h) cost == Dijkstra cost == BFS hop-count;
//  §2 weighted graph → A*(h=0) cost == Dijkstra cost (hand-computed) + path validity;
//  §3 unreachable goal → both return false;
//  §4 inadmissible heuristic guard (documented: completeness kept, optimality not).
// Every returned path is validated edge-by-edge against the graph and its summed
// weight checked against arena.dist_[goal].
#include <phyriad/search/Search.hpp>

#include <cstdint>
#include <cstdio>

using namespace phyriad::search;

namespace {

// ── Grid graph (unit weights, Manhattan-admissible) ───────────────────────────
struct GNode { int x; int y; };
struct GEdge { float w; };
using GGraph = Graph<GNode, GEdge, 16, 64>;

// ── Weighted graph (non-unit) ─────────────────────────────────────────────────
struct WNode { std::uint32_t id; };
struct WEdge { float w; };
using WGraph = Graph<WNode, WEdge, 8, 16>;

struct GridCtx { const GGraph* g; int goal_x; int goal_y; };

float grid_weight(EdgeId e, void* ctx) noexcept {
    return static_cast<const GridCtx*>(ctx)->g->edge_payload(e).w;
}
float manhattan(NodeId n, void* ctx) noexcept {
    const GridCtx* c = static_cast<const GridCtx*>(ctx);
    const GNode& nd = c->g->node(n);
    int dx = nd.x - c->goal_x; if (dx < 0) dx = -dx;
    int dy = nd.y - c->goal_y; if (dy < 0) dy = -dy;
    return static_cast<float>(dx + dy);                 // admissible on a unit grid
}
float manhattan_x100(NodeId n, void* ctx) noexcept {
    return 100.0f * manhattan(n, ctx);                  // INADMISSIBLE (overestimates)
}
float w_weight(EdgeId e, void* ctx) noexcept {
    return static_cast<const WGraph*>(ctx)->edge_payload(e).w;
}
float zero_heur(NodeId, void*) noexcept { return 0.0f; }

int g_pass = 0;
int g_fail = 0;
#define SECTION(msg) std::printf("  § %s\n", (msg))
#define EXPECT(cond)                                                            \
    do { if (cond) { ++g_pass; }                                                \
         else { ++g_fail; std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); } } while (false)

// Validate a path is a real walk start..goal and return its summed edge weight
// (-1 if any consecutive pair is not connected by an edge or endpoints wrong).
template <class G>
float path_cost(const G& g, const NodeId* path, std::uint32_t len, NodeId start, NodeId goal) {
    if (len == 0u || path[0] != start || path[len - 1u] != goal) return -1.0f;
    float sum = 0.0f;
    for (std::uint32_t i = 0; i + 1u < len; ++i) {
        const auto nbrs = g.neighbors(path[i]);
        bool found = false;
        for (std::uint32_t k = 0; k < nbrs.size(); ++k)
            if (nbrs[k].to == path[i + 1u]) { sum += nbrs[k].edge->w; found = true; break; }
        if (!found) return -1.0f;
    }
    return sum;
}

GGraph make_grid() {
    GGraph g;
    NodeId id[4][4];
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x)
            id[y][x] = g.add_node(GNode{x, y});
    for (int y = 0; y < 4; ++y)
        for (int x = 0; x < 4; ++x) {
            if (x + 1 < 4) g.add_edge(id[y][x], id[y][x + 1], GEdge{1.0f});
            if (x - 1 >= 0) g.add_edge(id[y][x], id[y][x - 1], GEdge{1.0f});
            if (y + 1 < 4) g.add_edge(id[y][x], id[y + 1][x], GEdge{1.0f});
            if (y - 1 >= 0) g.add_edge(id[y][x], id[y - 1][x], GEdge{1.0f});
        }
    g.finalize();
    return g;
}

// ── §1 unit-weight oracle: A*(Manhattan) == Dijkstra == BFS hops ──────────────
void test_unit_oracle() {
    SECTION("Test 1: unit grid — A*(admissible) == Dijkstra == BFS hop-count");
    const GGraph g = make_grid();
    const NodeId start = 0u, goal = 15u;       // (0,0) -> (3,3); Manhattan = 6
    GridCtx ctx{&g, 3, 3};
    SearchArena<16> a;
    NodeId path[16]; std::uint32_t len = 0;

    const bool d_ok = dijkstra(g, start, goal, grid_weight, &ctx, a, path, &len);
    const float d_cost = a.dist_[goal];
    const float d_pc   = path_cost(g, path, len, start, goal);
    EXPECT(d_ok);
    EXPECT(d_cost == 6.0f);
    EXPECT(d_pc == d_cost);                    // path is real and sums to the cost

    const bool a_ok = astar(g, start, goal, grid_weight, manhattan, &ctx, a, path, &len);
    const float a_cost = a.dist_[goal];
    const float a_pc   = path_cost(g, path, len, start, goal);
    EXPECT(a_ok);
    EXPECT(a_cost == d_cost);                  // A*(admissible) == Dijkstra
    EXPECT(a_pc == a_cost);

    // BFS hop-count from start to goal.
    NodeId ord[16]; std::uint32_t on = 0;
    const bool b_ok = bfs(g, start, goal, a, ord, &on);
    std::uint32_t hops = 0;
    for (NodeId cur = goal; cur != start; cur = a.came_from_[cur]) ++hops;
    EXPECT(b_ok);
    EXPECT(static_cast<float>(hops) == d_cost);  // unit weights → cost == hop count
}

// ── §2 weighted oracle: A*(h=0) cost == Dijkstra cost (hand-computed) ─────────
void test_weighted_oracle() {
    SECTION("Test 2: weighted graph — A*(h=0) cost == Dijkstra cost == 5");
    WGraph g;
    for (std::uint32_t i = 0; i < 6; ++i) g.add_node(WNode{i});
    g.add_edge(0, 1, WEdge{1.0f});
    g.add_edge(0, 2, WEdge{4.0f});
    g.add_edge(1, 2, WEdge{1.0f});
    g.add_edge(1, 3, WEdge{5.0f});
    g.add_edge(2, 3, WEdge{1.0f});
    g.add_edge(3, 4, WEdge{2.0f});
    g.add_edge(2, 4, WEdge{8.0f});
    g.finalize();
    // Shortest 0->4: 0-1-2-3-4 = 1+1+1+2 = 5.
    SearchArena<8> a;
    NodeId path[8]; std::uint32_t len = 0;

    const bool d_ok = dijkstra(g, 0u, 4u, w_weight, &g, a, path, &len);
    const float d_cost = a.dist_[4];
    EXPECT(d_ok);
    EXPECT(d_cost == 5.0f);
    EXPECT(path_cost(g, path, len, 0u, 4u) == 5.0f);

    const bool a_ok = astar(g, 0u, 4u, w_weight, zero_heur, &g, a, path, &len);
    EXPECT(a_ok);
    EXPECT(a.dist_[4] == d_cost);              // A*(h=0) == Dijkstra
    EXPECT(path_cost(g, path, len, 0u, 4u) == d_cost);
}

// ── §3 unreachable → false ────────────────────────────────────────────────────
void test_unreachable() {
    SECTION("Test 3: unreachable goal → dijkstra/astar return false");
    WGraph g;
    for (std::uint32_t i = 0; i < 3; ++i) g.add_node(WNode{i});
    g.add_edge(0, 1, WEdge{1.0f});             // node 2 isolated
    g.finalize();
    SearchArena<8> a;
    NodeId path[8]; std::uint32_t len = 99;
    EXPECT(!dijkstra(g, 0u, 2u, w_weight, &g, a, path, &len));
    EXPECT(len == 0u);
    EXPECT(!astar(g, 0u, 2u, w_weight, zero_heur, &g, a, path, &len));
}

// ── §4 inadmissible heuristic guard (documented) ──────────────────────────────
void test_inadmissible_guard() {
    SECTION("Test 4: inadmissible h — A* stays complete; cost may be >= optimal");
    const GGraph g = make_grid();
    const NodeId start = 0u, goal = 15u;
    GridCtx ctx{&g, 3, 3};
    SearchArena<16> a;
    NodeId path[16]; std::uint32_t len = 0;

    // Optimal cost (admissible Manhattan = Dijkstra).
    (void)dijkstra(g, start, goal, grid_weight, &ctx, a, path, &len);
    const float optimal = a.dist_[goal];

    // Inadmissible heuristic (Manhattan × 100, overestimates).
    const bool ok = astar(g, start, goal, grid_weight, manhattan_x100, &ctx, a, path, &len);
    const float cost = a.dist_[goal];
    EXPECT(ok);                                              // complete: a path is found
    EXPECT(path_cost(g, path, len, start, goal) == cost);    // path is valid + consistent
    EXPECT(cost >= optimal);                                 // never better than optimal
    // DOCUMENTED: with an inadmissible heuristic A* may return cost > optimal — that is
    // expected, not a bug. Optimality requires an admissible (non-overestimating) h.
    std::printf("    optimal=%.0f  inadmissible-h cost=%.0f%s\n",
                static_cast<double>(optimal), static_cast<double>(cost),
                cost > optimal ? "  (suboptimal, as documented)" : "  (still optimal here)");
}

} // namespace

int main() {
    std::printf("[astar_test] phyriad_search — Dijkstra/A* correctness oracle P1\n");
    std::printf("----------------------------------------------------------------\n");
    test_unit_oracle();
    test_weighted_oracle();
    test_unreachable();
    test_inadmissible_guard();
    std::printf("----------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
