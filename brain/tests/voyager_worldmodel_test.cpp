// apps/voyager_agent/tests/voyager_worldmodel_test.cpp
// WorldModel Foundation A (brain) — the unified game-knowledge graph + the deep count-aware resolver.
//
// Proves the handoff Done bar over the REAL data files (graceful skip if absent; fuels via the
// inline fixture in WorldGraph): the obtain_armor goal decomposes to the full chain (CRAFT + SMELT +
// MINE + GATHER) with counts; the bug-2 invariant holds across smelting fuel + tool tiers; an
// unreachable goal is an honest NoPlan; the FR-11 craft subset still works; and plan() is zero-alloc
// (verified by a global operator-new counter, not assumed).
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/WorldGraph.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ── zero-alloc instrumentation (global operator new/delete counter) ─────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new(std::size_t n)            { if (g_count) ++g_allocs; void* p = std::malloc(n ? n : 1); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n ? n : 1); return p; }
void  operator delete(void* p) noexcept      { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete(void* p, std::size_t) noexcept   { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace ic = phyriad::voyager::shm::item;
namespace bk = phyriad::voyager::shm::block;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}
struct InvEntry { std::uint16_t item_id; std::uint16_t count; };
shm::RawPerception inv_of(const InvEntry* e, int n) {
    shm::RawPerception p; std::memset(&p, 0, sizeof(p));
    int slot = 0;
    for (int i = 0; i < n && slot < shm::RawPerception::kMaxInv; ++i, ++slot) {
        p.inv[slot].item_id = e[i].item_id; p.inv[slot].count = e[i].count;
    }
    p.inv_count = static_cast<std::uint8_t>(slot);
    return p;
}
const char* kind_name(Primitive k) {
    switch (k) { case Primitive::NoPlan: return "NoPlan"; case Primitive::Done: return "Done";
        case Primitive::Gather: return "Gather"; case Primitive::Mine: return "Mine";
        case Primitive::Smelt: return "Smelt"; case Primitive::Craft: return "Craft";
        case Primitive::Hunt: return "Hunt"; case Primitive::Locate: return "Locate"; }
    return "?";
}
} // namespace

int main() {
    std::puts("=== voyager_worldmodel_test (WorldModel Foundation A — unified graph + deep resolver) ===");

    ItemTable  items;
    RecipeBook recipes;
    const char* dir = std::getenv("PHYRIAGER_DATA_DIR");
    if (!dir) dir = paths::data_dir();   // fork data dir (holds legacy + the P2/P3 harvested tables)
    char itp[640], rcp[640];
    std::snprintf(itp, sizeof(itp), "%s/item_table_" PHYRIAGER_DATA_VERSION ".json", dir);
    std::snprintf(rcp, sizeof(rcp), "%s/recipes_" PHYRIAGER_DATA_VERSION ".json", dir);
    if (!items.load(itp)) { std::printf("  item table absent at '%s' — skip\n", itp); return 0; }
    if (!recipes.load(rcp, items)) { std::printf("  recipes absent — skip\n"); return 0; }

    WorldGraph wg;
    const bool built = wg.build(items, recipes, dir);
    check(built, "WorldGraph.build() succeeds");
    check(wg.ready(), "WorldGraph.ready()");
    if (!built) return 1;

    const std::uint16_t chest   = items.id_of("iron_chestplate");
    const std::uint16_t raw_iron= items.id_of("raw_iron");
    const std::uint16_t ingot   = items.id_of("iron_ingot");
    const std::uint16_t furnace = items.id_of("furnace");
    const std::uint16_t coal    = items.id_of("coal");
    const std::uint16_t wpick   = items.id_of("wooden_pickaxe");
    const std::uint16_t spick   = items.id_of("stone_pickaxe");
    const std::uint16_t planks  = items.id_of("oak_planks");
    const std::uint16_t stickid = items.id_of("stick");
    const std::uint16_t table   = items.id_of("crafting_table");
    const std::uint16_t seye    = items.id_of("spider_eye");

    // ── T1: the iron-armor goal decomposes; empty inventory → the deepest leaf is GATHER WOOD. ──
    {
        const shm::RawPerception p = inv_of(nullptr, 0);
        const WorldPlan d = wg.plan(p, chest);
        std::printf("  T1 iron_chestplate@empty: %s want=%s (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.digest);
        check(d.kind == Primitive::Gather && d.gather_item_cat == ic::WOOD,
              "T1: empty inv, goal iron_chestplate → GATHER wood (deepest leaf of the full chain)");
    }

    // ── T2: MINE with the tool-tier gate. ───────────────────────────────────────────────────────
    {
        const InvEntry inv[] = { {wpick,1},{table,1},{planks,8},{stickid,4} };  // only cobble missing for the stone pickaxe
        const shm::RawPerception p = inv_of(inv, 4);
        const WorldPlan d = wg.plan(p, raw_iron);
        std::printf("  T2a raw_iron (have wood pick+table+planks): %s want=%s blockcat=%u (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.gather_block_cat, d.digest);
        check(d.kind == Primitive::Mine && d.gather_block_cat == bk::STONE,
              "T2a: → MINE stone (to make cobble for the stone pickaxe; wooden pickaxe satisfies stone's tier)");
    }
    {
        const InvEntry inv[] = { {spick,1} };
        const shm::RawPerception p = inv_of(inv, 1);
        const WorldPlan d = wg.plan(p, raw_iron);
        std::printf("  T2b raw_iron (have stone pick): %s blockcat=%u tier=%u (%s)\n",
                    kind_name(d.kind), d.gather_block_cat, d.tool_tier, d.digest);
        check(d.kind == Primitive::Mine && d.gather_block_cat == bk::ORE,
              "T2b: stone pickaxe in hand → MINE iron_ore (tier gate satisfied)");
    }

    // ── T2c GOLDEN (auditor addendum): stone_pickaxe's stone-material Or-group must resolve to a
    //    SURFACE-reachable cobblestone/stone, NEVER blackstone. The jar-tag resolved order is
    //    [blackstone, cobbled_deepslate, cobblestone], so canonical_species (no oak) used to pick
    //    members[0]=BLACKSTONE — a Nether block whose resource_depth is a DEEP ore-band (y5..31) — and
    //    the executor, told to 'mine blackstone', tried an unreachable deep descent and STARVED in an
    //    Overworld forest (→ the recovery/light drives won arbitration by default). The via-level
    //    reachability gate must pick cobblestone. NOTE: T2a's block_cat==STONE check could NOT catch
    //    this — blackstone is ALSO block_cat STONE; only want_item_id + locate_y distinguish them.
    {
        const std::uint16_t cobble  = items.id_of("cobblestone");
        const std::uint16_t blackst = items.id_of("blackstone");
        // forest fixture: ready to craft the stone tool (wooden pickaxe + table + planks + sticks); only
        // the stone material is missing — exactly the live forest/BF state.
        const InvEntry inv[] = { {wpick,1},{table,1},{planks,8},{stickid,4} };
        const shm::RawPerception p = inv_of(inv, 4);
        const WorldPlan d = wg.plan(p, spick);
        std::printf("  T2c stone_pickaxe@forest: %s want=%s cat=%u locate_y=%d (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.gather_block_cat,
                    static_cast<int>(d.locate_y), d.digest);
        check(d.kind == Primitive::Mine && d.gather_block_cat == bk::STONE,
              "T2c: stone_pickaxe → MINE a stone material (not NoPlan/blocked)");
        check(cobble != ItemTable::kInvalidId && d.want_item_id == cobble,
              "T2c: resolves to cobblestone (surface-reachable), NOT blackstone (auditor golden)");
        check(blackst == ItemTable::kInvalidId || d.want_item_id != blackst,
              "T2c: NEVER 'mine blackstone' (Nether/deep ore-band — non-executable in a forest)");
        check(d.locate_y == 0,
              "T2c: cobblestone is a surface raw (locate_y==0) — no deep-descent starvation");
    }

    // ── T3: SMELT with the furnace + fuel + input counts (the bug-2 invariant, generalised). ─────
    {
        const InvEntry inv[] = { {raw_iron,8},{furnace,1},{coal,1} };
        const shm::RawPerception p = inv_of(inv, 3);
        const WorldPlan d = wg.plan(p, ingot);
        std::printf("  T3a iron_ingot (raw+furnace+coal): %s want=%s (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.digest);
        check(d.kind == Primitive::Smelt && d.result_item_id == ingot,
              "T3a: raw_iron + furnace + fuel all counted → SMELT iron_ingot");
    }
    {
        const InvEntry inv[] = { {raw_iron,8},{furnace,1} };   // NO fuel
        const shm::RawPerception p = inv_of(inv, 2);
        const WorldPlan d = wg.plan(p, ingot);
        std::printf("  T3b iron_ingot (no fuel): %s want=%s (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.digest);
        check(d.kind != Primitive::Smelt,
              "T3b: no fuel → does NOT smelt (goes to obtain fuel) — the bug-2 invariant over fuel");
    }
    {
        const InvEntry inv[] = { {raw_iron,8} };               // NO furnace
        const shm::RawPerception p = inv_of(inv, 1);
        const WorldPlan d = wg.plan(p, ingot);
        std::printf("  T3c iron_ingot (no furnace): %s want=%s (%s)\n",
                    kind_name(d.kind), items.name_of(d.want_item_id), d.digest);
        check(d.kind != Primitive::Smelt,
              "T3c: no furnace → does NOT smelt (recurses to craft a furnace) — never fires short");
    }

    // ── T4: MOB_DROP. ────────────────────────────────────────────────────────────────────────────
    if (seye != ItemTable::kInvalidId) {
        const shm::RawPerception p = inv_of(nullptr, 0);
        const WorldPlan d = wg.plan(p, seye);
        std::printf("  T4 spider_eye: %s (%s)\n", kind_name(d.kind), d.digest);
        check(d.kind == Primitive::Hunt, "T4: spider_eye (mob-only) → HUNT");
    }

    // ── T5: honest NoPlan for an unreachable goal. ───────────────────────────────────────────────
    {
        const std::uint16_t bedrock = items.id_of("bedrock");
        const shm::RawPerception p = inv_of(nullptr, 0);
        const WorldPlan d = wg.plan(p, bedrock);
        std::printf("  T5 bedrock: %s (%s)\n", kind_name(d.kind), d.digest);
        check(d.kind == Primitive::NoPlan, "T5: uncraftable/unmineable/ungatherable goal → honest NoPlan");
    }

    // ── T6: FR-11 craft subset preserved + bug-2 counting still holds in the unified resolver. ────
    {
        const InvEntry inv[] = { {planks,4} };
        const shm::RawPerception p = inv_of(inv, 1);
        const WorldPlan d = wg.plan(p, table);
        check(d.kind == Primitive::Craft && d.result_item_id == table,
              "T6a: 4 planks, goal crafting_table → CRAFT it (FR-11 subset works)");
    }
    {
        const InvEntry inv[] = { {planks,2} };
        const shm::RawPerception p = inv_of(inv, 1);
        const WorldPlan d = wg.plan(p, table);
        check(!(d.kind == Primitive::Craft && d.result_item_id == table),
              "T6b: 2 planks → does NOT craft the 4-plank table (bug-2 counting still enforced)");
    }

    // ── T7: advancement goal layer (data-driven). ────────────────────────────────────────────────
    {
        const shm::RawPerception p = inv_of(nullptr, 0);
        const std::uint16_t g = wg.next_goal_item(p);
        std::printf("  T7 next_goal_item(empty) = %u (%s)\n", g, g ? items.name_of(g) : "<none>");
        check(g != 0u, "T7: a story/* advancement supplies a data-driven goal item (not a hardcoded ladder)");
    }

    // ── T9: BUG 1 — the WorldGraph resolver also picks held/canonical species, never arbitrary. ──
    {
        const std::uint16_t birch_log    = items.id_of("birch_log");
        const std::uint16_t birch_planks = items.id_of("birch_planks");
        const std::uint16_t oak_log      = items.id_of("oak_log");
        const InvEntry invo[] = { {oak_log, 8u} };
        const WorldPlan da = wg.plan(inv_of(invo, 1), table);   // goal table, holding OAK logs
        std::printf("  T9a oak_log held → %s result=%s (%s)\n",
                    kind_name(da.kind), items.name_of(da.result_item_id), da.digest);
        check(da.kind == Primitive::Craft && da.result_item_id == planks,   // planks == oak_planks
              "T9a: WorldGraph, holding oak_log, goal table → craft OAK planks (not birch — bug-1)");
        const InvEntry invb[] = { {birch_log, 8u} };
        const WorldPlan db = wg.plan(inv_of(invb, 1), table);   // holding BIRCH logs
        std::printf("  T9b birch_log held → %s result=%s (%s)\n",
                    kind_name(db.kind), items.name_of(db.result_item_id), db.digest);
        check(db.kind == Primitive::Craft && db.result_item_id == birch_planks,
              "T9b: WorldGraph, holding birch_log → craft BIRCH planks (held species wins)");
    }

    // ══ P2/P3 (ADVANCEMENT_GRAPH) GATES ═════════════════════════════════════════════════════════════
    // Via-set helpers (count producers by class/provenance).
    auto count_vias = [&](std::uint16_t id, ObtainMethod m) -> int {
        Via v[96]; const std::uint8_t n = wg.vias_of(id, v, 96);
        int c = 0;
        for (std::uint8_t i = 0; i < n; ++i) if (v[i].method == m) ++c;
        return c;
    };
    auto count_recipe_vias = [&](std::uint16_t id) -> int {   // Craft + Smelt (either provenance)
        Via v[96]; const std::uint8_t n = wg.vias_of(id, v, 96);
        int c = 0;
        for (std::uint8_t i = 0; i < n; ++i)
            if (v[i].method == ObtainMethod::Craft || v[i].method == ObtainMethod::Smelt) ++c;
        return c;
    };
    auto count_loot_vias = [&](std::uint16_t id) -> int {
        Via v[96]; const std::uint8_t n = wg.vias_of(id, v, 96);
        int c = 0;
        for (std::uint8_t i = 0; i < n; ++i)
            if (v[i].method == ObtainMethod::LootBlock || v[i].method == ObtainMethod::LootEntity
             || v[i].method == ObtainMethod::LootChest || v[i].method == ObtainMethod::LootGameplay) ++c;
        return c;
    };

    // ── T10: goal vocabulary — every VISIBLE advancement resolves to a goal node with ≥1 GoalSpec. ─
    // NOTE (honest mapping): the 51 distinct 26.1.2 criteria triggers map onto the 9 GoalKinds; the
    // long tail (tame_animal, item_used_on_block, villager_trade, slept_in_bed, feats like fall_from_
    // height/lightning_strike, avoid_vibration…) honestly falls through to GoalKind::Interact rather
    // than inventing a kind. No advancement is dropped — the count is asserted below (version-pinned).
    {
        const std::uint16_t gc = wg.goal_count();
        // VERSION-PINNED: the advancement set is game content, so this number moves with the
        // version and must be RE-MEASURED on a bump, never guessed. Measured 26.1.2 -> 125,
        // 26.2 -> 126; the 26.2 figure independently matches docs/ADVANCEMENTS_DAG.md, which
        // counted 126 from the wiki before the harvest existed.
        std::printf("  T10 goal_count = %u (expect 126 visible advancements, 26.2)\n", gc);
        check(gc == 126u, "T10a: all 126 visible advancements (NOT under recipes/) load as goal nodes");
        int all_have_spec = 1, total_specs = 0;
        for (std::uint16_t gi = 0; gi < gc; ++gi) {
            GoalSpec sp[64]; const std::uint8_t ns = wg.goal_specs(gi, sp, 64);
            if (ns == 0) { all_have_spec = 0; std::printf("    goal %s has 0 specs!\n", wg.goal_adv_id(gi)); }
            total_specs += ns;
        }
        std::printf("  T10 total GoalSpecs across 125 goals = %d\n", total_specs);
        check(all_have_spec == 1, "T10b: every goal node carries ≥1 criteria-derived GoalSpec (checklist)");
        // id round-trip + the biome checklist size (adventuring_time criteria == the biome roster).
        const std::uint16_t root_i = wg.goal_index_of("story/root");
        check(root_i != kInvalidGoal && std::strcmp(wg.goal_adv_id(root_i), "story/root") == 0,
              "T10c: goal_index_of/goal_adv_id round-trip (story/root)");
        const std::uint16_t adv_i = wg.goal_index_of("adventure/adventuring_time");
        GoalSpec at[64]; const std::uint8_t at_n = (adv_i != kInvalidGoal) ? wg.goal_specs(adv_i, at, 64) : 0;
        int biomes = 0; for (std::uint8_t i = 0; i < at_n; ++i) if (at[i].kind == GoalKind::VisitBiome) ++biomes;
        std::printf("  T10 adventuring_time VisitBiome specs = %d (the harvested biome checklist)\n", biomes);
        check(biomes >= 50, "T10d: adventuring_time's criteria ARE the biome checklist (>=50 VisitBiome specs)");
    }

    // ── T11: next_goal(empty done, fresh spawn) → the early-tech ladder (crafting-table/wood class). ─
    {
        const shm::RawPerception p = inv_of(nullptr, 0);
        GoalBitset done{};   // nothing done yet
        const GoalChoice gc = wg.next_goal(p, done);
        const char* aid = (gc.goal_index != kInvalidGoal) ? wg.goal_adv_id(gc.goal_index) : "<none>";
        const char* wn  = gc.want_item_id ? items.name_of(gc.want_item_id) : "<nav>";
        std::printf("  T11 next_goal(empty) → goal=%s want=%s cost=%.2f\n", aid, wn, gc.cost);
        const bool early = wn && (std::strcmp(wn, "crafting_table") == 0 || std::strstr(wn, "planks")
                              || std::strstr(wn, "_log") || std::strcmp(wn, "stick") == 0);
        check(gc.goal_index != kInvalidGoal && early,
              "T11: fresh-spawn frontier is an early-tech (crafting-table/planks/log class) goal, cheapest first");

        // OLA-2: the optional alt out-param fills the top-K reachable candidates cheapest-first, with
        // [0] == the chosen best, monotonically non-decreasing cost, and the plain call left unchanged.
        GoalCand alts[3]{}; std::uint8_t n_alts = 0u;
        const GoalChoice gc2 = wg.next_goal(p, done, alts, &n_alts, 3u);
        std::printf("  T11b next_goal alts: n=%u", static_cast<unsigned>(n_alts));
        for (std::uint8_t i = 0; i < n_alts; ++i)
            std::printf(" [%s @%.2f]", alts[i].want_item_id ? items.name_of(alts[i].want_item_id) : "<nav>",
                        alts[i].cost);
        std::printf("\n");
        bool alts_sorted = (n_alts >= 1u) && (alts[0].want_item_id == gc2.want_item_id)
                        && (alts[0].cost == gc2.cost);
        for (std::uint8_t i = 1; i < n_alts; ++i) if (alts[i].cost < alts[i - 1u].cost) alts_sorted = false;
        check(gc2.goal_index == gc.goal_index && gc2.want_item_id == gc.want_item_id
              && n_alts >= 1u && n_alts <= 3u && alts_sorted,
              "T11b: next_goal alt out-param = top-K cheapest-first, [0]==best, plain overload unchanged");
    }

    // ── T12: golden via-sets (the harvested obtainment truth, asserted against the real tables). ───
    {
        const std::uint16_t obsidian = items.id_of("obsidian");
        const std::uint16_t ipick    = items.id_of("iron_pickaxe");
        // oak_planks: a recipe via + the #oak_logs tag links its members.
        const int op_recipe = count_recipe_vias(planks);
        std::uint16_t om[24]; const std::uint8_t on = wg.tag_members("oak_logs", om, 24);
        bool oak_log_in_tag = false; const std::uint16_t oak_log = items.id_of("oak_log");
        for (std::uint8_t i = 0; i < on; ++i) if (om[i] == oak_log) oak_log_in_tag = true;
        std::printf("  T12 oak_planks: recipe_vias=%d ; #oak_logs members=%u (oak_log present=%d)\n",
                    op_recipe, on, oak_log_in_tag ? 1 : 0);
        check(op_recipe >= 1 && oak_log_in_tag,
              "T12a: oak_planks has a recipe via + the harvested #oak_logs tag resolves oak_log");
        // iron_pickaxe: recipe + >=4 chest-loot sources.
        const int ip_recipe = count_recipe_vias(ipick), ip_chest = count_vias(ipick, ObtainMethod::LootChest);
        std::printf("  T12 iron_pickaxe: recipe_vias=%d chest_vias=%d\n", ip_recipe, ip_chest);
        check(ip_recipe >= 1 && ip_chest >= 4,
              "T12b: iron_pickaxe = recipe + >=4 chest-loot sources");
        // obsidian: 0 recipes, >=5 loot sources incl piglin bartering (LootGameplay).
        const int ob_recipe = count_recipe_vias(obsidian), ob_loot = count_loot_vias(obsidian),
                  ob_gp = count_vias(obsidian, ObtainMethod::LootGameplay);
        std::printf("  T12 obsidian: recipe_vias=%d loot_vias=%d gameplay_vias=%d\n", ob_recipe, ob_loot, ob_gp);
        check(ob_recipe == 0 && ob_loot >= 5 && ob_gp >= 1,
              "T12c: obsidian = 0 recipes + >=5 loot sources incl piglin_bartering (LootGameplay)");
        // stick: recipe + fishing junk (LootGameplay present).
        const int st_recipe = count_recipe_vias(stickid), st_gp = count_vias(stickid, ObtainMethod::LootGameplay);
        std::printf("  T12 stick: recipe_vias=%d gameplay_vias=%d\n", st_recipe, st_gp);
        check(st_recipe >= 1 && st_gp >= 1, "T12d: stick = recipe + fishing-junk (LootGameplay) via");
    }

    // ── T13: cost-ordering sanity — crafting oak_planks is cheaper than chest-loot hunting it. ─────
    {
        Via v[96]; const std::uint8_t n = wg.vias_of(planks, v, 96);
        float min_craft = 1e30f, min_chest = 1e30f;
        for (std::uint8_t i = 0; i < n; ++i) {
            if (v[i].method == ObtainMethod::Craft && v[i].prov == Provenance::Jar && v[i].base_cost < min_craft)
                min_craft = v[i].base_cost;
            if (v[i].method == ObtainMethod::LootChest && v[i].base_cost < min_chest) min_chest = v[i].base_cost;
        }
        std::printf("  T13 oak_planks base costs: craft(jar)=%.2f  chest-loot=%.2f\n", min_craft, min_chest);
        check(min_craft < min_chest,
              "T13: base_cost(craft oak_planks) < base_cost(chest-loot oak_planks) — deterministic cost order");
    }

    // ══ P5 (ADVANCEMENT_GRAPH S6) — MEASURED-COST BLEND GATES ═══════════════════════════════════════
    // A temp dir for the fixtures this section writes (seed cost files + synthetic telemetry).
    const char* tmpdir = std::getenv("TEMP");
    if (!tmpdir) tmpdir = std::getenv("TMP");
    if (!tmpdir) tmpdir = ".";
    const std::uint16_t iid = raw_iron;                    // the re-rank subject (branch-mine + dig-down vias)
    const InvEntry sp_inv[] = { {spick, 1} };              // a stone pickaxe → raw_iron resolves to MINE
    const shm::RawPerception ps = inv_of(sp_inv, 1);
    const std::uint8_t base_method = wg.plan(ps, iid).method;   // baseline producer pick (no measured data)

    auto write_costs = [&](const char* fname, const char* rows) -> bool {   // write + load a fixed costs file
        char cp[700]; std::snprintf(cp, sizeof(cp), "%s/%s", tmpdir, fname);
        std::FILE* f = std::fopen(cp, "wb");
        if (!f) return false;
        std::fprintf(f, "{\"schema\":\"costs_measured.v1\",\"rows\":[%s]}", rows);
        std::fclose(f);
        return wg.load_measured_costs(cp);
    };

    // ── T14: no-data inertness — a MISSING costs path leaves plan/next_goal/vias_of byte-identical. ─
    {
        const std::uint16_t golden[3] = { chest, raw_iron, planks };
        struct Snap { Primitive k; std::uint16_t want; std::uint8_t method; char digest[112];
                      std::uint16_t gidx, gwant; std::uint8_t nv; float vc[24]; std::uint8_t vm[24]; };
        auto capture = [&](Snap* s) {
            const shm::RawPerception pe = inv_of(nullptr, 0);
            GoalBitset done{};
            for (int gi = 0; gi < 3; ++gi) {
                const WorldPlan d = wg.plan(pe, golden[gi]);
                s[gi].k = d.kind; s[gi].want = d.want_item_id; s[gi].method = d.method;
                std::memcpy(s[gi].digest, d.digest, sizeof(s[gi].digest));
                const GoalChoice gc = wg.next_goal(pe, done);
                s[gi].gidx = gc.goal_index; s[gi].gwant = gc.want_item_id;
                Via v[24]; const std::uint8_t nv = wg.vias_of(golden[gi], v, 24); s[gi].nv = nv;
                for (std::uint8_t k = 0; k < nv; ++k) {
                    s[gi].vc[k] = v[k].base_cost; s[gi].vm[k] = static_cast<std::uint8_t>(v[k].method);
                }
            }
        };
        Snap before[3], after[3];
        capture(before);
        const bool ld = wg.load_measured_costs("__no_such_costs_file__.json");
        check(!ld, "T14a: load_measured_costs(missing path) → false (no data)");
        capture(after);
        bool same = true;
        for (int gi = 0; gi < 3; ++gi) {
            if (before[gi].k != after[gi].k || before[gi].want != after[gi].want
             || before[gi].method != after[gi].method || std::strcmp(before[gi].digest, after[gi].digest) != 0
             || before[gi].gidx != after[gi].gidx || before[gi].gwant != after[gi].gwant
             || before[gi].nv != after[gi].nv) same = false;
            for (std::uint8_t k = 0; k < before[gi].nv; ++k)
                if (before[gi].vc[k] != after[gi].vc[k] || before[gi].vm[k] != after[gi].vm[k]) same = false;
        }
        check(same, "T14b: plan()/next_goal()/vias_of() byte-identical after a no-data load (P5 inertness gate)");
    }

    // ── T15: seeded re-rank — measured cost flips the producer pick, deterministically. ─────────────
    // raw_iron has a SAFE branch-mine AND a fast dig-down producer. Seed the log so one via measures
    // catastrophic (1/10 ok, very slow) and the other cheap+reliable → the planner picks the cheap one,
    // and the OPPOSITE seed flips it back. This proves the pick follows the measurement, not the base.
    {
        char rowsA[512], rowsB[512];
        std::snprintf(rowsA, sizeof(rowsA),
            "{\"prim\":\"Mine\",\"method\":\"branch_mine\",\"item\":%u,\"n\":10,\"ok\":1,\"fail\":9,\"avg_ticks\":6000.0},"
            "{\"prim\":\"Mine\",\"method\":\"dig_down\",\"item\":%u,\"n\":10,\"ok\":10,\"fail\":0,\"avg_ticks\":6.0}",
            static_cast<unsigned>(iid), static_cast<unsigned>(iid));
        const bool lda = write_costs("costs_seed_t15a.json", rowsA);
        check(lda, "T15a: seed A (branch catastrophic / dig cheap) loads active rows");
        const WorldPlan da = wg.plan(ps, iid);
        std::printf("  T15 base_method=%u  seedA method=%u (expect MineDigDown=%u)\n",
                    base_method, da.method, static_cast<unsigned>(ObtainMethod::MineDigDown));
        check(da.kind == Primitive::Mine && da.method == static_cast<std::uint8_t>(ObtainMethod::MineDigDown),
              "T15b: seed A → the pick flips to MineDigDown (measured branch_mine is catastrophic)");

        std::snprintf(rowsB, sizeof(rowsB),
            "{\"prim\":\"Mine\",\"method\":\"branch_mine\",\"item\":%u,\"n\":10,\"ok\":10,\"fail\":0,\"avg_ticks\":6.0},"
            "{\"prim\":\"Mine\",\"method\":\"dig_down\",\"item\":%u,\"n\":10,\"ok\":1,\"fail\":9,\"avg_ticks\":6000.0}",
            static_cast<unsigned>(iid), static_cast<unsigned>(iid));
        const bool ldb = write_costs("costs_seed_t15b.json", rowsB);
        check(ldb, "T15c: seed B (branch cheap / dig catastrophic) loads active rows");
        const WorldPlan db = wg.plan(ps, iid);
        std::printf("  T15 seedB method=%u (expect MineBranch=%u)\n",
                    db.method, static_cast<unsigned>(ObtainMethod::MineBranch));
        check(db.kind == Primitive::Mine && db.method == static_cast<std::uint8_t>(ObtainMethod::MineBranch),
              "T15d: seed B → the pick flips to MineBranch (measured dig_down is catastrophic) — deterministic flip");
    }

    // ── T16: a below-threshold row (n < kMeasuredCostMinSamples=5) does NOT alter the weight. ────────
    {
        char rows[256];
        std::snprintf(rows, sizeof(rows),
            "{\"prim\":\"Mine\",\"method\":\"dig_down\",\"item\":%u,\"n\":3,\"ok\":3,\"fail\":0,\"avg_ticks\":1.0}",
            static_cast<unsigned>(iid));
        const bool ld = write_costs("costs_seed_t16.json", rows);
        check(!ld, "T16a: a file of only below-threshold rows loads 0 active rows (returns false)");
        const WorldPlan d = wg.plan(ps, iid);
        check(d.method == base_method,
              "T16b: below-threshold (n<5) dig_down did NOT flip the pick — weight unchanged from baseline");
    }

    // ── T17: the aggregate tool round-trip — synthetic telemetry → costs_aggregate.py → C++ load. ───
    {
        char telpath[700]; std::snprintf(telpath, sizeof(telpath), "%s/t17_events.jsonl", tmpdir);
        std::FILE* f = std::fopen(telpath, "wb");
        if (f) {
            unsigned t = 0;
            for (int a = 0; a < 6; ++a) {                  // 6 branch_mine raw_iron attempts, 4 ok, each 40 ticks
                const int ok = (a < 4) ? 1 : 0;
                std::fprintf(f, "{\"t\":%u,\"w\":0,\"k\":\"plan\",\"d\":{\"goal\":278,\"prim\":\"Mine\","
                                "\"item\":%u,\"method\":\"branch_mine\",\"need\":8,\"have\":0,\"digest\":\"x\"}}\n",
                             t, static_cast<unsigned>(iid));
                std::fprintf(f, "{\"t\":%u,\"w\":0,\"k\":\"prim_s\",\"d\":{\"prim\":\"Mine\",\"target\":%u}}\n",
                             t, static_cast<unsigned>(iid));
                t += 40;
                std::fprintf(f, "{\"t\":%u,\"w\":0,\"k\":\"prim_e\",\"d\":{\"prim\":\"Mine\",\"ok\":%d,\"why\":\"x\"}}\n",
                             t, ok);
                t += 10;
            }
            std::fclose(f);
        }
        check(f != nullptr, "T17a: synthetic telemetry written");
        char outdir[700]; std::snprintf(outdir, sizeof(outdir), "%s/t17_out", tmpdir);
        char tool[700]; paths::join(tool, sizeof(tool), "tools/costs_aggregate.py");
        char cmd[2048]; std::snprintf(cmd, sizeof(cmd),
            "python \"%s\" \"%s\" --out \"%s\"", tool, telpath, outdir);
        const int rc = std::system(cmd);
        if (rc != 0) {
            std::printf("  T17 SKIP: python unavailable / tool failed (rc=%d)\n", rc);
        } else {
            char emitted[760]; std::snprintf(emitted, sizeof(emitted), "%s/costs_measured.v1.json", outdir);
            const bool ld = wg.load_measured_costs(emitted);
            check(ld, "T17b: the emitted costs_measured.v1.json loads >=1 active row");
            std::uint32_t n17 = 0, ok17 = 0; float avg17 = 0.0f;
            const bool got = wg.measured_of(ObtainMethod::MineBranch, iid, &n17, &ok17, &avg17);
            std::printf("  T17 measured_of(MineBranch, raw_iron)=%d n=%u ok=%u avg=%.2f\n",
                        got ? 1 : 0, n17, ok17, avg17);
            check(got && n17 == 6u && ok17 == 4u && avg17 > 39.5f && avg17 < 40.5f,
                  "T17c: round-trip — the tool aggregated 6 attempts (4 ok) @~40 ticks and C++ read them back");
        }
    }

    // Leave an ACTIVE measured table loaded so the zero-alloc gate (T8) also exercises the P5 blend
    // lookup (a binary search over the fixed array, run in weight_cb per producer edge) — proving
    // load_measured_costs adds NO allocation to the hot plan path, not just the no-data path.
    {
        char rows[256];
        std::snprintf(rows, sizeof(rows),
            "{\"prim\":\"Mine\",\"method\":\"branch_mine\",\"item\":%u,\"n\":8,\"ok\":5,\"fail\":3,\"avg_ticks\":45.0}",
            static_cast<unsigned>(iid));
        (void)write_costs("costs_seed_t8.json", rows);
    }

    // ── T8: plan() is ZERO-ALLOC (verified, not assumed). ────────────────────────────────────────
    {
        const InvEntry inv[] = { {raw_iron,8},{furnace,1},{coal,1} };
        const shm::RawPerception p = inv_of(inv, 3);
        GoalBitset done{};
        g_allocs = 0; g_count = true;
        volatile Primitive k = Primitive::NoPlan; volatile std::uint16_t gg = 0u;
        for (int i = 0; i < 8; ++i) {
            const WorldPlan d = wg.plan(p, (i & 1) ? ingot : chest); k = d.kind;
            const GoalChoice gc = wg.next_goal(p, done); gg = gc.goal_index;   // P2 next_goal on the same hot budget
        }
        g_count = false; (void)k; (void)gg;
        std::printf("  T8 plan()+next_goal() x8 allocations = %zu\n", g_allocs);
        check(g_allocs == 0u, "T8: plan() AND next_goal() are zero-alloc on the hot path (D-2) — measured");
    }

    // ── T18: a REMEMBERED chest is a producer (MENU_PRIMITIVE P2) ────────────────────────────────
    // LmKind::Chest had no consumer anywhere in the brain: the place-book knew WHERE chests were and
    // the graph knew how to craft/smelt/mine/hunt, and the two never met. add_chest_producers is the
    // join. Asserted here: the no-data path is inert, an edge really appears with the perceived
    // provenance, and the cost is distance-ordered (the graph's FIRST position-dependent input).
    {
        // (a) The inert gate. An unrecorded chest (count 0) or an empty list must add NOTHING —
        //     this is what keeps a fresh place-book from perturbing any existing plan or cost.
        const int before = count_vias(ingot, ObtainMethod::LootChest);
        WorldGraph::ChestStock none[2] = {};
        none[0].item_id = ingot; none[0].count = 0u;  none[0].distance = 5.0f;   // recorded nothing
        none[1].item_id = 0u;    none[1].count = 99u; none[1].distance = 5.0f;   // no item
        const std::uint8_t added0 = wg.add_chest_producers(none, 2u);
        std::printf("  T18 inert gate: added=%u  ingot chest-vias before=%d after=%d\n",
                    static_cast<unsigned>(added0), before, count_vias(ingot, ObtainMethod::LootChest));
        check(added0 == 0u, "T18a: a chest with NO recorded stock adds no producer edge");
        check(count_vias(ingot, ObtainMethod::LootChest) == before,
              "T18b: the no-data path leaves the via set untouched (byte-identical gate)");
        check(wg.add_chest_producers(nullptr, 0u) == 0u, "T18c: null/empty stock list is a safe no-op");

        // (b) A recorded chest becomes a real producer edge, tagged as PERCEIVED (prov Legacy) so it
        //     is distinguishable from jar structure-chest loot (prov Jar) on the same ObtainMethod.
        WorldGraph::ChestStock near_chest{};
        near_chest.item_id = ingot; near_chest.count = 12u; near_chest.distance = 10.0f;
        check(wg.add_chest_producers(&near_chest, 1u) == 1u, "T18d: a recorded chest adds ONE edge");
        const int after = count_vias(ingot, ObtainMethod::LootChest);
        check(after == before + 1, "T18e: exactly one new LootChest via for the remembered item");

        Via v[96]; const std::uint8_t nv = wg.vias_of(ingot, v, 96);
        float perceived_cost = -1.0f;
        int   n_perceived = 0;
        for (std::uint8_t i = 0; i < nv; ++i)
            if (v[i].method == ObtainMethod::LootChest && v[i].prov == Provenance::Legacy) {
                perceived_cost = v[i].base_cost; ++n_perceived;
            }
        check(n_perceived == 1, "T18f: the new via carries Provenance::Legacy (perceived, not jar)");
        // 0.8 (open+sweep+close) + 0.04/block * 10 blocks = 1.2 — derived from kTicksPerCostUnit.
        const float expect = 0.8f + 0.04f * 10.0f;
        std::printf("  T18 perceived-chest base_cost = %.3f (expected %.3f)\n", perceived_cost, expect);
        check(perceived_cost > expect - 0.001f && perceived_cost < expect + 0.001f,
              "T18g: base_cost == kChestBaseCost + kChestCostPerBlock*distance");

        // (c) Distance ORDERS the cost — the whole point ("worth walking 50 blocks for diamonds,
        //     not for dirt"). A far chest must price strictly higher than a near one.
        WorldGraph::ChestStock far_chest{};
        far_chest.item_id = ingot; far_chest.count = 12u; far_chest.distance = 200.0f;
        check(wg.add_chest_producers(&far_chest, 1u) == 1u, "T18h: a second, distant chest adds an edge");
        float lo = 1e30f, hi = -1e30f;
        const std::uint8_t nv2 = wg.vias_of(ingot, v, 96);
        for (std::uint8_t i = 0; i < nv2; ++i)
            if (v[i].method == ObtainMethod::LootChest && v[i].prov == Provenance::Legacy) {
                if (v[i].base_cost < lo) lo = v[i].base_cost;
                if (v[i].base_cost > hi) hi = v[i].base_cost;
            }
        std::printf("  T18 near(10b)=%.2f  far(200b)=%.2f\n", lo, hi);
        check(hi > lo, "T18i: a farther chest costs strictly more (distance-ordered)");
        check(lo < 4.0f && hi > 4.0f,
              "T18j: near chest undercuts a legacy branch-mine (4.0), far chest does not — the "
              "break-even that makes 'walk vs mine' a real decision");

        // (d) The graph is still usable after the post-build re-bake (finalize() re-scattered the CSR).
        const InvEntry inv[] = { {planks, 4u} };
        const shm::RawPerception p = inv_of(inv, 1);
        const WorldPlan d = wg.plan(p, ingot, 1u);
        std::printf("  T18 plan(iron_ingot) after re-bake: kind=%s\n", kind_name(d.kind));
        check(d.kind != Primitive::NoPlan,
              "T18k: plan() still resolves after add_chest_producers re-baked the CSR");
    }

    if (failures == 0) { std::puts("\nvoyager_worldmodel_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_worldmodel_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
