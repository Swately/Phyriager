// apps/voyager_agent/tests/voyager_mining_test.cpp
// LOOPS · MP-4 — MINING & RESOURCE DESCENT unit tests (PHYRIAGER_MP4_MINING_DESCENT_HANDOFF gates).
//
// Builds synthetic RawPerception (HUD + inventory) + LocalMapPayload fixtures and verifies the pure
// decision function mining_decide():
//   (a) goal=diamond, agent at y10              → DescendTo, target_y ≈ -59, urgency == MINE
//   (b) at depth, clear ahead                   → BranchMine a safe heading (the facing)
//   (c) a lava cell ahead in the localmap       → BranchMine RE-ROUTES (does not mine into lava)
//   (d) inventory full                          → ReturnUp (latches `returning`)
//   (e) stock satisfied (>= target_count held)  → None
// plus: no campaign → None; the baked resource_depth bands; the supervisor item→ore mapping; the
// returning-latch hysteresis; lm == nullptr → still descends/branches toward the facing. Zero-alloc
// verified by a global operator-new counter (D-2, measured not assumed). No Ollama, no SHM, no
// Minecraft — pure data-structure tests.
#include "voyager/ItemIds.hpp"
#include "voyager/Mining.hpp"
#include "voyager/ShmChannels.hpp"

#include <cmath>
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

// Stand-in item ids (real item_table_26.1.2.json indices for the campaign; filler is any non-zero id).
const std::uint16_t kDiamond = item_ids::id_by_name("diamond");   // mine_item::DIAMOND
constexpr std::uint16_t kFiller  = 999u;   // arbitrary non-diamond inventory junk (cobblestone-ish)

// Perception with the player at (0,py,0), a given yaw, nothing held (held_cat 0 → tool-low never fires).
sh::RawPerception make_p(float py, float yaw) {
    sh::RawPerception p{};
    p.health = 20.0f; p.food = 20u;
    p.px = 0.0f; p.py = py; p.pz = 0.0f;
    p.yaw = yaw; p.pitch = 0.0f;
    p.vitals.held_cat        = 0;
    p.vitals.held_durability = -1;     // N/A
    p.vitals.can_see_sky     = 0;
    return p;
}

MineState diamond_campaign(std::uint16_t want = 3u) {
    MineState st;
    st.target_ore   = static_cast<std::uint16_t>(MineOre::Diamond);
    st.target_count = want;
    return st;
}

void set_inv(sh::RawPerception& p, int slot, std::uint16_t id, std::uint16_t count = 1u) {
    p.inv[slot].item_id = id;
    p.inv[slot].count   = count;
}

// Reusable localmap in BSS (235 KB — keep it off the stack). Reset to all-UNKNOWN, then configure.
static sh::LocalMapPayload g_lm;
inline std::size_t cell_of(int lx, int ly, int lz) {
    return (static_cast<std::size_t>(ly) * lm::kSide + lz) * lm::kSide + lx;
}
sh::LocalMapPayload& fresh_lm() {
    std::memset(&g_lm, 0, sizeof(g_lm));     // all cells UNKNOWN(0)
    g_lm.active_r = lm::kRMax;
    return g_lm;
}
void set_cat(sh::LocalMapPayload& m, int lx, int ly, int lz, std::uint8_t cat) {
    m.cell[cell_of(lx, ly, lz)] = cat;
}
constexpr int kA = lm::kRMax;   // agent local coord on each axis

}  // namespace

// ── (a) goal=diamond, agent at y10 → DescendTo y ≈ -59 ───────────────────────────────────────────
static void test_descend_to_band() {
    std::puts("--- (a) diamond @ y10 → DescendTo y≈-59 ---");
    sh::RawPerception p = make_p(10.0f, 0.0f);   // facing +z
    MineState st = diamond_campaign();
    const MineDecision d = mining_decide(p, nullptr, st);
    std::printf("  (a) act=%s target_y=%.1f urg=%.1f dir=(%.2f,%.2f)\n", mine_act_name(d.act),
                static_cast<double>(d.target_y), static_cast<double>(d.urgency),
                static_cast<double>(d.dir_x), static_cast<double>(d.dir_z));
    check(d.act == MineAct::DescendTo,                 "(a) act == DescendTo (above the diamond band)");
    check(std::fabs(d.target_y - (-59.0f)) < 0.5f,     "(a) target_y ≈ -59 (resource_depth diamond)");
    check(d.urgency == mine_urg::MINE,                 "(a) urgency == MINE");
}

// ── (b) at depth, clear ahead → BranchMine the facing ────────────────────────────────────────────
static void test_branch_at_depth() {
    std::puts("--- (b) at depth, clear → BranchMine ---");
    sh::RawPerception p = make_p(-59.0f, 0.0f);   // at the band, facing +z
    sh::LocalMapPayload& m = fresh_lm();
    m.cell[cell_of(kA, kA, kA)] = lm::kWalkable;  // agent stands here (rest UNKNOWN ahead → fine to tunnel)
    MineState st = diamond_campaign();
    const MineDecision d = mining_decide(p, &m, st);
    std::printf("  (b) act=%s dir=(%.2f,%.2f) urg=%.1f\n", mine_act_name(d.act),
                static_cast<double>(d.dir_x), static_cast<double>(d.dir_z),
                static_cast<double>(d.urgency));
    check(d.act == MineAct::BranchMine,                "(b) act == BranchMine (within the band)");
    check(d.dir_z > 0.5f && std::fabs(d.dir_x) < 0.5f, "(b) heading aligns with the +z facing");
    check(d.urgency == mine_urg::MINE,                 "(b) urgency == MINE");
}

// ── (c) a lava cell directly ahead → BranchMine re-routes (does NOT dig into the lava) ────────────
static void test_lava_reroute() {
    std::puts("--- (c) lava ahead → BranchMine re-routes ---");
    sh::RawPerception p = make_p(-59.0f, -90.0f);   // yaw -90 → facing +x
    sh::LocalMapPayload& m = fresh_lm();
    m.cell[cell_of(kA, kA, kA)] = lm::kWalkable;
    set_cat(m, kA + 1, kA, kA, bk::LAVA);           // LAVA one step ahead (+x), at body level
    MineState st = diamond_campaign();
    const MineDecision d = mining_decide(p, &m, st);
    // The cell the chosen heading would dig into (one step out, body level) must NOT be lava.
    const int hx = (d.dir_x > 0.5f) ? 1 : (d.dir_x < -0.5f ? -1 : 0);
    const int hz = (d.dir_z > 0.5f) ? 1 : (d.dir_z < -0.5f ? -1 : 0);
    const std::uint8_t tgt = m.cell[cell_of(kA + hx, kA, kA + hz)] & lm::kCatMask;
    std::printf("  (c) act=%s dir=(%.2f,%.2f) → target cat=%u (lava=%u)\n", mine_act_name(d.act),
                static_cast<double>(d.dir_x), static_cast<double>(d.dir_z), tgt, bk::LAVA);
    check(d.act == MineAct::BranchMine,                "(c) still BranchMine (a safe heading exists)");
    check(!(hx == 1 && hz == 0),                       "(c) heading is NOT +x (the lava direction)");
    check(tgt != bk::LAVA,                             "(c) chosen tunnel cell is not perceived lava");
}

// ── (d) inventory full → ReturnUp ────────────────────────────────────────────────────────────────
static void test_inventory_full_return() {
    std::puts("--- (d) inventory full → ReturnUp ---");
    sh::RawPerception p = make_p(-59.0f, 0.0f);     // at depth
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i) set_inv(p, i, kFiller, 64u);  // every slot full
    MineState st = diamond_campaign();
    const MineDecision d = mining_decide(p, nullptr, st);
    std::printf("  (d) act=%s urg=%.1f returning=%u\n", mine_act_name(d.act),
                static_cast<double>(d.urgency), st.returning);
    check(d.act == MineAct::ReturnUp,                  "(d) act == ReturnUp (no free inventory slot)");
    check(d.urgency == mine_urg::MINE,                 "(d) urgency == MINE");
    check(st.returning == 1u,                          "(d) `returning` latch set");
}

// ── (e) stock satisfied → None ───────────────────────────────────────────────────────────────────
static void test_stock_satisfied_none() {
    std::puts("--- (e) stock satisfied → None ---");
    sh::RawPerception p = make_p(-59.0f, 0.0f);
    set_inv(p, 0, kDiamond, 3u);                    // 3 diamonds held, target_count = 3 → satisfied
    MineState st = diamond_campaign(3u);
    const MineDecision d = mining_decide(p, nullptr, st);
    std::printf("  (e) act=%s urg=%.1f\n", mine_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == MineAct::None,                      "(e) act == None (diamond stock met)");
    check(d.urgency == 0.0f,                           "(e) urgency == 0");
}

// ── no campaign set → None ───────────────────────────────────────────────────────────────────────
static void test_no_campaign_none() {
    std::puts("--- no campaign → None ---");
    sh::RawPerception p = make_p(10.0f, 0.0f);
    MineState st;   // target_ore = 0 (None)
    const MineDecision d = mining_decide(p, nullptr, st);
    check(d.act == MineAct::None && d.urgency == 0.0f, "no target_ore → None");
}

// ── baked resource_depth bands + supervisor item→ore mapping ─────────────────────────────────────
static void test_depth_and_mapping() {
    std::puts("--- resource_depth bands + item→ore mapping ---");
    check(std::fabs(mine_target_y(MineOre::Diamond) - (-59.0f)) < 0.5f, "diamond band ≈ -59");
    check(std::fabs(mine_target_y(MineOre::Iron)    -  (16.0f)) < 0.5f, "iron band ≈ 16");
    check(std::fabs(mine_target_y(MineOre::Coal)    -  (96.0f)) < 0.5f, "coal band ≈ 96");
    check(mine_ore_for_item(428u)  == MineOre::Diamond,  "item 428 (diamond) → Diamond");
    check(mine_ore_for_item(1096u) == MineOre::Iron,     "item 1096 (raw_iron) → Iron");
    check(mine_ore_for_item(655u)  == MineOre::Iron,     "item 655 (iron_ingot) → Iron");
    check(mine_ore_for_item(253u)  == MineOre::Coal,     "item 253 (coal) → Coal");
    check(mine_ore_for_item(7777u) == MineOre::None,     "unknown item → None");
    check(mine_product_item(MineOre::Diamond) == 428u,   "diamond product item == 428");
    // The exported registry carries the three handoff ores.
    check(kMineGoalsCount == 3,                          "kMineGoals has 3 standing goals");
    check(mine_goals()[0].kind == MaintainKind::ProcessRaw,"kMineGoals are ProcessRaw goals");
}

// ── returning-latch hysteresis: keep ascending until surfaced AND emptied ────────────────────────
static void test_returning_hysteresis() {
    std::puts("--- returning latch hysteresis ---");
    // tick 1: at depth, full → ReturnUp, latch set.
    sh::RawPerception p = make_p(-59.0f, 0.0f);
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i) set_inv(p, i, kFiller, 64u);
    MineState st = diamond_campaign();
    const MineDecision d1 = mining_decide(p, nullptr, st);
    check(d1.act == MineAct::ReturnUp && st.returning == 1u, "(h) full underground → ReturnUp + latch");

    // tick 2: a slot freed (no longer full) but STILL underground → latch keeps it ascending.
    p.inv[0].item_id = 0u; p.inv[0].count = 0u;     // one free slot now
    const MineDecision d2 = mining_decide(p, nullptr, st);
    check(d2.act == MineAct::ReturnUp && st.returning == 1u, "(h) still underground → keep ReturnUp");

    // tick 3: surfaced (py high + sky) AND not full → unlatch, resume the campaign (DescendTo again).
    p.py = 64.0f; p.vitals.can_see_sky = 1;
    const MineDecision d3 = mining_decide(p, nullptr, st);
    check(st.returning == 0u && d3.act != MineAct::ReturnUp, "(h) surfaced + emptied → unlatch + resume");
}

// ── lm == nullptr → still descends toward the facing (no perceived hazard to route around) ───────
static void test_null_lm_descends() {
    std::puts("--- lm == nullptr → DescendTo facing ---");
    sh::RawPerception p = make_p(20.0f, 0.0f);
    MineState st = diamond_campaign();
    const MineDecision d = mining_decide(p, nullptr, st);
    check(d.act == MineAct::DescendTo, "null lm → DescendTo (UNKNOWN is not danger — honest)");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    sh::RawPerception descend = make_p(10.0f, 0.0f);
    sh::RawPerception branch  = make_p(-59.0f, 0.0f);
    sh::RawPerception lava    = make_p(-59.0f, -90.0f);
    sh::RawPerception full    = make_p(-59.0f, 0.0f);
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i) set_inv(full, i, kFiller, 64u);
    sh::RawPerception done    = make_p(-59.0f, 0.0f); set_inv(done, 0, kDiamond, 3u);

    sh::LocalMapPayload& m = fresh_lm();
    m.cell[cell_of(kA, kA, kA)] = lm::kWalkable;
    set_cat(m, kA + 1, kA, kA, bk::LAVA);

    MineState st = diamond_campaign();

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += static_cast<int>(mining_decide(descend, nullptr, st).act);
    sink += static_cast<int>(mining_decide(branch,  &m,      st).act);
    sink += static_cast<int>(mining_decide(lava,    &m,      st).act);
    sink += static_cast<int>(mining_decide(full,    &m,      st).act);
    sink += static_cast<int>(mining_decide(done,    &m,      st).act);
    g_count = false;
    (void)sink;
    std::printf("  allocations across 5 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in mining_decide (D-2)");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_mining_test (LOOPS · MP-4 — mining & resource descent) ===");

    test_descend_to_band();
    test_branch_at_depth();
    test_lava_reroute();
    test_inventory_full_return();
    test_stock_satisfied_none();
    test_no_campaign_none();
    test_depth_and_mapping();
    test_returning_hysteresis();
    test_null_lm_descends();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_mining_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_mining_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
