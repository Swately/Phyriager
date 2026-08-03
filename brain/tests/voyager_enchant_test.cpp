// apps/voyager_agent/tests/voyager_enchant_test.cpp
// LOOPS · MP-5 — XP, ENCHANTING & REPAIR unit tests (PHYRIAGER_MP5_XP_ENCHANT_HANDOFF gates).
//
// Builds synthetic RawPerception (HUD: xp_level + gear[] + inventory + SEEN interactables[]) fixtures
// and verifies the pure decision function enchant_decide():
//   (a) plain key tool + XP + lapis but NO enchant table (craftable) → BuildStation(enchanting_table)
//   (b) plain diamond pickaxe + XP≥30 + lapis + table seen        → Enchant
//   (c) worn ENCHANTED sword + an anvil seen + its material        → AnvilRepair
//   (d) low XP                                                     → None
//   (e) all key gear enchanted + repaired                          → None
// plus: enchanted_book + anvil → AnvilCombine (deterministic Mending path); the tier→material hooks;
// zero-alloc verified by a global operator-new counter (D-2, measured). No Ollama / SHM / Minecraft.
#include "voyager/ItemIds.hpp"
#include "voyager/Enchanting.hpp"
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
namespace gr = phyriad::voyager::shm::gear;
namespace ia = phyriad::voyager::shm::interact;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// item ids (item_table_26.1.2.json indices).
const std::uint16_t kDiamondPick = item_ids::id_by_name("diamond_pickaxe");
const std::uint16_t kDiamondSword= item_ids::id_by_name("diamond_sword");
const std::uint16_t kDiamond     = item_ids::id_by_name("diamond");   // diamond-tier repair material
const std::uint16_t kLapis       = item_ids::id_by_name("lapis_lazuli");
constexpr std::uint16_t kEnchBook    = 470u;   // enchanted_book

sh::RawPerception make_p(int xp_level) {
    sh::RawPerception p{};
    p.health = 20.0f; p.food = 20u;
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.vitals.xp_level = xp_level;
    // gear[] defaults to all-empty (item_id 0); slot_kind == index by contract.
    for (int i = 0; i < sh::RawPerception::kGearSlots; ++i)
        p.gear[i].slot_kind = static_cast<std::uint8_t>(i);
    return p;
}

void set_gear(sh::RawPerception& p, std::uint8_t slot, std::uint16_t item_id, std::uint8_t dur_pct) {
    p.gear[slot].item_id        = item_id;
    p.gear[slot].durability_pct = dur_pct;
    p.gear[slot].slot_kind      = slot;
}

void set_inv(sh::RawPerception& p, int slot, std::uint16_t id, std::uint16_t count) {
    p.inv[slot].item_id = id;
    p.inv[slot].count   = count;
}

// Add a SEEN interactable (station) at a small relative offset.
void add_station(sh::RawPerception& p, std::uint8_t kind, float dx = 1.5f, float dz = 0.5f) {
    const int i = p.interact_count;
    p.interactables[i].kind = kind;
    p.interactables[i].dx = dx; p.interactables[i].dy = 0.0f; p.interactables[i].dz = dz;
    p.interact_count = static_cast<std::uint8_t>(i + 1);
}

}  // namespace

// ── (a) plain key tool + XP + lapis but NO enchant table → BuildStation(enchanting_table) ─────────
static void test_build_station() {
    std::puts("--- (a) no enchant table + craftable → BuildStation ---");
    sh::RawPerception p = make_p(30);
    set_gear(p, gr::MAINHAND, kDiamondPick, 100u);   // a plain diamond pickaxe
    set_inv(p, 0, kLapis, 3u);                       // lapis available
    // no interactables → no station seen
    EnchantState st;
    const EnchantDecision d = enchant_decide(p, st);
    std::printf("  (a) act=%s want_block=%u slot=%u urg=%.1f\n", enchant_act_name(d.act),
                d.want_block, d.gear_slot, static_cast<double>(d.urgency));
    check(d.act == EnchantAct::BuildStation,            "(a) act == BuildStation (no station seen)");
    check(d.want_block == ench_item::ENCHANTING_TABLE,  "(a) want_block == enchanting_table");
    check(d.gear_slot == gr::MAINHAND,                  "(a) targets the mainhand tool");
}

// ── (b) plain diamond pickaxe + XP≥30 + lapis + table → Enchant ───────────────────────────────────
static void test_enchant_at_table() {
    std::puts("--- (b) plain pick + XP≥30 + lapis + table → Enchant ---");
    sh::RawPerception p = make_p(30);
    set_gear(p, gr::MAINHAND, kDiamondPick, 100u);
    set_inv(p, 0, kLapis, 3u);
    add_station(p, ia::ENCHANT_TABLE, 2.0f, 0.0f);
    EnchantState st;
    const EnchantDecision d = enchant_decide(p, st);
    std::printf("  (b) act=%s slot=%u urg=%.1f tx=%.1f\n", enchant_act_name(d.act),
                d.gear_slot, static_cast<double>(d.urgency), static_cast<double>(d.tx));
    check(d.act == EnchantAct::Enchant,                 "(b) act == Enchant (table seen, XP+lapis ok)");
    check(d.gear_slot == gr::MAINHAND,                  "(b) enchants the mainhand pickaxe");
    check(d.urgency == ench_urg::ENCHANT,               "(b) urgency == ENCHANT");
    check(d.tx == 2.0f && d.ty == 64.0f,                "(b) station aimed in WORLD coords");
}

// ── (c) worn ENCHANTED sword + anvil + material → AnvilRepair ─────────────────────────────────────
static void test_anvil_repair() {
    std::puts("--- (c) worn enchanted sword + anvil + material → AnvilRepair ---");
    sh::RawPerception p = make_p(10);                  // some XP (anvil ops cost levels)
    set_gear(p, gr::MAINHAND, kDiamondSword, 15u);     // worn (15% < kWornPct)
    set_inv(p, 0, kDiamond, 2u);                       // the diamond-tier repair material
    add_station(p, ia::ANVIL, 1.0f, 1.0f);
    EnchantState st;
    st.enchanted_mask = static_cast<std::uint8_t>(1u << gr::MAINHAND);   // the sword IS enchanted
    const EnchantDecision d = enchant_decide(p, st);
    std::printf("  (c) act=%s slot=%u urg=%.1f\n", enchant_act_name(d.act),
                d.gear_slot, static_cast<double>(d.urgency));
    check(d.act == EnchantAct::AnvilRepair,             "(c) act == AnvilRepair (enchanted + worn + anvil + mat)");
    check(d.gear_slot == gr::MAINHAND,                  "(c) repairs the worn sword");
    check(d.urgency == ench_urg::REPAIR,                "(c) urgency == REPAIR");
}

// ── (d) low XP → None ────────────────────────────────────────────────────────────────────────────
static void test_low_xp_none() {
    std::puts("--- (d) low XP → None ---");
    sh::RawPerception p = make_p(2);                   // far below kTableMinXp (30)
    set_gear(p, gr::MAINHAND, kDiamondPick, 100u);     // plain
    set_inv(p, 0, kLapis, 3u);
    add_station(p, ia::ENCHANT_TABLE, 2.0f, 0.0f);
    EnchantState st;
    const EnchantDecision d = enchant_decide(p, st);
    std::printf("  (d) act=%s\n", enchant_act_name(d.act));
    check(d.act == EnchantAct::None,                   "(d) low XP → None (cannot afford the enchant)");
    check(st.busy_slot == 0xFFu,                        "(d) commit latch released");
}

// ── (e) all key gear enchanted + repaired → None ─────────────────────────────────────────────────
static void test_all_done_none() {
    std::puts("--- (e) all key gear enchanted + healthy → None ---");
    sh::RawPerception p = make_p(40);
    set_gear(p, gr::MAINHAND, kDiamondPick,  100u);
    set_gear(p, gr::CHEST,    432u /*diamond_chestplate*/, 95u);
    set_inv(p, 0, kLapis, 3u);
    set_inv(p, 1, kDiamond, 5u);
    add_station(p, ia::ENCHANT_TABLE, 2.0f, 0.0f);
    add_station(p, ia::ANVIL, 1.0f, 1.0f);
    EnchantState st;
    st.enchanted_mask = static_cast<std::uint8_t>((1u << gr::MAINHAND) | (1u << gr::CHEST));  // both enchanted
    const EnchantDecision d = enchant_decide(p, st);
    std::printf("  (e) act=%s\n", enchant_act_name(d.act));
    check(d.act == EnchantAct::None,                   "(e) all key gear enchanted + healthy → None");
}

// ── enchanted_book + plain item + anvil → AnvilCombine (deterministic Mending path) ──────────────
static void test_anvil_combine_book() {
    std::puts("--- enchanted_book + plain item + anvil → AnvilCombine ---");
    sh::RawPerception p = make_p(10);
    set_gear(p, gr::MAINHAND, kDiamondPick, 100u);     // plain
    set_inv(p, 0, kEnchBook, 1u);                      // a (Mending) book to apply
    add_station(p, ia::ANVIL, 1.0f, 0.0f);
    EnchantState st;
    const EnchantDecision d = enchant_decide(p, st);
    std::printf("  combine: act=%s slot=%u urg=%.1f\n", enchant_act_name(d.act),
                d.gear_slot, static_cast<double>(d.urgency));
    check(d.act == EnchantAct::AnvilCombine,            "book + anvil → AnvilCombine (deterministic, preferred)");
    check(d.urgency == ench_urg::COMBINE,               "urgency == COMBINE");
}

// ── tier → repair-material hooks ─────────────────────────────────────────────────────────────────
static void test_tier_hooks() {
    std::puts("--- tier → material hooks ---");
    check(gear_tier(kDiamondSword) == GearTier::Diamond,       "diamond_sword → Diamond tier");
    check(gear_tier(660u) == GearTier::Iron,                   "iron_pickaxe → Iron tier");
    check(gear_tier(878u) == GearTier::Netherite,              "netherite_pickaxe → Netherite tier");
    check(gear_tier(0u) == GearTier::Other,                    "empty → Other tier");
    check(is_enchant_worthy(kDiamondPick),                     "diamond pickaxe is enchant-worthy");
    check(!is_enchant_worthy(1u),                              "a random non-gear id is not enchant-worthy");
    check(repair_material_for(kDiamondSword) == kDiamond,      "diamond gear → diamond material");
    check(repair_material_for(660u) == ench_item::IRON_INGOT,  "iron gear → iron_ingot material");
    check(kEnchantGoalCount == 6,                              "kEnchantGoals has 6 standing goals");
    check(enchant_goals()[0].kind == MaintainKind::Tool,         "enchant_goals()[0] is the (Mending) tool goal");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    sh::RawPerception build = make_p(30); set_gear(build, gr::MAINHAND, kDiamondPick, 100u); set_inv(build, 0, kLapis, 3u);
    sh::RawPerception ench  = make_p(30); set_gear(ench,  gr::MAINHAND, kDiamondPick, 100u); set_inv(ench, 0, kLapis, 3u); add_station(ench, ia::ENCHANT_TABLE, 2.f, 0.f);
    sh::RawPerception rep   = make_p(10); set_gear(rep,   gr::MAINHAND, kDiamondSword, 15u); set_inv(rep, 0, kDiamond, 2u); add_station(rep, ia::ANVIL, 1.f, 1.f);
    sh::RawPerception none  = make_p(2);  set_gear(none,  gr::MAINHAND, kDiamondPick, 100u);

    EnchantState s1, s2, s3, s4;
    s3.enchanted_mask = static_cast<std::uint8_t>(1u << gr::MAINHAND);

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += static_cast<int>(enchant_decide(build, s1).act);
    sink += static_cast<int>(enchant_decide(ench,  s2).act);
    sink += static_cast<int>(enchant_decide(rep,   s3).act);
    sink += static_cast<int>(enchant_decide(none,  s4).act);
    g_count = false;
    (void)sink;
    std::printf("  allocations across 4 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in enchant_decide (D-2)");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_enchant_test (LOOPS · MP-5 — XP, enchanting & repair) ===");

    test_build_station();
    test_enchant_at_table();
    test_anvil_repair();
    test_low_xp_none();
    test_all_done_none();
    test_anvil_combine_book();
    test_tier_hooks();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_enchant_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_enchant_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
