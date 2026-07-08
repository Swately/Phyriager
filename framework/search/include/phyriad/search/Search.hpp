// framework/search/include/phyriad/search/Search.hpp
// Uninformed graph-search algorithms (P0): BFS, DFS, topological sort.
//
// Free functions, `noexcept`, taking `(const Graph&, args, SearchArena&, out...)`.
// ALL working state lives in the caller's SearchArena — no `new`/`malloc`/std-container
// growth is reachable from any call here (D-2; proven by the operator-new override test).
// The graph is read-only during search, so these are safe to run concurrently over one
// `const Graph&` with per-thread arenas (D-3). Weighted search (Dijkstra/A*) and AND-OR
// planning are P1/P2 — a separate session — and reuse the same arena's heap_/dist_.
// Contract: SEARCH_MASTER_PLAN §5 + SEARCH_IMPLEMENTATION_STRATEGIES §3 (P0 rows).
#pragma once

#include <phyriad/schema/Error.hpp>      // phyriad::Error, phyriad::ErrorCode
#include <phyriad/search/Graph.hpp>      // NodeId, kInvalidNode
#include <phyriad/search/SearchArena.hpp>

#include <cstdint>
#include <expected>

namespace phyriad::search {

// ── BFS ──────────────────────────────────────────────────────────────────────
// Breadth-first from `start`. Records the visit order into `out_order` (capacity
// >= g.node_count()) and the parent tree into `arena.came_from_`. If `goal` is a
// real node id and it is reached, returns true (early stop); for a full traversal
// pass `goal == kInvalidNode` and the call returns false with the complete order.
// `*out_n` receives the number of nodes visited. Reachability test: pass the target
// as `goal` and read the bool. No allocation.
template <class G, std::uint32_t MaxN>
bool bfs(const G& g, NodeId start, NodeId goal,
         SearchArena<MaxN>& arena, NodeId* out_order, std::uint32_t* out_n) noexcept {
    const std::uint32_t n = g.node_count();
    if (out_n) *out_n = 0u;
    if (start >= n) return false;

    arena.reset(n);
    std::uint32_t head = 0u, tail = 0u, order_i = 0u;
    arena.scratch_[tail++] = start;          // scratch_ is the FIFO queue
    arena.mark(start);
    arena.came_from_[start] = kInvalidNode;

    while (head < tail) {
        const NodeId v = arena.scratch_[head++];
        if (out_order) out_order[order_i] = v;
        ++order_i;
        if (v == goal) { if (out_n) *out_n = order_i; return true; }
        const auto nbrs = g.neighbors(v);
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) {
            const NodeId w = nbrs[i].to;
            if (!arena.seen(w)) {
                arena.mark(w);
                arena.came_from_[w] = v;
                arena.scratch_[tail++] = w;
            }
        }
    }
    if (out_n) *out_n = order_i;
    return false;
}

// ── DFS ──────────────────────────────────────────────────────────────────────
// Depth-first preorder from `start`, using `arena.scratch_` as an explicit stack
// (no recursion → bounded stack, D-2/D-4). Neighbors are pushed in reverse so the
// first neighbor is explored first (deterministic order). Same out/goal contract
// as bfs. No allocation.
template <class G, std::uint32_t MaxN>
bool dfs(const G& g, NodeId start, NodeId goal,
         SearchArena<MaxN>& arena, NodeId* out_order, std::uint32_t* out_n) noexcept {
    const std::uint32_t n = g.node_count();
    if (out_n) *out_n = 0u;
    if (start >= n) return false;

    arena.reset(n);
    std::uint32_t top = 0u, order_i = 0u;
    arena.scratch_[top++] = start;           // scratch_ is the LIFO stack
    arena.mark(start);
    arena.came_from_[start] = kInvalidNode;

    while (top > 0u) {
        const NodeId v = arena.scratch_[--top];
        if (out_order) out_order[order_i] = v;
        ++order_i;
        if (v == goal) { if (out_n) *out_n = order_i; return true; }
        const auto nbrs = g.neighbors(v);
        for (std::uint32_t i = nbrs.size(); i > 0u; --i) {
            const NodeId w = nbrs[i - 1u].to;
            if (!arena.seen(w)) {
                arena.mark(w);
                arena.came_from_[w] = v;
                arena.scratch_[top++] = w;
            }
        }
    }
    if (out_n) *out_n = order_i;
    return false;
}

// ── Topological sort (Kahn) ────────────────────────────────────────────────────
// Writes a topological ordering of all acyclically-orderable nodes into `out`
// (capacity >= g.node_count()) and their count into `*out_n`. Indegrees live in
// `arena.scratch_`; `out` doubles as the work queue (Kahn emits in order).
//   - DAG  → `out[0..*out_n)` is a full topo order; returns success.
//   - Cycle → `*out_n < node_count`; `out[0..*out_n)` is the valid acyclic prefix
//             (the nodes reachable before the cycle); returns Error{InvalidArgument}
//             whose source_node_id is one node still inside the cycle (diagnostic).
// There is no dedicated "Cycle" ErrorCode; InvalidArgument denotes "input graph
// violates the DAG precondition of a topological sort." No allocation.
template <class G, std::uint32_t MaxN>
[[nodiscard]] std::expected<void, phyriad::Error>
topo_sort(const G& g, SearchArena<MaxN>& arena, NodeId* out, std::uint32_t* out_n) noexcept {
    const std::uint32_t n = g.node_count();

    for (std::uint32_t i = 0; i < n; ++i) arena.scratch_[i] = 0u;          // indegree
    for (NodeId u = 0; u < n; ++u) {
        const auto nbrs = g.neighbors(u);
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) ++arena.scratch_[nbrs[i].to];
    }

    std::uint32_t qn = 0u, head = 0u;            // out[] is queue + result
    for (NodeId v = 0; v < n; ++v) if (arena.scratch_[v] == 0u) out[qn++] = v;
    while (head < qn) {
        const NodeId v = out[head++];
        const auto nbrs = g.neighbors(v);
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) {
            const NodeId w = nbrs[i].to;
            if (--arena.scratch_[w] == 0u) out[qn++] = w;
        }
    }

    if (out_n) *out_n = qn;
    if (qn < n) {
        NodeId cyc = kInvalidNode;
        for (NodeId v = 0; v < n; ++v) if (arena.scratch_[v] != 0u) { cyc = v; break; }
        return std::unexpected(phyriad::Error{phyriad::ErrorCode::InvalidArgument, cyc, 0u});
    }
    return {};
}

// ── Weighted shortest path (P1): Dijkstra + A* ────────────────────────────────
// The weight (and A* heuristic) are caller-supplied CAPTURELESS function pointers
// + a `void* ctx` (dogma 9). Weights MUST be non-negative (Dijkstra/A* invariant).
// A heuristic of `nullptr` ⇒ 0 ⇒ Dijkstra. An A* heuristic must be admissible
// (never overestimate the true remaining cost) for the result to be optimal.
//   WeightFn(EdgeId, ctx): EdgeId is the CSR slot id (pass it to g.edge_payload()).
//   HeurFn(NodeId, ctx):   estimated remaining cost from that node to the goal.
using WeightFn = float (*)(EdgeId, void* ctx) noexcept;
using HeurFn   = float (*)(NodeId, void* ctx) noexcept;

namespace detail {

// Decrease-key min-heap over the arena's heap_ + heap_n_, using scratch_ as the
// node->heap-position map. Decrease-key (not lazy deletion) bounds the heap to
// <= N live entries (one slot per node) so it always fits in heap_[MaxN] even on
// dense graphs. kHeapAbsent marks a node not currently in the heap.
inline constexpr std::uint32_t kHeapAbsent = 0xFFFFFFFFu;

template <std::uint32_t MaxN>
inline void dk_sift_up(SearchArena<MaxN>& a, std::uint32_t i) noexcept {
    while (i > 0u) {
        const std::uint32_t p = (i - 1u) >> 1u;
        if (a.heap_[p].key <= a.heap_[i].key) break;
        const auto t = a.heap_[p]; a.heap_[p] = a.heap_[i]; a.heap_[i] = t;
        a.scratch_[a.heap_[p].node] = p;
        a.scratch_[a.heap_[i].node] = i;
        i = p;
    }
}

template <std::uint32_t MaxN>
inline void dk_sift_down(SearchArena<MaxN>& a, std::uint32_t i) noexcept {
    const std::uint32_t n = a.heap_n_;
    for (;;) {
        const std::uint32_t l = 2u * i + 1u, r = 2u * i + 2u;
        std::uint32_t m = i;
        if (l < n && a.heap_[l].key < a.heap_[m].key) m = l;
        if (r < n && a.heap_[r].key < a.heap_[m].key) m = r;
        if (m == i) break;
        const auto t = a.heap_[m]; a.heap_[m] = a.heap_[i]; a.heap_[i] = t;
        a.scratch_[a.heap_[m].node] = m;
        a.scratch_[a.heap_[i].node] = i;
        i = m;
    }
}

template <std::uint32_t MaxN>
inline void dk_push_or_decrease(SearchArena<MaxN>& a, float key, NodeId node) noexcept {
    const std::uint32_t pos = a.scratch_[node];
    if (pos == kHeapAbsent) {
        const std::uint32_t i = a.heap_n_++;
        a.heap_[i] = typename SearchArena<MaxN>::HeapItem{key, node};
        a.scratch_[node] = i;
        dk_sift_up(a, i);
    } else if (key < a.heap_[pos].key) {
        a.heap_[pos].key = key;
        dk_sift_up(a, pos);
    }
}

template <std::uint32_t MaxN>
inline NodeId dk_extract_min(SearchArena<MaxN>& a) noexcept {
    const NodeId top = a.heap_[0].node;
    a.scratch_[top] = kHeapAbsent;
    const auto last = a.heap_[--a.heap_n_];
    if (a.heap_n_ > 0u) {
        a.heap_[0] = last;
        a.scratch_[last.node] = 0u;
        dk_sift_down(a, 0u);
    }
    return top;
}

} // namespace detail

// A* shortest path from `start` to `goal`. Writes the path (start..goal inclusive)
// into `path` (capacity >= node_count) and its length into `*len`. Returns true iff
// `goal` is reachable. `dist_`/`came_from_` hold cost/parent; `scratch_` is the heap
// position map. No allocation. (`dijkstra` below = `astar` with `h == nullptr`.)
template <class G, std::uint32_t MaxN>
bool astar(const G& g, NodeId start, NodeId goal, WeightFn w, HeurFn h, void* ctx,
           SearchArena<MaxN>& a, NodeId* path, std::uint32_t* len) noexcept {
    const std::uint32_t n = g.node_count();
    if (len) *len = 0u;
    if (start >= n || goal >= n) return false;

    a.reset(n);
    for (std::uint32_t i = 0; i < n; ++i) a.scratch_[i] = detail::kHeapAbsent;  // heap-pos map
    a.dist_[start] = 0.0f;
    detail::dk_push_or_decrease(a, h ? h(start, ctx) : 0.0f, start);

    bool reached = false;
    while (!a.heap_empty()) {
        const NodeId v = detail::dk_extract_min(a);
        if (a.seen(v)) continue;     // defensive (decrease-key avoids dup entries)
        a.mark(v);                   // settled: dist_[v] is final
        if (v == goal) { reached = true; break; }
        const auto nbrs = g.neighbors(v);
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) {
            const NodeId nb = nbrs[i].to;
            if (a.seen(nb)) continue;
            const EdgeId eid = nbrs.b_ + i;
            const float nd = a.dist_[v] + w(eid, ctx);
            if (nd < a.dist_[nb]) {
                a.dist_[nb]      = nd;
                a.came_from_[nb] = v;
                detail::dk_push_or_decrease(a, nd + (h ? h(nb, ctx) : 0.0f), nb);
            }
        }
    }
    if (!reached) return false;

    // Reconstruct start..goal by walking came_from_ backwards, then reversing.
    std::uint32_t cnt = 0u;
    for (NodeId cur = goal; ; cur = a.came_from_[cur]) {
        if (path) path[cnt] = cur;
        ++cnt;
        if (cur == start) break;
        if (cur == kInvalidNode) return false;  // defensive: broken parent chain
    }
    if (path) for (std::uint32_t i = 0; i < cnt / 2u; ++i) {
        const NodeId t = path[i]; path[i] = path[cnt - 1u - i]; path[cnt - 1u - i] = t;
    }
    if (len) *len = cnt;
    return true;
}

// Dijkstra = A* with a zero heuristic.
template <class G, std::uint32_t MaxN>
bool dijkstra(const G& g, NodeId start, NodeId goal, WeightFn w, void* ctx,
              SearchArena<MaxN>& a, NodeId* path, std::uint32_t* len) noexcept {
    return astar(g, start, goal, w, /*h=*/nullptr, ctx, a, path, len);
}

} // namespace phyriad::search
// Made with my soul - Swately <3
