// apps/voyager_agent/tests/voyager_planner_test.cpp
// FR-PHYRIAGER-11 (brain) — data-driven craft-tree planner + the bug-2 counting fix.
//
// Loads the REAL item_table + recipes JSON, builds the RecipePlanner (which CONSUMES the search
// pillar's AND-OR plan_backward), and asserts the planner counts ingredient QUANTITIES correctly:
//   T1 — tables load; the documented item ids resolve (oak_planks=895, crafting_table=320, …).
//   T2 — BUG 2: with 2 planks and no logs, goal=crafting_table must NOT craft a table (needs 4) —
//        it gathers wood for more planks. With 2 planks + logs, it crafts MORE planks, not a table.
//   T3 — with ≥4 planks, goal=crafting_table DOES craft the table (counts now sufficient).
//   T4 — multi-step: empty inventory, goal=wooden_pickaxe → the deepest leaf is "gather wood";
//        with logs in hand, the next step is "craft planks" (species-aware from the held log).
//   T5 — honest no-plan: an unreachable goal (bedrock — no recipe, not gatherable) → NoPlan.
//
// No Ollama, no SHM transport, no Minecraft — pure logic over RawPerception PODs + the data files.
#include "voyager/ProjectPaths.hpp"   // PHYRIAGER_DATA_VERSION — one place for the data version
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/RecipePlanner.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>   // std::getenv
#include <cstring>

using namespace phyriad::voyager;
namespace ic = phyriad::voyager::shm::item;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Build a perception POD carrying just an inventory (the planner reads only inv[].{item_id,count}).
struct InvEntry { std::uint16_t item_id; std::uint16_t count; };
shm::RawPerception with_inventory(const InvEntry* entries, int n) {
    shm::RawPerception p;
    std::memset(&p, 0, sizeof(p));
    int slot = 0;
    for (int i = 0; i < n && slot < shm::RawPerception::kMaxInv; ++i, ++slot) {
        p.inv[slot].item_id = entries[i].item_id;
        p.inv[slot].count   = entries[i].count;
        p.inv[slot].item_cat = ic::WOOD;   // cosmetic — the planner counts by fine item_id, not cat
    }
    p.inv_count = static_cast<std::uint8_t>(slot);
    return p;
}
const char* kind_name(PlanKind k) {
    switch (k) {
        case PlanKind::NoPlan: return "NoPlan";
        case PlanKind::Done:   return "Done";
        case PlanKind::Gather: return "Gather";
        case PlanKind::Craft:  return "Craft";
    }
    return "?";
}
} // namespace

int main() {
    std::puts("=== voyager_planner_test (FR-PHYRIAGER-11 data-driven craft planner + bug-2 counting) ===");

    ItemTable  items;
    RecipeBook book;
    const char* it_env = std::getenv("PHYRIAGER_ITEMTABLE_JSON");
    const char* rc_env = std::getenv("PHYRIAGER_RECIPES_JSON");
    const char* it_path = it_env ? it_env : paths::temp_data_file("item_table");
    const char* rc_path = rc_env ? rc_env : paths::temp_data_file("recipes");

    const bool it_ok = items.load(it_path);
    if (!it_ok) {
        std::printf("  item table not found at '%s' — skipping (data-dependent test)\n", it_path);
        return 0;   // honest graceful skip (mirrors voyager_blocktable_test)
    }
    const bool rc_ok = book.load(rc_path, items);
    if (!rc_ok) {
        std::printf("  recipes not found at '%s' — skipping (data-dependent test)\n", rc_path);
        return 0;
    }
    std::printf("  loaded %u items, %u recipes\n",
                static_cast<unsigned>(items.count()), static_cast<unsigned>(book.count()));

    RecipePlanner planner;
    const bool built = planner.build(items, book);
    check(built, "planner.build() succeeds");
    check(planner.ready(), "planner.ready()");
    if (!built) { std::fprintf(stderr, "cannot continue without a built planner\n"); return 1; }

    // ── Resolve the item ids we assert against (documents the data contract). ──────────
    const std::uint16_t oak_planks = items.id_of("oak_planks");
    const std::uint16_t oak_log    = items.id_of("oak_log");
    const std::uint16_t table      = items.id_of("crafting_table");
    const std::uint16_t pickaxe    = items.id_of("wooden_pickaxe");
    const std::uint16_t stick      = items.id_of("stick");

    // ── T1: documented ids resolve (the brain + mod share these). ──────────────────────
    check(oak_planks == 895u, "T1a: oak_planks id == 895");
    check(oak_log    == 894u, "T1b: oak_log id == 894");
    check(table      == 320u, "T1c: crafting_table id == 320");
    check(pickaxe    == 1478u, "T1d: wooden_pickaxe id == 1478");
    check(stick      == 1245u, "T1e: stick id == 1245");
    check(book.count() > 1000u, "T1f: recipe book has >1000 recipes (full tree, tags resolved)");

    // ── T2: BUG 2 — 2 planks is NOT enough for a 4-plank table. ─────────────────────────
    {
        const InvEntry inv[] = { { oak_planks, 2u } };   // 2 planks, NO logs
        const shm::RawPerception p = with_inventory(inv, 1);
        const PlanDecision d = planner.plan_next(p, table);
        std::printf("  T2a decision: %s craft=%u (digest: %s)\n",
                    kind_name(d.kind), static_cast<unsigned>(d.craft_item_id), d.digest);
        check(!(d.kind == PlanKind::Craft && d.craft_item_id == table),
              "T2a: with 2 planks it does NOT craft a crafting_table (bug-2 fix: 2 < 4)");
        check(d.kind == PlanKind::Gather && d.gather_item_cat == ic::WOOD,
              "T2a: with 2 planks + no logs it gathers WOOD (go get more, the honest next step)");
    }
    {
        const InvEntry inv[] = { { oak_planks, 2u }, { oak_log, 4u } };   // 2 planks + logs
        const shm::RawPerception p = with_inventory(inv, 2);
        const PlanDecision d = planner.plan_next(p, table);
        std::printf("  T2b decision: %s craft=%u (digest: %s)\n",
                    kind_name(d.kind), static_cast<unsigned>(d.craft_item_id), d.digest);
        check(!(d.kind == PlanKind::Craft && d.craft_item_id == table),
              "T2b: still does NOT craft the table with only 2 planks");
        check(d.kind == PlanKind::Craft && d.craft_item_id == oak_planks,
              "T2b: with logs in hand it crafts MORE planks (toward the 4 the table needs)");
    }

    // ── T3: ≥4 planks → the table craft is finally fired. ───────────────────────────────
    {
        const InvEntry inv[] = { { oak_planks, 4u } };
        const shm::RawPerception p = with_inventory(inv, 1);
        const PlanDecision d = planner.plan_next(p, table);
        std::printf("  T3 decision: %s craft=%u (digest: %s)\n",
                    kind_name(d.kind), static_cast<unsigned>(d.craft_item_id), d.digest);
        check(d.kind == PlanKind::Craft && d.craft_item_id == table,
              "T3: with 4 planks it crafts the crafting_table (counts now sufficient)");
    }

    // ── T4: multi-step plan toward wooden_pickaxe. ──────────────────────────────────────
    {
        const shm::RawPerception p = with_inventory(nullptr, 0);   // empty inventory
        const PlanDecision d = planner.plan_next(p, pickaxe);
        std::printf("  T4a decision: %s item_cat=%u (digest: %s)\n",
                    kind_name(d.kind), static_cast<unsigned>(d.gather_item_cat), d.digest);
        check(d.kind == PlanKind::Gather && d.gather_item_cat == ic::WOOD,
              "T4a: empty inventory, goal pickaxe → the deepest leaf is GATHER WOOD (logs)");
    }
    {
        const InvEntry inv[] = { { oak_log, 8u } };   // plenty of logs, nothing else
        const shm::RawPerception p = with_inventory(inv, 1);
        const PlanDecision d = planner.plan_next(p, pickaxe);
        std::printf("  T4b decision: %s craft=%u (digest: %s)\n",
                    kind_name(d.kind), static_cast<unsigned>(d.craft_item_id), d.digest);
        check(d.kind == PlanKind::Craft && d.craft_item_id == oak_planks,
              "T4b: logs in hand, goal pickaxe → next step is craft planks (species-aware from the log)");
    }

    // ── T5: honest no-plan for an unreachable goal (bedrock — no recipe, not gatherable). ─
    {
        const std::uint16_t bedrock = items.id_of("bedrock");
        const shm::RawPerception p = with_inventory(nullptr, 0);
        const PlanDecision d = planner.plan_next(p, bedrock);
        std::printf("  T5 decision: %s (bedrock id=%u, digest: %s)\n",
                    kind_name(d.kind), static_cast<unsigned>(bedrock), d.digest);
        check(d.kind == PlanKind::NoPlan,
              "T5: an uncraftable, ungatherable goal yields an honest NoPlan (not a bogus craft)");
    }

    // ── T6: BUG 2 — needs_table by grid WIDTH, not item count. ─────────────────────────
    {
        const std::uint16_t iron_boots = items.id_of("iron_boots");
        const CraftRecipe* rb = book.recipe_for_result(iron_boots);
        check(rb != nullptr, "T6a: iron_boots has a crafting recipe");
        if (rb) {
            std::printf("  T6 iron_boots: %ux%u total=%u needs_table=%u\n",
                        rb->width, rb->height, rb->total_count, rb->needs_table);
            check(rb->width == 3u && rb->height == 2u,
                  "T6b: iron_boots grid is 3x2 (width/height extracted from the pattern)");
            check(rb->total_count <= 4u && rb->needs_table == 1u,
                  "T6c: iron_boots (4 items but 3-WIDE) needs a table (bug-2: width>2, not count>4)");
        }
        const CraftRecipe* rt = book.recipe_for_result(table);
        check(rt && rt->width == 2u && rt->height == 2u && rt->needs_table == 0u,
              "T6d: crafting_table (2x2) does NOT need a table (fits the player's 2x2 grid)");
        const CraftRecipe* rp = book.recipe_for_result(pickaxe);
        check(rp && rp->needs_table == 1u, "T6e: wooden_pickaxe (3x3) needs a table");
    }

    // ── T7: BUG 1 — species selection prefers HELD then CANONICAL (never arbitrary birch). ─
    {
        const std::uint16_t birch_log    = items.id_of("birch_log");
        const std::uint16_t birch_planks = items.id_of("birch_planks");
        // (a) holding OAK logs, goal table → craft OAK planks (the live bug: it sought birch).
        const InvEntry invo[] = { { oak_log, 8u } };
        const PlanDecision da = planner.plan_next(with_inventory(invo, 1), table);
        std::printf("  T7a oak_log held → %s craft=%u (%s)\n",
                    kind_name(da.kind), static_cast<unsigned>(da.craft_item_id), da.digest);
        check(da.kind == PlanKind::Craft && da.craft_item_id == oak_planks,
              "T7a: holding oak_log, goal table → crafts OAK planks, not birch (bug-1 fix)");
        // (b) holding BIRCH logs → craft BIRCH planks (held species wins — adapts to what's held).
        const InvEntry invb[] = { { birch_log, 8u } };
        const PlanDecision db = planner.plan_next(with_inventory(invb, 1), table);
        std::printf("  T7b birch_log held → %s craft=%u (%s)\n",
                    kind_name(db.kind), static_cast<unsigned>(db.craft_item_id), db.digest);
        check(db.kind == PlanKind::Craft && db.craft_item_id == birch_planks,
              "T7b: holding birch_log → crafts BIRCH planks (held species wins)");
        // (c) NO wood, goal table → routes through the CANONICAL oak_log (deterministic, not acacia).
        const PlanDecision dc = planner.plan_next(with_inventory(nullptr, 0), table);
        std::printf("  T7c no wood → %s want=%s (%s)\n",
                    kind_name(dc.kind), items.name_of(dc.want_item_id), dc.digest);
        check(dc.kind == PlanKind::Gather && dc.want_item_id == oak_log,
              "T7c: no wood, goal table → routes through canonical oak_log (deterministic)");
    }

    if (failures == 0) {
        std::puts("\nvoyager_planner_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_planner_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
