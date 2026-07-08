// framework/search/include/phyriad/search/SearchArena.hpp
// Caller-owned, fixed-capacity work memory for graph search — the zero-alloc engine.
//
// One `SearchArena<MaxN>` holds every scratch buffer the algorithms need: a visited
// bitset, a binary min-heap frontier, `came_from[]` parent tree, `dist[]` cost, and a
// general `scratch[]` (BFS/DFS queue/stack, topo indegree). All MaxN-sized, in-struct,
// no pointer chasing (D-6). The caller stack- or pre-allocates ONE arena and `reset()`s
// it per search → the search hot path NEVER allocates (D-2). The graph is read-only
// during search, so N threads run N searches over one const Graph each with its OWN
// arena — no shared mutable state, no locks (D-3). Contract: SEARCH_MASTER_PLAN §3/§5 +
// SEARCH_IMPLEMENTATION_STRATEGIES §2.
#pragma once

#include <phyriad/hal/Cacheline.hpp>   // kCachelineSize — align the flat work arrays (D-6)
#include <phyriad/search/Graph.hpp>    // NodeId, kInvalidNode

#include <cstdint>

namespace phyriad::search {

// Large finite sentinel for "unreached" cost. Float, not infinity, so arithmetic
// (dist + weight) stays well-defined without inf/nan handling on the hot path.
inline constexpr float kUnreachedDist = 3.4e38f;

template <std::uint32_t MaxN>
struct SearchArena {
    static_assert(MaxN > 0, "SearchArena MaxN must be > 0");
    static constexpr std::uint32_t kMaxNodes = MaxN;

    // ── (key, node) frontier item for the weighted-search min-heap ─────────────
    struct HeapItem { float key; NodeId node; };

    // visited bitset — one bit per node.
    alignas(hal::kCachelineSize) std::uint64_t visited_[(MaxN + 63u) / 64u]{};
    // binary min-heap of (key, node); heap_n_ live entries. Consumed by Dijkstra/A*.
    alignas(hal::kCachelineSize) HeapItem heap_[MaxN];
    std::uint32_t heap_n_ = 0u;
    // path reconstruction + cost.
    alignas(hal::kCachelineSize) NodeId came_from_[MaxN];
    alignas(hal::kCachelineSize) float  dist_[MaxN];
    // general scratch — BFS/topo queue, DFS stack, indegree counters, etc.
    alignas(hal::kCachelineSize) std::uint32_t scratch_[MaxN];

    // Clear the arena for an n-node search. O(n), cold-ish (once per search).
    void reset(std::uint32_t n) noexcept {
        if (n > MaxN) n = MaxN;   // bound to capacity (D-4); also proves n<=MaxN to the optimizer
        const std::uint32_t words = (n + 63u) / 64u;
        for (std::uint32_t i = 0; i < words; ++i) visited_[i] = 0ull;
        heap_n_ = 0u;
        for (std::uint32_t i = 0; i < n; ++i) {
            came_from_[i] = kInvalidNode;
            dist_[i]      = kUnreachedDist;
        }
    }

    // ── visited bitset ─────────────────────────────────────────────────────────
    bool seen(NodeId v) const noexcept { return (visited_[v >> 6] & (1ull << (v & 63u))) != 0ull; }
    void mark(NodeId v)       noexcept { visited_[v >> 6] |= (1ull << (v & 63u)); }

    // ── binary min-heap (keyed by float `key`) ─────────────────────────────────
    // Frontier primitive for weighted search. Standard array-backed sift; no alloc.
    bool heap_empty() const noexcept { return heap_n_ == 0u; }

    void heap_push(float key, NodeId node) noexcept {
        std::uint32_t i = heap_n_++;
        heap_[i] = HeapItem{key, node};
        while (i > 0u) {
            const std::uint32_t parent = (i - 1u) >> 1u;
            if (heap_[parent].key <= heap_[i].key) break;
            const HeapItem tmp = heap_[parent];
            heap_[parent] = heap_[i];
            heap_[i] = tmp;
            i = parent;
        }
    }

    HeapItem heap_pop_min() noexcept {
        const HeapItem top = heap_[0];
        const HeapItem last = heap_[--heap_n_];
        if (heap_n_ > 0u) {
            heap_[0] = last;
            std::uint32_t i = 0u;
            for (;;) {
                const std::uint32_t l = 2u * i + 1u;
                const std::uint32_t r = 2u * i + 2u;
                std::uint32_t smallest = i;
                if (l < heap_n_ && heap_[l].key < heap_[smallest].key) smallest = l;
                if (r < heap_n_ && heap_[r].key < heap_[smallest].key) smallest = r;
                if (smallest == i) break;
                const HeapItem tmp = heap_[smallest];
                heap_[smallest] = heap_[i];
                heap_[i] = tmp;
                i = smallest;
            }
        }
        return top;
    }
};

} // namespace phyriad::search
// Made with my soul - Swately <3
