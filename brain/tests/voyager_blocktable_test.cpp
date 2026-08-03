// apps/voyager_agent/tests/voyager_blocktable_test.cpp
// FR-PHYRIAGER-10 (brain) — fine block identity + chop-aim unit tests.
//
// T1 — BlockTable loads the real JSON: block_name(639)=="oak_log", block_name(638)=="oak_leaves",
//      block_props(351 diamond_ore).tier=="iron"/.mine=="pickaxe", block_props(958 stone).mine=="pickaxe".
// T2 — CHOP-AIM picks the LOG ray (not a closer LEAVES ray) and aims down the exact grid offset.
// T3 — no on-target ray within attack reach → pick_chop_ray returns false (approach, don't hit air).
// T4 — fine block_id preference: with a target_block_id, the exact match wins over a closer ray.
// T5 — block_id == 0 (beyond discern distance) still chops by coarse cat (the mod gates id by range).
//
// No Ollama, no SHM transport, no Minecraft — pure logic over RawPerception PODs.
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/BlockTable.hpp"
#include "voyager/ShmDataTap.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>   // std::getenv
#include <cstring>
#include <cmath>

using namespace phyriad::voyager;
namespace bk = phyriad::voyager::shm::block;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Fill a fan with a uniform background (LEAVES at `bgDist`), then a caller can overwrite cells.
void fill_fan(shm::RawPerception& p, std::uint16_t bgCat, float bgDist) {
    std::memset(&p, 0, sizeof(p));
    p.yaw = 90.0f; p.pitch = 0.0f;
    for (int i = 0; i < shm::RawPerception::kVisRays; ++i) {
        p.vision[i].dist = bgDist;
        p.vision[i].cat  = bgCat;
        p.vision[i].block_id = 0u;
    }
}
inline int cell(int r, int c) { return r * shm::RawPerception::kVisCols + c; }
} // namespace

// T1 — BlockTable load + queries (real file; skip gracefully if absent).
static void test_T1_blocktable_load() {
    BlockTable bt;
    const char* env = std::getenv("PHYRIAGER_BLOCKTABLE_JSON");
    const char* path = env ? env : paths::temp_data_file("block_table");
    const bool ok = bt.load(path);
    if (!ok) {
        std::printf("  T1: block table not found at '%s' — skipping (chop-aim tests below still run)\n", path);
        check(std::strcmp(bt.block_name(639), "") == 0, "T1a: unloaded → block_name is empty (degrade)");
        return;
    }
    std::printf("  T1: loaded %u blocks\n", bt.count());
    check(std::strcmp(bt.block_name(639), "oak_log") == 0,    "T1a: block_name(639) == oak_log");
    check(std::strcmp(bt.block_name(638), "oak_leaves") == 0, "T1b: block_name(638) == oak_leaves");

    const BlockProps dia = bt.block_props(351);   // diamond_ore
    check(dia.valid, "T1c: diamond_ore props valid");
    check(std::strcmp(BlockTable::tier_name(dia.tier), "iron") == 0,
          "T1d: block_props(351 diamond_ore).tier == iron (needs an iron pickaxe)");
    check(std::strcmp(BlockTable::mine_name(dia.mine), "pickaxe") == 0,
          "T1e: block_props(351 diamond_ore).mine == pickaxe");

    const BlockProps stone = bt.block_props(958);  // stone
    check(std::strcmp(BlockTable::mine_name(stone.mine), "pickaxe") == 0,
          "T1f: block_props(958 stone).mine == pickaxe");
    check(stone.tier == MineTier::None, "T1g: stone.tier == none (any pickaxe tier harvests it)");

    const BlockProps log = bt.block_props(639);    // oak_log
    check(std::strcmp(BlockTable::mine_name(log.mine), "axe") == 0,
          "T1h: block_props(639 oak_log).mine == axe");
    std::printf("  T1 diamond_ore: mine=%s tier=%s | oak_log: mine=%s tier=%s\n",
                BlockTable::mine_name(dia.mine), BlockTable::tier_name(dia.tier),
                BlockTable::mine_name(log.mine), BlockTable::tier_name(log.tier));
}

// T2 — chop-aim picks the LOG ray over a closer LEAVES ray + aims down the exact grid offset.
static void test_T2_chop_aim_picks_log() {
    shm::RawPerception p;
    fill_fan(p, bk::LEAVES, /*bgDist=*/2.0f);   // leaves everywhere at 2 m (closer than the log)
    // One LOG ray at (row 1, col 7), dist 3.0, block_id 639 (oak_log).
    const int R = 1, C = 7;
    p.vision[cell(R, C)].cat = bk::LOG;
    p.vision[cell(R, C)].dist = 3.0f;
    p.vision[cell(R, C)].block_id = 639u;

    int r = -1, c = -1; float d = 0.0f;
    const bool got = pick_chop_ray(p, bk::LOG, /*target_block_id=*/0u, 4.5f, &r, &c, &d);
    check(got, "T2a: a LOG ray within reach is found");
    check(r == R && c == C, "T2b: chop-aim picks the LOG ray, NOT a closer leaves ray (cat filter)");
    check(std::fabs(d - 3.0f) < 1e-3f, "T2c: reports the LOG ray distance");

    // aim_at_ray writes the EXACT grid-offset angles.
    ShmBrainCtx ctx{};
    ctx.perception = p; ctx.have_perception = true;
    aim_at_ray(&ctx, r, c);
    using RP = shm::RawPerception;
    const float expYaw   = p.yaw   + static_cast<float>(RP::kVisHalfH * (2.0 * C / (RP::kVisCols - 1) - 1.0));
    const float expPitch = p.pitch + static_cast<float>(RP::kVisHalfV * (2.0 * R / (RP::kVisRows - 1) - 1.0));
    check(std::fabs(ctx.command.yaw   - expYaw)   < 1e-3f, "T2d: command.yaw aims down the LOG ray column");
    check(std::fabs(ctx.command.pitch - expPitch) < 1e-3f, "T2e: command.pitch aims down the LOG ray row");
    std::printf("  T2 aim: yaw=%.2f (exp %.2f) pitch=%.2f (exp %.2f)\n",
                static_cast<double>(ctx.command.yaw), static_cast<double>(expYaw),
                static_cast<double>(ctx.command.pitch), static_cast<double>(expPitch));
}

// T3 — LOG only beyond reach → no chop (approach instead).
static void test_T3_out_of_reach() {
    shm::RawPerception p;
    fill_fan(p, bk::LEAVES, 2.0f);              // leaves in reach (but wrong cat)
    p.vision[cell(2, 5)].cat = bk::LOG;
    p.vision[cell(2, 5)].dist = 10.0f;          // LOG 10 m away — beyond the 4.5 m reach
    p.vision[cell(2, 5)].block_id = 639u;

    int r, c; float d;
    const bool got = pick_chop_ray(p, bk::LOG, 0u, 4.5f, &r, &c, &d);
    check(!got, "T3a: a LOG beyond attack reach is NOT chopped (the agent approaches, not hits air)");
}

// T4 — fine block_id preference: exact id wins over a closer non-matching ray.
static void test_T4_fine_id_preference() {
    shm::RawPerception p;
    fill_fan(p, bk::AIR, 96.0f);                // empty background (open)
    // Ray A: closer (dist 2), cat LOG, block_id 6 (some other log species).
    p.vision[cell(2, 4)].cat = bk::LOG; p.vision[cell(2, 4)].dist = 2.0f; p.vision[cell(2, 4)].block_id = 6u;
    // Ray B: farther (dist 3), cat LOG, block_id 639 (oak_log — the exact target).
    p.vision[cell(1, 6)].cat = bk::LOG; p.vision[cell(1, 6)].dist = 3.0f; p.vision[cell(1, 6)].block_id = 639u;

    int r, c; float d;
    const bool got = pick_chop_ray(p, bk::LOG, /*target_block_id=*/639u, 4.5f, &r, &c, &d);
    check(got, "T4a: an on-target ray is found");
    check(r == 1 && c == 6, "T4b: the exact block_id match (639) wins over a closer non-matching LOG ray");

    // Without a target_block_id, the CLOSEST on-target ray wins (cat-only).
    const bool got2 = pick_chop_ray(p, bk::LOG, /*target_block_id=*/0u, 4.5f, &r, &c, &d);
    check(got2 && r == 2 && c == 4, "T4c: cat-only mode picks the CLOSEST LOG ray");
}

// T5 — block_id 0 (beyond discern) still chops by coarse cat.
static void test_T5_coarse_when_id_zero() {
    shm::RawPerception p;
    fill_fan(p, bk::AIR, 96.0f);
    p.vision[cell(2, 5)].cat = bk::LOG; p.vision[cell(2, 5)].dist = 3.0f; p.vision[cell(2, 5)].block_id = 0u;
    int r, c; float d;
    const bool got = pick_chop_ray(p, bk::LOG, 0u, 4.5f, &r, &c, &d);
    check(got && r == 2 && c == 5,
          "T5a: a LOG ray with block_id=0 (beyond discern) still chops by coarse cat");
}

int main() {
    std::puts("=== voyager_blocktable_test (FR-PHYRIAGER-10 fine identity + chop-aim) ===");
    test_T1_blocktable_load();
    test_T2_chop_aim_picks_log();
    test_T3_out_of_reach();
    test_T4_fine_id_preference();
    test_T5_coarse_when_id_zero();
    if (failures == 0) {
        std::puts("\nvoyager_blocktable_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_blocktable_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
