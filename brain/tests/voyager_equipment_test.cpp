// apps/voyager_agent/tests/voyager_equipment_test.cpp
// MP-2 · EQUIPMENT unit tests (PHYRIAGER_MP2_EQUIPMENT_HANDOFF validation gates a–e).
//
// Builds synthetic RawPerception fixtures (caps + gear[] per-slot durability + inventory) and
// verifies the pure decision function equipment_decide():
//   (a) no pickaxe owned                           → CraftReplace best tier
//   (b) held pickaxe at 10% durability + materials → CraftReplace (before it breaks)
//   (c) iron armour in inventory, slot unworn      → Equip
//   (d) stone pickaxe but iron now craftable        → TierUp
//   (e) full durable gear worn                      → None
// plus: per-slot armour wear (gear[]) → CraftReplace; low-durability hysteresis latch; the exported
// equip_goals()[] registry is well-formed. Zero-alloc by a global operator-new counter (D-2, measured).
//
// W1b `gear[]` LANDED — fixtures populate RawPerception.gear[] (mainhand + worn armour), which the
// module reads as its honest per-slot durability/worn source.
#include "voyager/ItemIds.hpp"
#include "voyager/Equipment.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>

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

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Fine item-table ids (mirror Equipment.cpp / item_table_26.1.2.json).
constexpr std::uint16_t kPickStone = 1255u;
constexpr std::uint16_t kPickIron  = 660u;
constexpr std::uint16_t kSwordIron = 663u;
const std::uint16_t kIronIngot = item_ids::id_by_name("iron_ingot");
const std::uint16_t kIronHelm  = item_ids::id_by_name("iron_helmet");
const std::uint16_t kIronChest = item_ids::id_by_name("iron_chestplate");
constexpr std::uint16_t kIronLegs  = 656u;
const std::uint16_t kIronBoots = item_ids::id_by_name("iron_boots");

sh::RawPerception make_perception() {
    sh::RawPerception p{};
    p.health = 20.0f; p.food = 20u;
    p.vitals.caps = 0;
    for (int i = 0; i < sh::RawPerception::kGearSlots; ++i) {
        p.gear[i].item_id = 0u; p.gear[i].durability_pct = 255u;   // empty / N/A
        p.gear[i].slot_kind = static_cast<std::uint8_t>(i);
    }
    return p;
}
void set_inv(sh::RawPerception& p, int slot, std::uint16_t id, std::uint16_t count = 1u) {
    p.inv[slot].item_id = id; p.inv[slot].count = count;
}
void set_gear(sh::RawPerception& p, std::uint8_t slot, std::uint16_t id, std::uint8_t dur_pct) {
    p.gear[slot].item_id = id; p.gear[slot].durability_pct = dur_pct;
    p.gear[slot].slot_kind = slot;
}
void give_cap(sh::RawPerception& p, std::int32_t bit) { p.vitals.caps |= bit; }
void wear_iron_set(sh::RawPerception& p, std::uint8_t dur) {
    set_gear(p, gr::HELMET, kIronHelm, dur); set_gear(p, gr::CHEST, kIronChest, dur);
    set_gear(p, gr::LEGS,   kIronLegs, dur); set_gear(p, gr::BOOTS, kIronBoots, dur);
}

}  // namespace

// ── (a) no pickaxe owned → CraftReplace best craftable tier (iron, ingots on hand) ───────────────
static void test_missing_pickaxe() {
    std::puts("--- (a) no pickaxe → CraftReplace ---");
    sh::RawPerception p = make_perception();      // caps = 0, gear empty → owns no pickaxe
    set_inv(p, 0, kIronIngot, 3u);                // materials for iron → "best tier"
    EquipState st;
    const EquipDecision d = equipment_decide(p, st);
    std::printf("  (a) act=%d want=%u urg=%.1f\n", static_cast<int>(d.act), d.want_item,
                static_cast<double>(d.urgency));
    check(d.act == EquipAct::CraftReplace,        "(a) act == CraftReplace");
    check(d.want_item == kPickIron,               "(a) want_item == iron_pickaxe (best craftable tier)");
    check(d.urgency == equip_urg::MISSING,        "(a) urgency == MISSING");
}

// ── (b) held pickaxe at 10% durability + materials → CraftReplace (before break) ─────────────────
static void test_worn_tool_replace() {
    std::puts("--- (b) held pickaxe at 10% → CraftReplace (before break) ---");
    sh::RawPerception p = make_perception();
    give_cap(p, sh::caps::PICKAXE); give_cap(p, sh::caps::SWORD);
    set_gear(p, gr::MAINHAND, kPickIron, 10u);    // holding an iron pickaxe worn to 10%
    set_inv(p, 0, kIronIngot, 3u);
    EquipState st;
    const EquipDecision d = equipment_decide(p, st);
    std::printf("  (b) act=%d want=%u urg=%.1f replacing=%d\n", static_cast<int>(d.act), d.want_item,
                static_cast<double>(d.urgency), st.replacing);
    check(d.act == EquipAct::CraftReplace,        "(b) act == CraftReplace (worn before break)");
    check(d.urgency == equip_urg::WEAR,           "(b) urgency == WEAR");
    check(d.want_item == kPickIron,               "(b) want_item == best craftable pickaxe (held kind)");
    check(st.replacing,                           "(b) low-durability latch set");
}

// ── (c) iron armour in inventory, slot unworn → Equip ────────────────────────────────────────────
static void test_equip_armour() {
    std::puts("--- (c) armour carried, slot unworn → Equip ---");
    sh::RawPerception p = make_perception();
    give_cap(p, sh::caps::PICKAXE); give_cap(p, sh::caps::SWORD);
    set_gear(p, gr::MAINHAND, kPickIron, 100u);   // healthy held tool (no wear)
    set_inv(p, 2, kIronChest);                    // chestplate carried; gear[CHEST] empty → not worn
    EquipState st;
    const EquipDecision d = equipment_decide(p, st);
    std::printf("  (c) act=%d slot=%u want=%u urg=%.1f\n", static_cast<int>(d.act), d.equip_slot,
                d.want_item, static_cast<double>(d.urgency));
    check(d.act == EquipAct::Equip,               "(c) act == Equip");
    check(d.equip_slot == 2u,                     "(c) equip_slot == 2 (the carried chestplate)");
    check(d.want_item == kIronChest,              "(c) want_item == the armour piece to wear");
    check(d.urgency == equip_urg::ARMOR,          "(c) urgency == ARMOR");
}

// ── (d) stone pickaxe but iron now craftable → TierUp ────────────────────────────────────────────
static void test_tier_up() {
    std::puts("--- (d) stone tool + iron craftable → TierUp ---");
    sh::RawPerception p = make_perception();
    give_cap(p, sh::caps::PICKAXE); give_cap(p, sh::caps::SWORD);
    set_gear(p, gr::MAINHAND, kPickStone, 100u);  // holding a healthy stone pickaxe (rank 2)
    set_inv(p, 1, kIronIngot, 3u);                // iron now craftable (rank 3)
    EquipState st;
    const EquipDecision d = equipment_decide(p, st);
    std::printf("  (d) act=%d want=%u urg=%.1f\n", static_cast<int>(d.act), d.want_item,
                static_cast<double>(d.urgency));
    check(d.act == EquipAct::TierUp,              "(d) act == TierUp");
    check(d.want_item == kPickIron,               "(d) want_item == iron_pickaxe (the upgrade)");
    check(d.urgency == equip_urg::TIERUP,         "(d) urgency == TIERUP");
}

// ── (e) full durable gear worn → None ────────────────────────────────────────────────────────────
static void test_none_when_geared() {
    std::puts("--- (e) full durable gear → None ---");
    sh::RawPerception p = make_perception();
    give_cap(p, sh::caps::PICKAXE); give_cap(p, sh::caps::SWORD);
    set_gear(p, gr::MAINHAND, kPickIron, 100u);   // healthy held tool
    wear_iron_set(p, 100u);                       // full iron armour worn; inventory empty
    EquipState st;
    const EquipDecision d = equipment_decide(p, st);
    std::printf("  (e) act=%d urg=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == EquipAct::None,                "(e) act == None");
    check(d.urgency == 0.0f,                      "(e) urgency == 0");
    check(d.equip_slot == 0xFFu,                  "(e) equip_slot stays 0xFF");
}

// ── per-slot armour wear (gear[]) → CraftReplace the worn piece ──────────────────────────────────
static void test_worn_armour_replace() {
    std::puts("--- worn armour (chest @15%) → CraftReplace ---");
    sh::RawPerception p = make_perception();
    give_cap(p, sh::caps::PICKAXE); give_cap(p, sh::caps::SWORD);
    set_gear(p, gr::MAINHAND, kPickIron, 100u);   // tool fine
    set_gear(p, gr::CHEST, kIronChest, 15u);      // chestplate worn below kArmorDurPct (20)
    EquipState st;
    const EquipDecision d = equipment_decide(p, st);
    std::printf("  worn-armour act=%d want=%u urg=%.1f\n", static_cast<int>(d.act), d.want_item,
                static_cast<double>(d.urgency));
    check(d.act == EquipAct::CraftReplace,        "worn armour → CraftReplace");
    check(d.want_item == kIronChest,              "worn armour → re-craft the worn piece (like-for-like)");
    check(d.urgency == equip_urg::WEAR,           "worn armour → WEAR urgency");
}

// ── hysteresis: the low-durability latch holds across a 10→30 oscillation, clears at >= 90% ──────
static void test_hysteresis() {
    std::puts("--- hysteresis: low-durability latch ---");
    sh::RawPerception p = make_perception();
    give_cap(p, sh::caps::PICKAXE); give_cap(p, sh::caps::SWORD);
    EquipState st;

    set_gear(p, gr::MAINHAND, kPickIron, 10u);
    const EquipDecision d1 = equipment_decide(p, st);
    check(d1.act == EquipAct::CraftReplace && st.replacing, "hys: 10% → CraftReplace (latch set)");

    set_gear(p, gr::MAINHAND, kPickIron, 30u);   // above trigger, below clear → latch holds (no thrash)
    const EquipDecision d2 = equipment_decide(p, st);
    check(d2.act == EquipAct::CraftReplace,                 "hys: 30% with latch → still CraftReplace");

    set_gear(p, gr::MAINHAND, kPickIron, 95u);   // a fresh tool → unlatch
    const EquipDecision d3 = equipment_decide(p, st);
    check(d3.act == EquipAct::None && !st.replacing,        "hys: 95% → unlatch, None");
}

// ── exported registry is well-formed (the supervisor concatenates it) ────────────────────────────
static void test_registry() {
    std::puts("--- equip_goals()[] registry ---");
    check(kEquipGoalCount == 6,                            "registry: 6 standing goals");
    check(equip_goals()[0].kind == MaintainKind::Tool && equip_goals()[0].item == kPickIron
          && equip_goals()[0].min_durability_pct == 25u,    "registry: iron pickaxe @25% is goal 0");
    check(equip_goals()[1].kind == MaintainKind::Weapon && equip_goals()[1].item == kSwordIron,
                                                          "registry: iron sword is goal 1");
    bool armour_ok = false;
    for (int i = 0; i < kEquipGoalCount; ++i)
        if (equip_goals()[i].kind == MaintainKind::Armor && equip_goals()[i].min_durability_pct == 20u)
            armour_ok = true;
    check(armour_ok,                                       "registry: armour goals at 20% durability");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    sh::RawPerception miss = make_perception();
    sh::RawPerception wear = make_perception(); give_cap(wear, sh::caps::PICKAXE); give_cap(wear, sh::caps::SWORD); set_gear(wear, gr::MAINHAND, kPickIron, 10u); set_inv(wear, 0, kIronIngot, 3u);
    sh::RawPerception awr  = make_perception(); give_cap(awr,  sh::caps::PICKAXE); give_cap(awr,  sh::caps::SWORD); set_gear(awr, gr::MAINHAND, kPickIron, 100u); set_gear(awr, gr::CHEST, kIronChest, 15u);
    sh::RawPerception arm  = make_perception(); give_cap(arm,  sh::caps::PICKAXE); give_cap(arm,  sh::caps::SWORD); set_gear(arm, gr::MAINHAND, kPickIron, 100u); set_inv(arm, 2, kIronChest);
    sh::RawPerception tier = make_perception(); give_cap(tier, sh::caps::PICKAXE); give_cap(tier, sh::caps::SWORD); set_gear(tier, gr::MAINHAND, kPickStone, 100u); set_inv(tier, 1, kIronIngot, 3u);
    sh::RawPerception ok   = make_perception(); give_cap(ok,   sh::caps::PICKAXE); give_cap(ok,   sh::caps::SWORD); set_gear(ok, gr::MAINHAND, kPickIron, 100u); wear_iron_set(ok, 100u);

    g_count = true; g_allocs = 0;
    volatile int sink = 0;
    EquipState s1, s2, s3, s4, s5, s6;
    sink += static_cast<int>(equipment_decide(miss, s1).act);
    sink += static_cast<int>(equipment_decide(wear, s2).act);
    sink += static_cast<int>(equipment_decide(awr,  s3).act);
    sink += static_cast<int>(equipment_decide(arm,  s4).act);
    sink += static_cast<int>(equipment_decide(tier, s5).act);
    sink += static_cast<int>(equipment_decide(ok,   s6).act);
    g_count = false;
    (void)sink;
    std::printf("  allocations across 6 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in equipment_decide (D-2)");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_equipment_test (MP-2 · EQUIPMENT — durability/craft-replace/equip/tier) ===");

    test_missing_pickaxe();
    test_worn_tool_replace();
    test_equip_armour();
    test_tier_up();
    test_none_when_geared();
    test_worn_armour_replace();
    test_hysteresis();
    test_registry();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_equipment_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_equipment_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
