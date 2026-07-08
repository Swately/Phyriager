// apps/voyager_agent/tests/voyager_shelter_test.cpp
// SURVIVAL · SHELTER unit tests (PHYRIAGER_SURVIVAL_SHELTER_HANDOFF validation gates a–f).
//
// Builds synthetic RawPerception (HUD + hotbar) + LocalMapPayload fixtures and verifies the pure
// decision function shelter_decide():
//   (a) day, exposed                                  → None
//   (b) night, exposed, no bed, block, wall adjacent  → DigIn toward it, block_slot, URG_SHELTER
//   (c) night, open field, block                      → WallUp
//   (d) night but caps::BED set                       → None (bed recall owns it)
//   (e) night, no placeable block                     → None (cannot shelter)
//   (f) hysteresis: stays sheltering across ticks until is_day flips
// plus: lm == nullptr → WallUp. Zero-alloc verified by a global operator-new counter (D-2, measured
// not assumed). No Ollama, no SHM, no Minecraft — pure data-structure tests.
#include "voyager/Shelter.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// ── zero-alloc instrumentation ─────────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;
namespace bk = phyriad::voyager::shm::block;
namespace lm = phyriad::voyager::shm::localmap;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Placeable block-id set the test seeds (the supervisor populates this live). Stand-in ids:
// cobblestone / dirt.
constexpr std::uint16_t kCobble = 1051u;
constexpr std::uint16_t kDirt   = 1052u;
const std::uint16_t kBlockIds[] = { kCobble, kDirt };

ShelterState fresh_state() {
    ShelterState st;
    st.block_ids  = kBlockIds;
    st.n_block    = static_cast<std::uint16_t>(sizeof(kBlockIds) / sizeof(kBlockIds[0]));
    st.sheltering = false;
    return st;
}

// Healthy DAY perception: full vitals, day, exposed (can see sky), bright, no bed, facing +z (yaw 0).
sh::RawPerception make_perception() {
    sh::RawPerception p{};
    p.health = 20.0f; p.food = 20u;
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.yaw = 0.0f; p.pitch = 0.0f;
    p.vitals.is_day      = 1;
    p.vitals.can_see_sky = 1;
    p.vitals.light_level = 15;
    p.vitals.weather     = 0;
    p.vitals.caps        = 0;
    return p;
}

// Flip a day perception to NIGHT + exposed + dark (the spawn-danger condition).
void make_night(sh::RawPerception& p) {
    p.vitals.is_day      = 0;
    p.vitals.time_of_day = 18000;
    p.vitals.can_see_sky = 1;
    p.vitals.light_level = 0;
}

void set_hotbar(sh::RawPerception& p, int slot, std::uint16_t item_id, std::uint16_t count = 1u) {
    p.inv[slot].item_id = item_id;
    p.inv[slot].count   = count;
}

// A reusable localmap in BSS (235 KB — keep it off the stack). Reset to all-UNKNOWN, then configure.
static sh::LocalMapPayload g_lm;
inline std::size_t cell_of(int lx, int ly, int lz) {
    return (static_cast<std::size_t>(ly) * lm::kSide + lz) * lm::kSide + lx;
}
sh::LocalMapPayload& fresh_lm() {
    std::memset(&g_lm, 0, sizeof(g_lm));     // all cells UNKNOWN(0)
    g_lm.origin_x = 0; g_lm.origin_y = 0; g_lm.origin_z = 0;
    g_lm.active_r = lm::kRMax;
    return g_lm;
}
void set_walkable(sh::LocalMapPayload& m, int lx, int ly, int lz) {
    m.cell[cell_of(lx, ly, lz)] = lm::kWalkable;           // AIR | walkable
}
void set_cat(sh::LocalMapPayload& m, int lx, int ly, int lz, std::uint8_t cat) {
    m.cell[cell_of(lx, ly, lz)] = cat;                     // solid category, not walkable
}
constexpr int kA = lm::kRMax;   // agent local coord on each axis (origin = agent − kRMax)

}  // namespace

// ── (a) day, exposed → None ──────────────────────────────────────────────────────────────────────
static void test_day_none() {
    std::puts("--- (a) day, exposed → None ---");
    sh::RawPerception p = make_perception();   // day
    set_hotbar(p, 0, kCobble);
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, nullptr, st);
    std::printf("  (a) act=%d urg=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == ShelterAct::None,            "(a) day → None");
    check(d.urgency == 0.0f,                    "(a) urgency == 0");
    check(!st.sheltering,                       "(a) not sheltering");
}

// ── (b) night, exposed, no bed, cobble in hotbar, a solid wall adjacent (+x) → DigIn toward it ────
static void test_night_dig_in() {
    std::puts("--- (b) night + adjacent wall → DigIn ---");
    sh::RawPerception p = make_perception(); make_night(p);
    set_hotbar(p, 3, kCobble);
    sh::LocalMapPayload& m = fresh_lm();
    set_walkable(m, kA, kA, kA);             // agent stands here
    set_cat(m, kA + 1, kA, kA, bk::STONE);   // a solid wall to the +x (east)
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, &m, st);
    std::printf("  (b) act=%d slot=%u urg=%.1f dir=(%.2f,%.2f)\n", static_cast<int>(d.act),
                d.block_slot, static_cast<double>(d.urgency),
                static_cast<double>(d.dir_x), static_cast<double>(d.dir_z));
    check(d.act == ShelterAct::DigIn,           "(b) act == DigIn (wall adjacent)");
    check(d.block_slot == 3u,                   "(b) block_slot == 3 (the cobble hotbar slot)");
    check(d.urgency == shelter_urg::SHELTER,    "(b) urgency == URG_SHELTER");
    check(d.dir_x > 0.5f && d.dir_z < 0.5f && d.dir_z > -0.5f,
                                                "(b) dig bearing points at the +x wall");
    check(st.sheltering,                        "(b) sheltering latch set");
}

// ── (c) night, open field (no adjacent wall) → WallUp ────────────────────────────────────────────
static void test_night_wall_up() {
    std::puts("--- (c) night, open field → WallUp ---");
    sh::RawPerception p = make_perception(); make_night(p);
    set_hotbar(p, 2, kDirt);
    sh::LocalMapPayload& m = fresh_lm();
    set_walkable(m, kA, kA, kA);             // open ground around the agent: cardinal cells AIR/walkable
    set_walkable(m, kA + 1, kA, kA);
    set_walkable(m, kA - 1, kA, kA);
    set_walkable(m, kA, kA, kA + 1);
    set_walkable(m, kA, kA, kA - 1);
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, &m, st);
    std::printf("  (c) act=%d slot=%u dir=(%.2f,%.2f)\n", static_cast<int>(d.act), d.block_slot,
                static_cast<double>(d.dir_x), static_cast<double>(d.dir_z));
    check(d.act == ShelterAct::WallUp,          "(c) act == WallUp (no adjacent wall to dig)");
    check(d.block_slot == 2u,                   "(c) block_slot == 2");
    check(d.urgency == shelter_urg::SHELTER,    "(c) urgency == URG_SHELTER");
}

// ── (d) night but caps::BED set → None (placebook recall owns it) ────────────────────────────────
static void test_night_has_bed_none() {
    std::puts("--- (d) night + bed → None ---");
    sh::RawPerception p = make_perception(); make_night(p);
    set_hotbar(p, 0, kCobble);
    p.vitals.caps |= sh::caps::BED;
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, nullptr, st);
    std::printf("  (d) act=%d\n", static_cast<int>(d.act));
    check(d.act == ShelterAct::None,            "(d) has a bed → None (bed recall owns night survival)");
    check(!st.sheltering,                       "(d) not sheltering");
}

// ── (e) night, no placeable block → None (cannot shelter) ────────────────────────────────────────
static void test_night_no_block_none() {
    std::puts("--- (e) night, no block → None ---");
    sh::RawPerception p = make_perception(); make_night(p);
    // empty hotbar — nothing placeable
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, nullptr, st);
    std::printf("  (e) act=%d slot=%u\n", static_cast<int>(d.act), d.block_slot);
    check(d.act == ShelterAct::None,            "(e) no placeable block → None (cannot shelter)");
    check(d.block_slot == 0xFFu,                "(e) block_slot stays 0xFF");
    check(!st.sheltering,                       "(e) not sheltering");
}

// ── (f) hysteresis: stays sheltering across ticks until is_day flips ─────────────────────────────
static void test_hysteresis() {
    std::puts("--- (f) hysteresis: commit until day breaks ---");
    sh::RawPerception p = make_perception(); make_night(p);
    set_hotbar(p, 4, kCobble);
    ShelterState st = fresh_state();

    // tick 1: night + exposed → start sheltering (WallUp, no map).
    const ShelterDecision d1 = shelter_decide(p, nullptr, st);
    check(d1.act != ShelterAct::None && st.sheltering, "(f) night → starts sheltering");

    // tick 2: exposure flickers off (lit, no sky) but it's STILL night → the latch keeps it going
    // (without hysteresis this would drop to None mid-build).
    p.vitals.can_see_sky = 0;
    p.vitals.light_level = 15;
    const ShelterDecision d2 = shelter_decide(p, nullptr, st);
    check(d2.act != ShelterAct::None && st.sheltering, "(f) still sheltering despite exposure flicker");

    // tick 3: day breaks → stop, unlatch.
    p.vitals.is_day = 1;
    const ShelterDecision d3 = shelter_decide(p, nullptr, st);
    check(d3.act == ShelterAct::None && !st.sheltering, "(f) day breaks → stop sheltering");
}

// ── lm == nullptr → WallUp (no map to find a wall in) ────────────────────────────────────────────
static void test_null_lm_wall_up() {
    std::puts("--- lm == nullptr → WallUp ---");
    sh::RawPerception p = make_perception(); make_night(p);
    set_hotbar(p, 1, kCobble);
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, nullptr, st);
    check(d.act == ShelterAct::WallUp,          "null lm → WallUp (default)");
    check(d.block_slot == 1u,                   "null lm → block_slot set");
}

// ── thunderstorm during the day also triggers sheltering (weather == 2 spawns mobs) ──────────────
static void test_thunder_triggers() {
    std::puts("--- thunderstorm (day) → shelter ---");
    sh::RawPerception p = make_perception();    // day
    p.vitals.weather = 2;                       // thunder → mobs spawn even by day
    set_hotbar(p, 0, kCobble);
    ShelterState st = fresh_state();
    const ShelterDecision d = shelter_decide(p, nullptr, st);
    check(d.act != ShelterAct::None,            "thunder by day → shelter (weather==2 counts as night)");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    sh::RawPerception day   = make_perception();                 set_hotbar(day, 0, kCobble);
    sh::RawPerception dig    = make_perception(); make_night(dig); set_hotbar(dig, 3, kCobble);
    sh::RawPerception wall   = make_perception(); make_night(wall); set_hotbar(wall, 2, kDirt);
    sh::RawPerception bed    = make_perception(); make_night(bed); set_hotbar(bed, 0, kCobble); bed.vitals.caps |= sh::caps::BED;
    sh::RawPerception noblk  = make_perception(); make_night(noblk);
    sh::LocalMapPayload& m = fresh_lm();
    set_walkable(m, kA, kA, kA);
    set_cat(m, kA + 1, kA, kA, bk::STONE);       // dig-in wall for the `dig` perception
    ShelterState st = fresh_state();

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += static_cast<int>(shelter_decide(day,   nullptr, st).act);
    sink += static_cast<int>(shelter_decide(dig,   &m,      st).act);
    sink += static_cast<int>(shelter_decide(wall,  nullptr, st).act);
    sink += static_cast<int>(shelter_decide(bed,   nullptr, st).act);
    sink += static_cast<int>(shelter_decide(noblk, nullptr, st).act);
    g_count = false;
    (void)sink;
    std::printf("  allocations across 5 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in shelter_decide (D-2)");
}

int main() {
    std::puts("=== voyager_shelter_test (SURVIVAL · SHELTER — survive the night: dig in / wall up) ===");

    test_day_none();
    test_night_dig_in();
    test_night_wall_up();
    test_night_has_bed_none();
    test_night_no_block_none();
    test_hysteresis();
    test_null_lm_wall_up();
    test_thunder_triggers();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_shelter_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_shelter_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
