// apps/voyager_agent/tests/voyager_huntcook_test.cpp
// LOOPS · MP-1a — FOOD via HUNT & COOK (PHYRIAGER_MP1A_HUNTCOOK_HANDOFF).
//
// Pure logic over PODs — no Ollama, no SHM transport, no Minecraft. Builds RawPerception fixtures
// (seen entities + inventory + caps) and asserts the handoff gates:
//   (a) raw beef + furnace + fuel        → Cook(cooked_beef)
//   (b) low food-stock + cow @4 blocks   → Hunt it (target set toward the cow)
//   (c) only a BABY cow seen             → None (no hunting babies)
//   (d) food-stock satisfied             → None (no needless slaughter)
//   (e) nothing perceived                → None
//   (f) anti-thrash: a single cow holds the same Hunt target across ticks
//   (g) registry: kFoodGoals exports {FoodStock, cooked_beef, N}
//   (z) ZERO-ALLOC: huntcook_decide makes 0 heap allocations (D-2)
#include "voyager/ItemIds.hpp"
#include "voyager/HuntCook.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <new>

// ── Global operator-new counter (D-2: assert the hot path never touches the heap). ──
static long g_alloc_count = 0;
void* operator new(std::size_t n)               { ++g_alloc_count; return std::malloc(n ? n : 1); }
void* operator new[](std::size_t n)             { ++g_alloc_count; return std::malloc(n ? n : 1); }
void  operator delete(void* p) noexcept         { std::free(p); }
void  operator delete[](void* p) noexcept       { std::free(p); }
void  operator delete(void* p, std::size_t) noexcept   { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;
namespace hc = phyriad::voyager::huntcook;

// Canonical item ids (item_table_26.1.2.json) used in the fixtures.
static constexpr std::uint16_t kBeef = 72u, kCookedBeef = 277u, kCoal = 253u;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

sh::RawPerception mk_perc() {
    sh::RawPerception p{};
    std::memset(&p, 0, sizeof(p));
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.health = 20.0f; p.food = 20u;
    return p;
}
void add_ent(sh::RawPerception& p, std::uint8_t cat, float dx, float dy, float dz, bool baby) {
    if (p.entity_count >= sh::RawPerception::kMaxEnt) return;
    auto& e = p.entities[p.entity_count];
    e.dx = dx; e.dy = dy; e.dz = dz;
    e.cat = cat;
    e.flags = (std::uint8_t)(baby ? hc::kEntFlagBaby : 0u);
    ++p.entity_count;
}
void add_inv(sh::RawPerception& p, std::uint16_t item_id, std::uint16_t count) {
    if (p.inv_count >= sh::RawPerception::kMaxInv) return;
    auto& s = p.inv[p.inv_count];
    s.item_id = item_id; s.count = count;
    ++p.inv_count;
}
} // namespace

void test_cook() {
    sh::RawPerception p = mk_perc();
    add_inv(p, kBeef, 2u);                  // raw beef in hand
    add_inv(p, kCoal, 1u);                  // fuel
    p.vitals.caps |= sh::caps::FURNACE;     // a furnace to use
    HuntCookState st{}; HuntCookDecision d = huntcook_decide(p, st);
    check(d.act == HuntCookAct::Cook,            "(a) raw beef + furnace + fuel → Cook");
    check(d.cook_result == kCookedBeef,          "(a) cook_result == cooked_beef id (→ smelt_item)");
    check(d.urgency == hc::URG_HUNTCOOK,         "(a) urgency == URG_HUNTCOOK");

    // Honesty: raw beef + furnace but NO fuel → does NOT cook (no instant/free smelt).
    sh::RawPerception p2 = mk_perc();
    add_inv(p2, kBeef, 2u);
    p2.vitals.caps |= sh::caps::FURNACE;     // furnace but no fuel
    HuntCookState st2{}; HuntCookDecision d2 = huntcook_decide(p2, st2);
    check(d2.act != HuntCookAct::Cook,           "(a) no fuel → NOT Cook (real fuel required)");
}

void test_hunt() {
    sh::RawPerception p = mk_perc();          // 0 cooked food → food-stock deficit
    add_ent(p, sh::ent::PASSIVE, 0.0f, 0.0f, 4.0f, /*baby=*/false);   // a cow 4 blocks ahead (+z)
    HuntCookState st{}; HuntCookDecision d = huntcook_decide(p, st);
    check(d.act == HuntCookAct::Hunt,            "(b) low stock + cow @4 → Hunt");
    check(d.cook_result == 0u,                   "(b) Hunt carries no cook_result");
    check(d.tz > 0.0f && std::abs(d.tz - 4.0f) < 0.01f,
                                                  "(b) Hunt target is the cow's world pos (+z 4)");
    check(d.urgency == hc::URG_HUNTCOOK,         "(b) urgency == URG_HUNTCOOK");
    check(st.commit_ticks > 0u,                  "(b) locks the hunt target (hysteresis armed)");
}

void test_skip_baby() {
    sh::RawPerception p = mk_perc();          // deficit, but the only animal is a baby
    add_ent(p, sh::ent::PASSIVE, 0.0f, 0.0f, 4.0f, /*baby=*/true);
    HuntCookState st{}; HuntCookDecision d = huntcook_decide(p, st);
    check(d.act == HuntCookAct::None,            "(c) only a baby cow → None (never hunt babies)");
}

void test_stock_satisfied() {
    sh::RawPerception p = mk_perc();
    add_inv(p, kCookedBeef, hc::kFoodStockMin); // stock met exactly (>= N)
    add_ent(p, sh::ent::PASSIVE, 0.0f, 0.0f, 4.0f, false);   // a cow IS in range...
    HuntCookState st{}; HuntCookDecision d = huntcook_decide(p, st);
    check(d.act == HuntCookAct::None,            "(d) food-stock satisfied → None (no needless slaughter)");
}

void test_nothing() {
    sh::RawPerception p = mk_perc();           // empty: no raw, no animals
    HuntCookState st{}; HuntCookDecision d = huntcook_decide(p, st);
    check(d.act == HuntCookAct::None && d.urgency == 0.0f, "(e) nothing perceived → None, urgency 0");
}

void test_anti_thrash() {
    // A single cow + stable deficit → the Hunt target stays fixed across ticks (no flip).
    sh::RawPerception p = mk_perc();
    add_ent(p, sh::ent::PASSIVE, 1.0f, 0.0f, 4.0f, false);
    HuntCookState st{};
    bool stable = true; float tx0 = 0, tz0 = 0;
    for (int i = 0; i < 20; ++i) {
        HuntCookDecision d = huntcook_decide(p, st);
        if (d.act != HuntCookAct::Hunt) { stable = false; break; }
        if (i == 0) { tx0 = d.tx; tz0 = d.tz; }
        else if (std::abs(d.tx - tx0) > 0.01f || std::abs(d.tz - tz0) > 0.01f) { stable = false; break; }
    }
    check(stable, "(f) single cow → Hunt target stable across 20 ticks (anti-thrash)");
}

void test_registry() {
    check(kFoodGoalsCount == 1, "(g) kFoodGoals exports one standing goal");
    check(food_goals()[0].kind == MaintainKind::FoodStock, "(g) goal kind == FoodStock");
    check(food_goals()[0].item == kCookedBeef,             "(g) goal item == cooked_beef (representative)");
    check(food_goals()[0].min_count == hc::kFoodStockMin,  "(g) goal min_count == kFoodStockMin");
}

void test_zero_alloc() {
    sh::RawPerception cook = mk_perc();  add_inv(cook, kBeef, 2u); add_inv(cook, kCoal, 1u); cook.vitals.caps |= sh::caps::FURNACE;
    sh::RawPerception hunt = mk_perc();  add_ent(hunt, sh::ent::PASSIVE, 1.0f, 0.0f, 4.0f, false);
    sh::RawPerception baby = mk_perc();  add_ent(baby, sh::ent::PASSIVE, 0.0f, 0.0f, 3.0f, true);
    sh::RawPerception none = mk_perc();  add_inv(none, kCookedBeef, hc::kFoodStockMin);

    HuntCookState s1{}, s2{}, s3{}, s4{};
    const long before = g_alloc_count;
    for (int i = 0; i < 2000; ++i) {
        volatile auto a = huntcook_decide(cook, s1);
        volatile auto b = huntcook_decide(hunt, s2);
        volatile auto c = huntcook_decide(baby, s3);
        volatile auto e = huntcook_decide(none, s4);
        (void)a; (void)b; (void)c; (void)e;
    }
    check(g_alloc_count - before == 0, "(z) huntcook_decide makes ZERO heap allocations (D-2)");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_huntcook_test (LOOPS · MP-1a — food via hunt & cook) ===");
    test_cook();
    test_hunt();
    test_skip_baby();
    test_stock_satisfied();
    test_nothing();
    test_anti_thrash();
    test_registry();
    test_zero_alloc();
    if (failures == 0) { std::puts("\nvoyager_huntcook_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_huntcook_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
