// apps/voyager_agent/tests/voyager_worldmodel_test.cpp
// WorldModel Foundation A (brain) — the unified game-knowledge graph + the deep count-aware resolver.
//
// Proves the handoff Done bar over the REAL data files (graceful skip if absent; fuels via the
// inline fixture in WorldGraph): the obtain_armor goal decomposes to the full chain (CRAFT + SMELT +
// MINE + GATHER) with counts; the bug-2 invariant holds across smelting fuel + tool tiers; an
// unreachable goal is an honest NoPlan; the FR-11 craft subset still works; and plan() is zero-alloc
// (verified by a global operator-new counter, not assumed).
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
    if (!dir) dir = "G:/phyriad/apps/voyager_agent/data";
    char itp[640], rcp[640];
    std::snprintf(itp, sizeof(itp), "%s/item_table_26.1.2.json", dir);
    std::snprintf(rcp, sizeof(rcp), "%s/recipes_26.1.2.json", dir);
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

    // ── T8: plan() is ZERO-ALLOC (verified, not assumed). ────────────────────────────────────────
    {
        const InvEntry inv[] = { {raw_iron,8},{furnace,1},{coal,1} };
        const shm::RawPerception p = inv_of(inv, 3);
        g_allocs = 0; g_count = true;
        volatile Primitive k = Primitive::NoPlan;
        for (int i = 0; i < 8; ++i) { const WorldPlan d = wg.plan(p, (i & 1) ? ingot : chest); k = d.kind; }
        g_count = false; (void)k;
        std::printf("  T8 plan() x8 allocations = %zu\n", g_allocs);
        check(g_allocs == 0u, "T8: plan() is zero-alloc on the hot path (D-2) — measured, not assumed");
    }

    if (failures == 0) { std::puts("\nvoyager_worldmodel_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_worldmodel_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
