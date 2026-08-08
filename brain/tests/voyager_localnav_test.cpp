// apps/voyager_agent/tests/voyager_localnav_test.cpp
// Foundation B1a — LocalNav unit tests (IMPL §5 B1a cases).
//
// Constructs synthetic LocalMapPayload fixtures with hand-crafted walkable cells, lava, solid
// walls, and voids, then verifies A* routes around hazards, step-down edges work, and each
// Obstruction type (Pit / Wall / Gap / Unreachable) is diagnosed correctly with the right cell.
// Zero-alloc verified by a global operator-new counter (D-2, measured not assumed).
// No Ollama, no SHM, no Minecraft — pure data-structure tests.
#include "voyager/LocalNav.hpp"
#include "voyager/ShmChannels.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ── zero-alloc instrumentation ────────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace lm = phyriad::voyager::shm::localmap;
namespace bk = phyriad::voyager::shm::block;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Single pre-allocated arena (BSS) shared across all tests — zero heap.
static NavArena s_arena;

// Index helpers matching ShmChannels.hpp convention.
inline int cell_of(int lx, int ly, int lz) { return (ly * lm::kSide + lz) * lm::kSide + lx; }

// Build an empty (all-zero / UNKNOWN) map.
shm::LocalMapPayload make_empty_map(int ox, int oy, int oz) {
    shm::LocalMapPayload m{};
    m.origin_x = ox; m.origin_y = oy; m.origin_z = oz;
    m.active_r = lm::kRMax;
    std::memset(m.cell, 0, sizeof(m.cell));
    return m;
}

// Mark a cell walkable (kWalkable | AIR = 0x80).
void set_walkable(shm::LocalMapPayload& m, int lx, int ly, int lz) {
    if (lx<0||lx>=lm::kSide||ly<0||ly>=lm::kSide||lz<0||lz>=lm::kSide) return;
    m.cell[cell_of(lx,ly,lz)] = lm::kWalkable;        // AIR (cat=0) | kWalkable
}
// Mark a cell with a given category (non-walkable solid or hazard).
void set_cat(shm::LocalMapPayload& m, int lx, int ly, int lz, std::uint8_t cat) {
    if (lx<0||lx>=lm::kSide||ly<0||ly>=lm::kSide||lz<0||lz>=lm::kSide) return;
    m.cell[cell_of(lx,ly,lz)] = cat;                  // category only, no kWalkable
}
// FR-HONESTVISION v2: set the per-cell numeric light (0..15).
void set_light(shm::LocalMapPayload& m, int lx, int ly, int lz, std::uint8_t v) {
    if (lx<0||lx>=lm::kSide||ly<0||ly>=lm::kSide||lz<0||lz>=lm::kSide) return;
    m.light[cell_of(lx,ly,lz)] = v;
}

// Agent always sits at local (kRMax, kRMax, kRMax) since origin = agent - kRMax.
constexpr int kA = lm::kRMax;   // agent local coord on each axis

}  // namespace

// ── T1: A* routes around a lava pit ──────────────────────────────────────────────────────────
static void test_route_around_lava() {
    std::puts("--- T1: route around a lava pit ---");
    // Layout: agent at (kA,kA,kA), goal at (kA+8,kA,kA). Lava at z=kA, x=kA+2..kA+6
    // blocks the direct line. A flanking corridor at z=kA+3 (x=kA..kA+8) provides the
    // detour. The agent's column and the goal's column each bridge between z=kA and z=kA+3
    // via walkable cells at z=kA+1..+3, so A* can find the around-lava path.
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Agent column (x=kA): z=kA..kA+3 (start + bridge to flanking route)
    for (int z = 0; z <= 3; ++z) set_walkable(m, kA, kA, kA+z);
    // Flanking route (z=kA+3): x=kA..kA+8
    for (int x = 0; x <= 8; ++x) set_walkable(m, kA+x, kA, kA+3);
    // Goal column (x=kA+8): z=kA..kA+3 (bridge back to z=kA)
    for (int z = 0; z <= 3; ++z) set_walkable(m, kA+8, kA, kA+z);
    // Lava at z=kA, x=kA+2..kA+6 (blocking the direct route)
    for (int x = 2; x <= 6; ++x) m.cell[cell_of(kA+x, kA, kA)] = bk::LAVA;

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 8 + 0.5f, gy = kA, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T1 has_path=%d step=(%.1f,%.1f,%.1f)\n", r.has_path,
                static_cast<double>(r.step_x), static_cast<double>(r.step_y), static_cast<double>(r.step_z));
    check(r.has_path, "T1a: A* finds a path around the lava via the flanking corridor");
    // First step moves toward the flanking route (z > kA, away from lava at z=kA).
    const bool routes_around = (r.step_z > static_cast<float>(kA) + 0.9f);
    check(routes_around, "T1b: first step heads toward the flanking route (z > kA)");
}

// ── T2: A* paths off a cliff (step-down edge) ────────────────────────────────────────────────
static void test_route_off_cliff() {
    std::puts("--- T2: route off a cliff (step-down) ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Upper walkable platform at ly=kA: agent is at (kA, kA, kA).
    set_walkable(m, kA, kA, kA);
    set_walkable(m, kA+1, kA, kA);   // one step forward at same level
    // Lower platform at ly=kA-2: (kA+2, kA-2, kA) - 2-block drop
    set_walkable(m, kA+2, kA-2, kA);
    set_walkable(m, kA+3, kA-2, kA);  // goal cell

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 3 + 0.5f, gy = kA - 2, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T2 has_path=%d step_y=%.1f\n", r.has_path, static_cast<double>(r.step_y));
    check(r.has_path, "T2a: A* routes off the cliff via the 2-block drop edge");
    // First step should move forward (step_x > ax)
    check(r.step_x > ax, "T2b: first step moves toward the cliff");
}

// ── T3: Pit diagnosis ─────────────────────────────────────────────────────────────────────────
static void test_pit_diagnosis() {
    std::puts("--- T3: Pit diagnosis ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Agent at (kA, kA, kA). All 4 horizontal neighbours AND the cell directly above agent
    // are SOLID — a true sealed pit with a solid ceiling.
    set_walkable(m, kA, kA, kA);  // only the agent's cell is walkable
    // Ceiling directly above agent (kA, kA+1, kA) = SOLID (the lip the code returns)
    set_cat(m, kA, kA+1, kA, bk::SOLID);
    for (int d = 0; d < 4; ++d) {
        static constexpr int ddx[4] = {1,-1,0,0}, ddz[4] = {0,0,1,-1};
        set_cat(m, kA+ddx[d], kA, kA+ddz[d], bk::SOLID);      // solid walls
        set_cat(m, kA+ddx[d], kA+1, kA+ddz[d], bk::SOLID);    // step-up also blocked
    }
    // Goal is 5 blocks ABOVE (the agent needs to get out, then up)
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 0.5f, gy = kA + 5, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T3 obstruction=%d block=(%d,%d,%d) breakable=%d goal_dy=%d\n",
                static_cast<int>(r.obstruction),
                r.block_x, r.block_y, r.block_z, r.breakable, r.goal_dy);
    check(!r.has_path,                              "T3a: no path from a Pit");
    check(r.obstruction == Obstruction::Pit,         "T3b: diagnosed as Pit");
    check(r.goal_dy == 1,                            "T3c: goal_dy == +1 (goal above)");
    check(r.block_cat == bk::SOLID,                  "T3d: obstructing cell is SOLID");
    check(r.breakable,                               "T3e: SOLID is breakable (can dig out)");
    // The lip cell should be directly above the agent.
    check(r.block_y == m.origin_y + kA + 1,         "T3f: obstruction block is the cell above agent");
}

// ── T4: Wall diagnosis (breakable) ────────────────────────────────────────────────────────────
static void test_wall_diagnosis() {
    std::puts("--- T4: Wall diagnosis ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Agent at (kA, kA, kA), goal at (kA+3, kA, kA).
    // Agent has a backward walkable cell (kA-1) so it's NOT "surrounded" (Pit check bypassed).
    // A SOLID wall at (kA+1, kA, kA) — immediately adjacent, directly in the goal direction.
    set_walkable(m, kA-1, kA, kA);  // backward escape: agent is not "pit-surrounded"
    set_walkable(m, kA,   kA, kA);
    set_walkable(m, kA+3, kA, kA);  // goal side (past the wall)
    // Wall directly in front of agent (kA+1 = step 1 in goal-dir).
    set_cat(m, kA+1, kA, kA, bk::SOLID);

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 3 + 0.5f, gy = kA, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T4 obstruction=%d block=(%d,%d,%d) cat=%d breakable=%d\n",
                static_cast<int>(r.obstruction),
                r.block_x, r.block_y, r.block_z, r.block_cat, r.breakable);
    check(!r.has_path,                              "T4a: no path through the wall");
    check(r.obstruction == Obstruction::Wall,        "T4b: diagnosed as Wall");
    check(r.block_cat == bk::SOLID,                  "T4c: obstructing block_cat is SOLID");
    check(r.breakable,                               "T4d: SOLID wall is breakable");
    // The obstructing cell should be in the goal direction (lx=kA+2 → world x=kA+2)
    check(r.block_x > m.origin_x + kA,              "T4e: obstruction is in front of agent");
}

// ── T5: Gap diagnosis ─────────────────────────────────────────────────────────────────────────
static void test_gap_diagnosis() {
    std::puts("--- T5: Gap diagnosis ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Agent at (kA, kA, kA), goal at (kA+7, kA, kA).
    // Walkable on both sides: kA and kA+7.
    // 4-block void at kA+2..kA+5 (cells are UNKNOWN=0 for 5 levels below too → no floor).
    set_walkable(m, kA, kA, kA);
    set_walkable(m, kA+1, kA, kA);     // edge cell (last walkable before void)
    set_walkable(m, kA+6, kA, kA);     // landing side
    set_walkable(m, kA+7, kA, kA);
    // kA+2..5 at level kA: all 0 (UNKNOWN/void), no floor below them either.
    // Cells already 0 from make_empty_map.

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 7 + 0.5f, gy = kA, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T5 obstruction=%d block=(%d,%d,%d)\n",
                static_cast<int>(r.obstruction), r.block_x, r.block_y, r.block_z);
    check(!r.has_path,                              "T5a: no path across the gap (too wide)");
    check(r.obstruction == Obstruction::Gap,         "T5b: diagnosed as Gap");
    // The edge cell recorded should be at the last walkable position before the void.
    check(r.block_x >= m.origin_x + kA,             "T5c: gap edge is in front of agent");
}

// ── T6: Unreachable (sealed box) ──────────────────────────────────────────────────────────────
static void test_unreachable() {
    std::puts("--- T6: Unreachable (sealed box) ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Agent is in a 1×1×1 walkable cell completely surrounded by solid on all sides.
    set_walkable(m, kA, kA, kA);
    for (int dx = -1; dx <= 1; ++dx)
        for (int dy = -1; dy <= 1; ++dy)
            for (int dz = -1; dz <= 1; ++dz)
                if (dx!=0 || dy!=0 || dz!=0)
                    set_cat(m, kA+dx, kA+dy, kA+dz, bk::SOLID);

    // Goal is somewhere outside.
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 20 + 0.5f, gy = kA, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T6 obstruction=%d\n", static_cast<int>(r.obstruction));
    check(!r.has_path, "T6a: sealed box has no path");
    // Either Pit or Unreachable depending on how many solid neighbours are detected.
    const bool blocked = (r.obstruction == Obstruction::Pit ||
                          r.obstruction == Obstruction::Unreachable ||
                          r.obstruction == Obstruction::Wall);
    check(blocked, "T6b: obstruction is Pit/Unreachable/Wall (blocked in all directions)");
}

// ── T7: zero-alloc per call ───────────────────────────────────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- T7: zero-alloc per local_nav call (D-2) ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Simple open corridor.
    for (int x = 0; x <= 10; ++x) set_walkable(m, kA+x, kA, kA);
    const float ax = kA+0.5f, ay = kA, az = kA+0.5f;
    const float gx = kA+10+0.5f, gy = kA, gz = kA+0.5f;

    g_allocs = 0; g_count = true;
    // Multiple calls — each must produce zero heap allocations.
    volatile bool r0 = local_nav(m, ax, ay, az, gx, gy, gz, s_arena).has_path;
    volatile bool r1 = local_nav(m, ax, ay, az, gx, gy, gz, s_arena).has_path;
    volatile bool r2 = local_nav(m, ax, ay, az, gx, gy, gz, s_arena).has_path;
    g_count = false;
    (void)r0; (void)r1; (void)r2;

    std::printf("  T7 allocations across 3 local_nav calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "T7: local_nav is zero-alloc (D-2) — measured, not assumed");
}

// ── T8: goal_dir and dist_to_goal are always set ─────────────────────────────────────────────
static void test_always_set_fields() {
    std::puts("--- T8: goal_dir + dist_to_goal always set ---");
    shm::LocalMapPayload m = make_empty_map(100, 64, 200);
    set_walkable(m, kA, kA, kA);

    const float ax = 100+kA+0.5f, ay = 64+kA, az = 200+kA+0.5f;
    const float gx = ax + 10.f, gy = ay + 5.f, gz = az;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T8 dir=(%.2f,%.2f) dist=%.1f goal_dy=%d\n",
                static_cast<double>(r.goal_dir_x), static_cast<double>(r.goal_dir_z),
                static_cast<double>(r.dist_to_goal), r.goal_dy);
    check(r.dist_to_goal > 0.f, "T8a: dist_to_goal is positive");
    check(r.goal_dir_x > 0.8f,  "T8b: goal_dir_x points east (goal is to the east)");
    check(r.goal_dy == 1,        "T8c: goal_dy == +1 (goal 5 blocks above)");
}

// ── T9: stair-cave → A* climbs UP and OUT (step-up chain) ─────────────────────────────────────
static void test_staircase_up() {
    std::puts("--- T9: stair-cave (climb up and out) ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // A rising staircase: each step is +1 x and +1 y, head room above each (left as air=0).
    for (int s = 0; s <= 4; ++s) set_walkable(m, kA + s, kA + s, kA);
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 4 + 0.5f, gy = kA + 4, gz = kA + 0.5f;   // top of the staircase

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T9 has_path=%d step=(%.1f,%.1f,%.1f)\n", r.has_path,
                static_cast<double>(r.step_x), static_cast<double>(r.step_y), static_cast<double>(r.step_z));
    check(r.has_path, "T9a: A* finds a path UP the staircase (step-up chain)");
    check(r.step_y > ay, "T9b: the first step climbs (step_y above the agent's foot level)");
    check(r.step_x > ax, "T9c: the first step also advances along the staircase");
}

// ── T10: 1-cell gap → jump-gap connects across it ─────────────────────────────────────────────
static void test_jump_gap() {
    std::puts("--- T10: jump-gap across a 1-cell void ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // A=(kA), gap at kA+1 (void: cell 0, no floor below), landing B=(kA+2). Goal = B.
    set_walkable(m, kA,   kA, kA);
    set_walkable(m, kA+2, kA, kA);
    // kA+1 left as 0 (UNKNOWN/air gap, no floor) → not walkable; head cells above all air.
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 2 + 0.5f, gy = kA, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T10 has_path=%d step_x=%.1f\n", r.has_path, static_cast<double>(r.step_x));
    check(r.has_path, "T10a: A* finds a path across the 1-cell gap (jump-gap edge)");
    // The only connection A→B is the jump (mid not walkable) → first hop lands on B at kA+2.
    check(r.step_x > static_cast<float>(kA + 1) + 0.4f, "T10b: the jump lands on B two cells away (kA+2)");
}

// ── T11: diagonal walk respects the corner-cut rule ───────────────────────────────────────────
static void test_diagonal_corner_cut() {
    std::puts("--- T11: diagonal corner-cut ---");
    // (a) OPEN corner: both orthogonals air → diagonal allowed → one-step diagonal to D.
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA,   kA, kA);          // agent
        set_walkable(m, kA+1, kA, kA);          // orthogonal (air-ish but walkable = passable)
        set_walkable(m, kA,   kA, kA+1);        // orthogonal
        set_walkable(m, kA+1, kA, kA+1);        // diagonal target D = goal
        const float ax = kA+0.5f, ay = kA, az = kA+0.5f;
        const float gx = kA+1+0.5f, gy = kA, gz = kA+1+0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  T11a OPEN corner: has_path=%d step=(%.1f,%.1f)\n", r.has_path,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_z));
        check(r.has_path, "T11a: open corner → path exists");
        const bool diag = r.step_x > static_cast<float>(kA)+0.9f && r.step_z > static_cast<float>(kA)+0.9f;
        check(diag, "T11a: open corner → first hop is the DIAGONAL (both x and z advance in one step)");
    }
    // (b) BLOCKED corner: one orthogonal SOLID → diagonal forbidden → must go around (cardinal first).
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA,   kA, kA);          // agent
        set_cat     (m, kA+1, kA, kA, bk::SOLID);  // BLOCKED orthogonal (a wall corner)
        set_walkable(m, kA,   kA, kA+1);        // open orthogonal
        set_walkable(m, kA+1, kA, kA+1);        // diagonal target D = goal
        const float ax = kA+0.5f, ay = kA, az = kA+0.5f;
        const float gx = kA+1+0.5f, gy = kA, gz = kA+1+0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  T11b BLOCKED corner: has_path=%d step=(%.1f,%.1f)\n", r.has_path,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_z));
        check(r.has_path, "T11b: blocked corner → still reaches D via the cardinal detour");
        // The diagonal is forbidden, so the first hop must be the cardinal +z cell (z advances, x does NOT).
        const bool cardinal_first = r.step_z > static_cast<float>(kA)+0.9f
                                 && r.step_x < static_cast<float>(kA)+0.9f;
        check(cardinal_first, "T11b: corner-cut blocks the diagonal → first hop is cardinal (z only, not x)");
    }
}

// ── T12: enclosed-dark → frontier climbs toward the brightest reachable cell ──────────────────
static void test_light_exit_frontier() {
    std::puts("--- T12: light-aware exit frontier ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Agent region (dark corridor along +z): (kA, kA, kA..kA+4). The far end (kA,kA,kA+4) is BRIGHT
    // (light 15) — the exit toward daylight. Everything else is light 0.
    for (int z = 0; z <= 4; ++z) set_walkable(m, kA, kA, kA + z);
    set_light(m, kA, kA, kA + 4, 15);
    // A separate, UNREACHABLE walkable cell NEARER the goal (+x) — this is what find_frontier picks as
    // the goal-ward frontier; it is isolated (neighbours all UNKNOWN), so the goal-ward A* fails.
    set_walkable(m, kA + 10, kA, kA);
    // Goal is far in +x, OUTSIDE the localmap → frontier-explore mode.
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = static_cast<float>(kA + 1000) + 0.5f, gy = kA, gz = kA + 0.5f;

    const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  T12 has_path=%d step=(%.1f,%.1f,%.1f) obstruction=%d\n", r.has_path,
                static_cast<double>(r.step_x), static_cast<double>(r.step_y), static_cast<double>(r.step_z),
                static_cast<int>(r.obstruction));
    check(r.has_path, "T12a: enclosed + goal outside → still produces a path (toward the light exit)");
    // The bright exit is at +z; the goal is at +x. A light-blind frontier would press +x into the wall;
    // the light-aware frontier heads +z toward the brightest reachable cell.
    check(r.step_z > az, "T12b: the chosen frontier climbs toward the highest light[] (+z), not the goal (+x)");
}

// ── T13: dig through a perceived stone wall ───────────────────────────────────────────────────
// FR-MININGNAV A: with a pickaxe (tier 1) the A* adds dig edges. A 1-block stone wall between
// agent and goal — no walkable detour — is traversable as a dig step.
static void test_dig_through_stone_wall() {
    std::puts("--- T13: dig through a perceived stone wall ---");
    local_nav_set_pick_tier(1);
    {
        // Layout: agent (kA, kA, kA) → stone wall at (kA+1) → walkable goal (kA+2).
        // No lateral walkable detour → A* MUST use the dig edge.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);               // agent
        set_cat(m, kA + 1, kA, kA, bk::STONE);    // perceived stone (breakable, raw != 0)
        set_walkable(m, kA + 2, kA, kA);           // destination beyond the wall
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 2 + 0.5f, gy = kA,  gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  T13 has_path=%d dig_step=%d step=(%.1f,%.1f,%.1f)\n",
                    r.has_path, r.dig_step,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                    static_cast<double>(r.step_z));
        check(r.has_path,  "T13a: A* finds a path through a perceived STONE wall (dig edge)");
        check(r.dig_step,  "T13b: first step is a dig (stone cell is solid)");
        // step_* should be the stone cell's world centre (origin=0, local kA+1, z=kA)
        const float exp_x = static_cast<float>(kA + 1) + 0.5f;
        const float exp_z = static_cast<float>(kA)     + 0.5f;
        check(std::fabs(r.step_x - exp_x) < 0.01f, "T13c: step_x == stone cell centre");
        check(std::fabs(r.step_z - exp_z) < 0.01f, "T13d: step_z == stone cell centre (same z)");
    }
    local_nav_set_pick_tier(0);   // reset so later tests are unaffected
}

// ── T14: UNKNOWN wall → no DIG path (honesty: byte 0 = not perceived = never a dig node) ─────
// AMENDED for obstacle course 4 (jump-gap-2): a 2-cell gap with a WALKABLE 3-away landing is
// now legitimately jumpable (sprint flight — same accepted byte-0-mid risk as the original
// 1-gap jump, since known-air and unseen share byte 0). The D-13 pin this test protects is the
// DIG half: UNKNOWN is never a dig node. Re-pinned with a 3-cell gap (beyond every jump shape,
// landing 4 away) — no walk, no jump, no dig → no path.
static void test_no_dig_unknown_wall() {
    std::puts("--- T14: UNKNOWN 4-block gap → no dig path (honesty; ≤3-gap is now jumpable) ---");
    local_nav_set_pick_tier(1);
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        // (kA+1..kA+4, kA, kA) intentionally NOT set → UNKNOWN (raw=0): a 4-cell section is the
        // PERMANENT boundary — beyond the vanilla max sprint jump (jump-gap-3, landing 4 out),
        // so no jump shape can ever cross it, and byte 0 provides no dig edge (D-13).
        set_walkable(m, kA + 5, kA, kA);
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 5 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  T14 has_path=%d obstruction=%d\n", r.has_path, static_cast<int>(r.obstruction));
        check(!r.has_path, "T14: 4-block UNKNOWN gap → no walk/jump/dig edge → no path (D-13 honesty)");

        // The AMENDMENT itself, pinned: the SAME shape one cell narrower (2-gap, landing 3 away)
        // now routes via the sprint jump — the exact capability obstacle course 4 demanded.
        shm::LocalMapPayload m2 = make_empty_map(0, 0, 0);
        set_walkable(m2, kA, kA, kA);
        set_walkable(m2, kA + 3, kA, kA);
        const NavResult r2 = local_nav(m2, ax, ay, az, kA + 3 + 0.5f, gy, gz, s_arena);
        check(r2.has_path, "T14b: 2-block gap + walkable landing → jump-gap-2 routes it");
    }
    local_nav_set_pick_tier(0);
}

// ── T15: LAVA on the only line → ∞ (never dig into lava) ────────────────────────────────────
static void test_no_dig_lava_line() {
    std::puts("--- T15: LAVA on only route → no path (∞) ---");
    local_nav_set_pick_tier(1);
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        m.cell[cell_of(kA + 1, kA, kA)] = bk::LAVA;   // LAVA: not traversable (raw != 0 but ∞)
        set_walkable(m, kA + 2, kA, kA);
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 2 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  T15 has_path=%d obstruction=%d\n", r.has_path, static_cast<int>(r.obstruction));
        check(!r.has_path, "T15: LAVA on only line → no dig edge → no path (∞ safety)");
    }
    local_nav_set_pick_tier(0);
}

// ── T16: walkable detour exists → walk preferred over dig (cost ordering) ────────────────────
static void test_walk_preferred_over_dig() {
    std::puts("--- T16: walkable detour → walk, not dig ---");
    local_nav_set_pick_tier(1);
    {
        // Agent (kA, kA, kA) → STONE wall at (kA+1, kA, kA) → goal (kA+2, kA, kA).
        // Walkable detour: go +z, then +x twice, then -z (cost 4 × kCostWalk = 4.0).
        // Dig path: mine stone then step (cost kDigStone*1.0 + kCostWalk = 7.0).
        // A* must choose the cheaper walkable detour.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA,     kA, kA);      // agent
        set_cat(m,    kA + 1,   kA, kA, bk::STONE);   // stone wall
        set_walkable(m, kA + 2, kA, kA);      // goal (reachable only via detour or dig)
        // Walkable detour (around the stone, via +z corridor)
        set_walkable(m, kA,     kA, kA + 1);
        set_walkable(m, kA + 1, kA, kA + 1);
        set_walkable(m, kA + 2, kA, kA + 1);
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 2 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  T16 has_path=%d dig_step=%d step=(%.1f,%.1f,%.1f)\n",
                    r.has_path, r.dig_step,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                    static_cast<double>(r.step_z));
        check(r.has_path,   "T16a: A* finds a path (via the cheaper walkable detour)");
        check(!r.dig_step,  "T16b: A* prefers walking (cost 4.0) over digging (cost 7.0)");
        // First step should head +z (into the detour), not +x into stone
        check(r.step_z > az, "T16c: first step heads +z (toward the detour), not into stone");
    }
    local_nav_set_pick_tier(0);
}

// ── T17: follow_step emits dig command correctly ─────────────────────────────────────────────
static void test_follow_step_dig() {
    std::puts("--- T17: follow_step emits dig command for dig_step ---");
    local_nav_set_pick_tier(1);
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        set_cat(m, kA + 1, kA, kA, bk::STONE);
        set_walkable(m, kA + 2, kA, kA);
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 2 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        shm::RawCommand cmd{};
        follow_step(r, cmd);
        std::printf("  T17 dig_step=%d attack=%u has_move=%u hold_slot=0x%02X\n",
                    r.dig_step, cmd.attack, cmd.has_move, cmd.hold_slot);
        check(r.dig_step,                   "T17a: NavResult.dig_step == true");
        check(cmd.attack   == 1u,            "T17b: follow_step sets attack=1 for dig step");
        check(cmd.has_move == 0u,            "T17c: follow_step sets has_move=0 (mine in place)");
        check(cmd.hold_slot == 0x40u,        "T17d: follow_step sets hold_slot=0x40 (pickaxe signal)");
        check(cmd.walk     == 0u,            "T17e: walk=0 (agent stays still while mining)");
    }
    local_nav_set_pick_tier(0);
}

// ── T18: zero-alloc with dig edges enabled ────────────────────────────────────────────────────
static void test_zero_alloc_dig() {
    std::puts("--- T18: zero-alloc with dig edges ---");
    local_nav_set_pick_tier(1);
    // Build 3 different dig-scenario maps before arming the counter.
    shm::LocalMapPayload m_dig = make_empty_map(0, 0, 0);
    set_walkable(m_dig, kA, kA, kA);
    set_cat(m_dig, kA + 1, kA, kA, bk::STONE);
    set_walkable(m_dig, kA + 2, kA, kA);

    shm::LocalMapPayload m_unk = make_empty_map(0, 0, 0);
    set_walkable(m_unk, kA, kA, kA);
    set_walkable(m_unk, kA + 2, kA, kA);   // UNKNOWN gap between — no dig path

    shm::LocalMapPayload m_walk = make_empty_map(0, 0, 0);
    set_walkable(m_walk, kA, kA, kA);
    set_cat(m_walk, kA + 1, kA, kA, bk::STONE);
    set_walkable(m_walk, kA, kA, kA + 1); set_walkable(m_walk, kA + 1, kA, kA + 1);
    set_walkable(m_walk, kA + 2, kA, kA + 1); set_walkable(m_walk, kA + 2, kA, kA);

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 2 + 0.5f, gy = kA, gz = kA + 0.5f;

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += local_nav(m_dig,  ax, ay, az, gx, gy, gz, s_arena).has_path;
    sink += local_nav(m_unk,  ax, ay, az, gx, gy, gz, s_arena).has_path;
    sink += local_nav(m_walk, ax, ay, az, gx, gy, gz, s_arena).has_path;
    g_count = false;
    (void)sink;
    std::printf("  T18 allocations across 3 local_nav (dig tier=1) calls = %zu\n", g_allocs);
    check(g_allocs == 0, "T18: zero heap allocations with dig edges enabled (D-2)");
    local_nav_set_pick_tier(0);
}

// ── ASCEND-MINING §2 (asc-1..asc-5): the dig-step-up edge ─────────────────────────────────────
// The dig-aware A* can now climb by mining a forward+up 2-tall column and stepping onto a solid
// block (mirror of the dig-DOWN / safe-drop). Honesty: UNKNOWN (byte 0) and LAVA are never cleared.

// ── asc-1: perceived STONE column above-forward + goal ABOVE → dig-step-up first step ──────────
static void test_ascend_dig_step_up() {
    std::puts("--- asc-1: dig-step-up over a perceived stone column ---");
    local_nav_set_pick_tier(1);
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);                  // agent stands here
        set_cat(m, kA + 1, kA,     kA, bk::STONE);    // SOLID floor to stand on after rising
        set_cat(m, kA + 1, kA + 1, kA, bk::STONE);    // the 2-tall column to mine (feet)
        set_cat(m, kA + 1, kA + 2, kA, bk::STONE);    // … and (head)
        // (kA, kA+2, kA) left UNKNOWN → passable: head room above the agent to jump.
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        // Goal is the stand cell one UP + one forward (above the agent).
        const float gx = kA + 1 + 0.5f, gy = kA + 1, gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  asc-1 has_path=%d dig_step=%d step=(%.1f,%.1f,%.1f) goal_dy=%d\n",
                    r.has_path, r.dig_step,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                    static_cast<double>(r.step_z), r.goal_dy);
        check(r.has_path,        "asc-1a: A* finds an upward path (dig-step-up edge)");
        check(r.dig_step,        "asc-1b: first step is a dig (the column cell is solid)");
        check(r.step_y > ay,     "asc-1c: the dig-step rises above the agent (step_y > foot level)");
        check(r.step_x > ax,     "asc-1d: the dig-step advances forward (+x), onto the step");
        const float exp_x = static_cast<float>(kA + 1) + 0.5f;
        check(std::fabs(r.step_x - exp_x) < 0.01f, "asc-1e: step_x == the up-forward column cell centre");
    }
    local_nav_set_pick_tier(0);
}

// ── asc-2: UNKNOWN column above (byte 0) → NO upward path (honesty) ────────────────────────────
static void test_ascend_unknown_no_path() {
    std::puts("--- asc-2: UNKNOWN column above → no dig-up (honesty) ---");
    local_nav_set_pick_tier(1);
    {
        // Identical to asc-1 EXCEPT the up-column is UNKNOWN instead of STONE: the agent cannot
        // clear what it has not perceived, so there is no upward dig path.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        set_cat(m, kA + 1, kA, kA, bk::STONE);        // solid floor, same as asc-1
        // (kA+1, kA+1, kA) and (kA+1, kA+2, kA) left UNKNOWN (byte 0) — not perceived.
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 0.5f, gy = kA + 6, gz = kA + 0.5f;   // goal straight UP, inside the map
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  asc-2 has_path=%d step_y=%.1f\n", r.has_path, static_cast<double>(r.step_y));
        check(!r.has_path, "asc-2: UNKNOWN column above → no dig-step-up node → no upward path (D-13)");
    }
    local_nav_set_pick_tier(0);
}

// ── asc-3: LAVA in the up-column → never cleared (∞) ──────────────────────────────────────────
static void test_ascend_lava_no_path() {
    std::puts("--- asc-3: LAVA in the up-column → no dig-up (∞) ---");
    local_nav_set_pick_tier(1);
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        set_cat(m, kA + 1, kA,     kA, bk::STONE);    // solid floor
        set_cat(m, kA + 1, kA + 1, kA, bk::STONE);    // feet column (mine-able)
        m.cell[cell_of(kA + 1, kA + 2, kA)] = bk::LAVA;  // HEAD cell is LAVA → never clear it
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 1 + 0.5f, gy = kA + 2, gz = kA + 0.5f;  // goal up toward the lava
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  asc-3 has_path=%d obstruction=%d\n", r.has_path, static_cast<int>(r.obstruction));
        check(!r.has_path, "asc-3: LAVA in the up-column → no dig-step-up → no path (∞ safety)");
    }
    local_nav_set_pick_tier(0);
}

// ── asc-4: a walkable ramp UP exists → A* WALKS it (no dig) — cost ordering ────────────────────
static void test_ascend_walk_ramp_preferred() {
    std::puts("--- asc-4: walkable ramp up → walk, not dig ---");
    local_nav_set_pick_tier(1);
    {
        // A real (walkable) rising staircase: each step is +1x +1y, air stand cells. A walkable
        // step-up (cost 2.0) is cheaper than any dig-step-up (>= 2.0 + dig), so A* must WALK.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        for (int s = 0; s <= 3; ++s) set_walkable(m, kA + s, kA + s, kA);
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 3 + 0.5f, gy = kA + 3, gz = kA + 0.5f;
        const NavResult r = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  asc-4 has_path=%d dig_step=%d step=(%.1f,%.1f,%.1f)\n",
                    r.has_path, r.dig_step,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                    static_cast<double>(r.step_z));
        check(r.has_path,    "asc-4a: A* climbs the walkable ramp");
        check(!r.dig_step,   "asc-4b: A* WALKS the ramp (step-up cost 2.0 < any dig-step-up)");
        check(r.step_y > ay, "asc-4c: the first step still rises (walkable step-up)");
    }
    local_nav_set_pick_tier(0);
}

// ── asc-5: zero-alloc with the dig-step-up edge active (D-2) ───────────────────────────────────
static void test_ascend_zero_alloc() {
    std::puts("--- asc-5: zero-alloc with dig-step-up edges ---");
    local_nav_set_pick_tier(1);
    shm::LocalMapPayload m_up = make_empty_map(0, 0, 0);   // asc-1 geometry
    set_walkable(m_up, kA, kA, kA);
    set_cat(m_up, kA + 1, kA,     kA, bk::STONE);
    set_cat(m_up, kA + 1, kA + 1, kA, bk::STONE);
    set_cat(m_up, kA + 1, kA + 2, kA, bk::STONE);
    shm::LocalMapPayload m_ramp = make_empty_map(0, 0, 0); // asc-4 geometry
    for (int s = 0; s <= 3; ++s) set_walkable(m_ramp, kA + s, kA + s, kA);

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 1 + 0.5f, gy = kA + 1, gz = kA + 0.5f;

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += local_nav(m_up,   ax, ay, az, gx, gy, gz, s_arena).has_path;
    sink += local_nav(m_ramp, ax, ay, az, kA + 3 + 0.5f, kA + 3, gz, s_arena).has_path;
    sink += local_nav(m_up,   ax, ay, az, gx, gy, gz, s_arena).has_path;
    g_count = false;
    (void)sink;
    std::printf("  asc-5 allocations across 3 local_nav (dig-step-up) calls = %zu\n", g_allocs);
    check(g_allocs == 0, "asc-5: zero heap allocations with the dig-step-up edge (D-2)");
    local_nav_set_pick_tier(0);
}

// ── esc-1: closed pocket + perceived STONE wall on the bright side + open beyond → dig ─────────
// (UB-A): the agent is enclosed by UNKNOWN on 5 sides; one side is a perceived breakable STONE
// wall (raw!=0); beyond the wall is a walkable cell with high light[].  With tier=1, build_graph
// adds a dig node for the stone and an exit edge to the bright cell.  BFS reaches the bright cell;
// its escape_score beats the agent's.  A* routes through the dig node → dig_step=true toward the wall.
static void test_escape_digs_to_open() {
    std::puts("--- esc-1: closed pocket + bright open beyond stone wall → dig toward it ---");
    local_nav_set_pick_tier(1);
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);                     // agent (dark, enclosed)
        set_cat(m, kA + 1, kA, kA, bk::STONE);           // perceived stone wall
        set_walkable(m, kA + 2, kA, kA);                 // bright open cell beyond the wall
        set_light(m, kA + 2, kA, kA, 15u);               // daylight beyond the wall
        // All other cells are UNKNOWN (byte 0) — agent is enclosed everywhere else.

        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const NavResult r = local_nav_escape(m, ax, ay, az, s_arena);
        std::printf("  esc-1 has_path=%d dig_step=%d step=(%.1f,%.1f,%.1f)\n",
                    r.has_path, r.dig_step,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                    static_cast<double>(r.step_z));
        check(r.has_path,   "esc-1a: has_path (escape found even through a wall)");
        check(r.dig_step,   "esc-1b: dig_step=true (commits to mine the stone wall toward openness)");
        check(r.step_x > ax, "esc-1c: first step aims in +x (toward the bright side, through the wall)");
    }
    local_nav_set_pick_tier(0);
}

// ── esc-2: open perceived tunnel leads out → walks it (no digging) ─────────────────────────────
static void test_escape_walks_open_tunnel() {
    std::puts("--- esc-2: open tunnel out → walks (no dig) ---");
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        // A short walkable corridor (+x): agent at kA, bright end at kA+4.
        for (int x = 0; x <= 4; ++x) set_walkable(m, kA + x, kA, kA);
        set_light(m, kA + 4, kA, kA, 14u);   // bright exit at the far end

        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const NavResult r = local_nav_escape(m, ax, ay, az, s_arena);
        std::printf("  esc-2 has_path=%d dig_step=%d step_x=%.1f\n",
                    r.has_path, r.dig_step, static_cast<double>(r.step_x));
        check(r.has_path,   "esc-2a: has_path (open tunnel is reachable)");
        check(!r.dig_step,  "esc-2b: dig_step=false (walks the open tunnel — no needless digging)");
    }
}

// ── esc-3: all neighbours UNKNOWN → has_path=false (honest; nothing to commit to → sweep) ──────
static void test_escape_unknown_pocket() {
    std::puts("--- esc-3: all neighbours UNKNOWN → no path ---");
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);   // only agent cell perceived; everything else byte 0

        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const NavResult r = local_nav_escape(m, ax, ay, az, s_arena);
        std::printf("  esc-3 has_path=%d obstruction=%d\n",
                    r.has_path, static_cast<int>(r.obstruction));
        check(!r.has_path, "esc-3: all UNKNOWN neighbours → has_path=false (D-13: never commit to UNKNOWN)");
    }
}

// ── esc-4: LAVA on the only non-UNKNOWN side → never targeted → no path ──────────────────────────
static void test_escape_lava_not_targeted() {
    std::puts("--- esc-4: LAVA on only non-UNKNOWN side → never cleared → no path ---");
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        m.cell[cell_of(kA + 1, kA, kA)] = bk::LAVA;   // LAVA: perceived but ∞ — never mine it
        set_light(m, kA + 1, kA, kA, 15u);             // LAVA is bright (tempting but off-limits)
        // All other neighbours are UNKNOWN (byte 0).

        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const NavResult r = local_nav_escape(m, ax, ay, az, s_arena);
        std::printf("  esc-4 has_path=%d obstruction=%d step_x=%.1f\n",
                    r.has_path, static_cast<int>(r.obstruction), static_cast<double>(r.step_x));
        check(!r.has_path, "esc-4: LAVA on only open side → never targeted → has_path=false (D-13 honesty)");
    }
}

// ── esc-5: two escape corridors — picks the higher-light one (toward daylight) ──────────────────
static void test_escape_picks_brighter() {
    std::puts("--- esc-5: two corridors — picks the brighter (higher light[]) one ---");
    {
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        // Agent at (kA, kA, kA).
        // Corridor A (dim, along +z): walkable kA..kA+3 at z-axis; far end light=5.
        for (int z = 0; z <= 3; ++z) set_walkable(m, kA, kA, kA + z);
        set_light(m, kA, kA, kA + 3, 5u);
        // Corridor B (bright, along +x): walkable kA..kA+3 at x-axis; far end light=15.
        for (int x = 1; x <= 3; ++x) set_walkable(m, kA + x, kA, kA);
        set_light(m, kA + 3, kA, kA, 15u);
        // All other cells UNKNOWN; agent connects to both corridors.

        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const NavResult r = local_nav_escape(m, ax, ay, az, s_arena);
        std::printf("  esc-5 has_path=%d step_x=%.1f step_z=%.1f\n",
                    r.has_path, static_cast<double>(r.step_x), static_cast<double>(r.step_z));
        check(r.has_path,   "esc-5a: has_path (at least one corridor reachable)");
        // The brighter corridor B is in +x; its endpoint scores 2×15=30 vs A's 2×5=10.
        // The first step must head in +x (toward B), not +z (toward A).
        check(r.step_x > ax && r.step_z <= az + 0.01f,
              "esc-5b: first step heads toward the BRIGHTER corridor (+x, light=15), not the dim one (+z, light=5)");
    }
}

// ── esc-6: zero-alloc across multiple local_nav_escape calls (D-2) ─────────────────────────────
static void test_escape_zero_alloc() {
    std::puts("--- esc-6: zero-alloc for local_nav_escape calls (D-2) ---");
    local_nav_set_pick_tier(1);   // exercise the dig-edge path too

    // Build maps before arming the counter.
    // Scenario a: open tunnel (walk path).
    shm::LocalMapPayload ma = make_empty_map(0, 0, 0);
    for (int x = 0; x <= 5; ++x) set_walkable(ma, kA + x, kA, kA);
    set_light(ma, kA + 5, kA, kA, 12u);

    // Scenario b: closed pocket + stone wall (dig path via A*).
    shm::LocalMapPayload mb = make_empty_map(0, 0, 0);
    set_walkable(mb, kA, kA, kA);
    set_cat(mb, kA + 1, kA, kA, bk::STONE);
    set_walkable(mb, kA + 2, kA, kA);
    set_light(mb, kA + 2, kA, kA, 15u);

    // Scenario c: all UNKNOWN (no-path case).
    shm::LocalMapPayload mc = make_empty_map(0, 0, 0);
    set_walkable(mc, kA, kA, kA);

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += local_nav_escape(ma, ax, ay, az, s_arena).has_path;
    sink += local_nav_escape(mb, ax, ay, az, s_arena).has_path;
    sink += local_nav_escape(mc, ax, ay, az, s_arena).has_path;
    g_count = false;
    (void)sink;

    std::printf("  esc-6 allocations across 3 local_nav_escape calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "esc-6: local_nav_escape is zero-alloc (D-2) — measured, not assumed");
    local_nav_set_pick_tier(0);
}

// ── NAV-A (mp-1..mp-6): local_nav_micro — reach-bounded, goal-directed local step ──────────────
// Tests the goal-directed, reach-bounded micro-step producer. No full path required: the function
// takes the best local executable step toward the goal, handling partial perception naturally.

// ── mp-1: stone directly below, goal below → DIG adjacent floor cell (staircase descent) ───────
static void test_micro_dig_adjacent() {
    std::puts("--- mp-1: stone floor below + goal below → DIG the adjacent floor cell ---");
    local_nav_set_pick_tier(1);
    {
        // Layout: agent on a walkable platform, stone directly below, goal further below.
        // There is no walkable path down (stone blocks all descent). With tier=1, the greedy
        // correctly picks DIG (0,-1,0) = the adjacent stone floor — the staircase-descend primitive.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);                    // agent stands here
        set_cat(m, kA, kA - 1, kA, bk::STONE);          // stone floor directly below
        // Goal far below (no walkable path exists)
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 0.5f, gy = kA - 5, gz = kA + 0.5f;
        const NavResult r = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  mp-1 has_path=%d dig_step=%d step=(%.1f,%.1f,%.1f)\n",
                    r.has_path, r.dig_step,
                    static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                    static_cast<double>(r.step_z));
        check(r.has_path,                "mp-1a: has_path (the adjacent stone is a valid dig step)");
        check(r.dig_step,                "mp-1b: dig_step=true (stone below is adjacent and breakable)");
        // step_y must be BELOW the agent (mining the floor, not above)
        const float exp_step_y = static_cast<float>(kA - 1);  // world y of the stone cell
        check(std::fabs(r.step_y - exp_step_y) < 0.01f,
                                         "mp-1c: step_y == adjacent floor cell (below agent)");
        check(std::fabs(r.step_x - (kA + 0.5f)) < 0.01f && std::fabs(r.step_z - (kA + 0.5f)) < 0.01f,
                                         "mp-1d: step_x/z at same XZ as agent (straight-down dig)");
    }
    local_nav_set_pick_tier(0);
}

// ── mp-2: after stone is cleared (walkable), next call returns WALK into it (advance) ───────────
static void test_micro_walk_cleared() {
    std::puts("--- mp-2: cleared cell below (now walkable) → WALK into it (advance) ---");
    local_nav_set_pick_tier(0);   // tier 0: no dig; walk only
    {
        // The previously-dug stone is now air/walkable. Goal is still below. The agent should
        // WALK into the cleared cell — this is the "step into the cleared space" part of dig-and-step.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);                    // agent stands here
        set_walkable(m, kA, kA - 1, kA);               // cleared cell below (previously mined)
        // Goal far below (no further path; greedy picks the walkable cell below)
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 0.5f, gy = kA - 5, gz = kA + 0.5f;
        const NavResult r = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  mp-2 has_path=%d dig_step=%d step_y=%.1f\n",
                    r.has_path, r.dig_step, static_cast<double>(r.step_y));
        check(r.has_path,                "mp-2a: has_path (cleared walkable cell is reachable)");
        check(!r.dig_step,               "mp-2b: dig_step=false (WALK into cleared space, not dig)");
        const float exp_step_y = static_cast<float>(kA - 1);
        check(std::fabs(r.step_y - exp_step_y) < 0.01f,
                                         "mp-2c: step_y == cleared cell (advancing down one block)");
    }
}

// ── mp-3: breakable stone is 3 cells away behind walkable air → WALK to close gap, never far dig ─
static void test_micro_no_far_dig() {
    std::puts("--- mp-3: stone 3 cells away behind air → WALK toward it, no far dig ---");
    local_nav_set_pick_tier(1);
    {
        // Layout: agent ... air ... air ... STONE ... (goal beyond).
        // The stone is NOT adjacent to the agent. The A* path goes through the air cells first;
        // path[1] is a walkable cell → WALK. dig_step must be false (reach-bounded: never far dig).
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);           // agent
        set_walkable(m, kA + 1, kA, kA);       // air cell 1
        set_walkable(m, kA + 2, kA, kA);       // air cell 2
        set_cat(m, kA + 3, kA, kA, bk::STONE); // stone (breakable, but 3 blocks away)
        // Goal is past the stone
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 4 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  mp-3 has_path=%d dig_step=%d step_x=%.1f\n",
                    r.has_path, r.dig_step, static_cast<double>(r.step_x));
        check(r.has_path,                "mp-3a: has_path (walks toward the stone to close gap)");
        check(!r.dig_step,               "mp-3b: dig_step=false (stone is NOT adjacent → WALK, never far dig)");
        // First step must advance toward the goal (+x), not the stone itself (which is not adjacent)
        check(r.step_x > ax,             "mp-3c: step_x advances +x (toward the goal direction)");
        check(r.step_x < static_cast<float>(kA + 3) + 0.5f,
                                         "mp-3d: step_x < stone position (walking through air first)");
    }
    local_nav_set_pick_tier(0);
}

// ── mp-4: goal-ward UNKNOWN neighbours → not targeted; if no alternative, has_path=false ────────
static void test_micro_unknown_not_targeted() {
    std::puts("--- mp-4: UNKNOWN goal-ward neighbours → not targeted (D-13), has_path=false ---");
    local_nav_set_pick_tier(1);
    {
        // All goal-ward neighbours are UNKNOWN (byte 0). The agent cannot perceive what is there
        // and must not target UNKNOWN cells (D-13 honesty). → has_path=false.
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);   // only the agent cell is perceived; everything else byte 0
        // Goal far in +x; +x neighbour is UNKNOWN (all cells left at byte 0)
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 5 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  mp-4 has_path=%d obstruction=%d\n",
                    r.has_path, static_cast<int>(r.obstruction));
        check(!r.has_path,               "mp-4a: has_path=false (no executable goal-ward step — all UNKNOWN)");
        // The agent must not have dug or walked anywhere
        check(r.obstruction == Obstruction::Unreachable,
                                         "mp-4b: obstruction==Unreachable (supervisor should reveal-sweep)");
    }
    local_nav_set_pick_tier(0);
}

// ── mp-5: LAVA in goal direction → never targeted or cleared (D-13) ──────────────────────────────
static void test_micro_lava_not_targeted() {
    std::puts("--- mp-5: LAVA in goal direction → never targeted/cleared (D-13) ---");
    local_nav_set_pick_tier(1);
    {
        // LAVA is right in front of the agent (goal direction). It MUST NOT be targeted.
        // All other neighbours are UNKNOWN → has_path=false (honesty: lava + unknown = no step).
        shm::LocalMapPayload m = make_empty_map(0, 0, 0);
        set_walkable(m, kA, kA, kA);
        m.cell[cell_of(kA + 1, kA, kA)] = bk::LAVA;   // LAVA directly in goal direction
        // All other neighbours: UNKNOWN (byte 0)
        const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
        const float gx = kA + 5 + 0.5f, gy = kA, gz = kA + 0.5f;
        const NavResult r = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
        std::printf("  mp-5 has_path=%d step_x=%.1f\n",
                    r.has_path, static_cast<double>(r.step_x));
        check(!r.has_path,               "mp-5a: has_path=false (LAVA not targeted — D-13 honesty)");
        // Confirm the step is not aimed at the LAVA cell
        const bool aimed_at_lava = r.has_path && std::fabs(r.step_x - (kA + 1 + 0.5f)) < 0.1f;
        check(!aimed_at_lava,            "mp-5b: step not aimed at LAVA cell (never clear LAVA)");
    }
    local_nav_set_pick_tier(0);
}

// ── mp-6: zero-alloc across multiple calls; T1-T18 + asc-* + esc-* still green (regression) ─────
static void test_micro_zero_alloc() {
    std::puts("--- mp-6: zero-alloc across local_nav_micro calls (D-2) ---");
    local_nav_set_pick_tier(1);

    // Build fixtures before arming the counter.
    // Scenario a: stone below → dig (mp-1 geometry)
    shm::LocalMapPayload ma = make_empty_map(0, 0, 0);
    set_walkable(ma, kA, kA, kA);
    set_cat(ma, kA, kA - 1, kA, bk::STONE);

    // Scenario b: cleared cell below → walk (mp-2 geometry)
    shm::LocalMapPayload mb = make_empty_map(0, 0, 0);
    set_walkable(mb, kA, kA, kA);
    set_walkable(mb, kA, kA - 1, kA);

    // Scenario c: walkable corridor → walk forward (mp-3 geometry)
    shm::LocalMapPayload mc = make_empty_map(0, 0, 0);
    set_walkable(mc, kA, kA, kA);
    set_walkable(mc, kA + 1, kA, kA);
    set_walkable(mc, kA + 2, kA, kA);
    set_cat(mc, kA + 3, kA, kA, bk::STONE);

    // Scenario d: all UNKNOWN → no path
    shm::LocalMapPayload md = make_empty_map(0, 0, 0);
    set_walkable(md, kA, kA, kA);

    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float ga_x = ax, ga_y = kA - 5, ga_z = az;
    const float gc_x = kA + 4 + 0.5f, gc_y = kA, gc_z = az;
    const float gd_x = kA + 5 + 0.5f, gd_y = kA, gd_z = az;

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += local_nav_micro(ma, ax, ay, az, ga_x, ga_y, ga_z, s_arena).has_path;
    sink += local_nav_micro(mb, ax, ay, az, ga_x, ga_y, ga_z, s_arena).has_path;
    sink += local_nav_micro(mc, ax, ay, az, gc_x, gc_y, gc_z, s_arena).has_path;
    sink += local_nav_micro(md, ax, ay, az, gd_x, gd_y, gd_z, s_arena).has_path;
    g_count = false;
    (void)sink;

    std::printf("  mp-6 allocations across 4 local_nav_micro calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "mp-6: local_nav_micro is zero-alloc (D-2) — measured, not assumed");
    local_nav_set_pick_tier(0);
}

// ── TOUCH-NAV: learned-blocked cells (tn-1..tn-5) ───────────────────────────────────────────────
// The perception can mark a cell walkable that the PHYSICS refuses (dripstone / solid head). A
// commanded walk-in-place toward it → local_nav_mark_blocked → the nav must stop routing a walk INTO
// that world cell (re-route or dig out). World-keyed + TTL-decayed. Origin 0 in these maps → world==local.

// ── tn-1: a learned-block on the straight-east phantom → A* RE-ROUTES via the z+1 detour ─────────
static void test_touch_reroute() {
    std::puts("--- tn-1: learned-block on the phantom-walkable step → A* re-routes (no walk-in-place) ---");
    local_nav_clear_blocked();
    local_nav_set_pick_tier(0);
    local_nav_touch_tick(1000u);
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    // Straight east corridor + a parallel z+1 detour lane that rejoins at the goal.
    for (int x = 0; x <= 3; ++x) { set_walkable(m, kA + x, kA, kA); set_walkable(m, kA + x, kA, kA + 1); }
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 3 + 0.5f, gy = kA, gz = kA + 0.5f;   // goal straight east

    const NavResult base = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  tn-1 baseline step=(%.1f,%.1f) dig=%d\n",
                static_cast<double>(base.step_x), static_cast<double>(base.step_z), base.dig_step);
    check(base.has_path && !base.dig_step && base.step_x > ax
              && std::fabs(base.step_z - az) < 0.4f,
          "tn-1a: baseline walks STRAIGHT east into the phantom (step_x advances, step_z level)");

    // A commanded walk toward (kA+1,kA,kA) kept failing → learn it blocked.
    local_nav_mark_blocked(kA + 1, kA, kA, kA, kA, kA, 1000u);
    check(local_nav_is_blocked(kA + 1, kA, kA) && local_nav_blocked_count() == 1u,
          "tn-1b: the cell is now a live learned-block");
    const NavResult blk = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  tn-1 blocked step=(%.1f,%.1f) dig=%d has_path=%d\n",
                static_cast<double>(blk.step_x), static_cast<double>(blk.step_z),
                blk.dig_step, blk.has_path);
    check(blk.has_path, "tn-1c: still has_path (the z+1 detour is found)");
    check(blk.step_z > az + 0.4f,
          "tn-1d: the step DEVIATES onto the detour (step_z advances) — the walk-in-place is killed");
    check(!(std::fabs(blk.step_x - (kA + 1 + 0.5f)) < 0.01f
            && std::fabs(blk.step_z - az) < 0.01f && !blk.dig_step),
          "tn-1e: the emitted step is NOT the straight walk into the blocked cell");
    local_nav_clear_blocked();
}

// ── tn-2: a learned-block forces a DIG-OUT when digging is the closer route ──────────────────────
static void test_touch_forces_dig_out() {
    std::puts("--- tn-2: learned-block on the phantom → greedy DIGS the real (east-down) rock ---");
    local_nav_clear_blocked();
    local_nav_set_pick_tier(1);
    local_nav_touch_tick(2000u);
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    set_walkable(m, kA, kA, kA);            // agent
    set_walkable(m, kA + 1, kA, kA);       // phantom walkable (physics refuses it)
    set_cat(m, kA + 1, kA - 1, kA, bk::STONE);  // real breakable rock, east-down (the honest way out)
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 4 + 0.5f, gy = kA, gz = kA + 0.5f;   // goal level-east

    const NavResult base = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  tn-2 baseline step=(%.1f,%.1f,%.1f) dig=%d\n", static_cast<double>(base.step_x),
                static_cast<double>(base.step_y), static_cast<double>(base.step_z), base.dig_step);
    check(base.has_path && !base.dig_step && base.step_x > ax
              && std::fabs(base.step_y - static_cast<float>(kA)) < 0.01f,
          "tn-2a: baseline WALKS level-east into the phantom (no dig — the walk looks free)");

    local_nav_mark_blocked(kA + 1, kA, kA, kA, kA, kA, 2000u);
    const NavResult blk = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  tn-2 blocked step=(%.1f,%.1f,%.1f) dig=%d has_path=%d\n",
                static_cast<double>(blk.step_x), static_cast<double>(blk.step_y),
                static_cast<double>(blk.step_z), blk.dig_step, blk.has_path);
    check(blk.has_path && blk.dig_step, "tn-2b: DIG step emitted (mine the real rock, not the phantom)");
    check(std::fabs(blk.step_y - static_cast<float>(kA - 1)) < 0.01f
              && std::fabs(blk.step_x - (kA + 1 + 0.5f)) < 0.01f,
          "tn-2c: the dig targets the east-down breakable rock (staircase-descend toward the goal)");
    local_nav_clear_blocked();
    local_nav_set_pick_tier(0);
}

// ── tn-3: TTL/decay — the world changes (dripstone is mineable), so a learned-block EXPIRES ───────
static void test_touch_ttl_decay() {
    std::puts("--- tn-3: a learned-block decays after its TTL → the walk resumes ---");
    local_nav_clear_blocked();
    local_nav_set_pick_tier(0);
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    for (int x = 0; x <= 3; ++x) set_walkable(m, kA + x, kA, kA);   // straight east corridor
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 3 + 0.5f, gy = kA, gz = kA + 0.5f;

    local_nav_touch_tick(5000u);
    local_nav_mark_blocked(kA + 1, kA, kA, kA, kA, kA, 5000u);
    check(local_nav_blocked_count() == 1u, "tn-3a: block live right after marking");
    const NavResult blk = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
    check(!(std::fabs(blk.step_x - (kA + 1 + 0.5f)) < 0.01f && !blk.dig_step),
          "tn-3b: while live, the straight-east walk is suppressed");

    // Advance the clock past the TTL — the world may have changed; forget the hypothesis.
    local_nav_touch_tick(5000u + touchnav::kTouchBlockTtl + 1u);
    check(local_nav_blocked_count() == 0u && !local_nav_is_blocked(kA + 1, kA, kA),
          "tn-3c: the block DECAYED after its TTL");
    const NavResult aft = local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  tn-3 after-decay step=(%.1f,%.1f) dig=%d\n",
                static_cast<double>(aft.step_x), static_cast<double>(aft.step_z), aft.dig_step);
    check(aft.has_path && !aft.dig_step && aft.step_x > ax && std::fabs(aft.step_z - az) < 0.4f,
          "tn-3d: after decay the straight-east walk resumes (no stale phantom-wall)");
    local_nav_clear_blocked();
}

// ── tn-4: clear-on-enter — standing in a cell proves it walkable → the block is dropped ──────────
static void test_touch_clear_on_enter() {
    std::puts("--- tn-4: clear a learned-block explicitly (clear-on-enter) ---");
    local_nav_clear_blocked();
    local_nav_touch_tick(7000u);
    local_nav_mark_blocked(kA + 1, kA, kA, kA, kA, kA, 7000u);
    check(local_nav_blocked_count() == 1u && local_nav_is_blocked(kA + 1, kA, kA),
          "tn-4a: block live before clear");
    local_nav_clear_blocked_cell(kA + 1, kA, kA);
    check(local_nav_blocked_count() == 0u && !local_nav_is_blocked(kA + 1, kA, kA),
          "tn-4b: clear-on-enter drops the block");
    // A different cell is untouched by the targeted clear.
    local_nav_mark_blocked(kA + 1, kA, kA, kA, kA, kA, 7000u);
    local_nav_mark_blocked(kA - 1, kA, kA, kA, kA, kA, 7000u);
    local_nav_clear_blocked_cell(kA + 1, kA, kA);
    check(local_nav_blocked_count() == 1u && local_nav_is_blocked(kA - 1, kA, kA),
          "tn-4c: the targeted clear leaves other blocks intact");
    local_nav_clear_blocked();
}

// ── tn-5: zero-alloc holds with a live learned-block projected into the graph (D-2) ──────────────
static void test_touch_zero_alloc() {
    std::puts("--- tn-5: zero-alloc across local_nav_micro calls WITH a live block (D-2) ---");
    local_nav_clear_blocked();
    local_nav_set_pick_tier(1);
    local_nav_touch_tick(9000u);
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    set_walkable(m, kA, kA, kA);
    set_walkable(m, kA + 1, kA, kA);
    set_cat(m, kA + 1, kA - 1, kA, bk::STONE);
    local_nav_mark_blocked(kA + 1, kA, kA, kA, kA, kA, 9000u);
    const float ax = kA + 0.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 4 + 0.5f, gy = kA, gz = kA + 0.5f;

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    for (int i = 0; i < 8; ++i)
        sink += local_nav_micro(m, ax, ay, az, gx, gy, gz, s_arena).dig_step ? 1 : 0;
    g_count = false;
    (void)sink;
    std::printf("  tn-5 allocations across 8 blocked-graph calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "tn-5: learned-block projection + build_graph stay zero-alloc (D-2)");
    local_nav_clear_blocked();
    local_nav_set_pick_tier(0);
}

// ── OBSTACLE COURSE 2 repro (2026-08-08 live): 1-wide cardinally-connected zigzag over void ──
// Exact geometry probed via server FIFO (execute-if-block, y=-57 supports): the operator's
// amethyst path. The live goto pursuit reported has_path=false from the bot's cell — this pins
// whatever that defect is. World cells (x,z) at walk level y=-56, agent at (-1.4,-56,6.8),
// goal (0,-56,19) (1.6 blocks off the path end (-2,18) — inside the 2.0 arrival radius).
static void test_obstacle_course_zigzag() {
    std::puts("--- OC2: 1-wide zigzag over void (live obstacle-course repro) ---");
    static const int kPath[][2] = {
        {-2,6},{-2,7},{-2,8},{-1,8},{0,8},{1,8},
        {1,9},{1,10},{1,11},{1,12},{1,13},
        {0,13},{-1,13},{-2,13},{-3,13},{-4,13},
        {-4,14},{-4,15},{-3,15},{-2,15},
        {-2,16},{-2,17},{-2,18}};
    // origin so the agent's world cell (-2,-56,6) sits at local (kA,kA,kA): origin = cell - kA.
    shm::LocalMapPayload m = make_empty_map(-2 - kA, -56 - kA, 6 - kA);
    for (const auto& p : kPath)
        set_walkable(m, kA + (p[0] + 2), kA, kA + (p[1] - 6));
    const NavResult r = local_nav(m, -1.4f, -56.0f, 6.8f, 0.0f, -56.0f, 19.0f, s_arena);
    std::printf("  OC2 has_path=%d dig=%u obstruction=%d step=(%.1f,%.1f,%.1f) block=(%d,%d,%d)\n",
                r.has_path, static_cast<unsigned>(r.dig_step), static_cast<int>(r.obstruction),
                static_cast<double>(r.step_x), static_cast<double>(r.step_y), static_cast<double>(r.step_z),
                static_cast<int>(r.block_x), static_cast<int>(r.block_y), static_cast<int>(r.block_z));
    check(r.has_path, "OC2a: A* finds the cardinally-connected zigzag (live goto returned no-path)");
    if (r.has_path) {
        // First step stays ON the path: south along x=-2 (never the void diagonal the guard vetoed).
        const bool on_path = (r.step_x > -2.0f - 0.6f && r.step_x < -1.0f + 0.6f) && (r.step_z > 6.5f);
        check(on_path, "OC2b: first step advances south on the x=-2 rail");
    }
}

// ── OC2-LIVE: replay the EXACT captured payload from the failing live call (skips if absent) ──
static void test_obstacle_course_live_replay() {
    const char* kDump = "C:/Users/Swately/AppData/Local/Temp/claude/F--Phyriad/"
                        "53606e8d-1d5c-4968-9d68-188d15451e5f/scratchpad/goto_nopath_map.bin";
    std::FILE* f = std::fopen(kDump, "rb");
    if (!f) { std::puts("--- OC2-LIVE: no captured payload — skip ---"); return; }
    std::puts("--- OC2-LIVE: replay of the captured live payload ---");
    static shm::LocalMapPayload m;
    const std::size_t got = std::fread(&m, 1, sizeof(m), f);
    std::fclose(f);
    std::printf("  loaded %zu/%zu B origin=(%d,%d,%d) active_r=%u\n", got, sizeof(m),
                m.origin_x, m.origin_y, m.origin_z, static_cast<unsigned>(m.active_r));
    if (got != sizeof(m)) { check(false, "OC2L: payload size mismatch"); return; }
    local_nav_set_pick_tier(0);
    // OC6-LIVE (2026-08-08): the BRIDGE no-path — replay the exact live call: agent on the
    // operator's patch lip, goal across 17 cells of void, 128 placeables in hand. The live brain
    // reported obstruction=Gap; place edges should chain to the landing.
    local_nav_set_place_blocks(128u);
    // Corridor slice from the payload: '#'=walkable '.'=byte0 'X'=solid-ish, walk level y=-56.
    {
        const int ly = -56 - m.origin_y;
        std::printf("  slice y=-56 (x -8..4, z 19..40):\n");
        for (int wz = 19; wz <= 40; ++wz) {
            char row[16]; int w = 0;
            for (int wx = -8; wx <= 4; ++wx) {
                const int lx = wx - m.origin_x, lz = wz - m.origin_z;
                char ch = '?';
                if (lx < 0 || lz < 0 || ly < 0 || lx >= lm::kSide || lz >= lm::kSide || ly >= lm::kSide) ch = '!';
                else {
                    const std::uint8_t cb = m.cell[cell_of(lx, ly, lz)];
                    ch = (cb & lm::kWalkable) ? '#' : (cb == 0u) ? '.' : 'X';
                }
                row[w++] = ch;
            }
            row[w] = '\0';
            std::printf("    z=%02d %s\n", wz, row);
        }
    }
    const NavResult rb = local_nav(m, -2.504f, -56.0f, 22.204f, 0.0f, -56.0f, 39.0f, s_arena);
    std::printf("  OC6L has_path=%d place=%u obstruction=%d step=(%.1f,%.1f,%.1f)\n",
                rb.has_path, static_cast<unsigned>(rb.place_step), static_cast<int>(rb.obstruction),
                static_cast<double>(rb.step_x), static_cast<double>(rb.step_y),
                static_cast<double>(rb.step_z));
    // INFORMATIONAL, not a gate: this replays whatever the LIVE world was at capture time —
    // an honestly-unroutable capture (e.g. the operator's phantom-wall era) is a true no-path,
    // not a code defect. The verdict prints above; the bench's value is dissection, not CI.
    std::printf("  OC6L verdict: %s (informational — depends on the captured world)\n",
                rb.has_path ? "routes" : "no-path");
    local_nav_set_place_blocks(0u);
    local_nav_set_pick_tier(1);
}

// ── OBSTACLE COURSE 4 repro (2026-08-08 live): jump-pad course — no walk path exists ──
// Probed via server FIFO. Start platform z3-5 (x -5..2) + finger (-2,6)(-2,7); then pads
// reachable ONLY by jumping: 2-gap cardinal (-2,7)→(-2,10) [pad A 1×2], diagonal 2,2
// (-2,11)→(0,13) [pad B 2×2], diagonal 2,2 (1,14)→... wait — (0,14)→(-2,16) [pad C 2×2],
// then 1-gap (-2,17)→(-2,19) [landing row x -5..2]. Exercises BOTH new edge kinds
// (jump-gap-2 + diagonal jump) plus the original 1-gap.
static void test_obstacle_course_jump_pads() {
    std::puts("--- OC4: jump-pad course (2-gap + diagonal jumps) ---");
    static const int kCells[][2] = {
        {-5,3},{-4,3},{-3,3},{-2,3},{-1,3},{0,3},{1,3},{2,3},
        {-5,4},{-4,4},{-3,4},{-2,4},{-1,4},{0,4},{1,4},{2,4},
        {-5,5},{-4,5},{-3,5},{-2,5},{-1,5},{0,5},{1,5},{2,5},
        {-2,6},{1,6},{-2,7},
        {-2,10},{-2,11},
        {0,13},{1,13},{0,14},{1,14},
        {-3,16},{-2,16},{-3,17},{-2,17},
        {-5,19},{-4,19},{-3,19},{-2,19},{-1,19},{0,19},{1,19},{2,19}};
    shm::LocalMapPayload m = make_empty_map(-2 - kA, -56 - kA, 4 - kA);
    for (const auto& p : kCells)
        set_walkable(m, kA + (p[0] + 2), kA, kA + (p[1] - 4));
    local_nav_set_pick_tier(0);
    const NavResult r = local_nav(m, -1.6f, -56.0f, 4.3f, 0.0f, -56.0f, 19.0f, s_arena);
    std::printf("  OC4 has_path=%d obstruction=%d step=(%.1f,%.1f,%.1f)\n",
                r.has_path, static_cast<int>(r.obstruction),
                static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                static_cast<double>(r.step_z));
    check(r.has_path, "OC4a: the jump-pad course routes (2-gap + diagonal jump edges)");
    local_nav_set_pick_tier(1);
}

// ── OBSTACLE COURSE 5 repro (2026-08-08 live): PRECISION jump course — max sprint jumps ──
// Probed live: platform z4-5 (x -4..1) + finger (-2,6)(-2,7); THREE-gap max jump to the 1×1
// pad (-2,11); then 1×1 pads (2,13) and (0,17); landing z19-20. The live goto reported
// no-path from (-1,4) — this pins whichever piece is missing.
static void test_obstacle_course_precision() {
    std::puts("--- OC5: precision course (3-gap max jump + 1x1 pads) ---");
    shm::LocalMapPayload m = make_empty_map(-1 - kA, -56 - kA, 4 - kA);
    auto W = [&](int x, int z) { set_walkable(m, kA + (x + 1), kA, kA + (z - 4)); };
    for (int x = -4; x <= 1; ++x) { W(x, 4); W(x, 5); }
    W(-2, 6); W(-2, 7);
    W(-2, 11); W(2, 13); W(0, 17);
    for (int x = -5; x <= 2; ++x) { W(x, 19); W(x, 20); }
    local_nav_set_pick_tier(0);
    const NavResult r = local_nav(m, -0.687f, -56.0f, 4.3f, 0.0f, -56.0f, 19.0f, s_arena);
    std::printf("  OC5 has_path=%d obs=%d step=(%.1f,%.1f,%.1f) block=(%d,%d,%d)\n",
                r.has_path, static_cast<int>(r.obstruction),
                static_cast<double>(r.step_x), static_cast<double>(r.step_y),
                static_cast<double>(r.step_z),
                static_cast<int>(r.block_x), static_cast<int>(r.block_y), static_cast<int>(r.block_z));
    check(r.has_path, "OC5a: the precision course routes (jump-gap-3 reaches pad 1)");
    local_nav_set_pick_tier(1);
}

// ── OBSTACLE COURSE 6: BRIDGE — place edges route across unjumpable void iff blocks in hand ──
static void test_obstacle_course_bridge() {
    std::puts("--- OC6: sneak-bridge place edges (blocks-in-hand gate) ---");
    shm::LocalMapPayload m = make_empty_map(0, 0, 0);
    for (int z = -1; z <= 1; ++z) for (int x = 0; x <= 2; ++x) set_walkable(m, kA + x, kA, kA + z);
    // void x kA+3..kA+10 (8 cells — beyond every jump shape), landing strip after
    for (int z = -1; z <= 1; ++z) for (int x = 11; x <= 12; ++x) set_walkable(m, kA + x, kA, kA + z);
    const float ax = kA + 1.5f, ay = kA, az = kA + 0.5f;
    const float gx = kA + 11.5f, gy = kA, gz = kA + 0.5f;

    local_nav_set_pick_tier(0);
    local_nav_set_place_blocks(0u);
    const NavResult r0 = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    // No blocks: PARTIAL COMMITMENT walks to the lip at most — never a place step.
    check(!r0.place_step, "OC6a: no blocks in hand → no place step ever");

    local_nav_set_place_blocks(64u);
    const NavResult r1 = local_nav(m, ax, ay, az, gx, gy, gz, s_arena);
    std::printf("  OC6 has_path=%d place=%u dig=%u step=(%.1f,%.1f,%.1f)\n",
                r1.has_path, static_cast<unsigned>(r1.place_step), static_cast<unsigned>(r1.dig_step),
                static_cast<double>(r1.step_x), static_cast<double>(r1.step_y),
                static_cast<double>(r1.step_z));
    check(r1.has_path, "OC6b: blocks in hand → the bridge chain routes across the void");
    local_nav_set_place_blocks(0u);
    local_nav_set_pick_tier(1);
}

int main() {
    std::puts("=== voyager_localnav_test (Foundation B1a — LocalNav path analysis) ===");

    test_obstacle_course_bridge();
    test_obstacle_course_precision();
    test_obstacle_course_jump_pads();
    test_obstacle_course_live_replay();
    test_obstacle_course_zigzag();
    test_route_around_lava();
    test_route_off_cliff();
    test_pit_diagnosis();
    test_wall_diagnosis();
    test_gap_diagnosis();
    test_unreachable();
    test_zero_alloc();
    test_always_set_fields();
    test_staircase_up();
    test_jump_gap();
    test_diagonal_corner_cut();
    test_light_exit_frontier();
    // FR-MININGNAV A — dig-aware A* tests (T13-T18)
    test_dig_through_stone_wall();
    test_no_dig_unknown_wall();
    test_no_dig_lava_line();
    test_walk_preferred_over_dig();
    test_follow_step_dig();
    test_zero_alloc_dig();
    // ASCEND-MINING §2 — the dig-step-up edge (asc-1..asc-5)
    test_ascend_dig_step_up();
    test_ascend_unknown_no_path();
    test_ascend_lava_no_path();
    test_ascend_walk_ramp_preferred();
    test_ascend_zero_alloc();
    // UB-A — committed escape from an enclosure (esc-1..esc-6)
    test_escape_digs_to_open();
    test_escape_walks_open_tunnel();
    test_escape_unknown_pocket();
    test_escape_lava_not_targeted();
    test_escape_picks_brighter();
    test_escape_zero_alloc();
    // NAV-A — reach-bounded goal-directed micro-step (mp-1..mp-6)
    test_micro_dig_adjacent();
    test_micro_walk_cleared();
    test_micro_no_far_dig();
    test_micro_unknown_not_targeted();
    test_micro_lava_not_targeted();
    test_micro_zero_alloc();
    // TOUCH-NAV — learned-blocked cells (tn-1..tn-5)
    test_touch_reroute();
    test_touch_forces_dig_out();
    test_touch_ttl_decay();
    test_touch_clear_on_enter();
    test_touch_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_localnav_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_localnav_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
