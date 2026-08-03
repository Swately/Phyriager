// brain/tests/voyager_routegraph_test.cpp
// P6 (ADVANCEMENT_GRAPH plan S7) gates — RouteGraph unit tests.
//
// Covers the P6 gate bar (MASTER_PLAN §4 / IMPLEMENTATION_STRATEGIES S7): the second trip to a
// known place replays the stored route (no re-explore), a seeded hazard raises an edge's cost so
// the alternate stored route is chosen, staleness decay makes a fresher parallel route win,
// persistence round-trips exactly, a corrupt file fails honestly without crashing, and filling to
// capacity rejects loudly with no silent overwrite. Plus a measured (not assumed) zero-alloc check
// on the query path, per the design contract. Pure data-structure tests — no MockWorld, no SHM,
// no Ollama, no Minecraft.
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/RouteGraph.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

// ── zero-alloc instrumentation (T7) ──────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n ? n : 1u); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n ? n : 1u); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Resolve the same on-disk path RouteGraph::save/load use for a given world (mirrors the private
// state_path() helper in RouteGraph.cpp — kept in sync manually since it's an implementation
// detail, not part of the public API).
void state_path(const char* world, char* out, std::size_t cap) {
    const char* env = std::getenv("PHYRIAGER_STATE_DIR");
    char dir[400];
    std::snprintf(dir, sizeof(dir), "%s", (env && env[0]) ? env : paths::state_dir());
    std::snprintf(out, cap, "%s/routes_%s.v%d.json", dir, world, RouteGraph::kFormatVersion);
}
} // namespace

// ── T1: second trip replays the stored route (no explore) ──────────────────────────────────────
static void test_replay_no_explore() {
    std::puts("--- T1: second trip replays a stored route (no explore) ---");
    RouteGraph rg;
    const PlaceId A = 1, B = 2, C = 3;
    check(rg.record_traversal(A, B, 100.0f, 0.0f, false, 1000u), "T1a: record A->B accepted");
    check(rg.record_traversal(B, C, 100.0f, 0.0f, false, 1000u), "T1b: record B->C accepted");

    PlaceId path[RouteGraph::kMaxRouteNodes];
    int n = 0;
    const bool ok = rg.plan_route(A, C, path, RouteGraph::kMaxRouteNodes, &n);
    check(ok, "T1c: plan_route(A,C) finds the stored route (the 'second trip')");
    check(n == 3, "T1d: route has 3 waypoints (A,B,C)");
    check(n >= 1 && path[0] == A, "T1e: route starts at A");
    check(n >= 3 && path[1] == B && path[2] == C, "T1f: route passes through B then reaches C");

    // A place never traversed to/from has no stored route -> honest false (caller explores).
    PlaceId lonely_out[4]; int lonely_n = 0;
    check(!rg.plan_route(A, 999, lonely_out, 4, &lonely_n), "T1g: plan_route to an unknown place returns false");
}

// ── T2: a seeded hazard raises cost -> the alternate route is chosen ────────────────────────────
static void test_hazard_alternate() {
    std::puts("--- T2: a seeded hazard raises cost -> the alternate route is chosen ---");
    RouteGraph rg;
    const PlaceId A = 1, B = 2, C = 3, D = 4, E = 5;
    // Direct route A->B->C: cheap, but the B->C hop turns deadly.
    check(rg.record_traversal(A, B, 50.0f, 0.0f, false, 1000u), "T2a: record A->B (cheap leg)");
    check(rg.record_traversal(B, C, 50.0f, 10.0f, true, 1000u), "T2b: record B->C died=true (hazard)");
    // Alternate route A->D->E->C: longer but safe.
    check(rg.record_traversal(A, D, 80.0f, 0.0f, false, 1000u), "T2c: record A->D (alt leg 1)");
    check(rg.record_traversal(D, E, 80.0f, 0.0f, false, 1000u), "T2d: record D->E (alt leg 2)");
    check(rg.record_traversal(E, C, 80.0f, 0.0f, false, 1000u), "T2e: record E->C (alt leg 3)");

    RouteEdgeStats bc{};
    check(rg.edge_stats(B, C, &bc), "T2f: B->C edge stats retrievable");
    check(bc.deaths == 1u, "T2g: B->C recorded exactly 1 death");
    check(bc.confidence < 1.0f, "T2h: B->C confidence demoted below 1.0 after the death");

    PlaceId path[RouteGraph::kMaxRouteNodes];
    int n = 0;
    const bool ok = rg.plan_route(A, C, path, RouteGraph::kMaxRouteNodes, &n);
    check(ok, "T2i: plan_route(A,C) still finds a route");
    bool via_hazard = false, via_alt = false;
    for (int i = 0; i < n; ++i) {
        if (path[i] == B) via_hazard = true;
        if (path[i] == D) via_alt = true;
    }
    check(!via_hazard, "T2j: the chosen route avoids the hazardous B hop");
    check(via_alt, "T2k: the chosen route uses the seeded alternate via D");
}

// ── T3: staleness decay makes a fresher parallel route win ─────────────────────────────────────
static void test_staleness_prefers_fresh() {
    std::puts("--- T3: staleness decay makes a fresher parallel route win ---");
    RouteGraph rg;
    const PlaceId A = 10, B = 11, C = 12, D = 13;
    // Two parallel routes A->C: via B (recorded once, then never re-verified -> grows stale) and
    // via D (re-verified recently -> stays fresh).
    check(rg.record_traversal(A, B, 60.0f, 0.0f, false, 0u), "T3a: record A->B at tick 0");
    check(rg.record_traversal(B, C, 60.0f, 0.0f, false, 0u), "T3b: record B->C at tick 0");
    check(rg.record_traversal(A, D, 60.0f, 0.0f, false, 0u), "T3c: record A->D at tick 0");
    check(rg.record_traversal(D, C, 60.0f, 0.0f, false, 0u), "T3d: record D->C at tick 0");
    check(rg.record_traversal(A, D, 60.0f, 0.0f, false, 90000u), "T3e: re-verify A->D at tick 90000");
    check(rg.record_traversal(D, C, 60.0f, 0.0f, false, 90000u), "T3f: re-verify D->C at tick 90000");

    rg.tick_staleness(100000u);   // "now": the B-route is 100000 ticks stale; the D-route only 10000.

    RouteEdgeStats ab{}, ad{};
    check(rg.edge_stats(A, B, &ab), "T3g: A->B stats retrievable");
    check(rg.edge_stats(A, D, &ad), "T3h: A->D stats retrievable");
    check(ab.confidence < ad.confidence,
          "T3i: the stale A->B route lost confidence relative to the fresh A->D route");

    PlaceId path[RouteGraph::kMaxRouteNodes];
    int n = 0;
    const bool ok = rg.plan_route(A, C, path, RouteGraph::kMaxRouteNodes, &n);
    check(ok, "T3j: plan_route(A,C) still finds a route after staleness decay");
    bool via_fresh = false, via_stale = false;
    for (int i = 0; i < n; ++i) {
        if (path[i] == D) via_fresh = true;
        if (path[i] == B) via_stale = true;
    }
    check(via_fresh && !via_stale, "T3k: the fresher D-route is chosen over the decayed B-route");
}

// ── T4: persistence round-trip (save -> load into a fresh instance) ─────────────────────────────
static void test_persistence_roundtrip() {
    std::puts("--- T4: persistence round-trip ---");
    const char* world = "routegraph_test_roundtrip";
    char path[512];
    state_path(world, path, sizeof(path));
    std::remove(path);   // clean slate in case a previous run left a file behind

    RouteGraph rg;
    const PlaceId A = 1, B = 2, C = 3, D = 4;
    rg.record_traversal(A, B, 73.5f, 4.25f, false, 2000u);
    rg.record_traversal(B, C, 44.0f, 0.0f, false, 2000u);
    rg.record_traversal(A, D, 120.0f, 15.0f, true, 2500u);   // a hazardous edge too — exercise deaths/confidence
    check(rg.save(world), "T4a: save() succeeds");

    RouteGraph loaded;
    check(loaded.load(world), "T4b: load() succeeds");
    check(loaded.edge_count() == rg.edge_count(), "T4c: loaded edge_count matches the original");

    PlaceId p1[RouteGraph::kMaxRouteNodes]; int n1 = 0;
    PlaceId p2[RouteGraph::kMaxRouteNodes]; int n2 = 0;
    const bool ok1 = rg.plan_route(A, C, p1, RouteGraph::kMaxRouteNodes, &n1);
    const bool ok2 = loaded.plan_route(A, C, p2, RouteGraph::kMaxRouteNodes, &n2);
    check(ok1 && ok2, "T4d: both instances resolve plan_route(A,C)");
    check(n1 == n2, "T4e: identical waypoint count, original vs loaded");
    bool same = (n1 == n2);
    for (int i = 0; i < n1 && i < n2; ++i) if (p1[i] != p2[i]) same = false;
    check(same, "T4f: identical waypoint chain, original vs loaded");

    RouteEdgeStats orig{}, ld{};
    check(rg.edge_stats(A, D, &orig) && loaded.edge_stats(A, D, &ld), "T4g: A->D edge present in both");
    check(orig.deaths == ld.deaths, "T4h: deaths round-trips");
    check(orig.use_count == ld.use_count, "T4i: use_count round-trips");
    check(orig.last_verified_tick == ld.last_verified_tick, "T4j: last_verified_tick round-trips");
    check(std::fabs(orig.confidence - ld.confidence) < 0.0005f, "T4k: confidence round-trips (float precision)");
    check(std::fabs(orig.traversal_ticks - ld.traversal_ticks) < 0.0005f, "T4l: traversal_ticks round-trips");
    check(std::fabs(orig.damage_taken - ld.damage_taken) < 0.0005f, "T4m: damage_taken round-trips");

    std::remove(path);   // leave no state behind for the next run
}

// ── T5: corrupt file fails honestly; missing file is graceful ──────────────────────────────────
static void test_corrupt_and_missing() {
    std::puts("--- T5: corrupt file -> honest failure; missing file -> graceful empty ---");
    const char* world = "routegraph_test_corrupt";
    char path[512];
    state_path(world, path, sizeof(path));
    std::remove(path);   // ensure a clean slate (genuinely missing)

    RouteGraph missing;
    check(missing.load(world), "T5a: load() of a genuinely missing file returns true (graceful)");
    check(missing.edge_count() == 0, "T5b: missing-file load leaves the store empty");

    // Write garbage — not RouteGraph's JSON format at all — directly to the target path.
    char dir[400];
    const char* env = std::getenv("PHYRIAGER_STATE_DIR");
    std::snprintf(dir, sizeof(dir), "%s", (env && env[0]) ? env : paths::state_dir());
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    std::FILE* f = std::fopen(path, "wb");
    check(f != nullptr, "T5c: test can create the corrupt fixture file");
    if (f) { std::fputs("this is not routegraph json at all {{{", f); std::fclose(f); }

    RouteGraph corrupt;
    // Pre-seed so we can verify a failed load leaves the instance EMPTY, not partially applied.
    corrupt.record_traversal(1, 2, 10.0f, 0.0f, false, 0u);
    check(corrupt.edge_count() == 1, "T5d: sanity - instance has 1 edge before the failed load");
    check(!corrupt.load(world), "T5e: load() of a corrupt file returns false (honest failure)");
    check(corrupt.edge_count() == 0, "T5f: a failed load leaves the instance empty (no crash, no partial state)");

    std::remove(path);
}

// ── T6: filling to kMax rejects loudly, never silently overwrites ──────────────────────────────
static void test_capacity_reject_loud() {
    std::puts("--- T6: filling to kMaxRouteEdges rejects loudly (no silent overwrite) ---");
    RouteGraph rg;
    // 40 distinct places give 40*39=1560 possible directed pairs, comfortably more than
    // kMaxRouteEdges (1024) while staying well under kMaxRouteNodes (256) — so the edge cap, not
    // the node cap, is what we exercise.
    const int kNodes = 40;
    int accepted = 0;
    bool saw_rejection = false;
    for (int i = 0; i < kNodes && !saw_rejection; ++i) {
        for (int j = 0; j < kNodes; ++j) {
            if (i == j) continue;
            if (rg.record_traversal(i, j, 10.0f, 0.0f, false, 0u)) ++accepted;
            else { saw_rejection = true; break; }
        }
    }
    check(saw_rejection, "T6a: a record_traversal() call was rejected once kMaxRouteEdges was reached");
    check(accepted == RouteGraph::kMaxRouteEdges,
          "T6b: exactly kMaxRouteEdges edges were accepted before the first rejection");
    check(rg.edge_count() == RouteGraph::kMaxRouteEdges, "T6c: edge_count() stayed at kMaxRouteEdges");

    // The FIRST edge ever recorded (0->1) must be untouched by the later rejected attempts.
    RouteEdgeStats first{};
    check(rg.edge_stats(0, 1, &first), "T6d: the first-ever recorded edge (0->1) is still present");
    check(first.use_count == 1u, "T6e: its use_count is still 1 (no silent overwrite/reuse of the slot)");
}

// ── T7: zero-alloc on the query path (D-2, measured not assumed) ───────────────────────────────
static void test_zero_alloc_query_path() {
    std::puts("--- T7: zero-alloc on the query path (D-2) ---");
    RouteGraph rg;
    // Pre-populate outside the counting window (edge CREATION is a cold-ish path; only the
    // reinforce/query/demote/staleness loop below is measured).
    rg.record_traversal(1, 2, 50.0f, 0.0f, false, 0u);
    rg.record_traversal(2, 3, 50.0f, 0.0f, false, 0u);

    g_allocs = 0; g_count = true;
    PlaceId path[RouteGraph::kMaxRouteNodes];
    int n = 0;
    volatile bool ok = false;
    for (int i = 0; i < 16; ++i) {
        rg.record_traversal(1, 2, 51.0f, 0.5f, false, static_cast<std::uint32_t>(1000 + i));  // reinforce existing
        ok = rg.plan_route(1, 3, path, RouteGraph::kMaxRouteNodes, &n);
        rg.demote(1, 2);
        rg.tick_staleness(static_cast<std::uint32_t>(2000 + i));
    }
    g_count = false; (void)ok;

    std::printf("  T7 query-path allocations (reinforce+plan_route+demote+tick_staleness x16) = %zu\n", g_allocs);
    check(g_allocs == 0u,
          "T7: reinforce/plan_route/demote/tick_staleness are zero-alloc (D-2) - measured, not assumed");
}

int main() {
    std::puts("=== voyager_routegraph_test (P6 - RouteGraph: waypoint-edge routes) ===");

    test_replay_no_explore();
    test_hazard_alternate();
    test_staleness_prefers_fresh();
    test_persistence_roundtrip();
    test_corrupt_and_missing();
    test_capacity_reject_loud();
    test_zero_alloc_query_path();

    if (failures == 0) { std::puts("\nvoyager_routegraph_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_routegraph_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
