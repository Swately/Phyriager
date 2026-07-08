// brain/src/RouteGraph.cpp
// P6 (S7) route graph implementation. See RouteGraph.hpp for the design contract.
//
// Cost formula (weight_cb -> edge_cost): a pure function of the edge's measured
// stats — NOT of now_tick (staleness is baked into `confidence` by tick_staleness()
// ahead of time, so plan_route()'s WeightFn stays a cheap array read):
//
//     conf  = max(e.confidence, kMinConfidence)
//     cost  = (e.traversal_ticks + kDeathPenaltyTicks * e.deaths) / conf
//
// Ticks is the honest base cost (how long the route actually took). Each recorded
// death on the edge adds a flat kDeathPenaltyTicks — a route that has killed the
// agent once is no longer "just slow", it is dangerous, and the search should
// strongly prefer any measured alternative. Dividing by confidence lets staleness/
// demote()/death-driven distrust inflate the same cost axis: a low-confidence edge
// looks expensive even with zero deaths (e.g. a stale success from long ago).
// confidence is floored (never divides by ~0) so a demoted edge is expensive but
// never unusable when it is genuinely the only route.
//
// Reinforcement: a clean (died=false) traversal moves confidence toward 1 by
// kReinforceGain of the remaining gap (asymptotic, never overshoots). A died=true
// traversal MULTIPLIES confidence by kDeathConfidenceMult (steep, one death is a
// strong signal) and still updates the EMA ticks/damage — the measurement is real
// even though the outcome was bad. demote() applies a gentler multiplicative cut
// (kDemoteConfidenceMult) for out-of-band distrust with no fresh measurement.
#include "voyager/RouteGraph.hpp"

#include <phyriad/search/Search.hpp>
#include <phyriad/search/SearchArena.hpp>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace phyriad::voyager {

namespace {

// BSS scratch buffer for JSON I/O (cold path only). kMaxRouteEdges (1024) entries at
// ~150 bytes/entry (6-decimal floats) is ~150 KB; 256 KB gives ample headroom.
char s_rg_buf[256u * 1024u];

constexpr float kInitialConfidence   = 1.0f;
constexpr float kMinConfidence       = 0.05f;
constexpr float kDeathConfidenceMult = 0.35f;   // demote factor per died=true traversal
constexpr float kDemoteConfidenceMult = 0.5f;   // demote factor for explicit demote()
constexpr float kReinforceGain       = 0.15f;   // confidence -> 1 (asymptotic) on a clean traversal
constexpr float kEmaAlpha            = 0.35f;   // recent-weighted EMA blend for ticks/damage
constexpr float kDeathPenaltyTicks   = 500.0f;  // flat cost added per recorded death
constexpr std::uint32_t kStalenessTicks   = 24000u;  // one Minecraft day (mirrors LandmarkMemory)
constexpr float kMaxStalenessDecay        = 0.9f;    // up to 90% confidence cut when fully stale

} // namespace

// ── lookups ──────────────────────────────────────────────────────────────────────────────────
int RouteGraph::find_node_index(PlaceId pid) const noexcept {
    const std::uint32_t n = graph_.node_count();
    for (std::uint32_t i = 0u; i < n; ++i)
        if (graph_.node(static_cast<search::NodeId>(i)).place_id == pid) return static_cast<int>(i);
    return -1;
}

int RouteGraph::find_edge_index(PlaceId a, PlaceId b) const noexcept {
    for (std::uint32_t i = 0u; i < n_edges_; ++i)
        if (edges_[i].a == a && edges_[i].b == b) return static_cast<int>(i);
    return -1;
}

bool RouteGraph::ensure_node(PlaceId pid, int* out_idx) noexcept {
    const int existing = find_node_index(pid);
    if (existing >= 0) { if (out_idx) *out_idx = existing; return true; }
    const search::NodeId nid = graph_.add_node(RgNode{pid});
    if (nid == search::kInvalidNode) {
        std::fprintf(stderr,
            "[routegraph] node capacity exceeded (kMaxRouteNodes=%d) - place %d rejected "
            "(fixed-capacity reject-loud; no eviction policy)\n", kMaxRouteNodes, pid);
        return false;
    }
    if (out_idx) *out_idx = static_cast<int>(nid);
    return true;
}

// ── cost ─────────────────────────────────────────────────────────────────────────────────────
float RouteGraph::edge_cost(const RouteEdgeStats& e) noexcept {
    const float conf = (e.confidence < kMinConfidence) ? kMinConfidence : e.confidence;
    const float base = e.traversal_ticks + kDeathPenaltyTicks * static_cast<float>(e.deaths);
    return base / conf;
}

float RouteGraph::weight_cb(phyriad::search::EdgeId e, void* ctx) noexcept {
    const RouteGraph* self = static_cast<const RouteGraph*>(ctx);
    const RgEdge& pe = self->graph_.edge_payload(e);
    return edge_cost(self->edges_[pe.edge_idx]);
}

// ── record_traversal ────────────────────────────────────────────────────────────────────────
bool RouteGraph::record_traversal(PlaceId a, PlaceId b, float ticks, float damage, bool died,
                                  std::uint32_t now_tick) noexcept {
    if (a == b) return false;                         // a route to yourself is not a waypoint edge
    if (ticks < 0.0f)  ticks = 0.0f;
    if (damage < 0.0f) damage = 0.0f;

    int idx = find_edge_index(a, b);
    if (idx < 0) {
        if (n_edges_ >= static_cast<std::uint32_t>(kMaxRouteEdges)) {
            std::fprintf(stderr,
                "[routegraph] edge capacity exceeded (kMaxRouteEdges=%d) - %d->%d rejected "
                "(fixed-capacity reject-loud; no eviction policy)\n", kMaxRouteEdges, a, b);
            return false;
        }
        int na = -1, nb = -1;
        if (!ensure_node(a, &na) || !ensure_node(b, &nb)) return false;
        const std::uint32_t new_idx = n_edges_;
        const search::EdgeId eid = graph_.add_edge(static_cast<search::NodeId>(na),
                                                    static_cast<search::NodeId>(nb),
                                                    RgEdge{new_idx});
        if (eid == search::kInvalidNode) {
            std::fprintf(stderr,
                "[routegraph] search-graph edge capacity exceeded (kMaxRouteEdges=%d) - "
                "%d->%d rejected\n", kMaxRouteEdges, a, b);
            return false;
        }
        edges_[new_idx] = RouteEdgeStats{a, b, 0.0f, 0.0f, 0u, 0u, now_tick, kInitialConfidence};
        idx = static_cast<int>(new_idx);
        ++n_edges_;
        // Topology changed: re-bake the CSR. edge_idx payloads survive re-scatter verbatim (see
        // the header's PGraph doc note), so pre-existing edges' stat lookups stay correct even
        // though their CSR slot ("EdgeId") may move.
        graph_.finalize();
    }

    RouteEdgeStats& e = edges_[static_cast<std::uint32_t>(idx)];
    e.traversal_ticks = (e.use_count == 0u) ? ticks
                       : (kEmaAlpha * ticks + (1.0f - kEmaAlpha) * e.traversal_ticks);
    e.damage_taken    = (e.use_count == 0u) ? damage
                       : (kEmaAlpha * damage + (1.0f - kEmaAlpha) * e.damage_taken);
    ++e.use_count;
    e.last_verified_tick = now_tick;
    if (died) {
        ++e.deaths;
        e.confidence *= kDeathConfidenceMult;
        if (e.confidence < kMinConfidence) e.confidence = kMinConfidence;
    } else {
        e.confidence = e.confidence + kReinforceGain * (1.0f - e.confidence);
    }
    return true;
}

// ── plan_route ───────────────────────────────────────────────────────────────────────────────
bool RouteGraph::plan_route(PlaceId from, PlaceId to, PlaceId* out_waypoints, int max,
                            int* out_n) const noexcept {
    if (out_n) *out_n = 0;
    if (!out_waypoints || max <= 0) return false;

    const int nf = find_node_index(from);
    const int nt = find_node_index(to);
    if (nf < 0 || nt < 0) return false;   // unknown place -> no stored route; caller explores

    search::SearchArena<static_cast<std::uint32_t>(kMaxRouteNodes)> arena;   // stack scratch, zero heap
    search::NodeId path[kMaxRouteNodes];
    std::uint32_t  len = 0u;
    void* ctx = const_cast<void*>(static_cast<const void*>(this));
    const bool ok = search::dijkstra(graph_, static_cast<search::NodeId>(nf),
                                     static_cast<search::NodeId>(nt),
                                     &RouteGraph::weight_cb, ctx, arena, path, &len);
    if (!ok) return false;

    const std::uint32_t n = (static_cast<std::uint32_t>(max) < len) ? static_cast<std::uint32_t>(max) : len;
    for (std::uint32_t i = 0u; i < n; ++i)
        out_waypoints[i] = graph_.node(path[i]).place_id;
    if (out_n) *out_n = static_cast<int>(n);
    return true;
}

// ── demote / tick_staleness ─────────────────────────────────────────────────────────────────
void RouteGraph::demote(PlaceId a, PlaceId b) noexcept {
    const int idx = find_edge_index(a, b);
    if (idx < 0) return;   // unknown edge -> honest no-op
    RouteEdgeStats& e = edges_[static_cast<std::uint32_t>(idx)];
    e.confidence *= kDemoteConfidenceMult;
    if (e.confidence < kMinConfidence) e.confidence = kMinConfidence;
}

void RouteGraph::tick_staleness(std::uint32_t now_tick) noexcept {
    for (std::uint32_t i = 0u; i < n_edges_; ++i) {
        RouteEdgeStats& e = edges_[i];
        const std::uint32_t age = (now_tick >= e.last_verified_tick) ? (now_tick - e.last_verified_tick) : 0u;
        if (age <= kStalenessTicks) continue;
        const float over = static_cast<float>(age - kStalenessTicks) / static_cast<float>(kStalenessTicks);
        const float clamped_over = (over > 1.0f) ? 1.0f : over;
        const float decay = 1.0f - clamped_over * kMaxStalenessDecay;
        e.confidence *= decay;
        if (e.confidence < kMinConfidence) e.confidence = kMinConfidence;
    }
}

// ── introspection ───────────────────────────────────────────────────────────────────────────
int RouteGraph::edge_count() const noexcept { return static_cast<int>(n_edges_); }
int RouteGraph::node_count() const noexcept { return static_cast<int>(graph_.node_count()); }

bool RouteGraph::edge_stats(PlaceId a, PlaceId b, RouteEdgeStats* out) const noexcept {
    const int idx = find_edge_index(a, b);
    if (idx < 0) return false;
    if (out) *out = edges_[static_cast<std::uint32_t>(idx)];
    return true;
}

// ── persistence ──────────────────────────────────────────────────────────────────────────────
namespace {
void state_path(const char* world, char* out, std::size_t cap) noexcept {
    const char* env = std::getenv("PHYRIAGER_STATE_DIR");
    char dir[400];
    std::snprintf(dir, sizeof(dir), "%s", (env && env[0]) ? env : "G:/Phyriager/state");
    std::snprintf(out, cap, "%s/routes_%s.v%d.json", dir, world, RouteGraph::kFormatVersion);
}
} // namespace

bool RouteGraph::save(const char* world) const noexcept {
    if (!world || !world[0]) return false;

    const char* env = std::getenv("PHYRIAGER_STATE_DIR");
    char dir[400];
    std::snprintf(dir, sizeof(dir), "%s", (env && env[0]) ? env : "G:/Phyriager/state");
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);   // best-effort; fopen below reports the real failure

    char path[512];
    state_path(world, path, sizeof(path));

    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;

    std::fprintf(f, "{\"_version\":%d,\"_world\":\"%s\",\"n_edges\":%u,\"edges\":[",
                 kFormatVersion, world, static_cast<unsigned>(n_edges_));
    for (std::uint32_t i = 0u; i < n_edges_; ++i) {
        const RouteEdgeStats& e = edges_[i];
        if (i > 0u) std::fprintf(f, ",");
        std::fprintf(f,
            "{\"a\":%d,\"b\":%d,\"ticks\":%.6f,\"damage\":%.6f,\"deaths\":%u,\"use_count\":%u,"
            "\"last_verified_tick\":%u,\"confidence\":%.6f}",
            e.a, e.b, static_cast<double>(e.traversal_ticks), static_cast<double>(e.damage_taken),
            static_cast<unsigned>(e.deaths), static_cast<unsigned>(e.use_count),
            static_cast<unsigned>(e.last_verified_tick), static_cast<double>(e.confidence));
    }
    std::fprintf(f, "]}");
    std::fclose(f);
    return true;
}

bool RouteGraph::load(const char* world) noexcept {
    graph_ = PGraph{};   // reset topology to empty
    n_edges_ = 0u;
    for (auto& e : edges_) e = RouteEdgeStats{};
    if (!world || !world[0]) return false;

    char path[512];
    state_path(world, path, sizeof(path));

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return true;   // missing file -> empty store, not an error (mirrors LandmarkMemory)

    const std::size_t nread = std::fread(s_rg_buf, 1u, sizeof(s_rg_buf) - 1u, f);
    std::fclose(f);
    if (nread == 0u) return false;   // present-but-empty file -> honest corrupt-file failure
    s_rg_buf[nread] = '\0';

    // Version gate (D-16): refuse a file that isn't ours or is a foreign format version.
    const char* vkey = std::strstr(s_rg_buf, "\"_version\":");
    if (!vkey) return false;
    const int file_version = std::atoi(vkey + std::strlen("\"_version\":"));
    if (file_version != kFormatVersion) return false;

    const char* arr = std::strstr(s_rg_buf, "\"edges\":");
    if (!arr) return false;
    const char* p = std::strchr(arr, '[');
    if (!p) return false;
    ++p;

    bool truncated = false;
    while (n_edges_ < static_cast<std::uint32_t>(kMaxRouteEdges)) {
        const char* ob = std::strchr(p, '{');
        if (!ob) break;   // no more objects: end of array (or a malformed tail, treated as "done")
        const char* oe = ob;
        int depth = 0;
        for (; *oe; ++oe) {
            if (*oe == '{') ++depth;
            else if (*oe == '}') { if (--depth == 0) break; }
        }
        if (*oe != '}') { truncated = true; break; }   // unterminated object -> corrupt tail

        auto read_int = [&](const char* key) -> long {
            const char* k = std::strstr(ob, key);
            if (!k || k >= oe) return 0;
            const char* v = std::strchr(k + std::strlen(key), ':');
            if (!v || v >= oe) return 0;
            return std::atol(v + 1);
        };
        auto read_float = [&](const char* key) -> float {
            const char* k = std::strstr(ob, key);
            if (!k || k >= oe) return 0.0f;
            const char* v = std::strchr(k + std::strlen(key), ':');
            if (!v || v >= oe) return 0.0f;
            return static_cast<float>(std::atof(v + 1));
        };

        RouteEdgeStats e{};
        e.a = static_cast<PlaceId>(read_int("\"a\""));
        e.b = static_cast<PlaceId>(read_int("\"b\""));
        e.traversal_ticks    = read_float("\"ticks\"");
        e.damage_taken       = read_float("\"damage\"");
        e.deaths             = static_cast<std::uint32_t>(read_int("\"deaths\""));
        e.use_count          = static_cast<std::uint32_t>(read_int("\"use_count\""));
        e.last_verified_tick = static_cast<std::uint32_t>(read_int("\"last_verified_tick\""));
        e.confidence         = read_float("\"confidence\"");

        int na = -1, nb = -1;
        if (e.a != e.b && ensure_node(e.a, &na) && ensure_node(e.b, &nb)
            && n_edges_ < static_cast<std::uint32_t>(kMaxRouteEdges)) {
            const std::uint32_t new_idx = n_edges_;
            const search::EdgeId eid = graph_.add_edge(static_cast<search::NodeId>(na),
                                                        static_cast<search::NodeId>(nb),
                                                        RgEdge{new_idx});
            if (eid != search::kInvalidNode) {
                edges_[new_idx] = e;
                ++n_edges_;
            }
        }

        p = oe + 1;
        while (*p == ',' || *p == ' ' || *p == '\n' || *p == '\r') ++p;
        if (*p == ']') break;
    }
    graph_.finalize();
    return !truncated;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
