// apps/voyager_agent/tests/voyager_maintenance_test.cpp
// MP-0 — select_maintenance_goal (the spine selector). Pure logic over PODs. Asserts:
//   T1  a goal with the item ABSENT → unsatisfied → selected.
//   T2  the item present (count >= min) → satisfied → not selected.
//   T3  a durable present but WORN below min_durability_pct → unsatisfied (replace before break).
//   T4  two unsatisfied goals → the HIGHER priority wins.
//   T5  FoodStock: count < min_count → unsatisfied; >= → satisfied.
//   T6  nullptr / empty registry → no goal; category goal (item 0) skipped.
//   T7  zero-alloc per call (D-2).
#include "voyager/MaintenanceGoals.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>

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
    std::printf("\n%s — %d failure(s)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
