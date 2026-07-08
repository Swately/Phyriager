// framework/search/tests/search_concurrent_test.cpp
// D-3 proof: N threads search one const Graph, each with its OWN SearchArena.
//
// The graph is immutable after finalize(), and every algorithm keeps all mutable
// state in the caller's arena. So concurrent searches share `const Graph&` with no
// shared writes and no locks. This test runs two threads, each looping many
// Dijkstra + A* + BFS searches over a shared const grid with a thread-local arena,
// and asserts every result matches the known answer. Each thread writes ONLY its own
// result slot (no shared mutable state) → TSan-clean by construction. TSan itself is
// the Linux/clang CI path (MinGW lacks the TSan runtime); locally this is a
// functional + race-free-by-design check. Contract: SEARCH_IMPLEMENTATION_STRATEGIES §4/§5.
#include <phyriad/search/Search.hpp>

#include <cstdint>
#include <cstdio>
#include <thread>

using namespace phyriad::search;

namespace {

struct GNode { int x; int y; };
struct GEdge { float w; };
using GGraph = Graph<GNode, GEdge, 16, 64>;

struct GridCtx { const GGraph* g; int goal_x; int goal_y; };

float grid_weight(EdgeId e, void* ctx) noexcept {
    return static_cast<const GridCtx*>(ctx)->g->edge_payload(e).w;
}
float manhattan(NodeId n, void* ctx) noexcept {
    const GridCtx* c = static_cast<const GridCtx*>(ctx);
    const GNode& nd = c->g->node(n);
    int dx = nd.x - c->goal_x; if (dx < 0) dx = -dx;
    int dy = nd.y - c->goal_y; if (dy < 0) dy = -dy;
    return static_cast<float>(dx + dy);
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

// Worker: run `iters` searches over the SHARED const graph with a LOCAL arena.
// Writes the count of incorrect results into *out_bad (thread-private slot).
void worker(const GGraph* g, std::uint32_t iters, int* out_bad) noexcept {
    GridCtx ctx{g, 3, 3};
    SearchArena<16> arena;            // thread-local — no sharing
    NodeId path[16]; std::uint32_t len = 0;
    int bad = 0;
    for (std::uint32_t it = 0; it < iters; ++it) {
        if (!dijkstra(*g, 0u, 15u, grid_weight, &ctx, arena, path, &len) || arena.dist_[15] != 6.0f) ++bad;
        if (!astar(*g, 0u, 15u, grid_weight, manhattan, &ctx, arena, path, &len) || arena.dist_[15] != 6.0f) ++bad;
        NodeId ord[16]; std::uint32_t on = 0;
        if (!bfs(*g, 0u, 15u, arena, ord, &on)) ++bad;
    }
    *out_bad = bad;
}

} // namespace

int main() {
    std::printf("[search_concurrent_test] phyriad_search — 2 threads, 2 arenas, 1 const graph\n");
    std::printf("----------------------------------------------------------------\n");

    const GGraph grid = make_grid();   // built once, then const-shared
    const std::uint32_t iters = 5000u;
    int bad_a = -1, bad_b = -1;

    std::thread ta(worker, &grid, iters, &bad_a);
    std::thread tb(worker, &grid, iters, &bad_b);
    ta.join();
    tb.join();

    std::printf("  thread A: %d bad / %u searches\n", bad_a, iters * 3u);
    std::printf("  thread B: %d bad / %u searches\n", bad_b, iters * 3u);
    const bool ok = (bad_a == 0 && bad_b == 0);
    std::printf("----------------------------------------------------------------\n");
    if (ok) std::printf("[OK] both threads: all searches correct (read-only graph, per-thread arenas)\n");
    else    std::printf("[FAIL] concurrent searches produced wrong results\n");
    return ok ? 0 : 1;
}
// Made with my soul - Swately <3
