// brain/include/voyager/RouteGraph.hpp
// P6 (ADVANCEMENT_GRAPH plan S7) - persistent waypoint-edge route graph over
// LandmarkMemory places; measured traversal costs; search-pillar macro-nav.
//
// A repeated journey stops re-exploring: RouteGraph is a fixed-capacity, directed
// waypoint-edge graph whose NODES ARE LandmarkMemory place ids (this class holds
// only the ids — it never duplicates the place-book's Landmark data, D-16 spirit:
// one source of truth for "where is X"). An EDGE a->b is a measured traversal the
// agent actually made between two places: EMA traversal ticks, EMA damage taken,
// a death counter, a use counter, the tick it was last verified, and a confidence
// score (0..1) that reinforces on success and demotes on death / explicit demote()
// / staleness decay. `plan_route()` reuses the `search` pillar's Dijkstra (D-12 —
// no hand-rolled router) over these edges, weighted by a pure function of
// (ticks, deaths, confidence); the caller falls back to exploring when it returns
// false (no stored route, or the endpoints aren't known places yet).
//
// Reuse note: the mutable per-edge stats (`RouteEdgeStats`) live in RouteGraph's
// OWN fixed array (`edges_`), never inside the `search::Graph` payload directly.
// The Graph's Edge POD only carries a stable index (`edge_idx`) back into that
// array. This decouples TOPOLOGY (which changes rarely — a newly-learned route)
// from WEIGHTS (which change often — every record_traversal()/demote()/
// tick_staleness()); only a topology change re-runs `search::Graph::finalize()`
// (cold-ish, O(V+E), zero heap alloc — the fixed CSR arrays are class members).
// Re-finalizing after a later add_edge() may reshuffle the CSR slot ("EdgeId") of
// PRE-EXISTING edges, but never their `edge_idx` payload, so stat lookups stay
// correct regardless of how many times finalize() has re-baked the adjacency.
//
// Capacity (D-4): kMaxRouteNodes mirrors LandmarkMemory::kCap (256) — a RouteGraph
// node can only ever be a place id from that same-capacity place-book, so it can
// never need more slots than the place-book itself has. kMaxRouteEdges = 1024
// (~4 directed edges/node headroom — enough for a few alternate routes between
// hotspots without a wastefully large fixed footprint, ~60 KB total object size).
// Eviction policy: NONE. At capacity, record_traversal()/ensure_node() REJECT the
// new entry, print a loud stderr diagnostic, and return false — existing entries
// are never silently overwritten or dropped (never a silent LRU-style evict, unlike
// LandmarkMemory's salience eviction; a route graph fabricating a "least useful"
// route to evict is a judgement call this class deliberately does not make yet).
//
// Persistence: versioned JSON, world-keyed filename `routes_<world>.v<N>.json`
// under `PHYRIAGER_STATE_DIR` (default `G:/Phyriager/state`, created if missing).
// Hand-rolled JSON (strstr/atol/atof), matching the ItemTable/LandmarkMemory/
// WorldGraph idiom in this codebase — no external JSON library. `load()` is
// tolerant of a MISSING file (empty store, not an error, returns true — mirrors
// LandmarkMemory) but reports FAILURE (returns false, empty store, never crashes)
// for a PRESENT-but-corrupt file: no `"_version"` key, an unsupported version
// number (D-16: refuse a mixed-version table), a missing `"edges"` array, or a
// zero-byte file. `save()`/`load()` are cold paths (file I/O, `<filesystem>`
// directory creation); every other method is zero-alloc.
//
// Dogmas: D-2 (query-path zero-alloc; save/load are the only cold paths), D-4
// (kMax* fixed caps, reject-loud, no growth), D-7 (noexcept throughout), D-12
// (search::Graph + search::dijkstra reused, no hand-rolled router), D-16 (no
// duplicated place-book truth; versioned persistence refuses a foreign version).
#pragma once

#include <phyriad/search/Graph.hpp>   // phyriad::search::Graph, NodeId, EdgeId, kInvalidNode

#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

// A LandmarkMemory place id (matches LandmarkMemory::nearest()/at()'s `int` index/handle type).
using PlaceId = int;

// One directed, measured waypoint edge a->b. POD (fixed-array storage + versioned persistence).
struct RouteEdgeStats {
    PlaceId       a = 0;                    // origin place id
    PlaceId       b = 0;                    // destination place id
    float         traversal_ticks = 0.0f;   // EMA of measured travel time (game ticks)
    float         damage_taken    = 0.0f;   // EMA of measured damage (HP units; caller-defined scale)
    std::uint32_t deaths          = 0u;     // count of died=true record_traversal() calls on this edge
    std::uint32_t use_count       = 0u;     // total record_traversal() calls on this edge
    std::uint32_t last_verified_tick = 0u;  // game tick of the most recent record_traversal()
    float         confidence      = 0.0f;   // 0..1 trust: reinforced on success, demoted on death/
                                             // demote()/staleness — see RouteGraph.cpp for the formula
};

static_assert(std::is_trivially_copyable_v<RouteEdgeStats> && std::is_standard_layout_v<RouteEdgeStats>,
              "RouteEdgeStats must be a POD (fixed-array storage + versioned JSON round-trip)");

class RouteGraph {
public:
    static constexpr int kMaxRouteNodes = 256;    // == LandmarkMemory::kCap (nodes ARE place ids)
    static constexpr int kMaxRouteEdges = 1024;   // ~4 directed edges/node headroom (D-4)
    static constexpr int kFormatVersion = 1;      // persisted file format version (D-16 refusal gate)

    RouteGraph() noexcept = default;

    // ── deposit / reinforce (called from telemetry: a completed macro-traversal) ──────────────
    // Records one measured traversal a->b at `now_tick`. First observation on a new (a,b) pair
    // creates the edge (rejected loudly, returns false, at kMaxRouteNodes/kMaxRouteEdges capacity —
    // see the class doc comment; no eviction). Subsequent calls blend ticks/damage into the edge's
    // EMA (weight `kEmaAlpha` toward the new sample) and bump use_count/last_verified_tick. A
    // `died=true` traversal increments `deaths` and MULTIPLICATIVELY demotes confidence (the route
    // still measured something real — ticks/damage still update — but is trusted far less); a clean
    // traversal REINFORCES confidence toward 1. Self-edges (a==b) are rejected (not a route).
    bool record_traversal(PlaceId a, PlaceId b, float ticks, float damage, bool died,
                          std::uint32_t now_tick) noexcept;

    // ── query (macro-nav) ── reuses search::dijkstra over the stored edges, weighted by a pure
    // function of (ticks, deaths, confidence) — see RouteGraph.cpp `edge_cost()`. Writes the
    // waypoint chain from..to INCLUSIVE into out_waypoints (capacity `max`; truncated if the path
    // is longer — callers should size `max` to kMaxRouteNodes to never truncate) and the written
    // count into *out_n. Returns false when `from`/`to` aren't known places yet, or no path exists
    // between them — the honest "no route" signal the caller falls back to exploring on.
    [[nodiscard]] bool plan_route(PlaceId from, PlaceId to, PlaceId* out_waypoints, int max,
                                  int* out_n) const noexcept;

    // ── demote (explicit distrust, independent of a measured traversal) ───────────────────────
    // Multiplicatively demotes an existing edge's confidence (floored at kMinConfidence). A no-op
    // (honest) if the edge is not known. For a demote tied to an actual failed traversal, prefer
    // record_traversal(..., died=true, ...) — it also updates the measured stats; demote() is for
    // out-of-band distrust (e.g. an external observation the edge is now blocked).
    void demote(PlaceId a, PlaceId b) noexcept;

    // ── staleness maintenance (call periodically, e.g. once per in-game day) ───────────────────
    // Any edge unverified for more than kStalenessTicks since last_verified_tick has its confidence
    // decayed proportionally to how far past the threshold it is (saturating at kMaxStalenessDecay,
    // floored at kMinConfidence — never zero, never re-raised by this call alone). Confidence is
    // decayed AT MOST once per call per edge; calling this repeatedly with the same now_tick without
    // an intervening record_traversal() compounds the decay (documented, intentional: the longer a
    // route goes unverified across repeated maintenance ticks, the less it is trusted).
    void tick_staleness(std::uint32_t now_tick) noexcept;

    // ── persistence (cold; world-keyed; graceful on missing, honest failure on corrupt) ────────
    [[nodiscard]] bool save(const char* world) const noexcept;
    [[nodiscard]] bool load(const char* world) noexcept;

    // ── introspection (tests + callers that need to inspect state directly) ───────────────────
    [[nodiscard]] int  edge_count() const noexcept;
    [[nodiscard]] int  node_count() const noexcept;
    [[nodiscard]] bool edge_stats(PlaceId a, PlaceId b, RouteEdgeStats* out) const noexcept;

private:
    struct RgNode { PlaceId place_id; };                // search::Graph node POD
    struct RgEdge { std::uint32_t edge_idx; };           // search::Graph edge POD: index into edges_[]
    static_assert(std::is_trivially_copyable_v<RgNode> && std::is_standard_layout_v<RgNode>);
    static_assert(std::is_trivially_copyable_v<RgEdge> && std::is_standard_layout_v<RgEdge>);

    using PGraph = phyriad::search::Graph<RgNode, RgEdge,
                                          static_cast<std::uint32_t>(kMaxRouteNodes),
                                          static_cast<std::uint32_t>(kMaxRouteEdges)>;

    int  find_node_index(PlaceId pid) const noexcept;
    int  find_edge_index(PlaceId a, PlaceId b) const noexcept;
    bool ensure_node(PlaceId pid, int* out_idx) noexcept;
    static float edge_cost(const RouteEdgeStats& e) noexcept;
    static float weight_cb(phyriad::search::EdgeId e, void* ctx) noexcept;

    PGraph          graph_;
    RouteEdgeStats  edges_[kMaxRouteEdges]{};
    std::uint32_t   n_edges_ = 0u;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
