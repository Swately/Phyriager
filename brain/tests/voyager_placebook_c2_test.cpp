// apps/voyager_agent/tests/voyager_placebook_c2_test.cpp
// Foundation C / Front C2 — the brain-wiring oracle for the landmark place-book.
//
// Exercises the C2 honest perceive+recall helpers (lmwire::*) over the PINNED C1 engine
// (LandmarkMemory), matching PHYRIAGER_PLACEBOOK §6 C2 + the handoff done-bar:
//   §1 best_pickaxe_tier from the inventory.
//   §2 KILLER CASE: a perceived iron_ore + a WOODEN pickaxe → DeferredOre recorded (need_tier=2);
//      recall with have_tier=1 (wooden) MISSES; with have_tier=2 (stone) HITS → the nav goal.
//   §3 a perceived (placed) crafting_table → a Station, recallable.
//   §4 a perceived bed → a PINNED Bed, recallable.
//   §5 revisit a now-mined-out vein (localmap cell = AIR) → CONSUMED → recall skips it.
//   §6 ZERO-ALLOC: no heap allocation inside populate+recall+revisit (D-2; operator-new sentinel).
// Honesty: every coord is a perceived fan-ray hit or a known localmap cell — never fabricated.
#include "voyager/ProjectPaths.hpp"   // PHYRIAGER_DATA_VERSION — one place for the data version
#include "voyager/LandmarkMemory.hpp"
#include "voyager/LandmarkWiring.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/BlockTable.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

// ── Global operator-new override — the zero-alloc sentinel (D-2) ──────────────
namespace { bool g_alloc_guard = false; bool g_alloc_violation = false; }
void* operator new(std::size_t n) {
    if (g_alloc_guard) g_alloc_violation = true;
    void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p;
}
void* operator new[](std::size_t n) {
    if (g_alloc_guard) g_alloc_violation = true;
    void* p = std::malloc(n ? n : 1); if (!p) throw std::bad_alloc(); return p;
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;

namespace {

int g_pass = 0, g_fail = 0;
#define SECTION(m) std::printf("  § %s\n", (m))
#define EXPECT(c) do { if (c) ++g_pass; else { ++g_fail; \
    std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (false)

// The centre ray of the fan (r=kVisRows/2, c=kVisCols/2). ABI v4: 21×11 → r=5,c=10 → idx = 5*21+10 = 115.
// Looking yaw=0/pitch=0 → +Z (straight ahead). Derived from the constants so it tracks any fan-dim bump.
constexpr int kCentreRay = (sh::RawPerception::kVisRows / 2) * sh::RawPerception::kVisCols
                         + (sh::RawPerception::kVisCols / 2);

std::uint16_t find_block_id(const BlockTable& bt, const char* name) {
    for (std::uint32_t i = 0; i < bt.count(); ++i) {
        const char* n = bt.block_name(static_cast<std::uint16_t>(i));
        if (n && std::strcmp(n, name) == 0) return static_cast<std::uint16_t>(i);
    }
    return 0u;
}

// A perception whose single centre ray hits (cat, block_id) at `dist`; all others open.
sh::RawPerception perc_with_ray(float px, float py, float pz,
                                float dist, std::uint16_t cat, std::uint16_t block_id) {
    sh::RawPerception p{};
    p.px = px; p.py = py; p.pz = pz; p.yaw = 0.0f; p.pitch = 0.0f; p.game_tick = 1000u;
    for (int i = 0; i < sh::RawPerception::kVisRays; ++i) {
        p.vision[i].dist = sh::RawPerception::kRayMax; p.vision[i].cat = 0u; p.vision[i].block_id = 0u;
    }
    p.vision[kCentreRay].dist = dist; p.vision[kCentreRay].cat = cat; p.vision[kCentreRay].block_id = block_id;
    return p;
}

// ── §1 best_pickaxe_tier ──────────────────────────────────────────────────────
void test_best_tier() {
    SECTION("Test 1: best_pickaxe_tier from the inventory (MineTier scale)");
    const std::uint16_t pick_ids[2] = { 100u, 101u };          // synthetic wooden=100, stone=101
    const std::uint8_t  pick_tiers[2] = { 1u, 2u };
    sh::RawPerception p{};
    p.inv_count = 1; p.inv[0].item_id = 100u;                  // holding a wooden pickaxe
    EXPECT(lmwire::best_pickaxe_tier(p, pick_ids, pick_tiers, 2) == 1u);
    p.inv_count = 2; p.inv[1].item_id = 101u;                  // + a stone pickaxe
    EXPECT(lmwire::best_pickaxe_tier(p, pick_ids, pick_tiers, 2) == 2u);
    sh::RawPerception empty{};
    EXPECT(lmwire::best_pickaxe_tier(empty, pick_ids, pick_tiers, 2) == 0u);   // bare hand
}

// ── §2 DeferredOre: defer with wooden, recall with stone (the killer case) ────
void test_deferred_ore(const BlockTable& bt, std::uint16_t iron) {
    SECTION("Test 2: iron_ore + wooden → DeferredOre(need=2); stone → recall hits");
    const std::uint8_t iron_tier = static_cast<std::uint8_t>(bt.block_props(iron).tier);
    EXPECT(iron_tier == 2u);                                   // iron_ore needs a stone pickaxe

    LandmarkMemory mem;
    auto p = perc_with_ray(0.0f, 64.0f, 0.0f, 5.0f, sh::block::ORE, iron);
    lmwire::populate_fan(mem, p, bt, /*best_tier=*/1u, 1000u);  // wooden (1) < iron(2) → defer
    EXPECT(mem.size() == 1);
    const int i = mem.nearest(LmKind::DeferredOre, p.px, p.py, p.pz, 128.0f, iron, 2u);
    EXPECT(i >= 0);
    if (i >= 0) {
        EXPECT(mem.at(i).kind == LmKind::DeferredOre);
        EXPECT(mem.at(i).ref_id == iron);
        EXPECT(mem.at(i).need_tier == 2u);
    }

    float rx = 0.0f, rz = 0.0f;
    EXPECT(!lmwire::recall(mem, LmKind::DeferredOre, p, 128.0f, iron, /*wooden*/1u, rx, rz)); // can't yet
    EXPECT( lmwire::recall(mem, LmKind::DeferredOre, p, 128.0f, iron, /*stone*/ 2u, rx, rz)); // now recall

    // With a stone pickaxe already, the agent does NOT defer a mineable vein.
    LandmarkMemory mem2;
    lmwire::populate_fan(mem2, p, bt, /*best_tier=*/2u, 1000u);
    EXPECT(mem2.size() == 0);
}

// ── §3 Station (placed crafting table) ────────────────────────────────────────
void test_station(const BlockTable& bt, std::uint16_t table) {
    SECTION("Test 3: perceived crafting_table → Station, recallable");
    LandmarkMemory mem;
    auto p = perc_with_ray(10.0f, 64.0f, 10.0f, 3.0f, sh::block::SOLID, table);
    lmwire::populate_fan(mem, p, bt, 2u, 1001u);
    const int i = mem.nearest(LmKind::Station, p.px, p.py, p.pz, 96.0f, table, 255u);
    EXPECT(i >= 0);
    if (i >= 0) EXPECT(mem.at(i).kind == LmKind::Station && mem.at(i).ref_id == table);
    float sx, sz;
    EXPECT(lmwire::recall(mem, LmKind::Station, p, 96.0f, table, 255u, sx, sz));
}

// ── §4 Bed (PINNED) ───────────────────────────────────────────────────────────
void test_bed(const BlockTable& bt, std::uint16_t bed) {
    SECTION("Test 4: perceived bed → PINNED Bed, recallable");
    if (bed == 0u) { std::printf("    (no bed id in block table — skipped)\n"); return; }
    LandmarkMemory mem;
    auto p = perc_with_ray(20.0f, 64.0f, 20.0f, 2.0f, sh::block::SOLID, bed);
    lmwire::populate_fan(mem, p, bt, 2u, 1002u);
    const int i = mem.nearest(LmKind::Bed, p.px, p.py, p.pz, 96.0f, 0u, 255u);
    EXPECT(i >= 0);
    if (i >= 0) EXPECT(mem.at(i).kind == LmKind::Bed && (mem.at(i).flags & lmflag::PINNED));
}

// ── §5 revisit-correction: mined-out vein → CONSUMED ──────────────────────────
void test_revisit_consumed(const BlockTable& bt, std::uint16_t iron) {
    SECTION("Test 5: revisit a mined-out vein (localmap AIR) → CONSUMED, recall skips it");
    LandmarkMemory mem;
    auto p = perc_with_ray(100.0f, 64.0f, 100.0f, 4.0f, sh::block::ORE, iron);
    lmwire::populate_fan(mem, p, bt, 1u, 2000u);
    const int oi = mem.nearest(LmKind::DeferredOre, p.px, p.py, p.pz, 128.0f, iron, 2u);
    EXPECT(oi >= 0);
    if (oi < 0) return;
    const Landmark ore = mem.at(oi);

    // Build a localmap whose cell AT the vein is now AIR (mined out); agent standing on it.
    static sh::LocalMapPayload lm;
    std::memset(lm.cell, 0, sizeof(lm.cell));                  // all UNKNOWN
    const int RM = sh::localmap::kRMax, S = sh::localmap::kSide;
    lm.origin_x = ore.x - RM; lm.origin_y = ore.y - RM; lm.origin_z = ore.z - RM;
    lm.active_r = 8u;
    lm.cell[(static_cast<std::size_t>(RM) * S + RM) * S + RM] = 0x80u;   // known walkable AIR (cat=0)

    sh::RawPerception on = p;
    on.px = static_cast<float>(ore.x) + 0.5f;
    on.py = static_cast<float>(ore.y);
    on.pz = static_cast<float>(ore.z) + 0.5f;
    lmwire::revisit_correct(mem, on, &lm);

    float rx, rz;
    EXPECT(!lmwire::recall(mem, LmKind::DeferredOre, on, 128.0f, iron, 2u, rx, rz));  // CONSUMED → skipped
}

// ── §6 zero-alloc on the per-tick populate+query path ─────────────────────────
void test_zero_alloc(const BlockTable& bt, std::uint16_t iron, std::uint16_t table) {
    SECTION("Test 6: NO heap allocation inside populate+recall+revisit (D-2)");
    LandmarkMemory mem;
    auto p  = perc_with_ray(0.0f, 64.0f, 0.0f, 5.0f, sh::block::ORE, iron);
    auto pt = perc_with_ray(0.0f, 64.0f, 0.0f, 5.0f, sh::block::SOLID, table);
    static sh::LocalMapPayload lm;
    std::memset(lm.cell, 0, sizeof(lm.cell));
    lm.origin_x = -sh::localmap::kRMax; lm.origin_y = 64 - sh::localmap::kRMax; lm.origin_z = -sh::localmap::kRMax;
    lm.active_r = 6u;
    float rx, rz;

    // Warmup OUTSIDE the guard (any one-time libc allocation excluded).
    lmwire::populate_fan(mem, p, bt, 1u, 10u);
    lmwire::populate_localmap_hazards(mem, lm, 10u);
    lmwire::revisit_correct(mem, p, &lm);
    (void)lmwire::recall(mem, LmKind::DeferredOre, p, 128.0f, iron, 2u, rx, rz);

    g_alloc_violation = false;
    g_alloc_guard = true;
    lmwire::populate_fan(mem, p,  bt, 1u, 11u);
    lmwire::populate_fan(mem, pt, bt, 2u, 11u);
    lmwire::populate_localmap_hazards(mem, lm, 11u);
    lmwire::revisit_correct(mem, p, &lm);
    (void)lmwire::recall(mem, LmKind::DeferredOre, p, 128.0f, iron, 2u, rx, rz);
    (void)lmwire::recall(mem, LmKind::Station, pt, 96.0f, table, 255u, rx, rz);
    g_alloc_guard = false;

    EXPECT(!g_alloc_violation);
}

// ── enclosure gate (drive-hijack fix): the UNBLOCK "boxed-in / mine out toward the light" drive
//    must fire on ACTUAL enclosure, not merely can_see_sky==0 — which is a FALSE positive under a
//    forest canopy. lmwire::agent_enclosed is the honest localmap gate.
//      (a) night + forest floor + can_see_sky=0 + OPEN walkable neighbours ⇒ NOT enclosed ⇒ the
//          boxed-in escape must NOT fire (Gather keeps the wheel).
//      (b) truly-sealed 1-wide pocket (all cardinals solid) ⇒ enclosed ⇒ the real dig-out still fires.
void test_agent_enclosed() {
    SECTION("agent_enclosed: open forest clearing (canopy) vs sealed shell");
    const int RM = sh::localmap::kRMax, S = sh::localmap::kSide;
    const int AX = 1043, AY = 114, AZ = -1162;   // the live forest-clearing coords (bus/telemetry)

    auto make_map = [&](sh::LocalMapPayload& m) {
        std::memset(&m, 0, sizeof(m));                                  // all UNKNOWN
        m.origin_x = AX - RM; m.origin_y = AY - RM; m.origin_z = AZ - RM;  // agent at local centre
        m.active_r = static_cast<std::uint8_t>(RM);
    };
    auto set = [&](sh::LocalMapPayload& m, int wx, int wy, int wz, std::uint8_t v) {
        const int lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
        if (lx < 0 || lx >= S || ly < 0 || ly >= S || lz < 0 || lz >= S) return;
        m.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx] = v;
    };

    sh::RawPerception p{};
    p.px = AX + 0.5f; p.py = static_cast<float>(AY); p.pz = AZ + 0.5f;
    p.vitals.can_see_sky = 0;   // under the forest canopy — the OLD (buggy) sky-only gate fired here
    p.vitals.is_day      = 0;   // night

    // (a) OPEN CLEARING — walkable forest floor on every cardinal at foot level.
    sh::LocalMapPayload open_m; make_map(open_m);
    set(open_m, AX,     AY, AZ,     sh::localmap::kWalkable);   // agent's stand cell
    set(open_m, AX + 1, AY, AZ,     sh::localmap::kWalkable);
    set(open_m, AX - 1, AY, AZ,     sh::localmap::kWalkable);
    set(open_m, AX,     AY, AZ + 1, sh::localmap::kWalkable);
    set(open_m, AX,     AY, AZ - 1, sh::localmap::kWalkable);
    EXPECT(lmwire::agent_enclosed(open_m, p) == false);        // (a) NOT enclosed → UNBLOCK must NOT fire

    // (b) SEALED SHELL — all four cardinals solid stone at foot / step-up / step-down.
    sh::LocalMapPayload box_m; make_map(box_m);
    set(box_m, AX, AY, AZ, sh::localmap::kWalkable);           // agent in a 1-wide pocket
    for (int dy = -1; dy <= 1; ++dy) {
        set(box_m, AX + 1, AY + dy, AZ,     sh::block::STONE);
        set(box_m, AX - 1, AY + dy, AZ,     sh::block::STONE);
        set(box_m, AX,     AY + dy, AZ + 1, sh::block::STONE);
        set(box_m, AX,     AY + dy, AZ - 1, sh::block::STONE);
    }
    EXPECT(lmwire::agent_enclosed(box_m, p) == true);          // (b) enclosed → the real dig-out case

    // (c) one cardinal opens as a STEP-UP only (canopy ledge) ⇒ still an exit ⇒ NOT enclosed.
    sh::LocalMapPayload ledge_m; make_map(ledge_m);
    set(ledge_m, AX, AY, AZ, sh::localmap::kWalkable);
    for (int dy = -1; dy <= 1; ++dy) {                          // seal three sides fully
        set(ledge_m, AX - 1, AY + dy, AZ,     sh::block::STONE);
        set(ledge_m, AX,     AY + dy, AZ + 1, sh::block::STONE);
        set(ledge_m, AX,     AY + dy, AZ - 1, sh::block::STONE);
    }
    set(ledge_m, AX + 1, AY,     AZ, sh::block::STONE);        // +X blocked at foot
    set(ledge_m, AX + 1, AY + 1, AZ, sh::localmap::kWalkable); // …but walkable one step up
    EXPECT(lmwire::agent_enclosed(ledge_m, p) == false);       // (c) step-up counts as an exit

    // (d) ESCAPE-TRAP live geometry (destapado shaft, can_see_sky==1): the EXACT decoded localmap of
    //     the wedged agent ~(1008,81,-1186) — STONE walls on E(+X) and S(+Z) at foot level, W(-X) and
    //     N(-Z) UNSEEN (LoS-culled → UNKNOWN), ONLY the agent's own cell walkable, and the SKY visible
    //     above. The honest gate must still read ENCLOSED (UNKNOWN is not a walkable exit — conservative),
    //     so the R3 GEOMETRY gate fires the dig-out here where the old can_see_sky==0 gate never could.
    //     This is the exact case that kept the agent walking-in-place forever (input also GUI-swallowed).
    sh::RawPerception psky = p;
    psky.vitals.can_see_sky = 1;   // destapado — the sky-only gate is USELESS here; geometry decides
    sh::LocalMapPayload trap_m; make_map(trap_m);
    set(trap_m, AX, AY, AZ, sh::localmap::kWalkable);          // only the agent's own cell is walkable
    for (int dy = -1; dy <= 1; ++dy) {
        set(trap_m, AX + 1, AY + dy, AZ,     sh::block::STONE);   // +X (east)  wall known
        set(trap_m, AX,     AY + dy, AZ + 1, sh::block::STONE);   // +Z (south) wall known
    }
    // -X (west) and -Z (north) left UNKNOWN — the LoS-culled live map never disclosed them.
    EXPECT(lmwire::agent_enclosed(trap_m, psky) == true);     // (d) enclosed by GEOMETRY despite the sky
}

} // namespace

int main() {
    std::printf("[voyager_placebook_c2_test] Foundation C2 — populate + recall brain wiring\n");
    std::printf("----------------------------------------------------------------\n");

    BlockTable bt;
    const char* bt_path = std::getenv("PHYRIAGER_BLOCKTABLE_JSON");
    if (!bt_path) bt_path = paths::temp_data_file("block_table");
    if (!bt.load(bt_path)) {
        std::printf("  [FAIL] could not load block table from %s (needed for ore tiers)\n", bt_path);
        return 1;
    }
    const std::uint16_t iron  = find_block_id(bt, "iron_ore");
    const std::uint16_t table = find_block_id(bt, "crafting_table");
    std::uint16_t bed = find_block_id(bt, "red_bed");
    if (bed == 0u) bed = find_block_id(bt, "white_bed");
    if (iron == 0u || table == 0u) {
        std::printf("  [FAIL] block table missing iron_ore(%u)/crafting_table(%u)\n", iron, table);
        return 1;
    }

    test_best_tier();
    test_deferred_ore(bt, iron);
    test_station(bt, table);
    test_bed(bt, bed);
    test_revisit_consumed(bt, iron);
    test_zero_alloc(bt, iron, table);
    test_agent_enclosed();

    std::printf("----------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
