// apps/voyager_agent/tests/voyager_vitals_test.cpp
// SURVIVAL · VITALS unit tests (PHYRIAGER_SURVIVAL_VITALS_HANDOFF validation gates a–g).
//
// Constructs synthetic RawPerception fixtures (HUD + hotbar + vision rays + entities) and verifies
// the pure decision function survival_vitals_decide():
//   (a) hungry + food in hotbar           → Eat, food_slot, URG_HUNGER
//   (b) starving                          → URG_HUNGER_CRIT
//   (c) low health + food                 → Eat (regen), URG_LOW_HEALTH, LowHealth
//   (d) low health, no food               → FleeTo, LowHealth
//   (e) on fire                           → FleeTo, URG_FIRE, Lava
//   (f) full vitals                       → None
//   (g) hunger hysteresis (16↔18)         → does NOT thrash eat on/off
// plus: lava-ahead vision ray → flee AWAY; flee toward a seen water entity; flee away from a seen
// hostile; hungry-but-no-food → SeekFood. Zero-alloc verified by a global operator-new counter
// (D-2, measured not assumed). No Ollama, no SHM, no Minecraft — pure data-structure tests.
#include "voyager/SurvivalVitals.hpp"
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
namespace bk = phyriad::voyager::shm::block;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Edible item-id set the test seeds (the supervisor populates this from a data dump live).
// Arbitrary stand-in ids: cooked_mutton / bread / golden_apple.
constexpr std::uint16_t kCookedMutton = 1001u;
constexpr std::uint16_t kBread        = 1002u;
constexpr std::uint16_t kGoldenApple  = 1003u;
const std::uint16_t kFoodIds[] = { kCookedMutton, kBread, kGoldenApple };

VitalsState fresh_state() {
    VitalsState st;
    st.food_ids = kFoodIds;
    st.n_food   = static_cast<std::uint16_t>(sizeof(kFoodIds) / sizeof(kFoodIds[0]));
    st.eating   = false;
    return st;
}

// Zeroed perception with healthy defaults (health/food full, facing yaw 0 → forward = +z, no
// hazards in the all-AIR vision fan).
sh::RawPerception make_perception() {
    sh::RawPerception p{};
    p.health = 20.0f;
    p.food   = 20u;
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.yaw = 0.0f; p.pitch = 0.0f;
    return p;
}

// Put a (stackable) food item in a hotbar slot (slot-indexed inv[0..8]).
void set_hotbar(sh::RawPerception& p, int slot, std::uint16_t item_id, std::uint16_t count = 1u) {
    p.inv[slot].item_id = item_id;
    p.inv[slot].count   = count;
}

// Vision fan flat index for (row, col): row 0 = top, col 0 = left; centre = straight ahead.
inline int vis_idx(int row, int col) { return row * sh::RawPerception::kVisCols + col; }
inline int vis_centre() { return vis_idx(sh::RawPerception::kVisRows / 2, sh::RawPerception::kVisCols / 2); }

}  // namespace

// ── (a) hungry + cooked_mutton in slot 2 → Eat, food_slot==2, URG_HUNGER ─────────────────────────
static void test_hunger_eat() {
    std::puts("--- (a) hunger → eat the hotbar food ---");
    sh::RawPerception p = make_perception();
    p.food = 10u;
    set_hotbar(p, 2, kCookedMutton);
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (a) act=%d slot=%u urg=%.1f\n", static_cast<int>(d.act), d.food_slot,
                static_cast<double>(d.urgency));
    check(d.act == VitalsAct::Eat,                 "(a) act == Eat");
    check(d.food_slot == 2u,                       "(a) food_slot == 2 (the cooked_mutton hotbar slot)");
    check(d.urgency == vitals_urg::HUNGER,         "(a) urgency == URG_HUNGER");
    check(d.threat == Threat::None,                "(a) threat == None (hunger is not a threat)");
    check(st.eating,                               "(a) eating latch set");
}

// ── (b) starving (food=1) + food in hotbar → URG_HUNGER_CRIT ─────────────────────────────────────
static void test_hunger_crit() {
    std::puts("--- (b) starving → critical urgency ---");
    sh::RawPerception p = make_perception();
    p.food = 1u;
    set_hotbar(p, 0, kBread);
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (b) act=%d slot=%u urg=%.1f\n", static_cast<int>(d.act), d.food_slot,
                static_cast<double>(d.urgency));
    check(d.act == VitalsAct::Eat,                 "(b) act == Eat");
    check(d.urgency == vitals_urg::HUNGER_CRIT,    "(b) urgency == URG_HUNGER_CRIT (food <= kStarving)");
}

// ── (c) low health + food in hotbar → Eat (regen), URG_LOW_HEALTH, LowHealth ─────────────────────
static void test_low_health_eats_for_regen() {
    std::puts("--- (c) low health + food → eat for regen ---");
    sh::RawPerception p = make_perception();
    p.health = 4.0f;
    p.food   = 8u;
    set_hotbar(p, 1, kGoldenApple);
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (c) act=%d slot=%u urg=%.1f threat=%d\n", static_cast<int>(d.act), d.food_slot,
                static_cast<double>(d.urgency), static_cast<int>(d.threat));
    check(d.act == VitalsAct::Eat,                 "(c) act == Eat (regen via full hunger)");
    check(d.food_slot == 1u,                       "(c) food_slot == 1");
    check(d.urgency == vitals_urg::LOW_HEALTH,     "(c) urgency == URG_LOW_HEALTH");
    check(d.threat == Threat::LowHealth,           "(c) threat == LowHealth");
}

// ── (d) low health, no food in hotbar → FleeTo, LowHealth ────────────────────────────────────────
static void test_low_health_flees() {
    std::puts("--- (d) low health, no food → flee to safety ---");
    sh::RawPerception p = make_perception();
    p.health = 4.0f;
    p.food   = 8u;          // hungry-ish, but the hotbar is EMPTY → cannot eat
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (d) act=%d urg=%.1f threat=%d tgt=(%.1f,%.1f)\n", static_cast<int>(d.act),
                static_cast<double>(d.urgency), static_cast<int>(d.threat),
                static_cast<double>(d.tx), static_cast<double>(d.tz));
    check(d.act == VitalsAct::FleeTo,              "(d) act == FleeTo");
    check(d.urgency == vitals_urg::LOW_HEALTH,     "(d) urgency == URG_LOW_HEALTH");
    check(d.threat == Threat::LowHealth,           "(d) threat == LowHealth");
}

// ── (d2) low health + a SEEN hostile at +z → flee AWAY (target -z) ───────────────────────────────
static void test_low_health_flees_away_from_hostile() {
    std::puts("--- (d2) low health + seen hostile → flee away from it ---");
    sh::RawPerception p = make_perception();
    p.health = 4.0f; p.food = 8u;
    p.entity_count = 1u;
    p.entities[0].cat = static_cast<std::uint8_t>(sh::ent::HOSTILE);
    p.entities[0].dx = 0.0f; p.entities[0].dz = 5.0f;   // zombie 5 blocks toward +z
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (d2) act=%d tgt=(%.1f,%.1f)\n", static_cast<int>(d.act),
                static_cast<double>(d.tx), static_cast<double>(d.tz));
    check(d.act == VitalsAct::FleeTo,              "(d2) act == FleeTo");
    check(d.tz < p.pz - 1.0f,                      "(d2) flee target heads AWAY from the +z hostile (tz < pz)");
}

// ── (e) on fire → FleeTo, URG_FIRE, Lava ─────────────────────────────────────────────────────────
static void test_on_fire() {
    std::puts("--- (e) on fire → flee, URG_FIRE ---");
    sh::RawPerception p = make_perception();
    p.vitals.on_fire = 1;
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (e) act=%d urg=%.1f threat=%d\n", static_cast<int>(d.act),
                static_cast<double>(d.urgency), static_cast<int>(d.threat));
    check(d.act == VitalsAct::FleeTo,              "(e) act == FleeTo");
    check(d.urgency == vitals_urg::FIRE,           "(e) urgency == URG_FIRE");
    check(d.threat == Threat::Lava,                "(e) threat == Lava");
}

// ── (e2) lava ray straight ahead (yaw 0 → +z) → flee AWAY (target -z) ────────────────────────────
static void test_lava_ahead_flees_back() {
    std::puts("--- (e2) lava ahead (vision) → flee opposite the bearing ---");
    sh::RawPerception p = make_perception();   // yaw 0 → forward = +z
    p.vision[vis_centre()].cat  = static_cast<std::uint16_t>(bk::LAVA);
    p.vision[vis_centre()].dist = 2.0f;        // within kLavaAhead (3)
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (e2) act=%d threat=%d urg=%.1f tgt=(%.1f,%.1f)\n", static_cast<int>(d.act),
                static_cast<int>(d.threat), static_cast<double>(d.urgency),
                static_cast<double>(d.tx), static_cast<double>(d.tz));
    check(d.act == VitalsAct::FleeTo,              "(e2) act == FleeTo (lava seen ahead, not on fire)");
    check(d.threat == Threat::Lava,                "(e2) threat == Lava");
    check(d.urgency == vitals_urg::FIRE,           "(e2) urgency == URG_FIRE");
    check(d.tz < p.pz - 1.0f,                      "(e2) flee target heads AWAY from the +z lava (tz < pz)");
}

// ── (e3) on fire + a seen WATER entity at +x → flee TOWARD the water (target +x) ─────────────────
static void test_on_fire_flees_to_water() {
    std::puts("--- (e3) on fire + seen water → flee toward the water ---");
    sh::RawPerception p = make_perception();
    p.vitals.on_fire = 1;
    p.entity_count = 1u;
    p.entities[0].cat = static_cast<std::uint8_t>(sh::ent::WATER);
    p.entities[0].dx = 6.0f; p.entities[0].dz = 0.0f;   // water 6 blocks toward +x
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (e3) act=%d tgt=(%.1f,%.1f)\n", static_cast<int>(d.act),
                static_cast<double>(d.tx), static_cast<double>(d.tz));
    check(d.act == VitalsAct::FleeTo,              "(e3) act == FleeTo");
    check(d.tx > p.px + 1.0f,                      "(e3) flee target heads TOWARD the +x water (tx > px)");
}

// ── (f) full vitals → None ───────────────────────────────────────────────────────────────────────
static void test_none_when_healthy() {
    std::puts("--- (f) full vitals → None ---");
    sh::RawPerception p = make_perception();   // health 20, food 20, no fire
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  (f) act=%d urg=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == VitalsAct::None,                "(f) act == None");
    check(d.urgency == 0.0f,                       "(f) urgency == 0");
    check(d.food_slot == 0xFFu,                    "(f) food_slot stays 0xFF (no eat)");
}

// ── (g) hunger hysteresis: a 16↔18 oscillation must NOT thrash eat on/off ────────────────────────
static void test_hunger_hysteresis() {
    std::puts("--- (g) hunger hysteresis (no thrash across 16<->18) ---");
    sh::RawPerception p = make_perception();
    set_hotbar(p, 3, kBread);
    VitalsState st = fresh_state();

    // food=16 (<= kEatBelow=17) → start eating (latch).
    p.food = 16u;
    VitalsDecision d1 = survival_vitals_decide(p, st);
    check(d1.act == VitalsAct::Eat && st.eating,   "(g) food=16 → Eat (latch set)");

    // food rises to 18 (> kEatBelow, but < kEatUntil=19) → WITHOUT hysteresis this would flip to
    // None and thrash; with the latch it KEEPS eating.
    p.food = 18u;
    VitalsDecision d2 = survival_vitals_decide(p, st);
    check(d2.act == VitalsAct::Eat,                "(g) food=18 with latch → still Eat (no thrash to None)");

    // dips back to 16 → still eating.
    p.food = 16u;
    VitalsDecision d3 = survival_vitals_decide(p, st);
    check(d3.act == VitalsAct::Eat,                "(g) food=16 again → still Eat (stable)");

    // tops up to 19 (>= kEatUntil) → unlatch, stop eating.
    p.food = 19u;
    VitalsDecision d4 = survival_vitals_decide(p, st);
    check(d4.act == VitalsAct::None && !st.eating, "(g) food=19 → unlatch, back to None (topped up)");
}

// ── hungry but NO food in hotbar → SeekFood (low urgency) ────────────────────────────────────────
static void test_seek_food_when_empty() {
    std::puts("--- hungry + empty hotbar → SeekFood ---");
    sh::RawPerception p = make_perception();
    p.food = 12u;          // hungry, but no edible item anywhere in the hotbar
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    std::printf("  seek act=%d urg=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == VitalsAct::SeekFood,            "hungry + no hotbar food → SeekFood");
    check(d.urgency == vitals_urg::SEEK_FOOD,      "SeekFood is low urgency");
}

// ── priority: fire beats hunger (return the single highest-urgency act) ──────────────────────────
static void test_fire_beats_hunger() {
    std::puts("--- priority: fire outranks hunger ---");
    sh::RawPerception p = make_perception();
    p.food = 2u;                       // starving (would be HUNGER_CRIT on its own)
    set_hotbar(p, 0, kBread);
    p.vitals.on_fire = 1;              // but on fire → fire wins
    VitalsState st = fresh_state();
    const VitalsDecision d = survival_vitals_decide(p, st);
    check(d.act == VitalsAct::FleeTo && d.threat == Threat::Lava,
          "on-fire-while-starving → FleeTo/Lava wins over Eat (highest urgency only)");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    // Build fixtures BEFORE arming the counter (the perception PODs are stack objects anyway).
    sh::RawPerception hungry = make_perception();   hungry.food = 10u; set_hotbar(hungry, 2, kBread);
    sh::RawPerception crit   = make_perception();   crit.food   = 1u;  set_hotbar(crit, 0, kBread);
    sh::RawPerception lowhp  = make_perception();   lowhp.health = 4.0f; lowhp.food = 8u; set_hotbar(lowhp, 1, kBread);
    sh::RawPerception flee   = make_perception();   flee.health = 4.0f; flee.food = 8u;
    sh::RawPerception fire   = make_perception();   fire.vitals.on_fire = 1;
    sh::RawPerception lava   = make_perception();   lava.vision[vis_centre()].cat = static_cast<std::uint16_t>(bk::LAVA); lava.vision[vis_centre()].dist = 2.0f;
    sh::RawPerception seek   = make_perception();   seek.food = 12u;
    sh::RawPerception none   = make_perception();
    VitalsState st = fresh_state();

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += static_cast<int>(survival_vitals_decide(hungry, st).act);
    sink += static_cast<int>(survival_vitals_decide(crit,   st).act);
    sink += static_cast<int>(survival_vitals_decide(lowhp,  st).act);
    sink += static_cast<int>(survival_vitals_decide(flee,   st).act);
    sink += static_cast<int>(survival_vitals_decide(fire,   st).act);
    sink += static_cast<int>(survival_vitals_decide(lava,   st).act);
    sink += static_cast<int>(survival_vitals_decide(seek,   st).act);
    sink += static_cast<int>(survival_vitals_decide(none,   st).act);
    g_count = false;
    (void)sink;
    std::printf("  allocations across 8 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in survival_vitals_decide (D-2)");
}

int main() {
    std::puts("=== voyager_vitals_test (SURVIVAL · VITALS — hunger / low-health / fire-lava) ===");

    test_hunger_eat();
    test_hunger_crit();
    test_low_health_eats_for_regen();
    test_low_health_flees();
    test_low_health_flees_away_from_hostile();
    test_on_fire();
    test_lava_ahead_flees_back();
    test_on_fire_flees_to_water();
    test_none_when_healthy();
    test_hunger_hysteresis();
    test_seek_food_when_empty();
    test_fire_beats_hunger();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_vitals_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_vitals_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
