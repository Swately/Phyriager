// apps/voyager_agent/tests/voyager_obtain_test.cpp
// OBTAIN — Phase B (the obtain executor) + Phase C (risk-weighted alternatives). CONSUMER work.
//
// Phase B (pure, no Minecraft) — obtain_execute maps the WorldGraph's Primitive → a command:
//   (a) Craft plan        → craft_item set
//   (b) Smelt plan        → smelt_item set
//   (c) Mine, ore in a localmap cell within reach → attack + request the best pickaxe (mine in place)
//   (j) Mine, held pickaxe nearly broken → retreat (anti-strand layer; move out, no mining attack)
//   (k) Mine, NO pickaxe owned → has_decision == false (defer; don't bare-hand an ore)
//   (d) Mine, ore NOT in sight, locate_y set, MineBranch → has_move toward a descent (DescendTo)
//   (d') MineDigDown + perceived LAVA below → does NOT dig straight down (honest; diverts to branch)
//   (d") MineDigDown + safe below → fast straight-down (pitch ≈ 89, no move)
//   (e) Hunt with a passive seen → move + attack (VAL_FIGHT)
//   (f) NoPlan → has_decision == false
//   (z) ZERO-ALLOC across N calls (D-2)
// Phase C (real WorldGraph, skipped if data absent) — plan_backward_cost + the risk WeightFn:
//   (h) goal raw_iron, stone pickaxe held, NO armour → wp.method == MineBranch (safe)
//   (i) same goal, FULL armour + water bucket        → wp.method == MineDigDown (fast) — the risk flip
#include "voyager/ItemIds.hpp"
#include "voyager/ProjectPaths.hpp"   // PHYRIAGER_DATA_VERSION — one place for the data version
#include "voyager/ObtainExecutor.hpp"
#include "voyager/WorldGraph.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/ShmChannels.hpp"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

// ── Global operator-new counter (D-2). ──
static long g_alloc_count = 0;
void* operator new(std::size_t n)               { ++g_alloc_count; return std::malloc(n ? n : 1); }
void* operator new[](std::size_t n)             { ++g_alloc_count; return std::malloc(n ? n : 1); }
void  operator delete(void* p) noexcept         { std::free(p); }
void  operator delete[](void* p) noexcept       { std::free(p); }
void  operator delete(void* p, std::size_t) noexcept   { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;

// Tier-ordered pickaxes (item_table_26.1.2.json) — the set the supervisor passes to obtain_execute.
static constexpr std::uint16_t kPickaxes[] = { 1478u /*wooden*/, 1255u /*stone*/, 660u /*iron*/,
                                               439u /*diamond*/, 878u /*netherite*/ };
static constexpr int kNPick = static_cast<int>(sizeof(kPickaxes) / sizeof(kPickaxes[0]));

// A big localmap lives in BSS (not the stack; allocated once, never in a measured loop).
static sh::LocalMapPayload g_lm;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

sh::RawPerception mk_perc() {
    sh::RawPerception p{}; std::memset(&p, 0, sizeof(p));
    p.px = 0.0f; p.py = 70.0f; p.pz = 0.0f; p.health = 20.0f; p.food = 20u;
    return p;
}
void add_inv(sh::RawPerception& p, std::uint16_t item_id, std::uint16_t count) {
    if (p.inv_count >= sh::RawPerception::kMaxInv) return;
    p.inv[p.inv_count].item_id = item_id; p.inv[p.inv_count].count = count; ++p.inv_count;
}
void set_mainhand(sh::RawPerception& p, std::uint16_t item_id, std::uint8_t dur_pct) {
    p.gear[0].item_id = item_id; p.gear[0].durability_pct = dur_pct; p.gear[0].slot_kind = 0u;
}
void lm_clear(sh::LocalMapPayload& lm) { std::memset(&lm, 0, sizeof(lm)); }
void lm_set(sh::LocalMapPayload& lm, int dx, int dy, int dz, std::uint8_t cat) {
    const int R = sh::localmap::kRMax, S = sh::localmap::kSide;
    const int lx = R + dx, ly = R + dy, lz = R + dz;
    if (lx < 0 || lx >= S || ly < 0 || ly >= S || lz < 0 || lz >= S) return;
    lm.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx] = cat;
}
// A FOV-fan first-hit: ray (row,col) hit `cat` at `dist` (mk_perc zeroes the fan = all-AIR misses).
void set_ray(sh::RawPerception& p, int row, int col, float dist, std::uint16_t cat) {
    auto& y = p.vision[row * sh::RawPerception::kVisCols + col];
    y.dist = dist; y.cat = cat; y.block_id = 0u;
}
// The fan cell ObtainExecutor::fan_cell_toward picks for a target `fwd` blocks straight ahead (+z) at
// feet level (eye ≈ 1.6 above feet, block centre +0.5). DERIVED from the fan constants so a kVisCols/
// kVisRows/kVisHalfV bump can never stale the obstruction fixtures again (ABI v4: 21×11 → cell (6,10)).
void toward_cell(int fwd, int& row, int& col) {
    using RP = sh::RawPerception;
    const double dy   = 0.5 - 1.6;                                     // block centre vs eye height
    const double poff = -std::atan2(dy, static_cast<double>(fwd)) * 180.0 / 3.141592653589793;
    col = static_cast<int>((0.0 / RP::kVisHalfH + 1.0) * (RP::kVisCols - 1) / 2.0 + 0.5);
    row = static_cast<int>((poff / RP::kVisHalfV + 1.0) * (RP::kVisRows - 1) / 2.0 + 0.5);
    if (col < 0) col = 0; else if (col >= RP::kVisCols) col = RP::kVisCols - 1;
    if (row < 0) row = 0; else if (row >= RP::kVisRows) row = RP::kVisRows - 1;
}
// Place a first-hit obstructor/target on the fan ray toward a `fwd`-blocks-ahead target (see toward_cell).
void set_ray_toward(sh::RawPerception& p, int fwd, float dist, std::uint16_t cat) {
    int row = 0, col = 0; toward_cell(fwd, row, col); set_ray(p, row, col, dist, cat);
}
} // namespace

void test_craft() {
    WorldPlan wp{}; wp.kind = Primitive::Craft; wp.result_item_id = 655u;   // iron_ingot id (any)
    ObtainState st{}; ObtainAct a = obtain_execute(wp, mk_perc(), nullptr, st, kPickaxes, kNPick);
    check(a.has_decision && a.craft_item == 655u, "(a) Craft plan → craft_item set");
    check(a.action_value == 50.0f /*VAL_MINE*/,   "(a) Craft action_value == VAL_MINE");
    check(a.smelt_item == 0u,                     "(a) Craft carries no smelt_item");
}

// (v) CRAFT VERIFICATION + escalation — the sterile-craft-loop fix. A craft is fire-and-forget over the
// SHM; the mod silently no-ops an unsatisfiable-HERE recipe (a 3x3/needs-table craft the agent, boxed in
// a 1-wide shaft, cannot place a table for). WITHOUT feedback the old Craft case re-emitted craft_item
// every tick FOREVER (the live stall: say="Crafting item #1255", atk/yaw/move=0, no replan). The fix
// commits, watches the result-count delta over a bounded window, and on a timeout DEFERS (cool down →
// relocate) then retries — mirrors mine_aim_locked's commit/dwell + the night verifier's bounded retry.
void test_craft_verify_escalation() {
    WorldPlan wp{}; wp.kind = Primitive::Craft; wp.result_item_id = 1255u;   // stone_pickaxe (the live loop)
    // The live case: 1 stone_pickaxe held, the keep-a-SPARE maintenance goal wants 2 → the craft targets
    // a SECOND one; boxed, the count never rises (the mod cannot place a table here).
    sh::RawPerception p0 = mk_perc(); add_inv(p0, 1255u, 1u);
    ObtainState st{};

    // (v) commit tick → still emits the craft (a fresh craft is attempted, not pre-emptively deferred).
    ObtainAct a = obtain_execute(wp, p0, nullptr, st, kPickaxes, kNPick);
    check(a.has_decision && a.craft_item == 1255u, "(v) craft commit tick → craft_item emitted");

    // (v) verify window with NO delta → emits for a bounded number of ticks, then DEFERS (escalates)
    // instead of re-emitting forever.
    bool deferred = false;
    for (int i = 0; i < obtain::kCraftVerifyDwell + 5; ++i) {
        ObtainAct r = obtain_execute(wp, p0, nullptr, st, kPickaxes, kNPick);
        if (!r.has_decision) { deferred = true; break; }
    }
    check(deferred, "(v) craft, no inventory delta → DEFERS after the verify window (no infinite re-emit)");

    // (v) cool-down: keeps deferring (the relocation window) rather than re-emitting the stuck craft.
    ObtainAct c = obtain_execute(wp, p0, nullptr, st, kPickaxes, kNPick);
    check(!c.has_decision, "(v) craft cool-down → still deferring (agent relocates)");

    // (v) after the full cool-down elapses it RE-ARMS (bounded retry, not a permanent give-up).
    ObtainAct re{};
    for (int i = 0; i < obtain::kCraftCooldown + 2; ++i)
        re = obtain_execute(wp, p0, nullptr, st, kPickaxes, kNPick);
    check(re.has_decision && re.craft_item == 1255u, "(v) craft re-arms after cool-down (bounded retry)");

    // (v) SUCCESS path: the result count rises during a verify window → keeps emitting AND clears the
    // commitment (a real in-flight craft is never falsely timed out).
    ObtainState su{};
    sh::RawPerception p1 = mk_perc(); add_inv(p1, 1255u, 1u);           // commit at count 1
    ObtainAct s0 = obtain_execute(wp, p1, nullptr, su, kPickaxes, kNPick);
    check(s0.has_decision && su.craft_item == 1255u, "(v) success-path: commit emits + arms the verifier");
    sh::RawPerception p2 = mk_perc(); add_inv(p2, 1255u, 2u);           // the craft LANDED (1 → 2)
    ObtainAct s1 = obtain_execute(wp, p2, nullptr, su, kPickaxes, kNPick);
    check(s1.has_decision && su.craft_item == 0u,
          "(v) success-path: a count delta clears the commitment (no false timeout)");
}

void test_smelt() {
    WorldPlan wp{}; wp.kind = Primitive::Smelt; wp.result_item_id = 655u;
    ObtainState st{}; ObtainAct a = obtain_execute(wp, mk_perc(), nullptr, st, kPickaxes, kNPick);
    check(a.has_decision && a.smelt_item == 655u, "(b) Smelt plan → smelt_item set");
    check(a.craft_item == 0u,                     "(b) Smelt carries no craft_item");
}

void test_mine_in_sight() {
    sh::RawPerception p = mk_perc();
    add_inv(p, 1255u, 1u);                       // a stone pickaxe in hotbar slot 0
    lm_clear(g_lm);
    lm_set(g_lm, 2, 0, 0, sh::block::ORE);       // an ORE cell 2 blocks away (within reach), LoS-seen
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::ORE;
    wp.tool_tier = 2u; wp.want_item_id = 1096u; wp.locate_y = 16;
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(a.has_decision && a.attack == 1u,      "(c) ore in a localmap cell ahead → mine in place (attack)");
    check(a.hold_slot == obtain::kHoldBestPickaxe,"(c) requests the best pickaxe in hand (0x40)");
    check(a.has_move == 0u,                      "(c) mines in place (no walk)");
}

void test_tool_guard_retreat() {
    sh::RawPerception p = mk_perc(); p.py = 30.0f;     // underground
    add_inv(p, 1255u, 1u);                             // owns a stone pickaxe...
    set_mainhand(p, 1255u, 5u);                        // ...held with only 5% durability (≤ critical 8)
    lm_clear(g_lm);
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::ORE;
    wp.tool_tier = 2u; wp.want_item_id = 1096u; wp.locate_y = 16;
    wp.method = static_cast<std::uint8_t>(ObtainMethod::MineBranch);
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    // The retreat hands the brain a dig-nav target UP (escape via the dig-aware A*), not a hardcoded pitch.
    check(a.has_decision && a.want_dig_nav && a.nav_target_y > static_cast<int>(p.py),
          "(j) held pickaxe nearly broken → dig-nav UP + out");
    check(std::strstr(a.say, "broken") != nullptr, "(j) says it is getting out");
}

void test_tool_guard_none() {
    sh::RawPerception p = mk_perc(); p.py = 30.0f;     // underground, EMPTY inventory (no pickaxe)
    lm_clear(g_lm);
    lm_set(g_lm, 2, 0, 0, sh::block::ORE);             // an ore right there — but no tool to break it
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::ORE;
    wp.tool_tier = 2u; wp.want_item_id = 1096u; wp.locate_y = 16;
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(!a.has_decision, "(k) no pickaxe owned → defer (don't bare-hand an ore)");
}

void test_mine_descend() {
    sh::RawPerception p = mk_perc(); p.py = 70.0f;     // surface, well above the iron band
    add_inv(p, 1255u, 1u);
    lm_clear(g_lm);                                    // no ore in sight
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::ORE;
    wp.tool_tier = 2u; wp.want_item_id = 1096u /*raw_iron → MineOre::Iron*/; wp.locate_y = 16;
    wp.method = static_cast<std::uint8_t>(ObtainMethod::MineBranch);
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    // MINING-NAV B: the descend is no longer a hardcoded pitch — it defers to the brain's dig-aware A*.
    check(a.has_decision && a.want_dig_nav,                  "(d) ore not in sight → dig-nav (dig-aware A*)");
    check(a.nav_target_y < static_cast<int>(p.py),          "(d) dig-nav target is DOWN toward the Y-band");
}

void test_mine_method_uniform() {
    // The descend STYLE (Branch vs DigDown) no longer changes the obtain output — both defer to the dig
    // -aware A* (want_dig_nav). The lava/honesty gate now lives in that A* (verified in localnav T15).
    sh::RawPerception p = mk_perc(); p.py = 70.0f;
    add_inv(p, 1255u, 1u);
    lm_clear(g_lm);
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::ORE;
    wp.tool_tier = 2u; wp.want_item_id = 1096u; wp.locate_y = 16;
    wp.method = static_cast<std::uint8_t>(ObtainMethod::MineDigDown);
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(a.has_decision && a.want_dig_nav && a.nav_target_y < static_cast<int>(p.py),
          "(d') Mine (any method) out of sight → dig-nav DOWN (lava-honesty is in the dig-A*)");
}

void test_mine_aim_no_spin() {
    // THE LIVE STALL (2026-07-10, brain15): mining cobblestone to descend, the agent was ENCLOSED in
    // stone at a pit floor. The OLD path re-picked the nearest FOV ray each tick and aimed RELATIVE to
    // the live yaw (yaw = p.yaw + column_offset); as the agent turned, the nearest fan column shifted, so
    // the emitted yaw tracked-and-re-rotated the player yaw = a rotational limit cycle (~-28°/perception
    // update, pitch clamped 90). The crosshair never dwelt on one block → break-progress reset → the
    // block below never broke → pos froze. FIX: commit a FIXED world cell + aim ABSOLUTELY → yaw-independent.
    auto mk_pit = [](float yaw) {
        sh::RawPerception p = mk_perc(); p.py = 101.0f; p.px = 1008.0f; p.pz = -1186.0f;
        p.yaw = yaw; p.pitch = 90.0f; return p;
    };
    lm_clear(g_lm);
    lm_set(g_lm, 0, -1, 0, sh::block::STONE);            // the floor block below the feet (the live case)
    lm_set(g_lm, 1, -1, 0, sh::block::STONE);            // + surrounding pit floor/walls (all stone)
    lm_set(g_lm, -1, -1, 0, sh::block::STONE);
    lm_set(g_lm, 0, -1, 1, sh::block::STONE);
    lm_set(g_lm, 0, -1, -1, sh::block::STONE);
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::STONE;
    wp.tool_tier = 0u; wp.want_item_id = 262u; wp.locate_y = 0;   // make torch: mine cobblestone (dig~Y0)

    // Two calls at very different player yaws, each also SEEING stone in the FOV fan (as in the live pit)
    // — the committed absolute aim must win over the fan AND be identical regardless of the player yaw.
    sh::RawPerception pa = mk_pit(25.0f);   add_inv(pa, 1478u, 1u); set_ray(pa, 2, 0, 1.6f, sh::block::STONE);
    sh::RawPerception pb = mk_pit(-123.0f); add_inv(pb, 1478u, 1u); set_ray(pb, 2, 0, 1.6f, sh::block::STONE);
    ObtainState sa{}; ObtainAct a = obtain_execute(wp, pa, &g_lm, sa, kPickaxes, kNPick);
    ObtainState sb{}; ObtainAct b = obtain_execute(wp, pb, &g_lm, sb, kPickaxes, kNPick);
    check(a.has_decision && a.attack == 1u, "(spin) enclosed in stone → mines in place (attack)");
    check(a.has_move == 0u,                 "(spin) mines in place (no walk)");
    check(a.hold_slot == obtain::kHoldBestPickaxe, "(spin) requests the best pickaxe in hand (0x40)");
    check(std::fabs(a.yaw - b.yaw) < 1.0f && std::fabs(a.pitch - b.pitch) < 1.0f,
          "(spin) emitted aim is INDEPENDENT of the player yaw (no rotational limit cycle)");
    check(std::fabs(a.pitch - 90.0f) < 1.0f, "(spin) nearest cell is the floor below → aims straight down");
    check(sa.mine_ty == static_cast<std::int32_t>(std::floor(pa.py)) - 1,
          "(spin) commits the floor WORLD cell (feet_y - 1)");
    check(sa.mine_aim_ticks > 0u, "(spin) holds the committed cell for a dwell (kMineAimDwell)");

    // Next tick, commitment still valid → HOLDS the same cell (stable aim), the dwell budget decrements.
    const std::uint16_t t0 = sa.mine_aim_ticks;
    ObtainAct a2 = obtain_execute(wp, pa, &g_lm, sa, kPickaxes, kNPick);
    check(a2.attack == 1u && std::fabs(a2.yaw - a.yaw) < 1.0f && std::fabs(a2.pitch - a.pitch) < 1.0f,
          "(spin) holds the committed cell across ticks (aim stays put)");
    check(sa.mine_aim_ticks == static_cast<std::uint16_t>(t0 - 1u), "(spin) dwell budget decrements while held");

    // Break the floor: that cell becomes AIR → the commitment RELEASES and re-commits the next stone
    // (the agent keeps mining/descending — it does not spin, does not freeze).
    const std::int32_t bx = sa.mine_tx, by = sa.mine_ty, bz = sa.mine_tz;   // the cell being broken
    lm_set(g_lm, 0, -1, 0, sh::block::AIR);
    ObtainAct a3 = obtain_execute(wp, pa, &g_lm, sa, kPickaxes, kNPick);
    check(a3.has_decision && a3.attack == 1u,
          "(spin) broken floor → releases + re-commits the next stone (keeps mining, no stall)");
    check(!(sa.mine_tx == bx && sa.mine_ty == by && sa.mine_tz == bz),
          "(spin) re-committed cell differs from the broken one");
}

// ── OBSTRUCTION CLEARING (line-of-action honesty) ────────────────────────────────────────────
// Geometry shared by (g1..g6): agent @(0,70,0) yaw=0 pitch=0 (MC forward = +z). A target cell 6
// blocks ahead (+z) is BEYOND the 4.5 strike reach; from the eye (~1.6 up) the ray toward it maps
// to the fan's toward-cell (toward_cell(6) — ABI v4 21×11 fan: row 6, col 10 ≈ +10.4° pitch offset).
void test_gather_clear_obstruction() {
    // (g1) a LOG trunk KNOWN in the localmap, leaves first-hit toward it → attack the LEAVES first.
    sh::RawPerception p = mk_perc();
    lm_clear(g_lm);
    lm_set(g_lm, 0, 0, 6, sh::block::LOG);              // trunk 6 ahead — known, beyond reach
    set_ray_toward(p, 6, 2.0f, sh::block::LEAVES);      // canopy leaves block the action ray at 2 m
    WorldPlan wp{}; wp.kind = Primitive::Gather; wp.gather_block_cat = sh::block::LOG;
    ObtainState st{};
    ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(a.has_decision && a.attack == 1u, "(g1) log behind leaves → attacks the LEAVES obstructor first");
    check(std::strstr(a.say, "Clearing") != nullptr,     "(g1) says it is clearing the way");
    check(a.pitch > 5.0f && a.pitch < 25.0f,             "(g1) aims DOWN the obstructor ray (toward-cell ≈ +11°)");
    check(a.has_move == 0u,                              "(g1) clears in place (steady aim)");
    // (g2) line CLEAR (the fan now first-hits the LOG itself, still beyond reach) → NEVER strike
    // toward the target from out of reach; defer so the approach path drives instead.
    sh::RawPerception p2 = mk_perc();
    set_ray_toward(p2, 6, 6.0f, sh::block::LOG);
    ObtainAct a2 = obtain_execute(wp, p2, &g_lm, st, kPickaxes, kNPick);
    check(!a2.has_decision, "(g2) line clear (target visible, out of reach) → defer to approach, no strike");
    // (g3) then the LOG: the trunk within reach → the normal direct gather strike takes the target.
    sh::RawPerception p3 = mk_perc();
    lm_clear(g_lm); lm_set(g_lm, 0, 0, 3, sh::block::LOG);
    ObtainAct a3 = obtain_execute(wp, p3, &g_lm, st, kPickaxes, kNPick);
    check(a3.has_decision && a3.attack == 1u && std::strstr(a3.say, "Gathering") != nullptr,
          "(g3) then the log: trunk in reach → the direct gather strike");
}

void test_mine_clear_obstruction() {
    // (g4) the mission's live case: surface stone KNOWN behind dirt, wooden pickaxe → dirt first.
    sh::RawPerception p = mk_perc();
    add_inv(p, 1478u, 1u);                              // a wooden pickaxe
    lm_clear(g_lm);
    lm_set(g_lm, 0, 0, 6, sh::block::STONE);            // a shallow stone face known 6 ahead
    set_ray_toward(p, 6, 2.0f, sh::block::SOLID);       // dirt is the first-hit toward it
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::STONE;
    wp.want_item_id = 262u; wp.locate_y = 0;            // cobblestone (locate_y 0 = surface stone)
    ObtainState st{};
    ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(a.has_decision && a.attack == 1u && std::strstr(a.say, "Clearing") != nullptr,
          "(g4) stone behind dirt + wooden pick → clears the dirt first");
}

void test_build_to_reach_trigger() {
    // (access) THE TRIGGER: a committed Mine target KNOWN 2..6 blocks ABOVE that cannot be struck in
    // place → obtain signals want_build_up (the brain then drives access_build_up = pillar/stair). The
    // live case: an iron ore in the cave CEILING the agent cannot reach. This is the branch that
    // REPLACES abandoning an unreachable-above target — fired ONLY by a committed target with a seen cell.
    sh::RawPerception p = mk_perc();                        // py=70
    add_inv(p, 1255u, 1u);                                  // a stone pickaxe (TOOL_OK)
    add_inv(p, 262u, 64u);                                  // cobblestone to build with
    lm_clear(g_lm);
    lm_set(g_lm, 0, 5, 0, sh::block::ORE);                  // an ORE cell 5 blocks straight UP (> 4.5 reach)
    WorldPlan wp{}; wp.kind = Primitive::Mine; wp.gather_block_cat = sh::block::ORE;
    wp.tool_tier = 2u; wp.want_item_id = 1096u; wp.locate_y = 16;
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(a.has_decision && a.want_build_up,
          "(access) ore 5 up + out of reach → want_build_up (BUILD-TO-REACH, not abandon/descend)");
    check(a.build_target_y == static_cast<std::int32_t>(std::floor(p.py)) + 5,
          "(access) build_target_y = the ore's world-y (feet + dy)");
    check(std::fabs(a.build_dir_x) < 0.01f && std::fabs(a.build_dir_z) < 0.01f,
          "(access) straight-overhead ore → zero horizontal bearing (pillar, not stair)");
    check(!a.want_dig_nav, "(access) build-to-reach ASCENDS to a seen cell — it is NOT a descend/dig-nav");

    // Contrast (a): an ore only 2 up is WITHIN reach → mined in place, NOT build-to-reach.
    sh::RawPerception p2 = mk_perc(); add_inv(p2, 1255u, 1u); add_inv(p2, 262u, 64u);
    lm_clear(g_lm); lm_set(g_lm, 0, 2, 0, sh::block::ORE);
    ObtainState st2{}; ObtainAct a2 = obtain_execute(wp, p2, &g_lm, st2, kPickaxes, kNPick);
    check(a2.has_decision && a2.attack == 1u && !a2.want_build_up,
          "(access) ore within reach (2 up) → mined in place, NOT build-to-reach (fires only when unreachable)");

    // Contrast (b): an ore below/aside never arms build-to-reach (goal-GEOMETRY gated, not any wander).
    sh::RawPerception p3 = mk_perc(); add_inv(p3, 1255u, 1u);
    lm_clear(g_lm); lm_set(g_lm, 0, -3, 5, sh::block::ORE);
    ObtainState st3{}; ObtainAct a3 = obtain_execute(wp, p3, &g_lm, st3, kPickaxes, kNPick);
    check(!a3.want_build_up, "(access) ore below/aside → never build-to-reach (only a committed ABOVE target)");
}

void test_clear_tool_gate() {
    // (g5) a STONE obstructor with NO pickaxe → no bare-hand stone clearing (tool-tier honest).
    sh::RawPerception p = mk_perc();                    // empty inventory
    lm_clear(g_lm);
    lm_set(g_lm, 0, 0, 6, sh::block::LOG);
    set_ray_toward(p, 6, 2.0f, sh::block::STONE);       // a stone shelf blocks the way
    WorldPlan wp{}; wp.kind = Primitive::Gather; wp.gather_block_cat = sh::block::LOG;
    ObtainState st{};
    ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(!a.has_decision, "(g5) stone obstructor + NO pickaxe → no clearing (tool-tier honest), defer");
}

void test_clear_budget() {
    // (g6) the budget bounds clearing per target — never strip-mine the forest.
    sh::RawPerception p = mk_perc();
    lm_clear(g_lm);
    lm_set(g_lm, 0, 0, 6, sh::block::LOG);
    set_ray_toward(p, 6, 2.0f, sh::block::LEAVES);
    WorldPlan wp{}; wp.kind = Primitive::Gather; wp.gather_block_cat = sh::block::LOG;
    ObtainState st{};
    int drove = 0;
    for (int i = 0; i < 500; ++i) {
        ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
        if (!a.has_decision) break;
        ++drove;
    }
    check(drove == static_cast<int>(obtain::kObstructTicks),
          "(g6) clearing is budget-bounded per target (kObstructTicks, then stop)");
    ObtainAct a = obtain_execute(wp, p, &g_lm, st, kPickaxes, kNPick);
    check(!a.has_decision, "(g6) budget exhausted → defer (approach/explore takes the tick)");
}

void test_hunt() {
    sh::RawPerception p = mk_perc();                 // empty inv → food deficit → huntcook hunts
    p.entity_count = 1; p.entities[0].cat = static_cast<std::uint8_t>(sh::ent::PASSIVE);
    p.entities[0].dx = 0.0f; p.entities[0].dy = 0.0f; p.entities[0].dz = 4.0f;
    WorldPlan wp{}; wp.kind = Primitive::Hunt; wp.mob_id = 0u; wp.want_item_id = 699u /*leather*/;
    ObtainState st{}; ObtainAct a = obtain_execute(wp, p, nullptr, st, kPickaxes, kNPick);
    check(a.has_decision && a.has_move == 1u && a.attack == 1u, "(e) Hunt: a passive seen → move + attack");
    check(a.action_value == 45.0f /*VAL_FIGHT*/,               "(e) Hunt action_value == VAL_FIGHT");
}

void test_noplan() {
    WorldPlan wp{}; wp.kind = Primitive::NoPlan;
    ObtainState st{}; ObtainAct a = obtain_execute(wp, mk_perc(), nullptr, st, kPickaxes, kNPick);
    check(!a.has_decision, "(f) NoPlan → has_decision == false (defer to explore)");
}

void test_zero_alloc() {
    sh::RawPerception craft = mk_perc();
    sh::RawPerception mineI = mk_perc(); add_inv(mineI, 1255u, 1u);
    sh::RawPerception hunt  = mk_perc(); hunt.entity_count = 1;
    hunt.entities[0].cat = static_cast<std::uint8_t>(sh::ent::PASSIVE); hunt.entities[0].dz = 4.0f;
    lm_clear(g_lm); lm_set(g_lm, 0, -1, 0, sh::block::STONE);
    WorldPlan wc{}; wc.kind = Primitive::Craft; wc.result_item_id = 655u;
    WorldPlan ws{}; ws.kind = Primitive::Smelt; ws.result_item_id = 655u;
    WorldPlan wm{}; wm.kind = Primitive::Mine; wm.gather_block_cat = sh::block::ORE; wm.want_item_id = 1096u;
        wm.locate_y = 16; wm.method = static_cast<std::uint8_t>(ObtainMethod::MineDigDown);
    WorldPlan wh{}; wh.kind = Primitive::Hunt;
    WorldPlan wn{}; wn.kind = Primitive::NoPlan;

    ObtainState s1{}, s2{}, s3{}, s4{}, s5{};
    const long before = g_alloc_count;
    for (int i = 0; i < 2000; ++i) {
        volatile auto a = obtain_execute(wc, craft, &g_lm, s1, kPickaxes, kNPick);
        volatile auto b = obtain_execute(ws, craft, &g_lm, s2, kPickaxes, kNPick);
        volatile auto c = obtain_execute(wm, mineI, &g_lm, s3, kPickaxes, kNPick);
        volatile auto d = obtain_execute(wh, hunt,  &g_lm, s4, kPickaxes, kNPick);
        volatile auto e = obtain_execute(wn, craft, &g_lm, s5, kPickaxes, kNPick);
        (void)a; (void)b; (void)c; (void)d; (void)e;
    }
    check(g_alloc_count - before == 0, "(z) obtain_execute makes ZERO heap allocations (D-2)");
}

// ── Phase C: the risk-weighted alternatives over the REAL WorldGraph (skipped if data absent). ──
void test_risk_pick() {
    ItemTable items; RecipeBook recipes;
    const char* dir = std::getenv("PHYRIAGER_DATA_DIR");
    if (!dir) dir = paths::data_dir();
    char itp[640], rcp[640];
    std::snprintf(itp, sizeof(itp), "%s/item_table_" PHYRIAGER_DATA_VERSION ".json", dir);
    std::snprintf(rcp, sizeof(rcp), "%s/recipes_" PHYRIAGER_DATA_VERSION ".json", dir);
    if (!items.load(itp) || !recipes.load(rcp, items)) {
        std::printf("  [Phase C] data absent — skipping the live risk-pick test (Phase B still gates it)\n");
        return;
    }
    WorldGraph wg;
    if (!wg.build(items, recipes, dir)) { std::printf("  [Phase C] WorldGraph.build failed — skip\n"); return; }

    const std::uint16_t raw_iron = items.id_of("raw_iron");
    const std::uint16_t stone_pick = items.id_of("stone_pickaxe");
    const std::uint16_t water_bkt  = items.id_of("water_bucket");
    if (raw_iron == ItemTable::kInvalidId || stone_pick == ItemTable::kInvalidId) {
        std::printf("  [Phase C] raw_iron/stone_pickaxe absent — skip\n"); return;
    }

    // Fresh agent: a stone pickaxe (so Mine is the plan), NO armour, no water → prefer the SAFE branch.
    sh::RawPerception fresh = mk_perc();
    add_inv(fresh, stone_pick, 1u);
    const WorldPlan wf = wg.plan(fresh, raw_iron);
    std::printf("  [Phase C] fresh: kind=%d method=%u digest=\"%s\"\n",
                static_cast<int>(wf.kind), static_cast<unsigned>(wf.method), wf.digest);
    check(wf.kind == Primitive::Mine, "(h) goal raw_iron + stone pickaxe → plan is Mine");
    check(wf.method == static_cast<std::uint8_t>(ObtainMethod::MineBranch),
          "(h) fresh / no armour → risk pick = MineBranch (safe)");

    // Well-equipped: full armour + a water bucket → the fast dig-down becomes the cheapest.
    sh::RawPerception eq = mk_perc();
    add_inv(eq, stone_pick, 1u);
    if (water_bkt != ItemTable::kInvalidId) add_inv(eq, water_bkt, 1u);
    eq.vitals.armor = 20;                              // full armour points on the HUD
    const WorldPlan we = wg.plan(eq, raw_iron);
    std::printf("  [Phase C] equipped: kind=%d method=%u digest=\"%s\"\n",
                static_cast<int>(we.kind), static_cast<unsigned>(we.method), we.digest);
    check(we.kind == Primitive::Mine, "(i) goal raw_iron + stone pickaxe → plan is Mine (equipped)");
    check(we.method == static_cast<std::uint8_t>(ObtainMethod::MineDigDown),
          "(i) full armour + water → risk pick flips to MineDigDown (fast) — plan_backward_cost works");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_obtain_test (OBTAIN — Phase B executor + Phase C risk pick) ===");
    test_craft();
    test_craft_verify_escalation();
    test_smelt();
    test_mine_in_sight();
    test_tool_guard_retreat();
    test_tool_guard_none();
    test_mine_descend();
    test_mine_method_uniform();
    test_mine_aim_no_spin();
    test_gather_clear_obstruction();
    test_mine_clear_obstruction();
    test_build_to_reach_trigger();
    test_clear_tool_gate();
    test_clear_budget();
    test_hunt();
    test_noplan();
    test_zero_alloc();
    test_risk_pick();
    if (failures == 0) { std::puts("\nvoyager_obtain_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_obtain_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
