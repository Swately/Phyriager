// apps/voyager_agent/tests/voyager_explore_test.cpp
// The Explore / surface-return drive (ExploreDrive.hpp). Pure logic over PODs — no Ollama, no
// SHM transport, no Minecraft. Asserts:
//   T1  Underground (can_see_sky==0) → surface_return goal, a FAR seed (~kSurfaceFar) ahead.
//   T2  Surface, no waypoint → picks an explore leg (~kExploreDist away), not surface_return.
//   T3  Surface, waypoint REACHED → re-picks a different leg (compass advances).
//   T4  Surface, leg STALLED (timeout, never arrived) → re-picks (picked_tick refreshed).
//   T5  Surface, leg in progress → returns the SAME waypoint (no thrash).
//   T6  Zero-alloc per call (D-2) — measured, not assumed.
#include "voyager/ExploreDrive.hpp"
#include "voyager/ShmChannels.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>

// ── zero-alloc instrumentation ──────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

sh::RawPerception mk_perc(float px, float pz, float yaw, std::int32_t can_see_sky,
                          std::uint64_t tick) {
    sh::RawPerception p{};
    p.px = px; p.py = 64.0f; p.pz = pz;
    p.yaw = yaw; p.pitch = 0.0f;
    p.game_tick = tick;
    p.vitals.can_see_sky = can_see_sky;
    return p;
}
float dist(float ax, float az, float bx, float bz) {
    const float dx = ax - bx, dz = az - bz; return std::sqrt(dx * dx + dz * dz);
}
} // namespace

static void test_surface_return() {
    std::puts("--- T1: underground → surface-return far seed ---");
    ExploreState st{};
    const sh::RawPerception p = mk_perc(0.0f, 0.0f, /*yaw=*/0.0f, /*can_see_sky=*/0, /*tick=*/5);
    const ExploreGoal g = explore_decide(p, st);
    check(g.has, "T1a: a goal is produced underground");
    check(g.surface_return, "T1b: it is flagged surface_return");
    check(std::fabs(dist(g.x, g.z, p.px, p.pz) - 32.0f) < 0.5f,
          "T1c: the seed is ~kSurfaceFar (32) away (outside the localmap → frontier engages)");
    check(!st.has_wp, "T1d: any stale surface waypoint is cleared");
}

static void test_surface_explore_pick() {
    std::puts("--- T2: surface, no waypoint → pick an explore leg ---");
    ExploreState st{};
    const sh::RawPerception p = mk_perc(0.0f, 0.0f, 0.0f, /*can_see_sky=*/1, /*tick=*/10);
    const ExploreGoal g = explore_decide(p, st);
    check(g.has && !g.surface_return, "T2a: a surface explore goal (not surface_return)");
    check(st.has_wp, "T2b: a waypoint is now latched");
    check(std::fabs(dist(g.x, g.z, 0.0f, 0.0f) - 24.0f) < 0.5f,
          "T2c: the leg is ~kExploreDist (24) away");
    check(st.picked_tick == 10u, "T2d: picked_tick records when the leg was chosen");
}

static void test_repick_on_reached() {
    std::puts("--- T3: waypoint reached → re-pick a different leg ---");
    ExploreState st{}; st.has_wp = true; st.wp_x = 0.0f; st.wp_z = 0.0f;
    st.heading_idx = 2; st.picked_tick = 0;
    // Agent standing ON the waypoint (reached).
    const sh::RawPerception p = mk_perc(0.0f, 0.0f, 0.0f, 1, /*tick=*/50);
    const ExploreGoal g = explore_decide(p, st);
    check(g.has, "T3a: a goal is produced");
    check(st.heading_idx == 3, "T3b: compass advanced by 1 on reached (2→3)");
    check(dist(g.x, g.z, 0.0f, 0.0f) > 5.0f, "T3c: the new leg points away from the reached spot");
    check(st.picked_tick == 50u, "T3d: picked_tick refreshed");
}

static void test_repick_on_stall() {
    std::puts("--- T4: leg stalled (timeout) → re-pick ---");
    ExploreState st{}; st.has_wp = true; st.wp_x = 24.0f; st.wp_z = 0.0f;  // far (not reached)
    st.heading_idx = 0; st.picked_tick = 0;
    const sh::RawPerception p = mk_perc(0.0f, 0.0f, 0.0f, 1, /*tick=*/300);  // > kLegTimeout(200)
    const ExploreGoal g = explore_decide(p, st);
    check(g.has, "T4a: a goal is produced");
    check(st.picked_tick == 300u, "T4b: stalled leg was re-picked (picked_tick refreshed)");
    check(st.heading_idx == 3, "T4c: not-reached re-pick turns by 3 (0→3, escape the dead-end)");
}

static void test_no_thrash() {
    std::puts("--- T5: leg in progress → keep the same waypoint ---");
    ExploreState st{}; st.has_wp = true; st.wp_x = 24.0f; st.wp_z = 0.0f;
    st.heading_idx = 0; st.picked_tick = 0;
    const sh::RawPerception p = mk_perc(0.0f, 0.0f, 0.0f, 1, /*tick=*/50);  // not reached, not timed out
    const ExploreGoal g = explore_decide(p, st);
    check(g.x == 24.0f && g.z == 0.0f, "T5a: the same waypoint is returned (no thrash)");
    check(st.picked_tick == 0u, "T5b: picked_tick unchanged");
}

static void test_zero_alloc() {
    std::puts("--- T6: zero-alloc per explore_decide call (D-2) ---");
    ExploreState st{};
    const sh::RawPerception up   = mk_perc(0.0f, 0.0f, 30.0f, 0, 1);
    const sh::RawPerception surf = mk_perc(3.0f, 1.0f, 90.0f, 1, 2);
    g_allocs = 0; g_count = true;
    volatile bool sink = false;
    for (int i = 0; i < 64; ++i) {
        const ExploreGoal a = explore_decide(up,   st);
        const ExploreGoal b = explore_decide(surf, st);
        sink = sink ^ a.has ^ b.has;
    }
    g_count = false;
    (void)sink;
    std::printf("  T6 allocations across 128 explore_decide calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "T6: explore_decide is zero-alloc (D-2) — measured, not assumed");
}

int main() {
    test_surface_return();
    test_surface_explore_pick();
    test_repick_on_reached();
    test_repick_on_stall();
    test_no_thrash();
    test_zero_alloc();
    std::printf("\n%s — %d failure(s)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
