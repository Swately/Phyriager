// apps/voyager_agent/tests/voyager_combat_test.cpp
// SURVIVAL · COMBAT — the threat-response decision layer (PHYRIAGER_SURVIVAL_COMBAT_HANDOFF).
//
// Pure logic over PODs — no Ollama, no SHM transport, no Minecraft. Builds RawPerception
// fixtures (seen entities + heard sounds + a hotbar sword) and asserts the handoff's gates:
//   (a) creeper at 3 blocks            → Backoff, want_attack==false, URG_CREEPER
//   (b) one zombie at 2 + sword + hp20 → Fight,   want_attack==true,  weapon_slot set
//   (c) one zombie, NO sword           → Flee
//   (d) three zombies + sword          → Flee (outnumbered)
//   (e) nothing seen, "Creeper hisses" → Backoff facing the heard bearing (blind spot)
//   (f) only a passive cow seen        → None, urgency 0
//   (g) anti-thrash: a single zombie never flips Fight↔Flee across ticks
//   (h) honesty: an unseen+unheard mob is NEVER reacted to (no radar)
//   (z) ZERO-ALLOC: combat_decide makes 0 heap allocations (D-2).
#include "voyager/Combat.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/AgentBlackboard.hpp"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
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
namespace cb = phyriad::voyager::combat;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

sh::RawPerception mk_perc(float health = 20.0f, float yaw = 0.0f) {
    sh::RawPerception p{};
    std::memset(&p, 0, sizeof(p));
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.yaw = yaw; p.pitch = 0.0f;
    p.health = health;
    return p;
}

void add_ent(sh::RawPerception& p, std::uint8_t cat, float dx, float dy, float dz, bool approaching) {
    if (p.entity_count >= sh::RawPerception::kMaxEnt) return;
    auto& e = p.entities[p.entity_count];
    e.dx = dx; e.dy = dy; e.dz = dz;
    e.cat = cat;
    e.flags = approaching ? 0x1u : 0x0u;
    ++p.entity_count;
}

void add_sound(sh::RawPerception& p, const char* text, float dx, float dz) {
    if (p.snd_count >= sh::RawPerception::kMaxSnd) return;
    auto& s = p.sounds[p.snd_count];
    s.dx = dx; s.dz = dz;
    std::memset(s.text, 0, sizeof(s.text));
    std::strncpy(s.text, text, sizeof(s.text) - 1);
    ++p.snd_count;
}

// Place an iron_sword (item_id 663) in a hotbar slot; widen inv_count to cover the hotbar.
void give_sword(sh::RawPerception& p, int slot = 0) {
    p.inv[slot].item_cat = sh::item::TOOL;
    p.inv[slot].count    = 1;
    p.inv[slot].item_id  = 663u;   // iron_sword
    if (p.inv_count < (std::uint8_t)(slot + 1)) p.inv_count = (std::uint8_t)(slot + 1);
}

void test_creeper_backoff() {
    sh::RawPerception p = mk_perc();
    add_ent(p, sh::ent::CREEPER, 0.0f, 0.0f, 3.0f, /*approaching=*/true);  // 3 blocks ahead
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::Backoff, "(a) creeper @3 → Backoff");
    check(d.want_attack == false,      "(a) never melee a creeper (want_attack==false)");
    check(d.urgency == cb::URG_CREEPER, "(a) urgency == URG_CREEPER");
    check(d.threat == Threat::Creeper,  "(a) threat == Creeper");
    check(d.weapon_slot == 0xFFu,       "(a) Backoff holds no weapon");
    check(d.tz < 0.0f,                  "(a) move target is AWAY from the creeper (ahead → flee back)");
}

void test_hostile_fight() {
    sh::RawPerception p = mk_perc(/*health=*/20.0f, /*yaw=*/0.0f);
    add_ent(p, sh::ent::HOSTILE, 0.0f, 0.0f, 2.0f, /*approaching=*/true);  // zombie 2 ahead
    give_sword(p, 3);
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::Fight,    "(b) zombie@2 + sword + hp20 → Fight");
    check(d.want_attack == true,        "(b) in melee range + facing → want_attack==true");
    check(d.weapon_slot == 3u,          "(b) weapon_slot points at the hotbar sword (slot 3)");
    check(d.urgency == cb::URG_HOSTILE,  "(b) urgency == URG_HOSTILE");
    check(d.threat == Threat::Hostile,   "(b) threat == Hostile");
}

void test_hostile_no_sword_flees() {
    sh::RawPerception p = mk_perc(20.0f);
    add_ent(p, sh::ent::HOSTILE, 0.0f, 0.0f, 2.0f, true);   // zombie, but NO sword
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::Flee,     "(c) zombie, no sword → Flee");
    check(d.want_attack == false,       "(c) Flee does not attack");
    check(d.weapon_slot == 0xFFu,       "(c) Flee holds no weapon (barehand)");
}

void test_outnumbered_flees() {
    sh::RawPerception p = mk_perc(20.0f);
    add_ent(p, sh::ent::HOSTILE, 0.0f, 0.0f, 2.0f, true);
    add_ent(p, sh::ent::HOSTILE, 2.0f, 0.0f, 1.0f, true);
    add_ent(p, sh::ent::HOSTILE, -1.0f, 0.0f, 2.0f, true);  // 3 seen > kMaxFightable(2)
    give_sword(p, 0);
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::Flee,     "(d) three zombies + sword → Flee (outnumbered)");
    check(d.threat == Threat::Hostile,  "(d) threat == Hostile");
}

void test_heard_creeper_backoff() {
    sh::RawPerception p = mk_perc(20.0f);
    // Nothing SEEN; a creeper hisses BEHIND (dz negative → bearing yaw ~180).
    add_sound(p, "Creeper hisses", 0.0f, -3.0f);
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::Backoff,  "(e) heard 'Creeper hisses' (nothing seen) → Backoff");
    check(d.threat == Threat::Creeper,  "(e) threat == Creeper (heard)");
    check(d.urgency == cb::URG_CREEPER,  "(e) urgency == URG_CREEPER");
    // Backoff faces TOWARD the heard bearing; the bearing is behind (~180°).
    const float expect = std::atan2(-0.0f, -3.0f) * 180.0f / 3.14159265358979323846f;
    check(std::fabs(std::fabs(d.face_yaw) - std::fabs(expect)) < 1.0f,
          "(e) face_yaw tracks the heard bearing (turns to face the blind-spot creeper)");
    check(d.tz > 0.0f,                  "(e) move target is AWAY from the behind-creeper (+z)");
}

void test_passive_only_none() {
    sh::RawPerception p = mk_perc(20.0f);
    add_ent(p, sh::ent::PASSIVE, 0.0f, 0.0f, 3.0f, false);  // a cow — not a threat
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::None,     "(f) only a passive cow → None");
    check(d.urgency == 0.0f,            "(f) no perceived threat → urgency 0");
    check(d.threat == Threat::None,     "(f) threat == None");
}

void test_anti_thrash() {
    // A single zombie, stable gates → the act must stay Fight across many ticks (no Fight↔Flee flip).
    sh::RawPerception p = mk_perc(20.0f, 0.0f);
    add_ent(p, sh::ent::HOSTILE, 0.0f, 0.0f, 2.5f, true);
    give_sword(p, 0);
    CombatState st{};
    bool all_fight = true;
    for (int i = 0; i < 30; ++i) {
        CombatDecision d = combat_decide(p, st);
        if (d.act != CombatAct::Fight) { all_fight = false; break; }
    }
    check(all_fight, "(g) single zombie never flips Fight↔Flee across 30 ticks (anti-thrash)");

    // And commitment holds the SAME target when a second, slightly-closer zombie appears mid-commit.
    CombatState st2{};
    sh::RawPerception p1 = mk_perc(20.0f, 0.0f);
    add_ent(p1, sh::ent::HOSTILE, 0.0f, 0.0f, 3.0f, true);   // target A (ahead)
    give_sword(p1, 0);
    CombatDecision d1 = combat_decide(p1, st2);
    check(d1.act == CombatAct::Fight && st2.commit_ticks > 0u, "(g) locks onto target A");
    sh::RawPerception p2 = mk_perc(20.0f, 0.0f);
    add_ent(p2, sh::ent::HOSTILE, 0.0f, 0.0f, 3.0f, true);   // A still there
    add_ent(p2, sh::ent::HOSTILE, 6.0f, 0.0f, 0.5f, true);   // B appears closer-ish, far bearing
    give_sword(p2, 0);
    CombatDecision d2 = combat_decide(p2, st2);
    check(std::fabs(st2.locked_dx - 0.0f) < cb::kLockTol,
          "(g) stays committed to A's bearing, not the new B (no target thrash)");
    (void)d2;
}

void test_honesty_no_radar() {
    // An empty perception (a mob exists in the world but is neither seen nor heard) → No reaction.
    sh::RawPerception p = mk_perc(20.0f);
    CombatState st{}; CombatDecision d = combat_decide(p, st);
    check(d.act == CombatAct::None && d.urgency == 0.0f,
          "(h) honesty: an unseen+unheard mob is NEVER reacted to (no mob radar)");
}

void test_zero_alloc() {
    // Exercise every branch many times; the heap counter must not move (D-2).
    sh::RawPerception fight = mk_perc(20.0f);  add_ent(fight, sh::ent::HOSTILE, 0,0,2, true); give_sword(fight,0);
    sh::RawPerception cre   = mk_perc(20.0f);  add_ent(cre,   sh::ent::CREEPER, 0,0,3, true);
    sh::RawPerception heard = mk_perc(20.0f);  add_sound(heard, "Zombie groans", 1.0f, -2.0f);
    sh::RawPerception flee  = mk_perc(20.0f);
    add_ent(flee, sh::ent::HOSTILE, 0,0,2, true); add_ent(flee, sh::ent::HOSTILE, 1,0,2, true);
    add_ent(flee, sh::ent::HOSTILE, -1,0,2, true); give_sword(flee, 1);

    CombatState s1{}, s2{}, s3{}, s4{};
    const long before = g_alloc_count;
    for (int i = 0; i < 2000; ++i) {
        volatile auto a = combat_decide(fight, s1);
        volatile auto b = combat_decide(cre,   s2);
        volatile auto c = combat_decide(heard, s3);
        volatile auto e = combat_decide(flee,  s4);
        (void)a; (void)b; (void)c; (void)e;
    }
    const long delta = g_alloc_count - before;
    check(delta == 0, "(z) combat_decide makes ZERO heap allocations (D-2)");
}

} // namespace

int main() {
    std::puts("=== voyager_combat_test (SURVIVAL · COMBAT — threat response) ===");
    test_creeper_backoff();
    test_hostile_fight();
    test_hostile_no_sword_flees();
    test_outnumbered_flees();
    test_heard_creeper_backoff();
    test_passive_only_none();
    test_anti_thrash();
    test_honesty_no_radar();
    test_zero_alloc();
    if (failures == 0) {
        std::puts("\nvoyager_combat_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_combat_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
