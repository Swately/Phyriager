// brain/tests/voyager_motionscript_test.cpp
// MOVEMENT_CATALOG P0 (S2) — MotionScript executor + ChannelSim harness unit tests.
//
// Validates the tick-precise movement executor + its P0 scripts against deterministic synthetic
// perception fixtures, plus the ChannelSim model of the latest-value SHM channel:
//
//   CATALOG        (a) build_p0_catalog → 4 scripts (mlg/melee/swim + respawn, ABI v5); EVERY step
//                      carries a NON-ZERO max_ticks (the MANDATORY per-step timeout, MASTER_PLAN §7 R3).
//   COOLDOWNS      (b) load the real weapon_cooldowns_26.1.2.json → sword/pickaxe/hand lookups;
//                      an unknown id falls back to the bare-hand gap.
//   MELEE          (c) press-edges spaced >= cooldown(weapon): NO two edges < the cooldown apart
//                      (the S2 gate); first edge fires immediately; <=1 seq-bump per tick.
//   CHANNEL WALL   (d) POSITIVE: a pulse held/spaced >=2 brain ticks is delivered exactly once
//                      under EVERY poll phase; NEGATIVE: an unspaced (single-tick) pulse is LOST
//                      under an adversarial poll phase (the MASTER_PLAN §6 wall — tested, not narrated).
//   MELEE DELIVERY (e) the executor's spaced edges are delivered once each under NOMINAL cadence.
//   MLG            (f) on a synthetic fall: no `use` during the fall (step0); EXACTLY ONE `use`
//                      place-pulse (step1); the script Succeeds after landing; HONEST abort when
//                      no water bucket is in the inventory.
//   DESCENT GUARD  (g) a free vertical drop >3 (no floor) raises the hazard; a staircase (on_ground
//                      each step) NEVER does; an active MLG suppresses it.
//   PREEMPTION     (h) a survival urgency > the lease preempts the script and does NOT touch `out`.
//   ZERO-ALLOC     (i) operator-new counter across the tick path == 0 (measured, not assumed).
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/MotionScript.hpp"
#include "voyager/ShmChannels.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <type_traits>

// ── zero-alloc instrumentation ──────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* q = std::malloc(n ? n : 1); return q; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* q = std::malloc(n ? n : 1); return q; }
void  operator delete  (void* q) noexcept    { std::free(q); }
void  operator delete[](void* q) noexcept    { std::free(q); }
void  operator delete  (void* q, std::size_t) noexcept { std::free(q); }
void  operator delete[](void* q, std::size_t) noexcept { std::free(q); }

using namespace phyriad::voyager;
namespace ms = phyriad::voyager::motionscript;
namespace sh = phyriad::voyager::shm;

// ── POD / layout assertions (D-8) ──────────────────────────────────────────────────────────
static_assert(std::is_standard_layout_v<ms::MotionStep>,        "MotionStep must be standard-layout");
static_assert(std::is_trivially_copyable_v<ms::MotionStep>,     "MotionStep must be trivially copyable");
static_assert(std::is_standard_layout_v<ms::MotionScriptDef>,   "MotionScriptDef must be standard-layout");
static_assert(std::is_trivially_copyable_v<ms::MotionScriptDef>,"MotionScriptDef must be trivially copyable");
static_assert(std::is_standard_layout_v<ms::MotionScriptState>, "MotionScriptState must be standard-layout");
static_assert(std::is_trivially_copyable_v<ms::MotionScriptState>, "MotionScriptState must be trivially copyable");
static_assert(std::is_standard_layout_v<ms::GateSpec>,          "GateSpec must be standard-layout");
static_assert(std::is_standard_layout_v<ms::StepResult>,        "StepResult must be standard-layout");
static_assert(std::is_standard_layout_v<ms::DescentGuardState>, "DescentGuardState must be standard-layout");
static_assert(std::is_standard_layout_v<ms::CooldownTable>,     "CooldownTable must be standard-layout");

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

constexpr int kCentre = (sh::RawPerception::kVisRows / 2) * sh::RawPerception::kVisCols
                      + (sh::RawPerception::kVisCols / 2);

// Zeroed perception with sane full-health defaults; callers overwrite what matters.
sh::RawPerception blank_perc() noexcept {
    sh::RawPerception p;
    std::memset(&p, 0, sizeof(p));
    p.health = 20.0f; p.food = 20u;
    p.on_ground = 1u; p.in_water = 0u;
    for (int i = 0; i < sh::RawPerception::kVisRays; ++i)
        p.vision[i].dist = sh::RawPerception::kRayMax;   // open (nothing hit) by default
    return p;
}

void set_inv(sh::RawPerception& p, std::uint16_t item, std::uint16_t count) noexcept {
    p.inv_count = 1u; p.inv[0].item_id = item; p.inv[0].count = count;
}

// ── ChannelSim — the latest-value SHM channel model (S2's new piece) ─────────────────────────
// One command slot (seq + pulse flag). The mod polls the LATEST published value; it de-dupes an
// attack/use pulse by seq (one click per distinct seq). A pulse is LOST if its seq is overwritten
// before the mod's poll lands on it — exactly the <50 ms overwrite of MASTER_PLAN §6.
struct ChannelSim {
    std::uint64_t seq = 0u;          // last published seq
    bool          pulse = false;     // pulse flag on the currently-published command
    std::uint64_t mod_seen = 0u;     // highest seq the mod has processed
    std::uint64_t mod_clicked = 0u;  // last seq a click was counted for (de-dupe)
    int           delivered = 0;

    void write(bool bump, bool p) noexcept { if (bump) ++seq; pulse = p; }
    void mod_poll() noexcept {
        if (seq > mod_seen) {
            if (pulse && seq > mod_clicked) { ++delivered; mod_clicked = seq; }
            mod_seen = seq;
        }
    }
};

// ── (a) catalog + mandatory-timeout invariant ────────────────────────────────────────────────
void test_catalog() {
    ms::MotionCatalog cat;
    ms::build_p0_catalog(cat);
    check(cat.n == 4u, "catalog: 4 P0 scripts built (mlg/melee/swim + respawn)");
    const auto* mlg   = cat.find(ms::script_id::kMlgBucket);
    const auto* melee = cat.find(ms::script_id::kMeleeChain);
    const auto* swim  = cat.find(ms::script_id::kSwimOut);
    const auto* resp  = cat.find(ms::script_id::kRespawn);
    check(mlg && melee && swim, "catalog: mlg + melee + swim all present by id");
    // ABI v5 (MENU_PRIMITIVE_MASTER_PLAN P1): respawn is one F_MENU-pulse step gated on the DEATH screen.
    check(resp && resp->n_steps == 1u, "catalog: respawn has 1 step (F_MENU pulse → mc.player.respawn)");
    check(resp && (resp->steps[0].field_mask & ms::F_MENU) != 0u, "catalog: respawn step owns F_MENU");
    check(resp && resp->steps[0].menu_op == sh::menu_op::RESPAWN, "catalog: respawn step emits menu_op RESPAWN");
    check(resp && resp->steps[0].pulse == 1u, "catalog: respawn step is a de-duped pulse (one respawn edge)");
    check(resp && resp->steps[0].enter.kind == ms::GateKind::ScreenIs
               && resp->steps[0].enter.item == sh::screen::DEATH, "catalog: respawn enter-gate = ScreenIs(DEATH)");
    check(resp && resp->steps[0].success.kind == ms::GateKind::ScreenNone, "catalog: respawn success-gate = ScreenNone");
    bool all_timeouts = true, steps_ok = true;
    for (std::uint8_t i = 0; i < cat.n; ++i) {
        const auto& d = cat.defs[i];
        if (d.n_steps == 0u || d.n_steps > ms::kMaxScriptSteps) steps_ok = false;
        for (std::uint8_t s = 0; s < d.n_steps; ++s)
            if (d.steps[s].max_ticks == 0u) all_timeouts = false;   // MANDATORY per-step timeout
    }
    check(steps_ok, "catalog: every script has 1..kMaxScriptSteps steps");
    check(all_timeouts, "catalog: EVERY step carries a non-zero max_ticks (mandatory timeout)");
    check(mlg && mlg->n_steps == 3u, "catalog: mlg_bucket has 3 steps (prep/place/recollect)");
}

// ── (b) cooldown table ───────────────────────────────────────────────────────────────────────
ms::CooldownTable load_cooldowns_any(bool& loaded) {
    ms::CooldownTable tab;
    const char* env = std::getenv("PHYRIAGER_DATA_DIR");
    char envpath[512] = {};
    if (env && *env) std::snprintf(envpath, sizeof(envpath), "%s/weapon_cooldowns_" PHYRIAGER_DATA_VERSION ".json", env);
    const char* candidates[] = {
        envpath[0] ? envpath : nullptr,
        "brain/data/weapon_cooldowns_" PHYRIAGER_DATA_VERSION ".json",
        "../brain/data/weapon_cooldowns_" PHYRIAGER_DATA_VERSION ".json",
        paths::temp_data_file("weapon_cooldowns"),
    };
    loaded = false;
    for (const char* c : candidates) {
        if (!c) continue;
        if (ms::load_cooldowns(c, tab)) { loaded = true; std::fprintf(stdout, "NOTE: cooldowns loaded from %s\n", c); break; }
    }
    return tab;
}

void test_cooldowns() {
    bool loaded = false;
    ms::CooldownTable tab = load_cooldowns_any(loaded);
    if (loaded) {
        check(tab.n >= 20u, "cooldowns: >=20 weapon rows parsed from the jar-derived table");
        check(tab.lookup(663u) == 14u,  "cooldowns: iron_sword (663) gap == 14 ticks");
        check(tab.lookup(660u) == 18u,  "cooldowns: iron_pickaxe (660) gap == 18 ticks");
        check(tab.lookup(1476u) == 26u, "cooldowns: wooden_axe (1476) gap == 26 ticks");
        check(tab.lookup(65000u) == tab.hand_ticks, "cooldowns: unknown id → bare-hand fallback");
    } else {
        std::fprintf(stdout, "NOTE: weapon_cooldowns_26.1.2.json not found from CWD — testing DEFAULT table only\n");
        check(tab.lookup(663u) == tab.hand_ticks, "cooldowns(default): unknown id → hand fallback");
        check(tab.hand_ticks == 6u, "cooldowns(default): bare-hand gap default == 6");
    }
}

// ── (c)+(e) melee edge spacing + nominal-cadence delivery ─────────────────────────────────────
void test_melee_spacing() {
    ms::MotionCatalog cat; ms::build_p0_catalog(cat);
    ms::MotionScriptState st{};
    const float cooldown = 14.0f;   // iron_sword full-charge+1
    check(ms::activate(cat, ms::script_id::kMeleeChain, /*lease*/45.0f, cooldown, 0, 0, st),
          "melee: activate ok");

    ChannelSim ch;
    int edges = 0, last_edge = -1000, min_gap = 100000, bumps_over1 = 0;
    bool first_edge_immediate = false;
    for (int i = 0; i < 60; ++i) {
        sh::RawPerception p = blank_perc();
        p.game_tick = static_cast<std::uint64_t>(1000 + i);
        sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
        const ms::StepResult r = ms::step(cat, p, /*preempt*/0.0f, st, cmd, nullptr);
        // <=1 seq-bump per tick is structural (a single bool); assert it never disagrees with a write.
        if (r.bumped_seq && !r.wrote_command) ++bumps_over1;
        ch.write(r.bumped_seq, cmd.attack != 0u);
        ch.mod_poll();                       // NOMINAL cadence: one mod poll per brain tick
        if (r.emitted_pulse) {
            if (edges == 0 && i == 0) first_edge_immediate = true;
            if (edges > 0) { const int g = i - last_edge; if (g < min_gap) min_gap = g; }
            last_edge = i; ++edges;
        }
    }
    check(edges >= 3, "melee: at least 3 press-edges in 60 ticks");
    check(first_edge_immediate, "melee: first edge fires immediately (tick 0)");
    check(min_gap >= 14, "melee: NO two edges closer than cooldown(14) ticks apart (S2 gate)");
    check(bumps_over1 == 0, "melee: bumped_seq implies a command write (<=1 seq-bump/tick)");
    check(ch.delivered == edges, "melee: every spaced edge delivered once under nominal cadence");
}

// ── (d) the channel wall: spaced/held vs unspaced pulse under an adversarial poll ─────────────
void test_channel_wall() {
    // POSITIVE — a pulse held for >=2 brain ticks (SAME seq) is delivered once under EVERY phase.
    bool pos_all_phases = true;
    for (int phase = 0; phase <= 1; ++phase) {
        ChannelSim ch;
        // brain: t0 publish(bump,pulse); t1 hold(no bump, pulse still live) — the >=2-tick guarantee.
        ch.write(/*bump*/true, /*pulse*/true);
        if (phase == 0) ch.mod_poll();       // poll lands on t0
        ch.write(/*bump*/false, /*pulse*/true);
        if (phase == 1) ch.mod_poll();       // poll lands on t1 (worst-case late) — seq still live
        if (ch.delivered != 1) pos_all_phases = false;
    }
    check(pos_all_phases, "channel: pulse held >=2 ticks → delivered exactly once under ALL poll phases");

    // NEGATIVE — a single-tick pulse then overwritten is LOST when the poll lands after the overwrite.
    int lost_phases = 0;
    for (int phase = 0; phase <= 1; ++phase) {
        ChannelSim ch;
        ch.write(/*bump*/true, /*pulse*/true);       // t0: the pulse (seq S)
        if (phase == 0) ch.mod_poll();               // early poll would catch it
        ch.write(/*bump*/true, /*pulse*/false);      // t1: overwrite with a fresh seq (S+1), no pulse
        if (phase == 1) ch.mod_poll();               // late poll sees S+1,no-pulse → LOST
        if (ch.delivered == 0) ++lost_phases;
    }
    check(lost_phases >= 1, "channel: UNSPACED single-tick pulse is LOST under >=1 adversarial phase (§6 wall)");
}

// ── (f) MLG on a synthetic fall + honest abort ───────────────────────────────────────────────
sh::RawPerception fall_frame(int i) {
    sh::RawPerception p = blank_perc();
    p.game_tick = static_cast<std::uint64_t>(2000 + i);
    set_inv(p, ms::item_id::kWaterBucket, 1u);
    p.gear[0].item_id = ms::item_id::kWaterBucket;
    if (i < 20) {                        // falling
        p.py = 100.0f - static_cast<float>(i);
        p.on_ground = 0u;
        p.vitals.fall_distance = static_cast<float>(i);
        p.vision[kCentre].dist = 20.0f - static_cast<float>(i);   // ground approaching (finite)
    } else {                             // landed
        p.py = 80.0f;
        p.on_ground = 1u;
        p.vitals.fall_distance = 0.0f;
        p.vision[kCentre].dist = 1.0f;
    }
    return p;
}

void test_mlg_fall() {
    ms::MotionCatalog cat; ms::build_p0_catalog(cat);
    ms::MotionScriptState st{};
    check(ms::activate(cat, ms::script_id::kMlgBucket, /*lease*/72.0f, 0, 0, 0, st), "mlg: activate ok");

    int prefall_use = 0, place_pulses = 0;
    ms::ScriptOutcome last = ms::ScriptOutcome::Running;
    for (int i = 0; i < 80; ++i) {
        sh::RawPerception p = fall_frame(i);
        sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
        const std::uint8_t step_before = st.step;
        const ms::StepResult r = ms::step(cat, p, 0.0f, st, cmd, nullptr);
        if (r.outcome == ms::ScriptOutcome::Idle) break;
        if (step_before == 0u && cmd.use != 0u) ++prefall_use;          // step0 must never place
        if (step_before == 1u && r.emitted_pulse) ++place_pulses;       // the single place click
        if (step_before == 0u) {
            // during the fall the bucket is held + look is straight down
            if (i < 17) { check(cmd.hold_item == ms::item_id::kWaterBucket && cmd.pitch > 89.0f,
                                (i == 0) ? "mlg: step0 holds the water bucket + looks straight down" : "mlg: step0 prep"); }
        }
        if (r.outcome == ms::ScriptOutcome::Succeeded || r.outcome == ms::ScriptOutcome::Aborted ||
            r.outcome == ms::ScriptOutcome::Preempted) { last = r.outcome; break; }
    }
    check(prefall_use == 0, "mlg: NO use during the fall (step0 never places early)");
    check(place_pulses == 1, "mlg: EXACTLY ONE use place-pulse (step1, MASTER_PLAN 'UN click de use')");
    check(last == ms::ScriptOutcome::Succeeded, "mlg: script Succeeds after landing");

    // Honest abort: no water bucket in inventory → immediate Aborted on the InvLacks gate.
    ms::MotionScriptState st2{};
    ms::activate(cat, ms::script_id::kMlgBucket, 72.0f, 0, 0, 0, st2);
    sh::RawPerception pe = blank_perc();                 // NO bucket in inventory
    pe.py = 100.0f; pe.on_ground = 0u; pe.vitals.fall_distance = 5.0f;
    sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
    const ms::StepResult ra = ms::step(cat, pe, 0.0f, st2, cmd, nullptr);
    check(ra.outcome == ms::ScriptOutcome::Aborted && ra.end_gate == ms::GateKind::InvLacks,
          "mlg: HONEST abort (no water bucket → InvLacks, immediate)");
}

// ── (g) safe-descent guard ─────────────────────────────────────────────────────────────────
void test_descent_guard() {
    // Free vertical drop, no floor → the accumulated drop exceeds kSafeDrop → hazard.
    ms::DescentGuardState st{};
    bool hazard_fired = false;
    for (int i = 0; i < 8; ++i) {
        sh::RawPerception p = blank_perc();
        p.py = 100.0f - static_cast<float>(i);   // -1 block/tick
        p.on_ground = 0u;                         // no floor: a free vertical drop
        const ms::DescentSignal s = ms::descent_guard(p, /*mlg_active*/false, st);
        if (s.hazard) hazard_fired = true;
    }
    check(hazard_fired, "descent: a free vertical drop >3 (no floor) raises the hazard");

    // Same drop but ON GROUND each step (a staircase) → accumulation resets → NEVER a hazard.
    ms::DescentGuardState st2{};
    bool stair_hazard = false;
    for (int i = 0; i < 12; ++i) {
        sh::RawPerception p = blank_perc();
        p.py = 100.0f - static_cast<float>(i);
        p.on_ground = 1u;                         // a controlled staircase step lands each tick
        const ms::DescentSignal s = ms::descent_guard(p, false, st2);
        if (s.hazard) stair_hazard = true;
    }
    check(!stair_hazard, "descent: a staircase (on_ground each step) NEVER raises the hazard (>3 w/o stair only)");

    // Free drop but MLG active → the guard yields to the MLG (no hazard).
    ms::DescentGuardState st3{};
    bool mlg_hazard = false;
    for (int i = 0; i < 8; ++i) {
        sh::RawPerception p = blank_perc();
        p.py = 100.0f - static_cast<float>(i);
        p.on_ground = 0u;
        const ms::DescentSignal s = ms::descent_guard(p, /*mlg_active*/true, st3);
        if (s.hazard) mlg_hazard = true;
    }
    check(!mlg_hazard, "descent: an active MLG suppresses the descent hazard");
}

// ── (h) preemption ─────────────────────────────────────────────────────────────────────────
void test_preemption() {
    ms::MotionCatalog cat; ms::build_p0_catalog(cat);
    ms::MotionScriptState st{};
    ms::activate(cat, ms::script_id::kMlgBucket, /*lease*/72.0f, 0, 0, 0, st);
    sh::RawPerception p = fall_frame(2);
    sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
    // A survival urgency of 96 (> URG_AIR) strictly exceeds the lease → preempt.
    const ms::StepResult r = ms::step(cat, p, /*preempt*/96.0f, st, cmd, nullptr);
    check(r.outcome == ms::ScriptOutcome::Preempted, "preempt: survival urgency > lease preempts the script");
    check(!r.wrote_command && cmd.use == 0u && cmd.has_move == 0u, "preempt: the executor did NOT touch `out`");
    check(st.active_id == 0u, "preempt: the script state is released (idle)");
}

// ── (i) zero-alloc ─────────────────────────────────────────────────────────────────────────
void test_zero_alloc() {
    ms::MotionCatalog cat; ms::build_p0_catalog(cat);   // (cold; not measured)
    ms::MotionScriptState st{};
    ms::DescentGuardState dg{};
    g_allocs = 0; g_count = true;
    ms::activate(cat, ms::script_id::kMeleeChain, 45.0f, 14.0f, 0, 0, st);
    for (int i = 0; i < 40; ++i) {
        sh::RawPerception p = blank_perc(); p.game_tick = static_cast<std::uint64_t>(i);
        sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
        (void)ms::step(cat, p, 0.0f, st, cmd, nullptr);
        (void)ms::descent_guard(p, false, dg);
    }
    ms::activate(cat, ms::script_id::kMlgBucket, 72.0f, 0, 0, 0, st);
    for (int i = 0; i < 40; ++i) {
        sh::RawPerception p = fall_frame(i);
        sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
        (void)ms::step(cat, p, 0.0f, st, cmd, nullptr);
    }
    g_count = false;
    check(g_allocs == 0, "zero-alloc: the executor + descent guard tick path allocates nothing");
}

} // namespace

// ── (j) ArrivedWithin — capture-at-arm arrival (the PosWithin-bug fix, ROUTINE_AUTOMATA §5 fix 1) ──
void test_arrived_within() {
    // One-step "walk to a fixed point": F_MOVE + capture_move, success = ArrivedWithin(1.5 blocks).
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 900u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 100u; s0.field_mask = ms::F_MOVE; s0.has_move = 1u;
        s0.capture_move = 1u;                 // snapshot the ABSOLUTE target once at arm
        s0.move_x = 10.0f; s0.move_z = 0.0f;  // target = arm_pos + (10, 0)
        s0.success = { ms::GateKind::ArrivedWithin, 1.5f, 0.0f, 0u };
        ++cat.n;
    }
    ms::MotionScriptState st{};
    check(ms::activate(cat, 900u, /*lease*/50.0f, 0, 0, 0, st), "arrived: activate ok");

    sh::RawCommand cmd{};
    sh::RawPerception p = blank_perc(); p.px = 100.0f; p.pz = 0.0f;
    ms::StepResult r = ms::step(cat, p, 0.0f, st, cmd, nullptr);   // arm at px=100 → capture target (110,0)
    check(r.outcome == ms::ScriptOutcome::Running, "arrived: running after arm");
    check(std::fabs(cmd.move_x - 110.0f) < 0.01f, "arrived: drives the CAPTURED target x=110 (not re-based)");

    p.px = 105.0f;                                                  // agent walks toward it
    r = ms::step(cat, p, 0.0f, st, cmd, nullptr);
    check(std::fabs(cmd.move_x - 110.0f) < 0.01f, "arrived: target stays FIXED at 110 as agent moves (no moving carrot)");
    check(r.outcome == ms::ScriptOutcome::Running, "arrived: still walking (dist 5 > 1.5)");

    p.px = 109.0f;                                                  // within 1.5 of 110
    r = ms::step(cat, p, 0.0f, st, cmd, nullptr);
    check(r.outcome == ms::ScriptOutcome::Succeeded, "arrived: Succeeded when within 1.5 of the captured target");

    // Contrast: capture_move=0 keeps the RELATIVE re-base (the default; kite/push scripts rely on it).
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 901u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 100u; s0.field_mask = ms::F_MOVE; s0.has_move = 1u;
        s0.capture_move = 0u; s0.move_x = 10.0f;
        s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 901u, 50.0f, 0, 0, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception q = blank_perc(); q.px = 100.0f;
    ms::step(cat2, q, 0.0f, st2, cmd2, nullptr);
    check(std::fabs(cmd2.move_x - 110.0f) < 0.01f, "no-capture: re-bases to px+10 = 110");
    q.px = 200.0f;
    ms::step(cat2, q, 0.0f, st2, cmd2, nullptr);
    check(std::fabs(cmd2.move_x - 210.0f) < 0.01f, "no-capture: target FOLLOWS the agent (px+10 = 210) — relative default preserved");

    std::puts("test_arrived_within OK");
}

// ── (k) RoutineScript v1 control-flow: budgeted backward goto → deadlock-abort; on_success DONE ──
void test_routing() {
    // step0 succeeds immediately (TimeoutOnly, max_ticks=1) → NEXT to step1. step1 always aborts
    // (HealthBelow) and on_fail = GOTO step0 with budget 2 → retries twice, then deadlock-aborts.
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 910u; d.n_steps = 2u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 1u; s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        s0.on_success = ms::routing::NEXT;
        ms::MotionStep& s1 = d.steps[1];
        s1.max_ticks = 5u; s1.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };   // never succeeds
        s1.abort = { ms::GateKind::HealthBelow, 100.0f, 0.0f, 0u };               // health<100 → abort
        s1.on_fail = ms::routing::GOTO; s1.on_fail_to = 0u; s1.fail_budget = 2u;  // retry step0 twice
        ++cat.n;
    }
    ms::MotionScriptState st{}; ms::activate(cat, 910u, 50.0f, 0, 0, 0, st);
    sh::RawCommand cmd{}; sh::RawPerception p = blank_perc(); p.health = 5.0f;   // < 100 → step1 aborts
    ms::ScriptOutcome final_o = ms::ScriptOutcome::Running;
    for (int i = 0; i < 40 && final_o == ms::ScriptOutcome::Running; ++i)
        final_o = ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome;
    check(final_o == ms::ScriptOutcome::Aborted, "routing: backward-goto budget exhausts → deadlock-abort");

    // on_success DONE ends the whole script at step0 — step1 never runs.
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 911u; d.n_steps = 2u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 1u; s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        s0.on_success = ms::routing::DONE;
        ms::MotionStep& s1 = d.steps[1];   // present but unreachable via DONE
        s1.max_ticks = 1u; s1.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 911u, 50.0f, 0, 0, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception q = blank_perc();
    const ms::StepResult r2 = ms::step(cat2, q, 0.0f, st2, cmd2, nullptr);
    check(r2.outcome == ms::ScriptOutcome::Succeeded, "routing: on_success DONE ends at step0 (step1 skipped)");

    std::puts("test_routing OK");
}

// ── (l) RoutineScript v1 routine-level guards: fire ABORT regardless of step; GOTO-recovery budget ──
void test_guards() {
    // A step that would run forever, but a guard {when HealthBelow(4), ABORT} ends the script the moment
    // health drops — from ANY step, no per-step edge.
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 920u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 200u; s0.field_mask = ms::F_MOVE; s0.has_move = 1u;
        s0.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };   // never succeeds on its own
        d.n_guards = 1u;
        d.guards[0].when = { ms::GateKind::HealthBelow, 4.0f, 0.0f, 0u };
        d.guards[0].do_goto = 0u;   // ABORT
        ++cat.n;
    }
    ms::MotionScriptState st{}; ms::activate(cat, 920u, 50.0f, 0, 0, 0, st);
    sh::RawCommand cmd{}; sh::RawPerception p = blank_perc(); p.health = 20.0f;   // healthy → guard silent
    check(ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome == ms::ScriptOutcome::Running,
          "guard: silent while healthy (script runs)");
    p.health = 3.0f;                                                              // < 4 → guard fires
    check(ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome == ms::ScriptOutcome::Aborted,
          "guard: HealthBelow(4) fires → script ABORTs regardless of step");

    // Guard GOTO recovery with a budget: step1 keeps being sent back to step0 by a ScreenAny guard, budget 2
    // → deadlock-abort.
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 921u; d.n_steps = 2u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 1u; s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        ms::MotionStep& s1 = d.steps[1];
        s1.max_ticks = 200u; s1.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };
        d.n_guards = 1u;
        d.guards[0].when = { ms::GateKind::ScreenAny, 0.0f, 0.0f, 0u };
        d.guards[0].do_goto = 1u; d.guards[0].do_to = 0u; d.guards[0].budget = 2u;
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 921u, 50.0f, 0, 0, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception q = blank_perc(); q.open_screen = sh::screen::CHEST;   // a screen is open
    ms::ScriptOutcome fo = ms::ScriptOutcome::Running;
    for (int i = 0; i < 20 && fo == ms::ScriptOutcome::Running; ++i)
        fo = ms::step(cat2, q, 0.0f, st2, cmd2, nullptr).outcome;
    check(fo == ms::ScriptOutcome::Aborted, "guard: GOTO-recovery budget exhausts → deadlock-abort");

    std::puts("test_guards OK");
}

// ── (m) RoutineScript v1 milestones (verified-expectation + MilestoneLost recovery) + satisfied_when skip ──
void test_milestones() {
    // milestone{holds_when ScreenIs(CHEST)} + guard{when MilestoneLost, ABORT}: step1 runs while the chest
    // is open; the moment it closes, the milestone that WAS held is lost → the guard aborts (divergence).
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 930u; d.n_steps = 2u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 1u; s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        ms::MotionStep& s1 = d.steps[1];
        s1.max_ticks = 200u; s1.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };
        d.n_milestones = 1u;
        d.milestones[0].holds_when = { ms::GateKind::ScreenIs, 0.0f, 0.0f, sh::screen::CHEST };
        d.n_guards = 1u;
        d.guards[0].when = { ms::GateKind::MilestoneLost, 0.0f, 0.0f, 0u };   // item = milestone index 0
        d.guards[0].do_goto = 0u;   // ABORT
        ++cat.n;
    }
    ms::MotionScriptState st{}; ms::activate(cat, 930u, 50.0f, 0, 0, 0, st);
    sh::RawCommand cmd{}; sh::RawPerception p = blank_perc(); p.open_screen = sh::screen::CHEST;
    check(ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome == ms::ScriptOutcome::Running,
          "milestone: running (step0→step1), chest open");
    check(ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome == ms::ScriptOutcome::Running,
          "milestone: still running while chest open (MilestoneLost silent)");
    p.open_screen = sh::screen::NONE;                                        // chest closes → milestone LOST
    check(ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome == ms::ScriptOutcome::Aborted,
          "milestone: chest closes → MilestoneLost guard ABORTs (divergence)");

    // satisfied_when: a single step whose goal already holds is SKIPPED → the script Succeeds without running it.
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 931u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 200u; s0.field_mask = ms::F_ATTACK; s0.attack = 1u;   // would mine forever
        s0.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };
        s0.satisfied_when = { ms::GateKind::InvHas, 1.0f, 0.0f, 5u };        // already have item 5 → skip
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 931u, 50.0f, 0, 0, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception q = blank_perc();
    q.inv_count = 1u; q.inv[0].item_id = 5u; q.inv[0].count = 3u;           // has 3 of item 5
    check(ms::step(cat2, q, 0.0f, st2, cmd2, nullptr).outcome == ms::ScriptOutcome::Succeeded,
          "satisfied_when: step skipped (already have the item) → Succeeded");

    std::puts("test_milestones OK");
}

// ── (n) RoutineScript v1 repeat: bounded loop (iteration count) + slot_stride multi-slot sweep ──
void test_repeat() {
    // repeat_max=3: a step that succeeds each tick re-arms 3 times → the script takes 3 ticks to Succeed
    // (not 1) — the bounded-loop iteration count.
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 940u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 1u; s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        s0.repeat_max = 3u;
        ++cat.n;
    }
    ms::MotionScriptState st{}; ms::activate(cat, 940u, 50.0f, 0, 0, 0, st);
    sh::RawCommand cmd{}; sh::RawPerception p = blank_perc();
    int ticks = 0; ms::ScriptOutcome o = ms::ScriptOutcome::Running;
    for (int i = 0; i < 10 && o == ms::ScriptOutcome::Running; ++i) { o = ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome; ++ticks; }
    check(o == ms::ScriptOutcome::Succeeded && ticks == 3, "repeat: max=3 → 3 iterations then Succeeded");

    // slot_stride: an F_MENU click step (one click/iteration via max_ticks=2) with slot 10, stride 1,
    // repeat_max 3 → the emitted menu_slot sweeps 10, 11, 12 across the iterations (multi-slot chest deposit).
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 941u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 2u; s0.field_mask = ms::F_MENU; s0.pulse = 1u;
        s0.menu_op = sh::menu_op::CLICK; s0.menu_slot = 10u; s0.menu_click = sh::menu_click::QUICK_MOVE;
        s0.slot_stride = 1u; s0.repeat_max = 3u;
        s0.success = { ms::GateKind::TimeoutOnly, 0.0f, 0.0f, 0u };
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 941u, 50.0f, 0, 0, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception q = blank_perc();
    int slots[8]; int ns = 0; ms::ScriptOutcome o2 = ms::ScriptOutcome::Running;
    for (int i = 0; i < 40 && o2 == ms::ScriptOutcome::Running; ++i) {
        cmd2.menu_op = 0u;   // clear so a fresh emit is detected
        o2 = ms::step(cat2, q, 0.0f, st2, cmd2, nullptr).outcome;
        if (cmd2.menu_op == sh::menu_op::CLICK && ns < 8) slots[ns++] = cmd2.menu_slot;
    }
    check(ns >= 3 && slots[0] == 10 && slots[1] == 11 && slots[2] == 12,
          "repeat: slot_stride sweeps menu_slot 10,11,12 across iterations");

    std::puts("test_repeat OK");
}

// ── (o) RoutineScript v1 by-result channels + emit modes (once vs pulse) ──
void test_byresult_emit() {
    // F_BYRESULT + emit ONCE (pulse=2): craft_item is emitted EXACTLY once, then never again while the step runs.
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 950u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 10u; s0.field_mask = ms::F_BYRESULT; s0.pulse = 2u;   // ONCE
        s0.craft_item = 320u;
        s0.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };
        ++cat.n;
    }
    ms::MotionScriptState st{}; ms::activate(cat, 950u, 50.0f, 0, 0, 0, st);
    sh::RawCommand cmd{}; sh::RawPerception p = blank_perc();
    int emits = 0;
    for (int i = 0; i < 10; ++i) { cmd.craft_item = 0u; (void)ms::step(cat, p, 0.0f, st, cmd, nullptr);
                                   if (cmd.craft_item == 320u) ++emits; }
    check(emits == 1, "byresult+once: craft_item emitted EXACTLY once (emit=once, T=2 idiom)");

    // Contrast: emit PULSE (pulse=1) re-fires over 10 ticks (first + every ~2-tick gap).
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 951u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 12u; s0.field_mask = ms::F_BYRESULT; s0.pulse = 1u;   // PULSE (repeated)
        s0.smelt_item = 500u;
        s0.success = { ms::GateKind::None, 0.0f, 0.0f, 0u };
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 951u, 50.0f, 0, 0, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception q = blank_perc();
    int emits2 = 0;
    for (int i = 0; i < 10; ++i) { cmd2.smelt_item = 0u; (void)ms::step(cat2, q, 0.0f, st2, cmd2, nullptr);
                                   if (cmd2.smelt_item == 500u) ++emits2; }
    check(emits2 >= 2, "byresult+pulse: smelt_item re-fires (>=2 over 10 ticks)");

    std::puts("test_byresult_emit OK");
}

// ── (p) RoutineScript v1 parameterized routines: $param binding on a gate + a by-result act ──
void test_params() {
    // Activate with p0 = item id 42. A by-result act craft_item_param=0 emits craft_item = p0 = 42; an
    // inv_has(item_param=0) success gate resolves the item to 42 and fires when the agent holds it.
    ms::MotionCatalog cat; cat.n = 0u;
    {
        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{};
        d.id = 960u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 5u; s0.field_mask = ms::F_BYRESULT; s0.pulse = 2u;   // once
        s0.craft_item_param = 0;   // craft_item = params[0] = p0
        s0.success = { ms::GateKind::InvHas, 1.0f, 0.0f, 0u, -1, 0 };   // a=1, item = params[0]
        ++cat.n;
    }
    ms::MotionScriptState st{}; ms::activate(cat, 960u, 50.0f, /*p0*/42.0f, 0, 0, st);
    sh::RawCommand cmd{}; sh::RawPerception p = blank_perc();
    cmd.craft_item = 0u;
    (void)ms::step(cat, p, 0.0f, st, cmd, nullptr);   // pulse fires → craft_item = param-resolved 42
    check(cmd.craft_item == 42u, "params: by-result craft_item resolves p0 (42)");

    p.inv_count = 1u; p.inv[0].item_id = 42u; p.inv[0].count = 1u;   // now holds item 42
    ms::ScriptOutcome o = ms::ScriptOutcome::Running;
    for (int i = 0; i < 5 && o == ms::ScriptOutcome::Running; ++i) o = ms::step(cat, p, 0.0f, st, cmd, nullptr).outcome;
    check(o == ms::ScriptOutcome::Succeeded, "params: inv_has(item_param) resolves p0=42 → success when held");

    // R1 (ROUTINE_LIBRARY): move param binding + absolute capture (goto shape). capture_move=2 with
    // move_x/z_param → the captured target IS (p0,p1) as world coords; ArrivedWithin measures it.
    ms::MotionCatalog cat2; cat2.n = 0u;
    {
        ms::MotionScriptDef& d = cat2.defs[cat2.n]; d = ms::MotionScriptDef{};
        d.id = 961u; d.n_steps = 1u;
        ms::MotionStep& s0 = d.steps[0];
        s0.max_ticks = 20u; s0.field_mask = ms::F_MOVE;
        s0.has_move = 1u; s0.capture_move = 2u;          // ABSOLUTE mode
        s0.move_x_param = 0; s0.move_z_param = 1;        // target = (p0, p1)
        s0.success = { ms::GateKind::ArrivedWithin, 1.5f, 0.0f, 0u };
        ++cat2.n;
    }
    ms::MotionScriptState st2{}; ms::activate(cat2, 961u, 50.0f, /*x*/100.0f, /*z*/-40.0f, 0, st2);
    sh::RawCommand cmd2{}; sh::RawPerception p2 = blank_perc();
    p2.px = 90.0f; p2.pz = -40.0f;                       // 10 blocks west of the target
    (void)ms::step(cat2, p2, 0.0f, st2, cmd2, nullptr);
    check(cmd2.has_move == 1u && cmd2.move_x == 100.0f && cmd2.move_z == -40.0f,
          "move params: absolute capture drives the (p0,p1) world target, not px+offset");
    p2.px = 99.2f;                                       // arrive within 1.5
    ms::ScriptOutcome o2 = ms::ScriptOutcome::Running;
    for (int i = 0; i < 20 && o2 == ms::ScriptOutcome::Running; ++i)
        o2 = ms::step(cat2, p2, 0.0f, st2, cmd2, nullptr).outcome;
    check(o2 == ms::ScriptOutcome::Succeeded, "move params: ArrivedWithin fires on the captured absolute target");

    std::puts("test_params OK");
}

// ── (p) MENU_PRIMITIVE P2 — the codegen'd chest routines drive a real slot sweep ──────────────
// NOT a POD-shape assertion: this ACTIVATES chest_deposit (102) / chest_withdraw (103) out of the
// codegen'd catalog and drives the REAL executor, recording every menu edge the mod would see.
// The properties under test are the ones the routines' correctness actually rests on:
//   * exactly ONE QUICK_MOVE click per swept slot — the 2-tick pulse gap vs the 2-tick iteration
//     is load-bearing, and a regression in either would show up here as a click count != 27;
//   * the swept slots are exactly the intended CONTIGUOUS range (27..53 deposit, 0..26 withdraw),
//     which is the single-chest ChestMenu map (container slots first, MAX_CONTAINER=27);
//   * satisfied_when really skips the sweep when the goal already holds (the honest resume path),
//     which also proves the $item/$keep_below -> p0/p1 param binding reaches the executor;
//   * the low-health guard CLOSES the chest instead of abandoning it open (an open GUI swallows
//     all movement input — the failure mode MENU_PRIMITIVE §1 measured as 64/95 NoMove stucks).
struct ChestRun {
    ms::ScriptOutcome outcome     = ms::ScriptOutcome::Running;
    int          n_click          = 0;
    int          n_close          = 0;
    int          ticks            = 0;
    std::uint8_t first_slot       = 0xFFu;
    std::uint8_t last_slot        = 0xFFu;
    bool         contiguous       = true;   // click i landed on first_slot + i
    bool         all_quick_move   = true;
};

// Drive routine `id` to completion against a chest screen that clears once CLOSE is emitted.
ChestRun run_chest_routine(std::uint16_t id, float p0, float p1,
                           std::uint16_t inv_item = 0u, std::uint16_t inv_count = 0u,
                           float health = 20.0f) {
    static ms::MotionCatalog cat;          // static: the def table is large for a stack frame
    static bool built = false;
    if (!built) { ms::build_p0_catalog(cat); ms::build_routine_catalog(cat); built = true; }

    ChestRun r{};
    ms::MotionScriptState st{};
    if (!ms::activate(cat, id, /*lease*/40.0f, p0, p1, 0.0f, st)) return r;

    sh::RawPerception p = blank_perc();
    p.health = health;
    p.open_screen = sh::screen::CHEST;      // already faced + open → open_chest's satisfied_when skips it
    p.is_container_open = 1u;
    if (inv_count > 0u) set_inv(p, inv_item, inv_count);

    for (int i = 0; i < 400; ++i) {
        sh::RawCommand cmd; std::memset(&cmd, 0, sizeof(cmd));
        const ms::StepResult res = ms::step(cat, p, 0.0f, st, cmd, nullptr);
        ++r.ticks;
        if (cmd.menu_op == sh::menu_op::CLICK) {
            if (r.n_click == 0) r.first_slot = cmd.menu_slot;
            else if (cmd.menu_slot != static_cast<std::uint8_t>(r.first_slot + r.n_click))
                r.contiguous = false;
            if (cmd.menu_click != sh::menu_click::QUICK_MOVE) r.all_quick_move = false;
            r.last_slot = cmd.menu_slot;
            ++r.n_click;
        } else if (cmd.menu_op == sh::menu_op::CLOSE) {
            ++r.n_close;
            p.open_screen = sh::screen::NONE;   // the mod closed it; perception catches up next tick
            p.is_container_open = 0u;
        }
        if (res.outcome != ms::ScriptOutcome::Running) { r.outcome = res.outcome; break; }
    }
    return r;
}

void test_chest_routines() {
    // The routines must actually be in the codegen'd catalog (ids 102/103, MENU_PRIMITIVE P2).
    static ms::MotionCatalog cat;
    ms::build_p0_catalog(cat);
    ms::build_routine_catalog(cat);
    const ms::MotionScriptDef* dep = cat.find(102u);
    const ms::MotionScriptDef* wit = cat.find(103u);
    check(dep != nullptr && wit != nullptr, "chest: ids 102 (deposit) + 103 (withdraw) in the catalog");
    check(cat.find_by_name("chest_deposit") == dep, "chest: find_by_name resolves chest_deposit -> 102");
    check(cat.find_by_name("chest_withdraw") == wit, "chest: find_by_name resolves chest_withdraw -> 103");
    if (!dep || !wit) return;
    // NO routine-level guard, deliberately — pinned so nobody "helpfully" adds one back.
    // A goto-guard CANNOT express "on low health, close the chest and leave": guards are
    // LEVEL-triggered and re-evaluated every tick BEFORE the current step's gates (step():
    // the guard loop runs ahead of the ARM/ARMED blocks). A sustained `when` therefore re-fires
    // on the very next tick, hits guard_budget_left == 0, and end_script("guard-deadlock")
    // aborts — so the recovery step it jumps to NEVER executes and the chest is left open,
    // which is the exact hazard the guard was meant to prevent. Measured, not theorised: an
    // earlier revision of these routines shipped that guard and this test caught it.
    // Survival preemption (step()'s preempt_urgency vs the lease) already owns "stop when dying".
    check(dep->n_guards == 0u && wit->n_guards == 0u,
          "chest: NO routine-level guard (a goto-guard cannot recover from a SUSTAINED condition)");

    // (1) DEPOSIT, no early exit (item 0 / keep_below 0) → the full player main-inventory sweep.
    const ChestRun d = run_chest_routine(102u, /*item*/0.0f, /*keep_below*/0.0f);
    check(d.n_click == 27, "chest deposit: EXACTLY 27 QUICK_MOVE clicks (one per main-inventory slot)");
    check(d.first_slot == 27u && d.last_slot == 53u,
          "chest deposit: swept slots are exactly 27..53 (hotbar 54..62 deliberately untouched)");
    check(d.contiguous, "chest deposit: slot sweep is contiguous (slot_stride 1, no gaps/repeats)");
    check(d.all_quick_move, "chest deposit: every menu edge is QUICK_MOVE (shift-click a whole stack)");
    check(d.ticks >= 54, "chest deposit: >=54 ticks for 27 clicks (the 2-tick channel-wall cadence holds)");
    check(d.n_close >= 1 && d.outcome == ms::ScriptOutcome::Succeeded,
          "chest deposit: emits CLOSE and Succeeds once the screen actually clears");

    // (2) WITHDRAW, no early exit (item 0 / want 1 — item 0 is never held) → the full chest sweep.
    const ChestRun w = run_chest_routine(103u, /*item*/0.0f, /*want*/1.0f);
    check(w.n_click == 27, "chest withdraw: EXACTLY 27 QUICK_MOVE clicks (one per chest slot)");
    check(w.first_slot == 0u && w.last_slot == 26u,
          "chest withdraw: swept slots are exactly 0..26 (container slots come FIRST in ChestMenu)");
    check(w.contiguous && w.all_quick_move, "chest withdraw: contiguous sweep, all QUICK_MOVE");
    check(w.n_close >= 1 && w.outcome == ms::ScriptOutcome::Succeeded,
          "chest withdraw: emits CLOSE and Succeeds once the screen actually clears");

    // (3) satisfied_when SKIPS the sweep when the goal already holds — and thereby proves the
    //     $item -> p0 / $want -> p1 binding really reaches the gate (item 894, want 2, holding 5).
    const ChestRun already = run_chest_routine(103u, /*item*/894.0f, /*want*/2.0f, 894u, 5u);
    check(already.n_click == 0,
          "chest withdraw: already holding `want` of `item` → sweep SKIPPED (satisfied_when, param-bound)");
    check(already.n_close >= 1 && already.outcome == ms::ScriptOutcome::Succeeded,
          "chest withdraw: the skip path still CLOSES the chest and Succeeds");

    // (4) The deposit twin: nothing left to deposit (inv_lacks holds) → sweep skipped, chest closed.
    const ChestRun nothing = run_chest_routine(102u, /*item*/894.0f, /*keep_below*/1.0f);
    check(nothing.n_click == 0,
          "chest deposit: inventory already lacks `item` → sweep SKIPPED (inv_lacks, param-bound)");
    check(nothing.n_close >= 1 && nothing.outcome == ms::ScriptOutcome::Succeeded,
          "chest deposit: the skip path still CLOSES the chest and Succeeds");

    // (5) With no guard, low health does NOT alter the routine — the sweep runs identically and
    //     "stop when dying" stays where it belongs (survival preemption at the brain arbitration,
    //     which aborts the script when a survival urgency outranks the lease).
    const ChestRun hurt = run_chest_routine(102u, 0.0f, 0.0f, 0u, 0u, /*health*/3.0f);
    check(hurt.n_click == 27 && hurt.outcome == ms::ScriptOutcome::Succeeded,
          "chest deposit: low health alone does NOT abort the routine (preemption owns that, not a guard)");

    std::puts("test_chest_routines OK");
}

int main() {
    test_catalog();
    test_cooldowns();
    test_melee_spacing();
    test_channel_wall();
    test_mlg_fall();
    test_descent_guard();
    test_preemption();
    test_zero_alloc();
    test_arrived_within();
    test_routing();
    test_guards();
    test_milestones();
    test_repeat();
    test_byresult_emit();
    test_params();
    test_chest_routines();
    if (failures == 0) std::fprintf(stdout, "\nALL MOTIONSCRIPT TESTS PASSED\n");
    else               std::fprintf(stderr, "\n%d MOTIONSCRIPT TEST(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
