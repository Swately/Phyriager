// apps/voyager_agent/tests/voyager_farming_test.cpp
// LOOPS · MP-1b — FOOD via AGRICULTURE & HUSBANDRY (PHYRIAGER_MP1B_FARMING_HANDOFF).
//
// Pure logic over PODs — no Ollama, no SHM transport, no Minecraft. Builds RawPerception fixtures from
// the W1b fields (interactables[] with crop maturity, entities[] with baby/breedable Ent.flags, the
// slot-indexed hotbar inv[]) and asserts the handoff gates:
//   (a) ripe wheat in interactables (maturity 7)      → Harvest (punch it; hold_slot none)
//   (b) empty tilled soil + wheat_seeds in hotbar      → Plant (hold the seed slot)
//   (c) tillable soil + a hoe in hotbar (no seed)      → Till  (hold the hoe slot)
//   (d) two adult breedable cows + wheat in hotbar     → Breed (hold the food slot)
//   (e) (d) + a baby present                           → NOT bred again (None)
//   (f) tillable soil but no hoe AND no seed           → None
//   (+) precedence: Harvest > Plant > Till; Plant > Till when both a seed and a hoe are held
//   (+) hold_slot maps to the REAL hotbar slot (seed parked at slot 4 → hold_slot == 4)
//   (g) registry: kFarmGoals exports {FoodStock, carrot, kCropFoodMin}
//   (z) ZERO-ALLOC: farm_decide makes 0 heap allocations (D-2)
#include "voyager/ItemIds.hpp"
#include "voyager/Farming.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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

// Canonical item ids (item_table_26.1.2.json "index") used in the fixtures.
static constexpr std::uint16_t kWheatSeeds = 1449u, kIronHoe = 653u, kWheat = 1448u,
                               kCarrot = 198u, kStone = 1u /*arbitrary non-farm filler*/;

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
// Append an inventory entry at the next slot (slots 0.. are the hotbar — slot-indexed like the mod).
void add_inv(sh::RawPerception& p, std::uint16_t item_id, std::uint16_t count) {
    if (p.inv_count >= sh::RawPerception::kMaxInv) return;
    auto& s = p.inv[p.inv_count];
    s.item_id = item_id; s.count = count;
    ++p.inv_count;
}
void add_interactable(sh::RawPerception& p, std::uint8_t kind, std::uint8_t state,
                      float dx, float dy, float dz) {
    if (p.interact_count >= sh::RawPerception::kMaxInteract) return;
    auto& it = p.interactables[p.interact_count];
    it.kind = kind; it.state = state; it.dx = dx; it.dy = dy; it.dz = dz;
    ++p.interact_count;
}
void add_ent(sh::RawPerception& p, std::uint8_t cat, float dx, float dy, float dz, std::uint8_t flags) {
    if (p.entity_count >= sh::RawPerception::kMaxEnt) return;
    auto& e = p.entities[p.entity_count];
    e.dx = dx; e.dy = dy; e.dz = dz; e.cat = cat; e.flags = flags;
    ++p.entity_count;
}
} // namespace

void test_harvest() {
    sh::RawPerception p = mk_perc();
    add_interactable(p, sh::interact::CROP, /*age*/ farm::kMatureAge, 1.0f, 0.0f, 0.5f);  // ripe wheat
    FarmState st{}; FarmDecision d = farm_decide(p, st);
    check(d.act == FarmAct::Harvest,                "(a) ripe crop (maturity 7) → Harvest");
    check(std::abs(d.tx - 1.0f) < 0.01f && std::abs(d.tz - 0.5f) < 0.01f,
                                                     "(a) Harvest target is the crop world pos");
    check(d.hold_slot == 0xFFu,                     "(a) Harvest holds nothing (punch the crop)");
    check(d.urgency == farm::URG_FARM,              "(a) urgency == URG_FARM");

    // Honesty: an UNRIPE crop (age < 7) is NOT harvested (no instant growth, no premature pull).
    sh::RawPerception p2 = mk_perc();
    add_interactable(p2, sh::interact::CROP, /*age*/ 3u, 1.0f, 0.0f, 0.0f);
    FarmState st2{}; FarmDecision d2 = farm_decide(p2, st2);
    check(d2.act != FarmAct::Harvest,               "(a) unripe crop (age 3) → NOT Harvest");
}

void test_plant() {
    sh::RawPerception p = mk_perc();
    add_inv(p, kWheatSeeds, 16u);                                    // seeds in hotbar slot 0
    add_interactable(p, sh::interact::TILLABLE_SOIL, 0u, 2.0f, 0.0f, 0.0f);
    FarmState st{}; FarmDecision d = farm_decide(p, st);
    check(d.act == FarmAct::Plant,                  "(b) seed in hotbar + tilled soil → Plant");
    check(d.hold_slot == 0u,                        "(b) Plant holds the seed's hotbar slot (0)");
    check(std::abs(d.tx - 2.0f) < 0.01f,            "(b) Plant target is the soil world pos");
    check(d.urgency == farm::URG_FARM,              "(b) urgency == URG_FARM");
}

void test_till() {
    sh::RawPerception p = mk_perc();
    add_inv(p, kIronHoe, 1u);                                        // hoe in hotbar slot 0, NO seed
    add_interactable(p, sh::interact::TILLABLE_SOIL, 0u, 1.0f, 0.0f, 1.0f);
    FarmState st{}; FarmDecision d = farm_decide(p, st);
    check(d.act == FarmAct::Till,                   "(c) hoe in hotbar + tillable soil (no seed) → Till");
    check(d.hold_slot == 0u,                        "(c) Till holds the hoe's hotbar slot (0)");
    check(d.urgency == farm::URG_FARM,              "(c) urgency == URG_FARM");
}

void test_breed() {
    sh::RawPerception p = mk_perc();
    add_inv(p, kWheat, 4u);                                          // breeding food in hotbar slot 0
    add_ent(p, sh::ent::PASSIVE,  1.0f, 0.0f, 1.0f, sh::entflag::BREEDABLE);   // adult, ready
    add_ent(p, sh::ent::PASSIVE, -1.0f, 0.0f, 1.0f, sh::entflag::BREEDABLE);   // adult, ready
    FarmState st{}; FarmDecision d = farm_decide(p, st);
    check(d.act == FarmAct::Breed,                  "(d) two adult breedable animals + food → Breed");
    check(d.hold_slot == 0u,                        "(d) Breed holds the food's hotbar slot (0)");
    check(d.urgency == farm::URG_BREED,             "(d) urgency == URG_BREED");
    check(st.commit_ticks > 0u,                     "(d) locks the breed partner (hysteresis armed)");

    // Honesty / no-overbreed: a baby already present → do NOT breed again.
    sh::RawPerception pe = mk_perc();
    add_inv(pe, kWheat, 4u);
    add_ent(pe, sh::ent::PASSIVE,  1.0f, 0.0f, 1.0f, sh::entflag::BREEDABLE);
    add_ent(pe, sh::ent::PASSIVE, -1.0f, 0.0f, 1.0f, sh::entflag::BREEDABLE);
    add_ent(pe, sh::ent::PASSIVE,  0.5f, 0.0f, 0.5f, sh::entflag::BABY);       // offspring already growing
    FarmState ste{}; FarmDecision de = farm_decide(pe, ste);
    check(de.act != FarmAct::Breed,                 "(e) a baby present → NOT bred again");

    // Only ONE adult (no pair) → cannot breed.
    sh::RawPerception p1 = mk_perc();
    add_inv(p1, kWheat, 4u);
    add_ent(p1, sh::ent::PASSIVE, 1.0f, 0.0f, 1.0f, sh::entflag::BREEDABLE);
    FarmState st1{}; FarmDecision d1 = farm_decide(p1, st1);
    check(d1.act != FarmAct::Breed,                 "(d) a single adult (no pair) → NOT Breed");
}

void test_none() {
    // Tillable soil in view but NEITHER a hoe NOR a seed held → cannot act → None.
    sh::RawPerception p = mk_perc();
    add_inv(p, kStone, 8u);                                          // irrelevant filler item
    add_interactable(p, sh::interact::TILLABLE_SOIL, 0u, 2.0f, 0.0f, 0.0f);
    FarmState st{}; FarmDecision d = farm_decide(p, st);
    check(d.act == FarmAct::None && d.urgency == 0.0f, "(f) no tool/seed → None, urgency 0");

    // Nothing perceived at all → None.
    sh::RawPerception pn = mk_perc();
    FarmState stn{}; FarmDecision dn = farm_decide(pn, stn);
    check(dn.act == FarmAct::None,                  "(f) nothing perceived → None");
}

void test_precedence() {
    // Ripe crop + seeds + soil → Harvest wins (highest priority).
    sh::RawPerception ph = mk_perc();
    add_inv(ph, kWheatSeeds, 16u);
    add_interactable(ph, sh::interact::TILLABLE_SOIL, 0u, 2.0f, 0.0f, 0.0f);
    add_interactable(ph, sh::interact::CROP, farm::kMatureAge, 1.0f, 0.0f, 0.0f);
    FarmState sth{}; FarmDecision dh = farm_decide(ph, sth);
    check(dh.act == FarmAct::Harvest,               "(+) Harvest > Plant when a ripe crop is in view");

    // Seed AND hoe both held + soil → Plant wins over Till (fill soil before tilling more).
    sh::RawPerception pp = mk_perc();
    add_inv(pp, kIronHoe, 1u);                                       // slot 0
    add_inv(pp, kWheatSeeds, 16u);                                   // slot 1
    add_interactable(pp, sh::interact::TILLABLE_SOIL, 0u, 2.0f, 0.0f, 0.0f);
    FarmState stp{}; FarmDecision dp = farm_decide(pp, stp);
    check(dp.act == FarmAct::Plant,                 "(+) Plant > Till when both a seed and a hoe are held");
    check(dp.hold_slot == 1u,                       "(+) Plant holds the seed's real hotbar slot (1, not the hoe)");
}

void test_holdslot_mapping() {
    // A seed parked at hotbar slot 4 (slots 0-3 empty) → hold_slot == 4 (slot-indexed hotbar).
    sh::RawPerception p = mk_perc();
    p.inv[4].item_id = kWheatSeeds; p.inv[4].count = 8u;
    p.inv_count = 5u;                                                // slots 0-3 empty (id 0), 4 = seeds
    add_interactable(p, sh::interact::TILLABLE_SOIL, 0u, 1.0f, 0.0f, 0.0f);
    FarmState st{}; FarmDecision d = farm_decide(p, st);
    check(d.act == FarmAct::Plant && d.hold_slot == 4u,
                                                     "(+) hold_slot maps to the REAL hotbar slot (4)");
}

void test_registry() {
    check(kFarmGoalsCount == 1,                          "(g) kFarmGoals exports one standing goal");
    check(farm_goals()[0].kind == MaintainKind::FoodStock, "(g) goal kind == FoodStock");
    check(farm_goals()[0].item == farm::kRepCropFood && farm_goals()[0].item == kCarrot,
                                                          "(g) goal item == carrot (representative crop food)");
    check(farm_goals()[0].min_count == farm::kCropFoodMin, "(g) goal min_count == kCropFoodMin");
}

void test_zero_alloc() {
    sh::RawPerception harvest = mk_perc(); add_interactable(harvest, sh::interact::CROP, farm::kMatureAge, 1,0,0);
    sh::RawPerception plant   = mk_perc(); add_inv(plant, kWheatSeeds, 16u); add_interactable(plant, sh::interact::TILLABLE_SOIL, 0u, 2,0,0);
    sh::RawPerception till    = mk_perc(); add_inv(till, kIronHoe, 1u);      add_interactable(till,  sh::interact::TILLABLE_SOIL, 0u, 2,0,0);
    sh::RawPerception breed   = mk_perc(); add_inv(breed, kWheat, 4u);
        add_ent(breed, sh::ent::PASSIVE, 1,0,1, sh::entflag::BREEDABLE); add_ent(breed, sh::ent::PASSIVE, -1,0,1, sh::entflag::BREEDABLE);
    sh::RawPerception none    = mk_perc();

    FarmState s1{}, s2{}, s3{}, s4{}, s5{};
    const long before = g_alloc_count;
    for (int i = 0; i < 2000; ++i) {
        volatile auto a = farm_decide(harvest, s1);
        volatile auto b = farm_decide(plant,   s2);
        volatile auto c = farm_decide(till,    s3);
        volatile auto e = farm_decide(breed,   s4);
        volatile auto f = farm_decide(none,    s5);
        (void)a; (void)b; (void)c; (void)e; (void)f;
    }
    check(g_alloc_count - before == 0, "(z) farm_decide makes ZERO heap allocations (D-2)");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_farming_test (LOOPS · MP-1b — food via agriculture & husbandry) ===");
    test_harvest();
    test_plant();
    test_till();
    test_breed();
    test_none();
    test_precedence();
    test_holdslot_mapping();
    test_registry();
    test_zero_alloc();
    if (failures == 0) { std::puts("\nvoyager_farming_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_farming_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
