// apps/voyager_agent/tests/voyager_expedition_test.cpp
// MP-6 · EXPEDITION unit tests (PHYRIAGER_MP6_EXPLORATION_HANDOFF validation gates a–d + extras).
//
// Builds synthetic RawPerception (HUD + caps + SEEN entities + biome) and a LandmarkMemory place-book
// and verifies the pure decision function expedition_decide():
//   (a) self-sustaining + a far wanted biome (none of it in view) → SeekBiome, a FAR waypoint
//   (b) a structure-signal entity SEEN (a villager)               → ApproachStructure toward it
//   (c) sustenance UNMET (hungry)                                  → None (yields to the real loops)
//   (d) a target already visited (looted)                         → NOT re-picked (falls to SeekBiome)
//   + recall: a remembered Structure landmark                     → ApproachStructure toward it
//   + cycle:  arrive → LootStructure → MarkAndReturn home (a remembered Base)
//   + urgency below sustenance (EXPEDITION < arb::URG_SEEK_FOOD < arb::URG_HUNGER)
// Zero-alloc verified by a global operator-new counter (D-2, measured not assumed). No Ollama, no SHM,
// no Minecraft — pure data-structure tests.
#include "voyager/Expedition.hpp"
#include "voyager/AgentBlackboard.hpp"   // arb::URG_* — assert the urgency placement
#include "voyager/LandmarkMemory.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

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

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// A stand-in for the future ent::VILLAGER category the §1d perception bump will add. The supervisor
// sets st.structure_ent_cat to the real id live; the test seeds this one. (Config-gated so a cow,
// ent::PASSIVE, is never mistaken for a village — see the module's scope note.)
constexpr std::uint16_t kVillagerCat = 7u;

const char* kWanted[] = { "plains", "savanna", "desert" };

void set_biome(sh::RawPerception& p, const char* name) {
    std::memset(p.biome, 0, sizeof(p.biome));
    std::strncpy(p.biome, name, sizeof(p.biome) - 1);
}

// A SELF-SUSTAINING agent at the origin: well-fed (bar + food reserve), geared (pickaxe + sword),
// based (a bed), healthy, on the surface, in a biome it does NOT want (so SeekBiome ranges out).
sh::RawPerception make_sustaining() {
    sh::RawPerception p{};
    p.game_tick = 100u;
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.yaw = 0.0f; p.pitch = 0.0f;
    p.health = 20.0f; p.food = 20u;
    p.vitals.can_see_sky = 1;                 // surface (so the SeekBiome leg is a normal explore leg)
    p.vitals.is_day      = 1;
    p.vitals.caps = sh::caps::FOOD | sh::caps::PICKAXE | sh::caps::SWORD | sh::caps::BED;
    set_biome(p, "minecraft:ocean");          // NOT in kWanted → a far wanted biome to seek
    return p;
}

ExpeditionState fresh_state() {
    ExpeditionState st;                        // value-init: clean compass, empty visited-set
    st.wanted_biomes = kWanted;
    st.n_wanted = static_cast<std::uint16_t>(sizeof(kWanted) / sizeof(kWanted[0]));
    return st;
}

void put_entity(sh::RawPerception& p, int i, std::uint16_t cat, float dx, float dz) {
    p.entities[i].cat = static_cast<std::uint8_t>(cat);
    p.entities[i].dx = dx; p.entities[i].dy = 0.0f; p.entities[i].dz = dz;
    if (i + 1 > p.entity_count) p.entity_count = static_cast<std::uint8_t>(i + 1);
}

float dist_xz(const sh::RawPerception& p, float x, float z) {
    const float dx = x - p.px, dz = z - p.pz;
    return std::sqrt(dx * dx + dz * dz);
}

}  // namespace

// ── (a) self-sustaining + a far wanted biome → SeekBiome with a FAR waypoint ──────────────────────
static void test_seek_biome() {
    std::puts("--- (a) self-sustaining, far wanted biome → SeekBiome (far waypoint) ---");
    sh::RawPerception p = make_sustaining();   // current biome = ocean (not wanted)
    ExpeditionState st = fresh_state();
    const ExpeditionDecision d = expedition_decide(p, st);
    const float wpd = dist_xz(p, d.tx, d.tz);
    std::printf("  (a) act=%s urg=%.1f wp=(%.1f,%.1f) dist=%.1f\n", expedition_act_name(d.act),
                static_cast<double>(d.urgency), static_cast<double>(d.tx),
                static_cast<double>(d.tz), static_cast<double>(wpd));
    check(d.act == ExpeditionAct::SeekBiome,        "(a) act == SeekBiome");
    check(d.urgency == expedition_urg::EXPEDITION,  "(a) urgency == EXPEDITION");
    check(wpd > 48.0f,                              "(a) waypoint is FAR (long-range seek leg)");
}

// ── (b) a villager seen → ApproachStructure toward it ─────────────────────────────────────────────
static void test_villager_approach() {
    std::puts("--- (b) a villager seen → ApproachStructure ---");
    sh::RawPerception p = make_sustaining();
    put_entity(p, 0, kVillagerCat, 8.0f, 0.0f);    // a villager 8 blocks east (a village signal)
    ExpeditionState st = fresh_state();
    st.structure_ent_cat = kVillagerCat;           // supervisor-wired villager id (test stand-in)
    const ExpeditionDecision d = expedition_decide(p, st);
    std::printf("  (b) act=%s target=(%.1f,%.1f) urg=%.1f\n", expedition_act_name(d.act),
                static_cast<double>(d.tx), static_cast<double>(d.tz), static_cast<double>(d.urgency));
    check(d.act == ExpeditionAct::ApproachStructure, "(b) act == ApproachStructure (villager → village)");
    check(std::fabs(d.tx - 8.0f) < 0.5f && std::fabs(d.tz) < 0.5f,
                                                     "(b) heads toward the seen villager (+x 8)");
    check(d.urgency == expedition_urg::EXPEDITION,   "(b) urgency == EXPEDITION");
}

// ── (c) sustenance UNMET → None (yields to the real loops) ────────────────────────────────────────
static void test_unmet_none() {
    std::puts("--- (c) sustenance UNMET → None ---");
    sh::RawPerception p = make_sustaining();
    put_entity(p, 0, kVillagerCat, 8.0f, 0.0f);    // even WITH a village in view …
    p.food = 5u;                                   // … hungry → not self-sustaining
    ExpeditionState st = fresh_state();
    st.structure_ent_cat = kVillagerCat;
    const ExpeditionDecision d = expedition_decide(p, st);
    std::printf("  (c) act=%s urg=%.1f\n", expedition_act_name(d.act), static_cast<double>(d.urgency));
    check(d.act == ExpeditionAct::None,  "(c) hungry → None (sustenance owns the tick)");
    check(d.urgency == 0.0f,             "(c) urgency == 0");

    // also: missing gear / missing base → None.
    sh::RawPerception p2 = make_sustaining();
    p2.vitals.caps = sh::caps::FOOD | sh::caps::PICKAXE | sh::caps::BED;   // no SWORD
    ExpeditionState st2 = fresh_state();
    check(expedition_decide(p2, st2).act == ExpeditionAct::None, "(c) no sword → None (ungeared)");
    sh::RawPerception p3 = make_sustaining();
    p3.vitals.caps = sh::caps::FOOD | sh::caps::PICKAXE | sh::caps::SWORD; // no BED
    ExpeditionState st3 = fresh_state();
    check(expedition_decide(p3, st3).act == ExpeditionAct::None, "(c) no base/bed → None (unbased)");
}

// ── (d) an already-visited target is NOT re-picked (falls to SeekBiome) ───────────────────────────
static void test_visited_not_repicked() {
    std::puts("--- (d) already-visited target → not re-picked ---");
    sh::RawPerception p = make_sustaining();
    put_entity(p, 0, kVillagerCat, 8.0f, 0.0f);    // villager at absolute (8,0)
    ExpeditionState st = fresh_state();
    st.structure_ent_cat = kVillagerCat;

    // tick 1: approach.
    const ExpeditionDecision d1 = expedition_decide(p, st);
    check(d1.act == ExpeditionAct::ApproachStructure, "(d) tick1 → ApproachStructure");

    // tick 2: arrive at the villager → loot it + pin it visited.
    p.px = 8.0f; p.pz = 0.0f;                       // walked to the village
    put_entity(p, 0, kVillagerCat, 0.0f, 0.0f);     // still in view, now at our feet (absolute (8,0))
    const ExpeditionDecision d2 = expedition_decide(p, st);
    check(d2.act == ExpeditionAct::LootStructure,   "(d) tick2 arrive → LootStructure");

    // tick 3: same villager still in view, but it is now VISITED → must NOT re-approach.
    const ExpeditionDecision d3 = expedition_decide(p, st);
    std::printf("  (d) tick3 act=%s\n", expedition_act_name(d3.act));
    check(d3.act == ExpeditionAct::SeekBiome,        "(d) visited target NOT re-picked → SeekBiome");
}

// ── recall + full cycle: remembered Structure → Approach → Loot → MarkAndReturn home ─────────────
static void test_recall_and_return() {
    std::puts("--- recall a Structure landmark → Approach → Loot → MarkAndReturn ---");
    LandmarkMemory places;
    Landmark lstruct{}; lstruct.x = 40; lstruct.y = 64; lstruct.z = 0; lstruct.kind = LmKind::Structure;
    lstruct.first_seen_tick = 50u; lstruct.last_seen_tick = 50u;
    Landmark lbase{};   lbase.x   = 0;  lbase.y   = 64; lbase.z   = 0; lbase.kind   = LmKind::Base;
    lbase.first_seen_tick = 10u; lbase.last_seen_tick = 10u;
    check(places.upsert(lstruct, 50u), "recall: structure landmark stored");
    check(places.upsert(lbase,   50u), "recall: base landmark stored");

    sh::RawPerception p = make_sustaining();        // at the base (0,64,0)
    ExpeditionState st = fresh_state();
    st.places = &places;                            // REUSE LandmarkMemory

    // approach the remembered structure at (40,0).
    const ExpeditionDecision a = expedition_decide(p, st);
    std::printf("  recall approach act=%s target=(%.1f,%.1f)\n", expedition_act_name(a.act),
                static_cast<double>(a.tx), static_cast<double>(a.tz));
    check(a.act == ExpeditionAct::ApproachStructure && std::fabs(a.tx - 40.0f) < 0.5f,
          "recall: remembered Structure → ApproachStructure toward (40,0)");

    // arrive → loot + set up the return home.
    p.px = 40.0f; p.pz = 0.0f;
    const ExpeditionDecision l = expedition_decide(p, st);
    check(l.act == ExpeditionAct::LootStructure, "recall: arrive → LootStructure");

    // heading home to the base at (0,0).
    const ExpeditionDecision r = expedition_decide(p, st);
    std::printf("  return act=%s target=(%.1f,%.1f)\n", expedition_act_name(r.act),
                static_cast<double>(r.tx), static_cast<double>(r.tz));
    check(r.act == ExpeditionAct::MarkAndReturn && std::fabs(r.tx) < 0.5f && std::fabs(r.tz) < 0.5f,
          "recall: after loot → MarkAndReturn toward the base (0,0)");

    // arrive home → clear; the structure is visited → SeekBiome (no re-loot).
    p.px = 0.0f; p.pz = 0.0f;
    const ExpeditionDecision h = expedition_decide(p, st);
    check(h.act == ExpeditionAct::SeekBiome, "recall: home reached, structure visited → SeekBiome");
}

// ── urgency placement: BELOW every sustenance loop, ABOVE idle explore ────────────────────────────
static void test_urgency_ladder() {
    std::puts("--- urgency placement (below sustenance, above idle explore) ---");
    check(expedition_urg::EXPEDITION < arb::URG_SEEK_FOOD, "EXPEDITION < arb::URG_SEEK_FOOD (12)");
    check(expedition_urg::EXPEDITION < arb::URG_HUNGER,    "EXPEDITION < arb::URG_HUNGER (25)");
    check(expedition_urg::EXPEDITION > arb::VAL_EXPLORE,   "EXPEDITION > arb::VAL_EXPLORE (10, idle)");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    // None branch.
    sh::RawPerception none = make_sustaining(); none.food = 4u;
    // SeekBiome branch.
    sh::RawPerception seek = make_sustaining();
    // ApproachStructure branch.
    sh::RawPerception appr = make_sustaining(); put_entity(appr, 0, kVillagerCat, 8.0f, 0.0f);
    // Loot/MarkAndReturn branch: an "arrived approach" state + a base in the place-book.
    LandmarkMemory places;
    Landmark lbase{}; lbase.x = 0; lbase.y = 64; lbase.z = 0; lbase.kind = LmKind::Base;
    lbase.last_seen_tick = 1u; places.upsert(lbase, 1u);
    sh::RawPerception loot = make_sustaining(); loot.px = 40.0f; loot.pz = 0.0f;

    ExpeditionState st_seek = fresh_state();
    ExpeditionState st_appr = fresh_state(); st_appr.structure_ent_cat = kVillagerCat;
    ExpeditionState st_none = fresh_state();
    ExpeditionState st_loot = fresh_state();
    st_loot.places = &places;
    st_loot.has_target = true; st_loot.phase = ExpeditionAct::ApproachStructure;
    st_loot.tx = 40.0f; st_loot.tz = 0.0f;          // already AT the target → triggers Loot + Return

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    sink += static_cast<int>(expedition_decide(none, st_none).act);
    sink += static_cast<int>(expedition_decide(seek, st_seek).act);
    sink += static_cast<int>(expedition_decide(appr, st_appr).act);
    sink += static_cast<int>(expedition_decide(loot, st_loot).act);   // Loot → sets MarkAndReturn
    g_count = false;
    (void)sink;
    std::printf("  allocations across 4 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in expedition_decide (D-2)");
}

int main() {
    std::puts("=== voyager_expedition_test (MP-6 · EXPEDITION — directed biome/structure exploration) ===");

    test_seek_biome();
    test_villager_approach();
    test_unmet_none();
    test_visited_not_repicked();
    test_recall_and_return();
    test_urgency_ladder();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_expedition_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_expedition_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
