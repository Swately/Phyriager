// apps/voyager_agent/tests/voyager_invutil_test.cpp
// INV-A — marginal item-utility ranker unit tests.
//
// Covers the §1 tests of PHYRIAGER_INVENTORY_UTILITY_IMPLEMENTATION_STRATEGIES:
//   (a) copper×4 utility > copper×64 (marginal decay)
//   (b) a goal-relevant raw (raw_iron when goal=iron_pickaxe) outranks an equal pile of junk
//   (c) discard list is lowest-utility-excess first AND excludes tools/food/goal items
//   (d) hotbar_want holds the pickaxe + food + torch (hand-worthy)
//   (e) capacity_tight flips at the threshold
//   (f) zero-alloc across all branches
//
// No Ollama, no SHM, no Minecraft — pure data-structure tests. The WorldGraph is built once from
// the shipped data tables for the goal-relevance check (cold path; not measured for zero-alloc).
#include "voyager/ItemIds.hpp"
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/InventoryUtility.hpp"
#include "voyager/WorldGraph.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/RecipeBook.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

// ── zero-alloc instrumentation ─────────────────────────────────────────────────────────────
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
void check(bool cond, const char* msg) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", msg); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", msg); }
}

// Canonical item_table_26.1.2.json IDs (public game data).
const std::uint16_t kRawIron     = item_ids::id_by_name("raw_iron");
const std::uint16_t kRawCopper   = item_ids::id_by_name("raw_copper");
const std::uint16_t kIronPickaxe = item_ids::id_by_name("iron_pickaxe");
const std::uint16_t kStonePick   = item_ids::id_by_name("stone_pickaxe");
const std::uint16_t kCoal        = item_ids::id_by_name("coal");
const std::uint16_t kTorch       = item_ids::id_by_name("torch");
const std::uint16_t kCobble      = item_ids::id_by_name("cobblestone");
const std::uint16_t kDirt        = item_ids::id_by_name("dirt");
const std::uint16_t kGravel      = item_ids::id_by_name("gravel");
const std::uint16_t kDiorite     = item_ids::id_by_name("diorite");
const std::uint16_t kBread       = item_ids::id_by_name("bread");
const std::uint16_t kCookedBeef  = item_ids::id_by_name("cooked_beef");

sh::RawPerception make_perc() {
    sh::RawPerception p{};
    p.px = 0.f; p.py = 64.f; p.pz = 0.f;
    p.inv_count = 0u;
    return p;
}
// Put a stack into an inventory slot (item_cat optional — TOOL=3 for tools).
void set_inv(sh::RawPerception& p, int slot, std::uint16_t id, std::uint16_t count,
             std::uint16_t cat = 0u) {
    p.inv[slot].item_id  = id;
    p.inv[slot].count    = count;
    p.inv[slot].item_cat = cat;
    if (slot + 1 > p.inv_count) p.inv_count = static_cast<std::uint8_t>(slot + 1);
}

// Find an item's utility in the ranking (returns -1 if absent).
float util_of(const InvRanking& r, std::uint16_t id) {
    for (int i = 0; i < r.n; ++i) if (r.items[i].item_id == id) return r.items[i].utility;
    return -1.f;
}
bool in_list(const std::uint16_t* list, std::uint8_t n, std::uint16_t id) {
    for (int i = 0; i < n; ++i) if (list[i] == id) return true;
    return false;
}

// A lazily-built WorldGraph (cold). May or may not be ready depending on data files; tests that
// rely on goal-relevance check wg.ready() and degrade gracefully.
struct GraphFixture {
    ItemTable  items;
    RecipeBook recipes;
    WorldGraph wg;
    bool       ready = false;
    GraphFixture() {
        const char* itf = paths::temp_data_file("item_table");
        const char* rbf = paths::temp_data_file("recipes");
        const bool it_ok = items.load(itf);
        const bool rb_ok = it_ok ? recipes.load(rbf, items) : false;
        (void)rb_ok;
        if (it_ok) ready = wg.build(items, recipes, paths::data_dir());
    }
};

}  // namespace

// ── (a) marginal decay: copper×4 utility > copper×64 ─────────────────────────────────────────
static void test_marginal_decay() {
    std::puts("--- (a) copper×4 > copper×64 (marginal decay) ---");
    ItemTable empty_it;          // unloaded → item_id fallback path
    WorldGraph empty_wg;         // not ready → goal_relevance ×1

    sh::RawPerception p4 = make_perc();
    set_inv(p4, 0, kRawCopper, 4u);
    const InvRanking r4 = rank_inventory(p4, empty_wg, 0u);

    sh::RawPerception p64 = make_perc();
    set_inv(p64, 0, kRawCopper, 64u);
    const InvRanking r64 = rank_inventory(p64, empty_wg, 0u);

    const float u4  = util_of(r4,  kRawCopper);
    const float u64 = util_of(r64, kRawCopper);
    std::printf("  (a) util(copper×4)=%.3f  util(copper×64)=%.3f\n",
                static_cast<double>(u4), static_cast<double>(u64));
    check(u4 > u64, "(a) copper×4 utility > copper×64 (marginal decay)");
    check(u4 > 0.f && u64 > 0.f, "(a) both utilities positive");
    (void)empty_it;
}

// ── (b) goal-relevant raw outranks equal junk pile ───────────────────────────────────────────
static void test_goal_relevance() {
    std::puts("--- (b) goal-relevant raw_iron > equal junk pile ---");
    GraphFixture gf;
    std::printf("  (b) WorldGraph ready=%d\n", gf.ready);

    sh::RawPerception p = make_perc();
    set_inv(p, 0, kRawIron, 8u);   // goal-relevant when goal=iron_pickaxe
    set_inv(p, 1, kDirt,    8u);   // junk, same qty

    const InvRanking r = rank_inventory(p, gf.wg, kIronPickaxe);
    const float u_iron = util_of(r, kRawIron);
    const float u_dirt = util_of(r, kDirt);
    std::printf("  (b) util(raw_iron)=%.3f  util(dirt)=%.3f\n",
                static_cast<double>(u_iron), static_cast<double>(u_dirt));
    // raw_iron is MED role (3) and dirt is LOW (1); even without goal boost raw_iron wins.
    // With the goal boost (×2 if WorldGraph maps it) it wins by an even larger margin.
    check(u_iron > u_dirt, "(b) raw_iron (goal-relevant) outranks an equal junk pile");
}

// ── (c) discard order ascending + excludes tools/food/goal ───────────────────────────────────
static void test_discard_order() {
    std::puts("--- (c) discard ascending + excludes tools/food/goal ---");
    WorldGraph empty_wg;
    sh::RawPerception p = make_perc();
    // Excess junk piles (above sufficiency=8) at differing utilities.
    set_inv(p, 0, kDirt,    64u);          // junk, big excess → very low utility
    set_inv(p, 1, kGravel,  32u);          // junk, excess → low utility
    set_inv(p, 2, kDiorite, 16u);          // junk, excess → low-ish
    // Items that must NOT be discarded even if "excess":
    set_inv(p, 3, kIronPickaxe, 3u, sh::item::TOOL);  // tool (hand-worthy)
    set_inv(p, 4, kBread,       70u);                 // food excess but hand-worthy
    set_inv(p, 5, kRawIron,     64u);                 // goal item, excess

    const InvRanking r = rank_inventory(p, empty_wg, kRawIron);
    std::printf("  (c) n_discard=%d:", r.n_discard);
    for (int i = 0; i < r.n_discard; ++i) std::printf(" %u(%.2f)", r.discard[i], static_cast<double>(util_of(r, r.discard[i])));
    std::printf("\n");

    check(r.n_discard >= 2, "(c) discard list is populated with excess junk");
    // Ascending: each successive discard has utility >= previous.
    bool ascending = true;
    for (int i = 1; i < r.n_discard; ++i)
        if (util_of(r, r.discard[i]) < util_of(r, r.discard[i-1])) ascending = false;
    check(ascending, "(c) discard order is ascending utility (lowest dropped first)");
    // Exclusions: never a tool, food, or the goal item.
    check(!in_list(r.discard, r.n_discard, kIronPickaxe), "(c) discard EXCLUDES the tool (pickaxe)");
    check(!in_list(r.discard, r.n_discard, kBread),       "(c) discard EXCLUDES food (bread)");
    check(!in_list(r.discard, r.n_discard, kRawIron),     "(c) discard EXCLUDES the goal item (raw_iron)");
    // First discarded is the lowest-utility (dirt×64, the biggest dead-weight excess).
    check(r.n_discard > 0 && r.discard[0] == kDirt, "(c) first to drop is dirt×64 (lowest utility)");
}

// ── (d) hotbar_want holds pickaxe + food + torch ─────────────────────────────────────────────
static void test_hotbar_want() {
    std::puts("--- (d) hotbar_want has pickaxe + food + torch ---");
    WorldGraph empty_wg;
    sh::RawPerception p = make_perc();
    set_inv(p, 0, kIronPickaxe, 1u, sh::item::TOOL);
    set_inv(p, 1, kBread,       10u);
    set_inv(p, 2, kTorch,       8u);
    set_inv(p, 3, kDirt,        64u);   // junk — NOT hand-worthy
    set_inv(p, 4, kCobble,      32u);   // build block — hand-worthy (MED_HIGH)

    const InvRanking r = rank_inventory(p, empty_wg, 0u);
    std::printf("  (d) n_hotbar=%d:", r.n_hotbar);
    for (int i = 0; i < r.n_hotbar; ++i) std::printf(" %u", r.hotbar_want[i]);
    std::printf("\n");

    check(in_list(r.hotbar_want, r.n_hotbar, kIronPickaxe), "(d) hotbar_want holds the pickaxe");
    check(in_list(r.hotbar_want, r.n_hotbar, kBread),       "(d) hotbar_want holds food (bread)");
    check(in_list(r.hotbar_want, r.n_hotbar, kTorch),       "(d) hotbar_want holds torch");
    check(!in_list(r.hotbar_want, r.n_hotbar, kDirt),       "(d) hotbar_want EXCLUDES junk (dirt)");
}

// ── (e) capacity_tight flips at the threshold ────────────────────────────────────────────────
static void test_capacity_tight() {
    std::puts("--- (e) capacity_tight at the threshold ---");
    WorldGraph empty_wg;

    // Roomy: 2 slots used of 16 → 14 free > 3 → not tight.
    sh::RawPerception roomy = make_perc();
    set_inv(roomy, 0, kCobble, 10u);
    set_inv(roomy, 1, kDirt,   10u);
    const InvRanking r_roomy = rank_inventory(roomy, empty_wg, 0u);
    check(!r_roomy.capacity_tight, "(e) 14 free slots → NOT capacity_tight");

    // Tight: 13 slots used of 16 → 3 free ≤ 3 → tight.
    sh::RawPerception tight = make_perc();
    for (int i = 0; i < 13; ++i) set_inv(tight, i, static_cast<std::uint16_t>(kCobble + i), 1u);
    const InvRanking r_tight = rank_inventory(tight, empty_wg, 0u);
    std::printf("  (e) tight inv_count=%d capacity_tight=%d\n",
                tight.inv_count, static_cast<int>(r_tight.capacity_tight));
    check(r_tight.capacity_tight, "(e) 3 free slots → capacity_tight (≤ threshold 3)");

    // Just above: 12 slots used → 4 free > 3 → not tight (threshold check).
    sh::RawPerception edge = make_perc();
    for (int i = 0; i < 12; ++i) set_inv(edge, i, static_cast<std::uint16_t>(kCobble + i), 1u);
    const InvRanking r_edge = rank_inventory(edge, empty_wg, 0u);
    check(!r_edge.capacity_tight, "(e) 4 free slots → NOT tight (just above threshold)");
}

// ── extra: sufficiency thresholds via item_sufficiency ───────────────────────────────────────
static void test_sufficiency() {
    std::puts("--- item_sufficiency by category ---");
    ItemTable empty_it;   // unloaded → item_id fallback
    check(item_sufficiency(kIronPickaxe, empty_it) == inv_th::kSufTool, "suf(pickaxe) == kSufTool");
    check(item_sufficiency(kBread,       empty_it) == inv_th::kSufFood, "suf(bread) == kSufFood");
    check(item_sufficiency(kTorch,       empty_it) == inv_th::kSufTorch,"suf(torch) == kSufTorch");
    check(item_sufficiency(kDirt,        empty_it) == inv_th::kSufJunk, "suf(dirt) == kSufJunk");
    check(item_sufficiency(kRawIron,     empty_it) == inv_th::kSufOre,  "suf(raw_iron) == kSufOre");
}

// ── (f) zero-alloc ───────────────────────────────────────────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- (f) zero-alloc ---");
    WorldGraph empty_wg;   // not-ready WG → no plan() calls allocate (and we pass goal 0 below)
    sh::RawPerception p = make_perc();
    set_inv(p, 0, kIronPickaxe, 1u, sh::item::TOOL);
    set_inv(p, 1, kBread,       20u);
    set_inv(p, 2, kTorch,       8u);
    set_inv(p, 3, kDirt,        64u);
    set_inv(p, 4, kGravel,      32u);
    set_inv(p, 5, kRawIron,     8u);
    set_inv(p, 6, kCoal,        20u);
    set_inv(p, 7, kCobble,      40u);

    g_count = true; g_allocs = 0;
    volatile int sink = 0;
    for (int it = 0; it < 4; ++it) {
        const InvRanking r = rank_inventory(p, empty_wg, 0u);
        sink += r.n + r.n_hotbar + r.n_discard + (r.capacity_tight ? 1 : 0);
    }
    g_count = false;
    (void)sink;
    std::printf("  (f) allocations across 4 rank_inventory calls = %zu\n", g_allocs);
    check(g_allocs == 0, "(f) rank_inventory is zero-alloc (D-2)");
}

int main() {
    std::puts("=== voyager_invutil_test (INV-A — marginal item-utility ranker) ===");

    test_marginal_decay();
    test_goal_relevance();
    test_discard_order();
    test_hotbar_want();
    test_capacity_tight();
    test_sufficiency();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_invutil_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_invutil_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
