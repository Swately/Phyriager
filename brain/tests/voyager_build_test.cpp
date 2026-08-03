// apps/voyager_agent/tests/voyager_build_test.cpp
// BUILD-A — BuildPlanner + Structures unit tests.
//
// Tests (a)–(e) from PHYRIAGER_CONSTRUCTION_IMPLEMENTATION_STRATEGIES.md §1:
//   (a) pillar_up on flat ground  → Place(cobble) bottom-first (dy=+1 before dy=+2)
//   (b) portal frame sequence     → Place bottom row → scaffold cobble for top row →
//                                   Place top obsidian → Activate → teardown cobble → Done
//   (c) Permanent cell already correct → skip (not returned as action)
//   (d) all Permanent done, scaffold cells still solid → Clear ONLY scaffold material
//   (e) zero-alloc across multiple build_step calls
//
// No Ollama, no SHM, no Minecraft — pure data-structure tests.
#include "voyager/ItemIds.hpp"
#include "voyager/BuildPlanner.hpp"
#include "voyager/Structures.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// ── zero-alloc instrumentation ─────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh  = phyriad::voyager::shm;
namespace lmc = phyriad::voyager::shm::localmap;
namespace bk  = phyriad::voyager::shm::block;

namespace {

int failures = 0;
void check(bool cond, const char* msg) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", msg); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", msg); }
}

// ── Map / perception helpers ─────────────────────────────────────────────────────────────────
inline int cell_idx(int lx, int ly, int lz) {
    return (ly * lmc::kSide + lz) * lmc::kSide + lx;
}

// Create an all-UNKNOWN map centred on (0,0,0).
sh::LocalMapPayload make_map(int ox, int oy, int oz) {
    sh::LocalMapPayload m{};
    m.origin_x = ox; m.origin_y = oy; m.origin_z = oz;
    m.active_r = lmc::kRMax;
    std::memset(m.cell, 0, sizeof(m.cell));
    return m;
}
// Set a cell to AIR (perceived-empty, walkable).
void set_air(sh::LocalMapPayload& m, int wx, int wy, int wz) {
    const int lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx<0||lx>=lmc::kSide||ly<0||ly>=lmc::kSide||lz<0||lz>=lmc::kSide) return;
    m.cell[cell_idx(lx,ly,lz)] = lmc::kWalkable;   // cat=AIR + walkable flag
}
// Set a cell to a solid category (not walkable).
void set_solid(sh::LocalMapPayload& m, int wx, int wy, int wz, std::uint8_t cat = bk::STONE) {
    const int lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx<0||lx>=lmc::kSide||ly<0||ly>=lmc::kSide||lz<0||lz>=lmc::kSide) return;
    m.cell[cell_idx(lx,ly,lz)] = cat;   // solid, no walkable bit
}

// Minimal perceived perception with the agent standing at (ax+0.5, ay, az+0.5).
sh::RawPerception make_perc(float px, float py, float pz) {
    sh::RawPerception p{};
    p.px = px; p.py = py; p.pz = pz;
    return p;
}
void give_item(sh::RawPerception& p, std::uint16_t id, std::uint16_t count, int slot = 0) {
    p.inv[slot].item_id = id; p.inv[slot].count = count;
}

// ── Anchor / localmap coords ─────────────────────────────────────────────────────────────────
// Place the anchor at world (0,0,0) and set origin so (0,0,0) maps to local (kRMax,kRMax,kRMax).
// Agent stands AT anchor, at world foot (0.5, 0, 0.5).
constexpr int AX = 0, AY = 0, AZ = 0;   // build anchor (world)

} // namespace

// ── (a) pillar_up: Place bottom-first, skip already-placed cells ──────────────────────────────
static void test_pillar_place_bottom_first() {
    std::puts("--- (a) pillar_up: Place cobble bottom-first ---");
    // Map: solid ground plane at y=0 (the anchor level). The first pillar cell at dy=+1 (y=+1)
    // has (0,0,0) as its solid support face below. Agent stands at y=+1 on top of the ground.
    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    for (int dx = -2; dx <= 2; ++dx)
    for (int dz = -2; dz <= 2; ++dz)
        set_solid(m, AX+dx, AY, AZ+dz, bk::STONE);   // solid ground at y=AY=0
    // Pillar slots above the ground are air
    for (int dy = 1; dy <= 4; ++dy) set_air(m, AX, AY+dy, AZ);
    // Agent stands at y=+1 (one above the solid ground plane)
    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY + 1), AZ + 0.5f);
    give_item(p, blk_id::COBBLE, 16u, 0);

    const Structure& pillar = structure_pillar_up();
    BuildAct a = build_step(m, pillar, AX, AY, AZ, p);
    std::printf("  (a) op=%d cell_y=%d block=%u\n",
                static_cast<int>(a.op), a.cell_y, a.block_id);
    check(a.op == BuildOp::Place,            "(a) first action is Place");
    check(a.block_id == blk_id::COBBLE,      "(a) places cobblestone");
    check(a.cell_y == AY + 1,               "(a) places at dy=+1 first (bottom-up)");
}

// ── (c) skip already-correct Permanent cell ──────────────────────────────────────────────────
static void test_skip_correct_cell() {
    std::puts("--- (c) correct Permanent cell is skipped ---");
    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    // Floor
    for (int dx = -2; dx <= 2; ++dx)
    for (int dz = -2; dz <= 2; ++dz)
        set_solid(m, AX+dx, AY-1, AZ+dz, bk::STONE);
    // Pillar slot: dy=+1 already has cobble (solid), dy=+2..+4 are air
    set_solid(m, AX, AY+1, AZ, bk::STONE);   // "something solid" at dy+1 = skip it
    for (int dy = 2; dy <= 4; ++dy) set_air(m, AX, AY+dy, AZ);
    set_air(m, AX, AY, AZ);

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::COBBLE, 16u, 0);

    const Structure& pillar = structure_pillar_up();
    BuildAct a = build_step(m, pillar, AX, AY, AZ, p);
    std::printf("  (c) op=%d cell_y=%d\n", static_cast<int>(a.op), a.cell_y);
    check(a.op == BuildOp::Place,            "(c) action is still Place (not Done)");
    check(a.cell_y == AY + 2,               "(c) skips dy+1 (already solid) → places dy+2");
}

// ── (d) teardown: only scaffold material cleared ──────────────────────────────────────────────
// Simulate: all Permanent portal obsidian is placed, but a scaffold cobble is still there.
// The schema has one Scaffold cell; the planner should Clear it but NOT touch obsidian.
static void test_teardown_only_scaffold() {
    std::puts("--- (d) teardown clears ONLY scaffold, never obsidian ---");
    // Build a small custom structure with 1 Permanent + 1 Scaffold + activation
    Structure s{};
    s.n = 2u; s.activate_item = 0u;
    s.act_dx = 0; s.act_dy = 0; s.act_dz = 0;
    // Cell 0: Permanent obsidian at (0,0,0)
    s.cells[0] = { 0, 0, 0, blk_id::OBSIDIAN, CellRole::Permanent, 0 };
    // Cell 1: Scaffold cobble at (1,0,0)
    s.cells[1] = { 1, 0, 0, blk_id::COBBLE, CellRole::Scaffold, 0 };

    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    // Permanent cell filled with solid (obsidian placed)
    set_solid(m, AX + 0, AY, AZ, bk::STONE);   // represents the obsidian
    // Scaffold cell still solid (cobble not yet torn down)
    set_solid(m, AX + 1, AY, AZ, bk::STONE);
    // Support for both (below)
    set_solid(m, AX, AY-1, AZ, bk::STONE);
    set_solid(m, AX+1, AY-1, AZ, bk::STONE);

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::COBBLE, 4u, 0);

    BuildAct a = build_step(m, s, AX, AY, AZ, p);
    std::printf("  (d) op=%d cell=(%d,%d,%d) block=%u dig=%d\n",
                static_cast<int>(a.op), a.cell_x, a.cell_y, a.cell_z,
                a.block_id, static_cast<int>(a.dig_step));
    check(a.op == BuildOp::Clear,            "(d) op is Clear (teardown scaffold)");
    check(a.cell_x == AX + 1,               "(d) clears the scaffold cell (+1), not the obsidian (0)");
    check(a.dig_step,                        "(d) dig_step=true → drives local_nav dig-nav");
}

// ── (b) portal partial-sequence check ────────────────────────────────────────────────────────
// Verify that with only the BOTTOM ROW obsidian missing, build_step places at dy=0 first.
// (Full portal sequencing is implicit; we check the key waypoints.)
static void test_portal_bottom_row_first() {
    std::puts("--- (b) portal: places bottom row first ---");
    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    // Flat stone floor at y=-1 so the bottom row of the portal (dy=0) has support
    for (int dz = -1; dz <= 4; ++dz)
        set_solid(m, AX, AY-1, AZ+dz, bk::STONE);
    // All portal slots are AIR (nothing placed yet)
    for (int dy = 0; dy <= 4; ++dy)
    for (int dz = 0; dz <= 3; ++dz)
        set_air(m, AX, AY+dy, AZ+dz);

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::OBSIDIAN, 10u, 0);
    give_item(p, blk_id::COBBLE,   8u,  1);   // scaffold material

    const Structure& portal = structure_nether_portal();
    BuildAct a = build_step(m, portal, AX, AY, AZ, p);
    std::printf("  (b) op=%d cell_y=%d cell_z=%d block=%u\n",
                static_cast<int>(a.op), a.cell_y, a.cell_z, a.block_id);
    check(a.op == BuildOp::Place,            "(b) first action is Place");
    // SCAFFOLD FIX: corner cobble scaffold at dy=0 is placed BEFORE bar obsidian at dy=0
    // (the bar has no support until the corner scaffold is placed).
    check(a.block_id == blk_id::COBBLE,      "(b) places corner scaffold cobble first (before bar obsidian)");
    check(a.cell_y == AY + 0,               "(b) places at dy=0 first (corner scaffold row)");
}

// ── scaffold synthesis: when a cell has no support, scaffold is placed first ─────────────────
static void test_scaffold_synthesis() {
    std::puts("--- scaffold synthesis: declared Scaffold cell placed before the Permanent it supports ---");
    // SCAFFOLD FIX: scaffold positions are DECLARED in the schema (CellRole::Scaffold), not
    // synthesised at runtime.  The structure has Permanent cobble at dy=+2 AND a declared
    // Scaffold dirt at dy=+1 (below the target, providing the support face).  build_step places
    // the scaffold first (it's at a lower dy AND is placeable), then the permanent cell.
    Structure s{};
    s.n = 2u; s.activate_item = 0u;
    s.act_dx = 0; s.act_dy = 0; s.act_dz = 0;
    s.cells[0] = { 0, 2, 0, blk_id::COBBLE, CellRole::Permanent, 0 };
    s.cells[1] = { 0, 1, 0, blk_id::DIRT,   CellRole::Scaffold,  0 };  // declared scaffold below

    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    // Floor at y=-1 and solid at y=0 (so dy=+1 would be placeable, but we skip it).
    // dy=+2 is air and has NO solid neighbour → not placeable.
    // dy=+1 is also air but has a solid below (floor at dy=0 = solid).
    set_solid(m, AX, AY-1, AZ, bk::STONE);   // solid floor at y=-1
    set_solid(m, AX, AY+0, AZ, bk::STONE);   // solid at y=0 (would support dy+1)
    set_air(m, AX, AY+1, AZ);
    set_air(m, AX, AY+2, AZ);

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::COBBLE, 16u, 0);   // the structure material (COBBLE is Permanent)
    give_item(p, blk_id::DIRT,   8u,  1);   // scaffold material: MUST be distinct from COBBLE

    BuildAct a = build_step(m, s, AX, AY, AZ, p);
    std::printf("  scaffold op=%d cell=(%d,%d,%d) block=%u\n",
                static_cast<int>(a.op), a.cell_x, a.cell_y, a.cell_z, a.block_id);
    // dy+2 has no support face → planner synthesises a scaffold at dy+1 (below the target).
    // Scaffold material must be DISTINCT from COBBLE (the structure block) → DIRT is chosen.
    check(a.op == BuildOp::Place,            "scaffold: action is Place");
    check(a.cell_y == AY + 1,               "scaffold: places scaffold at dy+1 first (support for dy+2)");
    check(a.block_id == blk_id::DIRT,        "scaffold: scaffold material is DIRT (distinct from structure COBBLE)");
}

// ── Activate after all Permanent done ────────────────────────────────────────────────────────
static void test_activate() {
    std::puts("--- Activate once all Permanent cells filled ---");
    // Structure with one Permanent + activation (flint&steel)
    Structure s{};
    s.n = 1u;
    s.activate_item = blk_id::FLINT_STEEL;
    s.act_dx = 0; s.act_dy = 1; s.act_dz = 1;
    s.cells[0] = { 0, 0, 0, blk_id::OBSIDIAN, CellRole::Permanent, 0 };

    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    // Permanent cell already filled (solid)
    set_solid(m, AX, AY, AZ, bk::STONE);

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::FLINT_STEEL, 1u, 0);

    BuildAct a = build_step(m, s, AX, AY, AZ, p);
    std::printf("  activate op=%d block=%u\n", static_cast<int>(a.op), a.block_id);
    check(a.op == BuildOp::Activate,          "Activate op when all Permanent done");
    check(a.block_id == blk_id::FLINT_STEEL,  "Activate block_id == flint_and_steel");
}

// ── Done when nothing left to do ─────────────────────────────────────────────────────────────
static void test_done() {
    std::puts("--- Done when structure complete ---");
    Structure s{};
    s.n = 1u; s.activate_item = 0u;
    s.cells[0] = { 0, 0, 0, blk_id::COBBLE, CellRole::Permanent, 0 };

    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    set_solid(m, AX, AY, AZ, bk::STONE);   // permanent cell is filled

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);

    BuildAct a = build_step(m, s, AX, AY, AZ, p);
    std::printf("  done op=%d\n", static_cast<int>(a.op));
    check(a.op == BuildOp::Done, "Done when all cells match and no activation needed");
}

// ── None when material not held ───────────────────────────────────────────────────────────────
static void test_none_no_material() {
    std::puts("--- None when block not in hand ---");
    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    set_solid(m, AX, AY-1, AZ, bk::STONE);   // floor
    set_air(m, AX, AY+1, AZ);               // target cell is air

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    // No items in inventory

    const Structure& pillar = structure_pillar_up();
    BuildAct a = build_step(m, pillar, AX, AY, AZ, p);
    std::printf("  none op=%d\n", static_cast<int>(a.op));
    check(a.op == BuildOp::None, "None when required block not held (brain's obtain acquires it)");
}

// ── (e) zero-alloc ────────────────────────────────────────────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- (e) zero-alloc ---");
    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    set_solid(m, AX, AY-1, AZ, bk::STONE);
    for (int dy = 0; dy <= 4; ++dy) set_air(m, AX, AY+dy, AZ);
    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::COBBLE, 16u, 0);

    const Structure& pillar  = structure_pillar_up();
    const Structure& shelter = structure_shelter_box();
    const Structure& portal  = structure_nether_portal();

    g_count = true; g_allocs = 0;
    volatile int sink = 0;
    sink += static_cast<int>(build_step(m, pillar,  AX, AY, AZ, p).op);
    sink += static_cast<int>(build_step(m, shelter, AX, AY, AZ, p).op);
    sink += static_cast<int>(build_step(m, portal,  AX, AY, AZ, p).op);
    g_count = false;
    (void)sink;
    std::printf("  (e) allocations across 3 build_step calls = %zu\n", g_allocs);
    check(g_allocs == 0, "(e) build_step is zero-alloc (D-2)");
}

// ── portal full scaffold sequence: corners→bar→teardown ONLY cobble→activate→done ─────────────
// Validates the core SCAFFOLD FIX end-to-end on the nether_portal schema:
//   (1) First action must be Place(cobble corner) — the declared scaffold at dy=0/dz=0.
//   (2) After all Permanent + Scaffold cells are filled (simulated), next action is
//       Clear(cobble) — teardown targets ONLY the declared Scaffold cells, never obsidian.
//   (3) After scaffolds cleared + flint&steel held: Activate.
static void test_portal_scaffold_sequence() {
    std::puts("--- portal: scaffold corners→obsidian→teardown cobble only→activate ---");
    const Structure& portal = structure_nether_portal();

    // Flat ground at y=-1; all portal cells start as AIR.
    sh::LocalMapPayload m = make_map(-lmc::kRMax, -lmc::kRMax, -lmc::kRMax);
    for (int dz = -1; dz <= 4; ++dz) set_solid(m, AX, AY-1, AZ+dz, bk::STONE);
    for (int dy = 0; dy <= 4; ++dy)
    for (int dz = 0; dz <= 3; ++dz)
        set_air(m, AX, AY+dy, AZ+dz);

    sh::RawPerception p = make_perc(AX + 0.5f, static_cast<float>(AY), AZ + 0.5f);
    give_item(p, blk_id::OBSIDIAN, 10u, 0);
    give_item(p, blk_id::COBBLE,    8u, 1);

    // ── Step 1: first action is the cobble corner scaffold (dy=0, dz=0) ─────────────────────
    BuildAct a0 = build_step(m, portal, AX, AY, AZ, p);
    std::printf("  seq step1: op=%d block=%u cell=(%d,%d,%d)\n",
                static_cast<int>(a0.op), a0.block_id, a0.cell_x, a0.cell_y, a0.cell_z);
    check(a0.op == BuildOp::Place && a0.block_id == blk_id::COBBLE,
          "portal seq: corner scaffold (cobble) placed before bar obsidian");

    // ── Step 2: simulate all Permanent + Scaffold cells placed (pre-teardown state) ──────────
    for (int i = 0; i < static_cast<int>(portal.n); ++i) {
        const SchemaCell& sc = portal.cells[i];
        if (sc.role == CellRole::Permanent || sc.role == CellRole::Scaffold)
            set_solid(m, AX + sc.dx, AY + sc.dy, AZ + sc.dz, bk::STONE);
    }
    // Agent still holds cobble (not flint&steel yet) — teardown runs before activation check.
    BuildAct a1 = build_step(m, portal, AX, AY, AZ, p);
    std::printf("  seq step2: op=%d block=%u cell=(%d,%d,%d)\n",
                static_cast<int>(a1.op), a1.block_id, a1.cell_x, a1.cell_y, a1.cell_z);
    check(a1.op == BuildOp::Clear && a1.block_id == blk_id::COBBLE,
          "portal seq: teardown clears cobble scaffold (never obsidian) after permanent done");

    // ── Step 3: simulate all scaffolds torn down, then add flint&steel → Activate ─────────────
    for (int i = 0; i < static_cast<int>(portal.n); ++i) {
        const SchemaCell& sc = portal.cells[i];
        if (sc.role == CellRole::Scaffold)
            set_air(m, AX + sc.dx, AY + sc.dy, AZ + sc.dz);
    }
    give_item(p, blk_id::FLINT_STEEL, 1u, 2);
    BuildAct a2 = build_step(m, portal, AX, AY, AZ, p);
    std::printf("  seq step3: op=%d block=%u\n", static_cast<int>(a2.op), a2.block_id);
    check(a2.op == BuildOp::Activate,
          "portal seq: Activate after scaffolds torn down (not Done, not Clear)");
}

// ── schema registry sanity ────────────────────────────────────────────────────────────────────
static void test_registry_schemas() {
    std::puts("--- schema registry sanity ---");
    const Structure& pillar  = structure_pillar_up();
    const Structure& shelter = structure_shelter_box();
    const Structure& portal  = structure_nether_portal();

    check(pillar.n == 4u,   "pillar: 4 cells");
    check(shelter.n <= kMaxSchemaCells, "shelter: within cap");

    // Portal: 10 Permanent (obsidian) + 6 Air = 16 cells
    int portal_perm = 0, portal_air = 0;
    for (int i = 0; i < static_cast<int>(portal.n); ++i) {
        if (portal.cells[i].role == CellRole::Permanent) ++portal_perm;
        if (portal.cells[i].role == CellRole::Air)       ++portal_air;
    }
    std::printf("  portal perm=%d air=%d activate=%u\n",
                portal_perm, portal_air, portal.activate_item);
    check(portal_perm == 10, "portal: 10 obsidian Permanent cells");
    check(portal_air  == 6,  "portal: 6 Air interior cells");
    check(portal.activate_item == blk_id::FLINT_STEEL, "portal: activate_item == flint_and_steel");
    check(portal.n  <= kMaxSchemaCells, "portal: within kMaxSchemaCells cap");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_build_test (BUILD-A: BuildPlanner + Structures) ===");

    test_registry_schemas();
    test_pillar_place_bottom_first();
    test_skip_correct_cell();
    test_teardown_only_scaffold();
    test_portal_bottom_row_first();
    test_scaffold_synthesis();
    test_portal_scaffold_sequence();
    test_activate();
    test_done();
    test_none_no_material();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_build_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_build_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
