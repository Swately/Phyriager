// apps/voyager_agent/tests/voyager_maintenance_test.cpp
// MP-0 — select_maintenance_goal (the spine selector). Pure logic over PODs. Asserts:
//   T1  a goal with the item ABSENT → unsatisfied → selected.
//   T2  the item present (count >= min) → satisfied → not selected.
//   T3  a durable present but WORN below min_durability_pct → unsatisfied (replace before break).
//   T4  two unsatisfied goals → the HIGHER priority wins.
//   T5  FoodStock: count < min_count → unsatisfied; >= → satisfied.
//   T6  nullptr / empty registry → no goal; category goal (item 0) skipped.
//   T7  zero-alloc per call (D-2).
//   T8  goal-stagnation ROOT: goal_index_of tolerates the save's "minecraft:" namespace prefix.
//   T9  goal ROTATION: with the 5 real done advancements marked, next_goal advances PAST the done
//       story/upgrade_tools (whose enabling item is the HELD stone_pickaxe) to a still-unheld,
//       ACTIONABLE frontier item — never Done-idle (the >1h stall fix, 2026-07-09).
//   T10 the sensible sustain path: with the live inventory + an unmet torch/iron registry, the
//       maintenance selector returns a real goal and its WorldGraph plan is an actionable furnace/iron
//       chain (Mine/Smelt/Craft), never Done.
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/MaintenanceGoals.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/WorldGraph.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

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
// perception with one inventory entry + one gear entry (0 = unused).
sh::RawPerception mk(std::uint16_t inv_id, std::uint16_t inv_n,
                     std::uint16_t gear_id, std::uint8_t gear_dur) {
    sh::RawPerception p{};
    p.inv_count = 0;
    if (inv_id) { p.inv[0].item_id = inv_id; p.inv[0].count = inv_n; p.inv_count = 1; }
    if (gear_id) { p.gear[0].item_id = gear_id; p.gear[0].durability_pct = gear_dur; }
    return p;
}
constexpr std::uint16_t PICK = 1255, FOOD = 277;

// ── T8/T9/T10: the progression-frontier gates over a REAL WorldGraph (goal-stagnation fix). Builds
// the graph from the harvested data; gracefully skips (no failures) if the data dir is absent, exactly
// like voyager_smelt_test — so this test never breaks on a data-less checkout. ─────────────────────
void progression_frontier_tests() {
    std::puts("--- T8/T9/T10: progression frontier (goal-stagnation fix) over a real WorldGraph ---");
    ItemTable  items;
    RecipeBook recipes;
    const char* dir = std::getenv("PHYRIAGER_DATA_DIR");
    if (!dir) dir = paths::data_dir();   // fork data dir (advancements_full lives here)
    char itp[640], rcp[640];
    std::snprintf(itp, sizeof(itp), "%s/item_table_" PHYRIAGER_DATA_VERSION ".json", dir);
    std::snprintf(rcp, sizeof(rcp), "%s/recipes_" PHYRIAGER_DATA_VERSION ".json", dir);
    if (!items.load(itp))          { std::printf("  data absent at '%s' — skip T8/T9/T10 (graceful)\n", itp); return; }
    if (!recipes.load(rcp, items)) { std::printf("  recipes absent — skip T8/T9/T10 (graceful)\n"); return; }
    WorldGraph wg;
    if (!wg.build(items, recipes, dir)) { std::printf("  WorldGraph.build failed — skip T8/T9/T10\n"); return; }

    const std::uint16_t wpick = items.id_of("wooden_pickaxe");
    const std::uint16_t spick = items.id_of("stone_pickaxe");
    const std::uint16_t ipick = items.id_of("iron_pickaxe");
    const std::uint16_t stk   = items.id_of("stick");
    const std::uint16_t torch = items.id_of("torch");

    // Live inventory: wooden_pickaxe + stone_pickaxe + sticks (no torch, no iron) — the stalled state.
    sh::RawPerception p{};
    p.inv[0].item_id = wpick; p.inv[0].count = 1;
    p.inv[1].item_id = spick; p.inv[1].count = 1;
    p.inv[2].item_id = stk;   p.inv[2].count = 4;
    p.inv_count = 3;

    // ── T8: goal_index_of tolerates the save's "minecraft:" prefix (THE root). Before the fix the
    // prefixed form returned kInvalidGoal → adv_done never populated → next_goal phantom-selected. ──
    const std::uint16_t bare = wg.goal_index_of("story/upgrade_tools");
    const std::uint16_t pref = wg.goal_index_of("minecraft:story/upgrade_tools");
    check(bare != kInvalidGoal,  "T8: bare 'story/upgrade_tools' maps to a goal index");
    check(pref == bare,          "T8b: 'minecraft:'-prefixed id maps to the SAME index (prefix-tolerant)");

    // ── T9: rotation. Mark the 5 real done advancements using the PREFIXED forms the brain feeds
    // (ProgressReader.done_ids are namespaced) → adv_done must fill → next_goal advances past
    // story/upgrade_tools to an unheld, actionable frontier item (never the held stone_pickaxe). ──
    const char* done5[] = { "minecraft:story/root", "minecraft:adventure/sleep_in_bed",
                            "minecraft:story/mine_stone", "minecraft:story/upgrade_tools",
                            "minecraft:adventure/root" };
    GoalBitset done{};
    int mapped = 0;
    for (const char* id : done5) {
        const std::uint16_t gi = wg.goal_index_of(id);   // exactly the brain's phyriager_brain.cpp:1802 call
        if (gi != kInvalidGoal) { done.set(gi); ++mapped; }
    }
    check(mapped == 5, "T9: all 5 prefixed done-ids map (adv_done populates — was 0 before the fix)");

    const GoalChoice gc = wg.next_goal(p, done);
    const char* gname = (gc.want_item_id != 0u) ? items.name_of(gc.want_item_id) : "(none)";
    std::printf("  T9 next_goal → item=%u name=%s adv=%s\n", gc.want_item_id, gname,
                gc.goal_index != kInvalidGoal ? wg.goal_adv_id(gc.goal_index) : "(none)");
    check(gc.goal_index != kInvalidGoal && gc.want_item_id != 0u,
          "T9a: next_goal returns a real frontier once the done-set is honoured");
    check(gc.want_item_id != spick,
          "T9b: the frontier is NOT the already-held stone_pickaxe (rotated past the done advancement)");
    check(WorldGraph::count_item(p, gc.want_item_id) < 1u,
          "T9c: the frontier item is still UNHELD (actionable, not Done-idle)");
    const WorldPlan fp = wg.plan(p, gc.want_item_id, 1u);
    check(fp.kind != Primitive::Done && fp.kind != Primitive::NoPlan,
          "T9d: the frontier plan is ACTIONABLE (Gather/Mine/Smelt/Craft), never Done");

    // Contrast — the BUG, documented: an empty done-set (the pre-fix state, when nothing mapped) makes
    // next_goal re-select story/upgrade_tools' held enabling item = stone_pickaxe → plan Done forever.
    const GoalBitset empty{};
    const GoalChoice buggy = wg.next_goal(p, empty);
    check(buggy.want_item_id == spick,
          "T9e: with an EMPTY done-set next_goal re-selects the HELD stone_pickaxe (the stall it caused)");

    // ── T10: the sensible sustain path is a real furnace/iron chain, never Done-idle. With the live
    // inventory + an unmet torch/iron registry, the maintenance selector returns a real goal, and the
    // WorldGraph plan toward iron_pickaxe is an actionable Mine/Smelt/Craft chain (Acquire Hardware). ──
    const MaintenanceGoal reg[] = {
        { MaintainKind::Tool,  ipick, 1, 0, 35.0f },
        { MaintainKind::Light, torch, 8, 0, 45.0f },
    };
    const MaintainResult mg = select_maintenance_goal(p, reg, 2);
    check(mg.has_goal && mg.goal_item == torch,
          "T10: maintenance returns the highest-priority unmet sustain goal (torch), not Done");
    const WorldPlan tp = wg.plan(p, torch, 8u);
    check(tp.kind != Primitive::Done,
          "T10b: the torch plan is real work (mine coal → craft torch), not Done-idle");
    const WorldPlan ironp = wg.plan(p, ipick, 1u);
    std::printf("  T10 iron_pickaxe plan: kind=%d digest=%s\n", static_cast<int>(ironp.kind), ironp.digest);
    check(ironp.kind != Primitive::Done && ironp.kind != Primitive::NoPlan,
          "T10c: iron_pickaxe decomposes to an actionable furnace/iron chain (Acquire Hardware), never Done");
}
}

int main() {
    // T1: pickaxe goal, none held → selected.
    {
        const MaintenanceGoal g[] = {{MaintainKind::Tool, PICK, 1, 25, 40.0f}};
        const sh::RawPerception p = mk(0,0,0,0);
        const MaintainResult r = select_maintenance_goal(p, g, 1);
        check(r.has_goal && r.goal_item == PICK && r.kind == MaintainKind::Tool, "T1: absent durable → selected");
    }
    // T2: pickaxe present in inv → satisfied → none.
    {
        const MaintenanceGoal g[] = {{MaintainKind::Tool, PICK, 1, 0, 40.0f}};
        const sh::RawPerception p = mk(PICK,1,0,0);
        check(!select_maintenance_goal(p, g, 1).has_goal, "T2: present → not selected");
    }
    // T3: pickaxe worn at 10% with a 25% floor → unsatisfied (replace). A HELD tool is in inv[hotbar]
    // AND gear[0] (as the live mod packs it) — represent it in BOTH; it must be COUNTED ONCE.
    {
        const MaintenanceGoal g[] = {{MaintainKind::Tool, PICK, 1, 25, 40.0f}};
        const sh::RawPerception p = mk(PICK,1,PICK,10);
        check(select_maintenance_goal(p, g, 1).has_goal, "T3: worn below floor → selected (replace before break)");
        const sh::RawPerception p2 = mk(PICK,1,PICK,90);
        check(!select_maintenance_goal(p2, g, 1).has_goal, "T3b: worn above floor → satisfied");
        // T3c: a single HELD tool must NOT satisfy a "keep a spare" (min_count=2) goal — the held tool
        // is counted once (inv), not double (inv + gear), so 1 < 2 → unsatisfied → craft a spare.
        const MaintenanceGoal gs[] = {{MaintainKind::Tool, PICK, 2, 0, 40.0f}};
        check(select_maintenance_goal(p2, gs, 1).has_goal, "T3c: 1 held tool does NOT satisfy keep-a-spare (min_count=2)");
    }
    // T4: two unsatisfied → higher priority wins.
    {
        const MaintenanceGoal g[] = {
            {MaintainKind::FoodStock, FOOD, 8, 0, 30.0f},
            {MaintainKind::Tool,      PICK, 1, 0, 40.0f},
        };
        const sh::RawPerception p = mk(0,0,0,0);
        const MaintainResult r = select_maintenance_goal(p, g, 2);
        check(r.has_goal && r.goal_item == PICK, "T4: highest-priority unsatisfied wins (Tool 40 > Food 30)");
    }
    // T5: FoodStock count threshold.
    {
        const MaintenanceGoal g[] = {{MaintainKind::FoodStock, FOOD, 8, 0, 30.0f}};
        check(select_maintenance_goal(mk(FOOD,3,0,0), g, 1).has_goal,  "T5: 3 < 8 → unsatisfied");
        check(!select_maintenance_goal(mk(FOOD,8,0,0), g, 1).has_goal, "T5b: 8 >= 8 → satisfied");
    }
    // T6: nullptr / item-0 category.
    {
        check(!select_maintenance_goal(mk(0,0,0,0), nullptr, 0).has_goal, "T6: nullptr registry → none");
        const MaintenanceGoal g[] = {{MaintainKind::FoodStock, 0, 8, 0, 99.0f}};
        check(!select_maintenance_goal(mk(0,0,0,0), g, 1).has_goal, "T6b: item-0 category goal skipped");
    }
    // T7: zero-alloc.
    {
        const MaintenanceGoal g[] = {
            {MaintainKind::FoodStock, FOOD, 8, 0, 30.0f},
            {MaintainKind::Tool,      PICK, 1, 25, 40.0f},
        };
        const sh::RawPerception p = mk(FOOD,3,PICK,10);
        g_allocs = 0; g_count = true;
        volatile bool sink = false;
        for (int i = 0; i < 128; ++i) sink ^= select_maintenance_goal(p, g, 2).has_goal;
        g_count = false; (void)sink;
        std::printf("  T7 allocations across 128 calls = %zu\n", g_allocs);
        check(g_allocs == 0u, "T7: select_maintenance_goal is zero-alloc (D-2)");
    }
    // T8/T9/T10: the progression frontier over a real WorldGraph (goal-stagnation fix).
    progression_frontier_tests();
    std::printf("\n%s — %d failure(s)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
