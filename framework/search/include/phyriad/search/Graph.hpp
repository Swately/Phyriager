// framework/search/include/phyriad/search/Graph.hpp
// Fixed-capacity, append-only typed directed graph with CSR adjacency.
//
// The `search` pillar's data structure: build a problem-specific directed graph
// of POD nodes + typed edges (cold `add_node`/`add_edge`), `finalize()` once to
// bake a Compressed-Sparse-Row adjacency (contiguous edge ranges per node, D-6),
// then it is READ-ONLY during search — many threads may search one const Graph,
// each with its own SearchArena (D-3). Caps `MaxN`/`MaxE` are compile-time (D-4);
// `add_*` fail cleanly with `kInvalidNode` at the cap, never grow (D-2). Node/Edge
// are constrained POD so an ipc-backed graph is a free P3 (D-8).
// Contract: docs/planning/SEARCH_MASTER_PLAN.md §3/§5 + SEARCH_IMPLEMENTATION_STRATEGIES.md §1.
#pragma once

#include <phyriad/hal/Cacheline.hpp>   // kCachelineSize — align the hot CSR arrays (D-6)

#include <cstdint>
#include <type_traits>

namespace phyriad::search {

using NodeId = std::uint32_t;
using EdgeId = std::uint32_t;

// Sentinel returned by add_node/add_edge at capacity, and used by algorithms as
// "no parent" / "not present". All-ones so it is never a valid index.
inline constexpr NodeId kInvalidNode = 0xFFFFFFFFu;

// ── Graph<Node, Edge, MaxN, MaxE> ────────────────────────────────────────────
// Append-only during build, read-only during search. CSR adjacency.
template <class Node, class Edge, std::uint32_t MaxN, std::uint32_t MaxE>
class Graph {
    static_assert(MaxN > 0, "Graph MaxN must be > 0");
    static_assert(MaxE > 0, "Graph MaxE must be > 0");
    static_assert(std::is_trivially_copyable_v<Node> && std::is_standard_layout_v<Node>,
                  "Graph Node must be standard-layout + trivially-copyable POD (D-8)");
    static_assert(std::is_trivially_copyable_v<Edge> && std::is_standard_layout_v<Edge>,
                  "Graph Edge must be standard-layout + trivially-copyable POD (D-8)");

 public:
    static constexpr std::uint32_t kMaxNodes = MaxN;
    static constexpr std::uint32_t kMaxEdges = MaxE;

    // ── build (COLD) ─────────────────────────────────────────────────────────
    // Append a node; returns its id, or kInvalidNode at capacity.
    NodeId add_node(const Node& n) noexcept {
        if (n_count_ >= MaxN) return kInvalidNode;
        nodes_[n_count_]   = n;
        out_deg_[n_count_] = 0u;
        return n_count_++;
    }

    // Append a directed edge from->to. Returns its id, or kInvalidNode at
    // capacity / on an out-of-range endpoint. Edges are staged in tmp_ and
    // scattered into CSR by finalize() — neighbors() is invalid until then.
    EdgeId add_edge(NodeId from, NodeId to, const Edge& e) noexcept {
        if (e_count_ >= MaxE || from >= n_count_ || to >= n_count_) return kInvalidNode;
        tmp_[e_count_] = Tmp{from, to, e};
        ++out_deg_[from];
        return e_count_++;
    }

    // Bake the CSR layout: row_start_ = prefix-sum of out-degrees, then scatter
    // each staged edge into its source's contiguous slice. Cold seam between
    // "graph built" and "graph searchable". Idempotent only if not re-built.
    void finalize() noexcept {
        std::uint32_t acc = 0u;
        for (NodeId i = 0; i < n_count_; ++i) { row_start_[i] = acc; acc += out_deg_[i]; }
        row_start_[n_count_] = acc;

        // Per-source write cursor, seeded at each row's start.
        std::uint32_t cur[MaxN];
        for (NodeId i = 0; i < n_count_; ++i) cur[i] = row_start_[i];
        for (EdgeId k = 0; k < e_count_; ++k) {
            const Tmp& t = tmp_[k];
            const std::uint32_t slot = cur[t.from]++;
            adj_to_[slot]   = t.to;
            adj_edge_[slot] = t.payload;
        }
        finalized_ = true;
    }

    // ── query (HOT, read-only after finalize) ─────────────────────────────────
    struct Neighbor { NodeId to; const Edge* edge; };

    // A contiguous CSR slice [b, e) into the baked adjacency arrays.
    struct NeighborRange {
        const NodeId* to_;
        const Edge*   ed_;
        std::uint32_t b_;
        std::uint32_t e_;
        std::uint32_t size() const noexcept { return e_ - b_; }
        bool empty() const noexcept { return e_ == b_; }
        Neighbor operator[](std::uint32_t i) const noexcept {
            return Neighbor{ to_[b_ + i], &ed_[b_ + i] };
        }
    };

    // Out-neighbors of v as a CSR slice. Requires finalize() first; before
    // finalize() row_start_ is all-zero so the range is empty (no UB).
    NeighborRange neighbors(NodeId v) const noexcept {
        return NeighborRange{ adj_to_, adj_edge_, row_start_[v], row_start_[v + 1] };
    }

    std::uint32_t node_count() const noexcept { return n_count_; }
    std::uint32_t edge_count() const noexcept { return e_count_; }
    bool          finalized()  const noexcept { return finalized_; }
    const Node&   node(NodeId v) const noexcept { return nodes_[v]; }

    // P1: random-access to an edge's payload by its CSR slot id. The id is the
    // value `neighbors()` ranges over (`NeighborRange::b_ + i`), stable after
    // finalize(). This lets a weighted-search `WeightFn(EdgeId, ctx=&graph)` read
    // the cost stored in the `Edge`. NOTE: this id is the CSR slot index, which
    // differs from the insertion-order id returned by `add_edge` (finalize()
    // scatters edges by source). Treat it as opaque: pass back here, don't assume.
    const Edge&   edge_payload(EdgeId id) const noexcept { return adj_edge_[id]; }

 private:
    struct Tmp { NodeId from; NodeId to; Edge payload; };

    Node          nodes_[MaxN];
    std::uint32_t out_deg_[MaxN]{};
    std::uint32_t row_start_[MaxN + 1]{};
    alignas(hal::kCachelineSize) NodeId adj_to_[MaxE];   // hot, read-only on search
    alignas(hal::kCachelineSize) Edge   adj_edge_[MaxE];
    Tmp           tmp_[MaxE];          // build scratch (overlay on adj_* to halve BSS — measure first, D-11)
    std::uint32_t n_count_ = 0u;
    std::uint32_t e_count_ = 0u;
    bool          finalized_ = false;
};

} // namespace phyriad::search
// Made with my soul - Swately <3
