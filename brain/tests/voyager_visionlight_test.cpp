// apps/voyager_agent/tests/voyager_visionlight_test.cpp
// DRIVE-LIGHT § 1 — VisionLight unit tests.
//
// Covers the four tests specified in PHYRIAGER_SURVIVAL_DRIVES_IMPLEMENTATION_STRATEGIES §1:
//   (a) light_level 2 + torch held + underground + HOSTILE evidence → PlaceTorch, URG_BLIND (55)
//   (b) light_level 12 (above kSafeFloor=8) → None, urgency 0
//   (c) light_level 3 + NO torch held + NO hostile evidence → act==None, urgency == NUISANCE (12)
//   (d) torch spacing: won't place a second torch within kMinSpacing blocks of the first
//   (e) zero-alloc across all branches (D-2)
// Plus: daylight shortcut; SeekLight when dark + no torch but localmap has brighter cells.
//
// EVIDENCE-GATED URG_BLIND fix (2026-07-09, resolutor-6 — see VisionLight.hpp for the full bug
// writeup): darkness alone used to fire URG_BLIND(55), permanently outranking mining/gather work
// (~VAL_MINE=50) even with zero threat (e.g. peaceful difficulty, no hostile anywhere) — a live
// hijack (agent frozen face-into-dirt in a dim self-dug pit). Fixed by gating the veto-level
// urgency on ACTUAL hostile-class evidence (a HOSTILE/CREEPER entity seen, sticky window). The
// three gates below are the operator-specified acceptance tests for that fix:
//   (i)   dark + NO hostile evidence  => urgency <= 15 (work wins arbitration at VAL_MINE=50)
//   (ii)  dark + hostile seen         => urgency == 55 (veto preserved — the original behaviour)
//   (iii) the sticky evidence window decays back to the no-evidence tier once it expires
//
// No Ollama, no SHM, no Minecraft — pure data-structure tests.
#include "voyager/VisionLight.hpp"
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
namespace sh  = phyriad::voyager::shm;
namespace lmc = phyriad::voyager::shm::localmap;
namespace bk  = phyriad::voyager::shm::block;

namespace {

int failures = 0;
void check(bool cond, const char* msg) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", msg); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", msg); }
}

constexpr std::uint16_t kTorchId = 1311u;

// ── Perception helpers ──────────────────────────────────────────────────────────────────────
sh::RawPerception make_perc(float px, float py, float pz) {
    sh::RawPerception p{};
    p.px = px; p.py = py; p.pz = pz;
    p.yaw = 0.f; p.pitch = 0.f;
    p.vitals.light_level = 15;   // safe default — callers override
    p.vitals.can_see_sky = 0;
    p.vitals.is_day      = 0;
    return p;
}
void set_light(sh::RawPerception& p, std::int32_t lv) { p.vitals.light_level = lv; }
void give_torch(sh::RawPerception& p, int slot = 0, std::uint16_t count = 16u) {
    p.inv[slot].item_id = kTorchId;
    p.inv[slot].count   = count;
}
// Place a single hostile-class entity (default HOSTILE; pass sh::ent::CREEPER for the other case)
// in the CURRENT perception — the honest minimal threat-evidence proxy the fix reads.
void see_hostile(sh::RawPerception& p, std::uint16_t cat = sh::ent::HOSTILE) {
    p.entity_count = 1u;
    p.entities[0].dx = 2.f; p.entities[0].dy = 0.f; p.entities[0].dz = 0.f;
    p.entities[0].cat = static_cast<std::uint8_t>(cat);
    p.entities[0].flags = 0u;
}

// ── Localmap helpers ────────────────────────────────────────────────────────────────────────
inline int cell_idx(int lx, int ly, int lz) {
    return (ly * lmc::kSide + lz) * lmc::kSide + lx;
}
sh::LocalMapPayload make_lm(int ox, int oy, int oz) {
    sh::LocalMapPayload m{};
    m.origin_x = ox; m.origin_y = oy; m.origin_z = oz;
    m.active_r = lmc::kRMax;
    std::memset(m.cell,  0, sizeof(m.cell));
    std::memset(m.light, 0, sizeof(m.light));
    return m;
}
void set_solid(sh::LocalMapPayload& m, int wx, int wy, int wz) {
    const int lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx<0||lx>=lmc::kSide||ly<0||ly>=lmc::kSide||lz<0||lz>=lmc::kSide) return;
    m.cell[cell_idx(lx,ly,lz)] = bk::STONE;  // solid, no walkable bit
}
void set_walkable(sh::LocalMapPayload& m, int wx, int wy, int wz, std::uint8_t light_val = 0u) {
    const int lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx<0||lx>=lmc::kSide||ly<0||ly>=lmc::kSide||lz<0||lz>=lmc::kSide) return;
    m.cell [cell_idx(lx,ly,lz)] = lmc::kWalkable;
    m.light[cell_idx(lx,ly,lz)] = light_val;
}

}  // namespace

// ── (a) dark underground + torch held + HOSTILE evidence → PlaceTorch, URG_BLIND ─────────────
// The WITH-EVIDENCE case: the original veto-level urgency is preserved when a hostile is
// actually seen (mandate #3: keep the existing thresholds for the with-evidence case).
static void test_dark_underground_place_torch() {
    std::puts("--- (a) light=2 + torch + underground + hostile seen → PlaceTorch high urgency ---");
    sh::RawPerception p = make_perc(10.5f, 30.f, 10.5f);
    set_light(p, 2);                  // lv=2 ≤ kBlindThresh(4) → URG_BLIND tier
    p.vitals.can_see_sky = 0;         // underground
    p.vitals.is_day      = 0;
    give_torch(p, 0);
    see_hostile(p);                   // recent threat evidence → full veto-level urgency applies

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    std::printf("  (a) act=%d urgency=%.1f slot=0x%02X\n",
                static_cast<int>(d.act), static_cast<double>(d.urgency), d.torch_slot);
    check(d.act == LightAct::PlaceTorch, "(a) act == PlaceTorch");
    check(d.urgency >= light_urg::BLIND, "(a) urgency >= URG_BLIND (55) — above VAL_MINE(50)");
    check(d.torch_slot == (0x80u | 0u),  "(a) torch_slot encodes hotbar slot 0");
}

// ── (b) light=12 → satisfied, None, urgency 0 ────────────────────────────────────────────────
static void test_light_ok_none() {
    std::puts("--- (b) light=12 → None, urgency 0 ---");
    sh::RawPerception p = make_perc(10.5f, 64.f, 10.5f);
    set_light(p, 12);    // ≥ kSafeFloor(8)
    give_torch(p, 0);    // torch present but not needed

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    std::printf("  (b) act=%d urgency=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == LightAct::None, "(b) act == None (satisfied)");
    check(d.urgency == 0.f,        "(b) urgency == 0 (no deficit)");
}

// ── (c) light=3, no torch held, NO hostile evidence → act=None, urgency==NUISANCE (defer) ────
// The NO-EVIDENCE case (the fix): darkness with zero threat evidence is a nuisance, well below
// VAL_MINE(50), so it never vetoes work — this is what unfroze the agent in the dim self-dug pit.
static void test_dark_no_torch_deferred() {
    std::puts("--- (c) light=3, no torch, no hostile evidence → None, urgency==NUISANCE (defer) ---");
    sh::RawPerception p = make_perc(10.5f, 30.f, 10.5f);
    set_light(p, 3);     // blind-dark tier, but NO threat evidence
    p.vitals.can_see_sky = 0;
    // No torches given → inv all empty; no entities → entity_count defaults to 0 (make_perc zero-inits)

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    std::printf("  (c) act=%d urgency=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == LightAct::None,  "(c) act == None (no torch to place)");
    check(d.urgency > 0.f,          "(c) urgency > 0 — deferred to obtain/maintenance");
    check(d.urgency == light_urg::BLIND_NUISANCE, "(c) urgency == URG_BLIND_NUISANCE (12), NOT the veto tier");
    check(d.urgency < 50.0f,        "(c) urgency < VAL_MINE(50) — darkness never vetoes work without evidence");
}

// ── (d) spacing gate: second call too close to last torch → act suppressed ───────────────────
static void test_torch_spacing() {
    std::puts("--- (d) torch spacing: no stacking ---");
    sh::RawPerception p = make_perc(10.5f, 30.f, 10.5f);
    set_light(p, 2);
    p.vitals.can_see_sky = 0;
    give_torch(p, 0);

    // First call: places a torch (no last_torch recorded yet).
    LightState st{};
    const LightDecision d1 = vision_light_decide(p, nullptr, st);
    check(d1.act == LightAct::PlaceTorch, "(d) first call → PlaceTorch");
    check(st.has_last, "(d) after first placement has_last is true");

    // Second call: agent is still at the same position → within kMinSpacing → act suppressed.
    const LightDecision d2 = vision_light_decide(p, nullptr, st);
    std::printf("  (d) second act=%d urgency=%.1f\n",
                static_cast<int>(d2.act), static_cast<double>(d2.urgency));
    check(d2.act == LightAct::None, "(d) second call at same position → suppressed (within spacing)");
    check(d2.urgency > 0.f,         "(d) urgency still > 0 even when spacing suppresses act");

    // Third call: agent has moved far enough away → can place again.
    p.px += static_cast<float>(light_th::kMinSpacing + 1);
    const LightDecision d3 = vision_light_decide(p, nullptr, st);
    std::printf("  (d) after moving act=%d\n", static_cast<int>(d3.act));
    check(d3.act == LightAct::PlaceTorch, "(d) after moving > kMinSpacing → PlaceTorch again");
}

// ── daylight shortcut: sky + is_day + lv≥kSafeFloor → None, 0 ───────────────────────────────
static void test_daylight_satisfied() {
    std::puts("--- daylight shortcut → None, 0 ---");
    sh::RawPerception p = make_perc(0.5f, 64.f, 0.5f);
    set_light(p, 15);
    p.vitals.can_see_sky = 1;
    p.vitals.is_day      = 1;
    give_torch(p, 0);

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    check(d.act == LightAct::None && d.urgency == 0.f, "daylight + sky → fully satisfied");
}

// ── SeekLight: dark, no torch, but localmap has brighter walkable cells ───────────────────────
static void test_seek_light_with_localmap() {
    std::puts("--- SeekLight: dark + no torch + brighter localmap cell → SeekLight ---");
    sh::RawPerception p = make_perc(0.5f, 30.f, 0.5f);
    set_light(p, 2);   // blind
    p.vitals.can_see_sky = 0;
    // No torches

    // A localmap centred slightly around agent.  Place a bright walkable cell a few blocks away.
    sh::LocalMapPayload lm = make_lm(0 - lmc::kRMax, 30 - lmc::kRMax, 0 - lmc::kRMax);
    const int BRIGHT_X = 5, BRIGHT_Y = 30, BRIGHT_Z = 5;
    set_walkable(lm, BRIGHT_X, BRIGHT_Y, BRIGHT_Z, 12u);   // bright walkable cell

    LightState st{};
    const LightDecision d = vision_light_decide(p, &lm, st);
    std::printf("  seek act=%d cx=%d cy=%d cz=%d urgency=%.1f\n",
                static_cast<int>(d.act), d.cx, d.cy, d.cz, static_cast<double>(d.urgency));
    check(d.act == LightAct::SeekLight, "SeekLight: act == SeekLight when brighter cell reachable");
    check(d.cx == BRIGHT_X && d.cz == BRIGHT_Z, "SeekLight: target is the bright walkable cell");
    check(d.urgency > 0.f, "SeekLight: urgency > 0");
}

// ── no-torch SeekLight dwell/backoff: the light drive cannot dominate the arbiter forever ──────
// At night with no torch, SeekLight is a WEAK non-terminating action (wandering can't reach light≥8
// without a torch). Unbounded it starved the obtain goal — the very path that crafts torches — so the
// agent cycled "Seeking light" forever instead of gathering (the live drive-hijack). A dwell/backoff
// duty-cycle throttles it: seek for kSeekDwellMax ticks, then yield (act=None → the brain defers to
// obtain) for kSeekBackoff ticks, then retry. This test proves the throttle without disabling the drive.
static void test_seek_light_backoff() {
    std::puts("--- no-torch SeekLight backs off after dwell (anti-starvation) ---");
    sh::RawPerception p = make_perc(0.5f, 30.f, 0.5f);
    set_light(p, 2);                  // blind, no torch held
    p.vitals.can_see_sky = 0;
    p.vitals.is_day      = 0;         // night → no daylight short-circuit
    sh::LocalMapPayload lm = make_lm(0 - lmc::kRMax, 30 - lmc::kRMax, 0 - lmc::kRMax);
    set_walkable(lm, 5, 30, 5, 12u);  // a brighter reachable cell → a standing SeekLight candidate

    LightState st{};
    int seek = 0, yield = 0;

    // Phase 1 — the dwell window: SeekLight fires for the full kSeekDwellMax ticks.
    for (std::uint16_t i = 0; i < light_th::kSeekDwellMax; ++i)
        if (vision_light_decide(p, &lm, st).act == LightAct::SeekLight) ++seek;
    check(seek == static_cast<int>(light_th::kSeekDwellMax),
          "backoff: SeekLight fires through the full dwell window");
    check(st.seek_backoff == light_th::kSeekBackoff, "backoff: armed after the dwell window");

    // Phase 2 — the backoff window: act=None (yielding to obtain) for kSeekBackoff ticks, urgency held.
    bool all_yield = true, urg_held = true;
    for (std::uint16_t i = 0; i < light_th::kSeekBackoff; ++i) {
        const LightDecision d = vision_light_decide(p, &lm, st);
        if (d.act != LightAct::None) all_yield = false;
        if (d.urgency <= 0.f)        urg_held  = false; else ++yield;
    }
    check(all_yield, "backoff: yields the wheel (act=None) for the whole backoff window");
    check(urg_held,  "backoff: keeps urgency>0 while yielding (brain defers to obtain, not idle)");
    check(yield == static_cast<int>(light_th::kSeekBackoff), "backoff: yield window == kSeekBackoff");

    // Phase 3 — after the cooldown, SeekLight resumes (throttled, not disabled).
    check(vision_light_decide(p, &lm, st).act == LightAct::SeekLight,
          "backoff: SeekLight resumes after the cooldown");
}

// ── dim (lv=6) → URG_DARK, not URG_BLIND ─────────────────────────────────────────────────────
static void test_dim_dark_urgency() {
    std::puts("--- dim (lv=6) → URG_DARK ---");
    sh::RawPerception p = make_perc(0.5f, 64.f, 0.5f);
    set_light(p, 6);   // kDimThresh range (5..7)
    p.vitals.can_see_sky = 0;
    give_torch(p, 0);

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    std::printf("  dim act=%d urgency=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == LightAct::PlaceTorch, "dim (lv=6) → PlaceTorch");
    check(d.urgency == light_urg::DARK,   "dim (lv=6) → urgency == URG_DARK (30)");
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// EVIDENCE-GATED URG_BLIND fix — the three operator-specified acceptance gates (i)/(ii)/(iii).
// ══════════════════════════════════════════════════════════════════════════════════════════════

// ── gate (i): dark + NO hostile evidence → urgency <= 15 (work wins arbitration at VAL_MINE=50) ─
static void test_gate_i_no_evidence_low_urgency() {
    std::puts("--- gate (i): dark + no hostile evidence → urgency <= 15 ---");
    sh::RawPerception p = make_perc(0.5f, 20.f, 0.5f);
    set_light(p, 1);                  // as dark as it gets
    p.vitals.can_see_sky = 0;
    p.vitals.is_day      = 0;
    // entity_count defaults to 0 (make_perc zero-inits the whole struct) — no threat evidence.

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    std::printf("  gate(i) urgency=%.1f\n", static_cast<double>(d.urgency));
    check(d.urgency <= 15.0f, "gate(i): no-evidence darkness urgency <= 15");
    check(d.urgency <  50.0f, "gate(i): urgency well below VAL_MINE(50) — work wins arbitration");
}

// ── gate (ii): dark + hostile seen → urgency == 55 (veto preserved) ──────────────────────────
static void test_gate_ii_hostile_evidence_veto() {
    std::puts("--- gate (ii): dark + hostile seen → urgency == 55 (veto preserved) ---");
    sh::RawPerception p = make_perc(0.5f, 20.f, 0.5f);
    set_light(p, 1);
    p.vitals.can_see_sky = 0;
    p.vitals.is_day      = 0;
    see_hostile(p, sh::ent::CREEPER);  // hostile-class evidence (CREEPER counts too)

    LightState st{};
    const LightDecision d = vision_light_decide(p, nullptr, st);
    std::printf("  gate(ii) urgency=%.1f\n", static_cast<double>(d.urgency));
    check(d.urgency == light_urg::BLIND, "gate(ii): hostile-evidence darkness urgency == URG_BLIND (55)");
    check(d.urgency > 50.0f, "gate(ii): urgency above VAL_MINE(50) — the veto is preserved with evidence");
}

// ── gate (iii): the sticky evidence window decays ─────────────────────────────────────────────
static void test_gate_iii_sticky_window_decays() {
    std::puts("--- gate (iii): sticky evidence window decays back to no-evidence tier ---");
    sh::RawPerception p = make_perc(0.5f, 20.f, 0.5f);
    set_light(p, 1);
    p.vitals.can_see_sky = 0;
    p.vitals.is_day      = 0;
    see_hostile(p);   // one sighting, refreshes the sticky window

    LightState st{};
    const LightDecision d0 = vision_light_decide(p, nullptr, st);
    check(d0.urgency == light_urg::BLIND, "gate(iii): first tick (hostile seen) → URG_BLIND");
    check(st.hostile_evidence == light_th::kHostileEvidenceWindow,
          "gate(iii): sighting refreshes the sticky window to its full value");

    // The hostile leaves the perception entirely — no further sightings.
    p.entity_count = 0u;

    bool stayed_veto = true;
    for (std::uint16_t i = 0; i + 1 < light_th::kHostileEvidenceWindow; ++i) {
        const LightDecision di = vision_light_decide(p, nullptr, st);
        if (di.urgency != light_urg::BLIND) stayed_veto = false;
    }
    check(stayed_veto, "gate(iii): urgency stays at the veto tier while the sticky window has not expired");
    check(st.hostile_evidence == 1u, "gate(iii): exactly one decrement left before the window empties");

    // One more tick empties the window — urgency drops to the no-evidence (nuisance) tier.
    const LightDecision dExpired = vision_light_decide(p, nullptr, st);
    std::printf("  gate(iii) post-expiry urgency=%.1f hostile_evidence=%u\n",
                static_cast<double>(dExpired.urgency), st.hostile_evidence);
    check(st.hostile_evidence == 0u, "gate(iii): window fully decayed to 0");
    check(dExpired.urgency == light_urg::BLIND_NUISANCE,
          "gate(iii): urgency decays to URG_BLIND_NUISANCE (12) once the window expires");
}

// ── torch placement with localmap (finds floor support face) ─────────────────────────────────
static void test_place_torch_with_floor() {
    std::puts("--- PlaceTorch finds floor support face via localmap ---");
    sh::RawPerception p = make_perc(5.5f, 30.f, 5.5f);
    set_light(p, 2);
    p.vitals.can_see_sky = 0;
    give_torch(p, 1);    // torch in slot 1

    sh::LocalMapPayload lm = make_lm(5 - lmc::kRMax, 30 - lmc::kRMax, 5 - lmc::kRMax);
    // Agent at world (5, 30, 5): foot cell walkable, floor below solid.
    set_walkable(lm, 5, 30, 5);            // agent's cell = air/walkable
    set_solid(lm, 5, 29, 5);              // solid floor below

    LightState st{};
    const LightDecision d = vision_light_decide(p, &lm, st);
    std::printf("  lm_place act=%d slot=0x%02X cx=%d cy=%d pitch=%.1f\n",
                static_cast<int>(d.act), d.torch_slot, d.cx, d.cy,
                static_cast<double>(d.pitch));
    check(d.act == LightAct::PlaceTorch, "lm_place: PlaceTorch");
    check(d.torch_slot == (0x80u | 1u),   "lm_place: torch_slot == slot 1");
    // The placement is at the agent's cell (5, 30, 5) — floor below at (5, 29, 5) is support.
    check(d.cx == 5 && d.cy == 30,        "lm_place: target cell == agent's world position");
    // MC pitch convention: +90 = straight down, 0 = horizon.
    // Target face is the top face of the block at y=29, below the agent eye at y=31.6 → pitch > 0.
    check(d.pitch > 0.f, "lm_place: pitch > 0 (looking downward at floor support face, MC convention)");
}

// ── (e) zero-alloc ────────────────────────────────────────────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- (e) zero-alloc across all branches ---");
    sh::RawPerception dark  = make_perc(0.5f, 30.f, 0.5f); set_light(dark, 2); give_torch(dark, 0);
    sh::RawPerception light_ = make_perc(0.5f, 64.f, 0.5f); set_light(light_, 12);
    sh::RawPerception notorch = make_perc(0.5f, 30.f, 0.5f); set_light(notorch, 3);
    sh::RawPerception day   = make_perc(0.5f, 64.f, 0.5f);  set_light(day, 15);
    day.vitals.can_see_sky = 1; day.vitals.is_day = 1;
    sh::RawPerception dim   = make_perc(0.5f, 64.f, 0.5f);  set_light(dim, 6); give_torch(dim, 0);
    sh::RawPerception threat = make_perc(0.5f, 30.f, 0.5f); set_light(threat, 2); give_torch(threat, 0);
    see_hostile(threat);   // exercises the new entity-scan branch (scan_hostile_now)
    LightState sa, sb, sc, sd, se, sf;

    g_count = true; g_allocs = 0;
    volatile int sink = 0;
    sink += static_cast<int>(vision_light_decide(dark,   nullptr, sa).act);
    sink += static_cast<int>(vision_light_decide(light_, nullptr, sb).act);
    sink += static_cast<int>(vision_light_decide(notorch,nullptr, sc).act);
    sink += static_cast<int>(vision_light_decide(day,    nullptr, sd).act);
    sink += static_cast<int>(vision_light_decide(dim,    nullptr, se).act);
    sink += static_cast<int>(vision_light_decide(threat, nullptr, sf).act);
    g_count = false;
    (void)sink;
    std::printf("  (e) allocations across 6 calls = %zu\n", g_allocs);
    check(g_allocs == 0, "(e) vision_light_decide is zero-alloc (D-2)");
}

int main() {
    std::puts("=== voyager_visionlight_test (DRIVE-LIGHT §1 — VisionLight instinct) ===");

    test_dark_underground_place_torch();
    test_light_ok_none();
    test_dark_no_torch_deferred();
    test_torch_spacing();
    test_daylight_satisfied();
    test_seek_light_with_localmap();
    test_seek_light_backoff();
    test_dim_dark_urgency();
    test_gate_i_no_evidence_low_urgency();
    test_gate_ii_hostile_evidence_veto();
    test_gate_iii_sticky_window_decays();
    test_place_torch_with_floor();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_visionlight_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_visionlight_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
