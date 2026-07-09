// apps/voyager_agent/tests/voyager_recovery_test.cpp
// Foundation B1b — the Recovery maneuver toolkit (PHYRIAGER_LOCOMOTION IMPL §5 B1b).
//
// Pure logic over PODs — no Ollama, no SHM transport, no Minecraft. Constructs NavResult
// diagnoses + RawPerception inventories + a LocalMapPayload, then asserts:
//   T1  each Obstruction selects the expected maneuver (Ledge→StepUp … Water→Swim).
//   T2  Wall feasibility: breakable+pickaxe → DigThrough; else ReRoute.
//   T3  Pit arbitration: cheapest feasible (mine StaircaseOut before place PillarOut).
//   T4  Pit feasibility FALL-THROUGH: no pickaxe + no blocks → DigToOpening / Backtrack.
//   T5  Gap: SprintJump (cheap) when jumpable; Bridge when far + blocks.
//   T6  Water → Swim TOWARD the goal (never toward escape) — the honesty reframe.
//   T7  Unreachable chain Backtrack→ReRoute→FrontierExplore→AbandonGoal; AbandonGoal sets the mark.
//   T8  Escalation: repeated stall walks the chain to AbandonGoal (escalate on failure).
//   T9  Honesty: a known LAVA cell is never mined into — the maneuver sidesteps.
#include "voyager/Recovery.hpp"
#include "voyager/LocalNav.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstring>

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// A NavResult diagnosis (no path; an obstruction + its cell + goal direction).
NavResult mk_nav(Obstruction o, bool breakable, int bx, int by, int bz,
                 float gdx, float gdz, std::int8_t goal_dy = 0) {
    NavResult nr{};
    nr.has_path     = false;
    nr.obstruction  = o;
    nr.breakable    = breakable;
    nr.block_x = bx; nr.block_y = by; nr.block_z = bz;
    nr.block_cat    = sh::block::SOLID;
    nr.goal_dy      = goal_dy;
    nr.goal_dir_x = gdx; nr.goal_dir_z = gdz;
    nr.dist_to_goal = 10.0f;
    return nr;
}

// A perception with optional pickaxe (caps + a TOOL in hotbar slot 0) + placeable blocks.
sh::RawPerception mk_perc(bool pickaxe, int stone_blocks, int wood_blocks,
                          float px = 0.0f, float py = 64.0f, float pz = 0.0f) {
    sh::RawPerception p{};
    std::memset(&p, 0, sizeof(p));
    p.px = px; p.py = py; p.pz = pz;
    int n = 0;
    if (pickaxe) {
        p.vitals.caps |= sh::caps::PICKAXE;
        p.inv[n].item_cat = sh::item::TOOL; p.inv[n].count = 1; ++n;   // hotbar slot 0
    }
    if (stone_blocks > 0) { p.inv[n].item_cat = sh::item::STONE; p.inv[n].count = (std::uint16_t)stone_blocks; ++n; }
    if (wood_blocks  > 0) { p.inv[n].item_cat = sh::item::WOOD;  p.inv[n].count = (std::uint16_t)wood_blocks;  ++n; }
    p.inv_count = (std::uint8_t)n;
    return p;
}

// Write a category byte into a localmap cell (origin-relative world coords).
void set_cell(sh::LocalMapPayload& m, std::int32_t wx, std::int32_t wy, std::int32_t wz,
              std::uint8_t cat) {
    const int S = sh::localmap::kSide;
    const std::int32_t lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx < 0 || ly < 0 || lz < 0 || lx >= S || ly >= S || lz >= S) return;
    m.cell[(std::size_t)(ly * S + lz) * S + lx] = cat;
}

// Write the per-cell NUMERIC light (0..15) into the v2 light[] cube (same index as cell[]).
void set_light(sh::LocalMapPayload& m, std::int32_t wx, std::int32_t wy, std::int32_t wz,
               std::uint8_t lvl) {
    const int S = sh::localmap::kSide;
    const std::int32_t lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx < 0 || ly < 0 || lz < 0 || lx >= S || ly >= S || lz >= S) return;
    m.light[(std::size_t)(ly * S + lz) * S + lx] = lvl;
}

// Centre the cube's origin so a world cell at (wx,wy,wz) lands near the middle (agent at world y).
void center_origin(sh::LocalMapPayload& m, std::int32_t ax, std::int32_t ay, std::int32_t az) {
    m.origin_x = ax - sh::localmap::kRMax;
    m.origin_y = ay - sh::localmap::kRMax;
    m.origin_z = az - sh::localmap::kRMax;
}

void test_per_obstruction() {
    sh::LocalMapPayload map{};   // all UNKNOWN(0) → no lava gate trips
    RecoveryState st{}; sh::RawCommand out{};

    // Ledge → StepUp (free).
    st = RecoveryState{}; out = sh::RawCommand{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Ledge, false, 1,64,0, 1,0), mk_perc(false,0,0), map, st, out);
    check(m == Maneuver::StepUp, "T1 Ledge → StepUp");
    check(out.has_move == 1u && out.jump == 1u, "T1 StepUp hops forward (has_move + jump)");

    // Wall breakable + pickaxe → DigThrough (mine), hold_slot points at the tool in slot 0.
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Wall, true, 1,64,0, 1,0), mk_perc(true,0,0), map, st, out);
    check(m == Maneuver::DigThrough, "T2 Wall (breakable+pickaxe) → DigThrough");
    check(out.attack == 1u, "T2 DigThrough mines (attack)");
    check(out.hold_slot == (std::uint8_t)(0x80u | 0u), "T2 DigThrough sets hold_slot = 0x80|toolSlot");

    // Wall but NO pickaxe → ReRoute (can't dig it).
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Wall, true, 1,64,0, 1,0), mk_perc(false,0,0), map, st, out);
    check(m == Maneuver::ReRoute, "T2 Wall (no pickaxe) → ReRoute (go around)");

    // Water → Swim (handled below in test_water for the toward-goal honesty check).
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Water, false, 0,0,0, 1,0), mk_perc(false,0,0), map, st, out);
    check(m == Maneuver::Swim, "T1 Water → Swim");
}

void test_pit_arbitration_and_feasibility() {
    sh::LocalMapPayload map{}; RecoveryState st{}; sh::RawCommand out{};
    // Pit lip at y=66, agent feet y=64 → needed height 2.

    // Pickaxe + blocks → cheapest feasible is MINE (StaircaseOut), NOT place (PillarOut).
    st = RecoveryState{}; out = sh::RawCommand{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Pit, true, 0,66,0, 1,0, +1), mk_perc(true, 64, 0), map, st, out);
    check(m == Maneuver::StaircaseOut, "T3 Pit (pickaxe+blocks) → StaircaseOut (mine < place: cheapest)");
    check(out.attack == 1u && out.hold_slot != 0u, "T3 StaircaseOut mines with the held tool");

    // No pickaxe BUT blocks → place (PillarOut).
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Pit, false, 0,66,0, 1,0, +1), mk_perc(false, 64, 0), map, st, out);
    check(m == Maneuver::PillarOut, "T3 Pit (blocks, no pickaxe) → PillarOut (place)");
    // CLOSED-LOOP (not a timed replay): on the GROUNDED tick (py at an integer, feet clearance 0) the
    // pillar looks straight down, jumps, and SELECTS a placeable block — but does NOT place yet (the
    // place is state-gated on py; proven by the rising-py series in test_pillar_closed_loop below).
    check(out.jump == 1u && out.has_move == 0u && out.pitch > 0.0f && out.hold_slot != 0u,
          "T3 PillarOut (closed-loop) looks down, jumps, SELECTS a block; place is state-gated (no place at clr=0)");
    check(out.use == 0u, "T3 PillarOut does NOT spam-place on the grounded tick (feet have not cleared)");

    // Feasibility FALL-THROUGH: no pickaxe + no blocks, but a breakable (soft) lip → DigToOpening.
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Pit, true, 0,66,0, 1,0, +1), mk_perc(false, 0, 0), map, st, out);
    check(m == Maneuver::DigToOpening, "T4 Pit (no pickaxe, no blocks, breakable) → DigToOpening (fall-through)");

    // Feasibility FALL-THROUGH worst case: no pickaxe + no blocks + NOT breakable → Backtrack.
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Pit, false, 0,66,0, 1,0, +1), mk_perc(false, 0, 0), map, st, out);
    check(m == Maneuver::Backtrack, "T4 Pit (nothing feasible) → Backtrack (retreat)");
}

void test_gap_and_hazard() {
    sh::LocalMapPayload map{}; RecoveryState st{}; sh::RawCommand out{};

    // Near gap (edge ~2.5 away) → SprintJump (cheap, free).
    st = RecoveryState{}; out = sh::RawCommand{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Gap, false, 2,64,0, 1,0), mk_perc(false,0,0), map, st, out);
    check(m == Maneuver::SprintJump, "T5 Gap (near) → SprintJump");
    check(out.jump == 1u && out.has_move == 1u, "T5 SprintJump leaps forward");

    // Far gap + blocks → Bridge (place).
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Gap, false, 12,64,0, 1,0), mk_perc(false, 0, 32), map, st, out);
    check(m == Maneuver::Bridge, "T5 Gap (far) + blocks → Bridge");

    // HazardAhead + blocks → Bridge over it.
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::HazardAhead, false, 1,64,0, 1,0), mk_perc(false, 32, 0), map, st, out);
    check(m == Maneuver::Bridge, "T5 HazardAhead + blocks → Bridge over it");

    // HazardAhead, no blocks → ReRoute (route around the hazard).
    st = RecoveryState{}; out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::HazardAhead, false, 1,64,0, 1,0), mk_perc(false, 0, 0), map, st, out);
    check(m == Maneuver::ReRoute, "T5 HazardAhead (no blocks) → ReRoute");
}

void test_water_swims_toward_goal() {
    sh::LocalMapPayload map{}; RecoveryState st{}; sh::RawCommand out{};
    // Agent in water at (5,62,5); goal direction +x. Swim must head +x (toward goal), NOT back to land.
    sh::RawPerception p = mk_perc(false, 0, 0, /*px=*/5.0f, /*py=*/62.0f, /*pz=*/5.0f);
    p.in_water = 1u;
    Maneuver m = recovery_tick(mk_nav(Obstruction::Water, false, 0,0,0, /*gdx=*/1.0f, /*gdz=*/0.0f), p, map, st, out);
    check(m == Maneuver::Swim, "T6 Water → Swim");
    check(out.has_move == 1u && out.move_x > p.px,
          "T6 Swim heads TOWARD the goal (+goal_dir), never toward escape — the honesty reframe");
    check(out.jump == 1u, "T6 Swim bobs up to stay afloat");
}

void test_unreachable_chain_and_abandon() {
    sh::LocalMapPayload map{}; sh::RawCommand out{};

    // Fresh Unreachable → Backtrack (escalation 0 = first in the chain).
    RecoveryState st{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Unreachable, false, 3,64,3, 1,0), mk_perc(false,0,0), map, st, out);
    check(m == Maneuver::Backtrack, "T7 Unreachable (esc 0) → Backtrack");
    check(out.has_move == 1u && out.move_x < 0.0f, "T7 Backtrack retreats opposite goal_dir");

    // Forced full escalation → AbandonGoal, which raises the place-book unreachable mark.
    RecoveryState st2{};
    st2.active_obs  = Obstruction::Unreachable;   // same obstruction (no reset)
    st2.escalation  = 3u;                          // end of the chain
    out = sh::RawCommand{};
    m = recovery_tick(mk_nav(Obstruction::Unreachable, false, 7,64,8, 1,0), mk_perc(false,0,0), map, st2, out);
    check(m == Maneuver::AbandonGoal, "T7 Unreachable (esc 3) → AbandonGoal");
    check(st2.abandon == true, "T7 AbandonGoal raises the place-book unreachable mark (out_abandon)");
    check(st2.abandon_x == 7 && st2.abandon_y == 64 && st2.abandon_z == 8,
          "T7 AbandonGoal marks the dead goal cell");
    // FIX (MODE-A freeze root): AbandonGoal is a ONE-SHOT — the escalation resets after it fires so
    // recovery does not re-select the has_move=0 dead-stand every tick (which permanently froze a
    // wedged explore agent). The abandon SIGNAL above is unchanged; only the escalation is re-armed.
    check(st2.escalation == 0u, "T7 FIX: AbandonGoal resets escalation (one-shot, not a saturated dead-stand)");
}

void test_escalation_on_repeated_stall() {
    // MODE-A FREEZE FIXTURE (measured live 2026-07-08: driver=explore, has_move=0 for >1 h at
    // (1050,-1141)). The agent never actually moves (no physics here) → every maneuver stalls → the
    // FSM escalates through the Unreachable chain (Backtrack→ReRoute→FrontierExplore→AbandonGoal).
    // BUG (pre-fix): once escalation saturated at AbandonGoal — and the obstruction stayed Unreachable
    // so the change-reset never fired — recovery re-selected AbandonGoal EVERY tick, and AbandonGoal
    // drives has_move=0: a permanent frozen no-op. FIX: AbandonGoal is a one-shot (escalation resets),
    // so the agent keeps retrying locomotion instead of standing dead.
    sh::LocalMapPayload map{}; RecoveryState st{}; sh::RawCommand out{};
    const NavResult nr = mk_nav(Obstruction::Unreachable, false, 4,64,4, 1,0);
    const sh::RawPerception p = mk_perc(false, 0, 0);   // fixed position → every maneuver stalls

    // Climb the chain until AbandonGoal fires (freeze onset) — proves the escalation still reaches it.
    int abandon_iter = -1;
    for (int i = 0; i < 200 && abandon_iter < 0; ++i) {
        out = sh::RawCommand{};
        if (recovery_tick(nr, p, map, st, out) == Maneuver::AbandonGoal) abandon_iter = i;
    }
    check(abandon_iter >= 0, "T8 repeated stall escalates the chain all the way to AbandonGoal (freeze onset)");
    check(st.abandon == true, "T8 AbandonGoal raises the unreachable mark");
    check(st.escalation == 0u, "T8 FIX: AbandonGoal resets escalation (one-shot — no permanent dead-stand)");

    // The VERY NEXT tick must not re-freeze: recovery restarts at the cheapest maneuver (Backtrack, a
    // WALK), not another has_move=0 AbandonGoal. This is the anti-freeze guarantee the live agent lost.
    out = sh::RawCommand{};
    const Maneuver next = recovery_tick(nr, p, map, st, out);
    check(next == Maneuver::Backtrack && out.has_move == 1u,
          "T8 FIX: post-abandon the agent retries locomotion (Backtrack walk), not a frozen no-op");
}

void test_honesty_never_mine_lava() {
    // A Wall the planner deems breakable, with a pickaxe — but the obstructing cell is LAVA in the
    // perceived localmap. The maneuver must NOT mine into it (sidestep), the honesty boundary.
    sh::LocalMapPayload map{};
    map.origin_x = 0; map.origin_y = 40; map.origin_z = 0;   // so block_y=64 maps inside the cube
    set_cell(map, 1, 64, 0, sh::block::LAVA);

    RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Wall, true, 1,64,0, 1,0),
                               mk_perc(true, 0, 0, 0.0f, 64.0f, 0.0f), map, st, out);
    check(m == Maneuver::DigThrough, "T9 Wall+pickaxe still SELECTS DigThrough");
    check(out.attack == 0u, "T9 honesty: a known LAVA cell is NEVER mined into — sidestep, no attack");
    check(out.has_move == 1u, "T9 the sidestep still moves (not a freeze)");
}

// ── B1b-advanced: the newly-driven maneuvers ────────────────────────────────────────────────

void test_descent_controlled_drop() {
    // Gap with the goal BELOW (goal_dy<0) + a SEEN landing ≤3 down → ControlledDrop (free, no damage).
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    set_cell(map, 2, 62, 0, (std::uint8_t)(sh::localmap::kWalkable | sh::block::AIR)); // landing 2 down
    RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Gap, false, 2,64,0, 1,0, /*goal_dy=*/-1),
                               mk_perc(false, 0, 0), map, st, out);
    check(m == Maneuver::ControlledDrop, "T10 descent + seen landing ≤3 → ControlledDrop");
    check(out.has_move == 1u && out.move_x > 0.0f, "T10 ControlledDrop steps off toward the goal");
}

void test_descent_staircase_down() {
    // Gap, goal below, NO confirmed landing (unknown void) + a pickaxe → StaircaseDown carves down.
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    set_cell(map, 1, 62, 0, sh::block::STONE);   // a SEEN solid floor under the next diagonal step
    RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Gap, true, 2,64,0, 1,0, /*goal_dy=*/-1),
                               mk_perc(true, 0, 0), map, st, out);
    check(m == Maneuver::StaircaseDown, "T11 descent + unknown void + pickaxe → StaircaseDown");
    check(out.attack == 1u, "T11 StaircaseDown mines the step (phase 0)");
    check(out.hold_slot != 0u, "T11 StaircaseDown holds the pickaxe (tool-aware)");
}

void test_descent_water_bucket_mlg() {
    // Gap, goal below, a CONFIRMED long landing (>3) + a water_bucket in the hotbar → WaterBucketMLG.
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    set_cell(map, 2, 58, 0, (std::uint8_t)(sh::localmap::kWalkable | sh::block::AIR)); // landing 6 down
    sh::RawPerception p{}; std::memset(&p, 0, sizeof(p));
    p.px = 0; p.py = 64; p.pz = 0;
    p.inv[0].item_cat = sh::item::OTHER; p.inv[0].count = 1; p.inv[0].item_id = 1369u; // water_bucket
    p.inv_count = 1;
    RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Gap, false, 2,64,0, 1,0, /*goal_dy=*/-1), p, map, st, out);
    check(m == Maneuver::WaterBucketMLG, "T12 long descent + water_bucket → WaterBucketMLG");
    check(out.use == 1u, "T12 WaterBucketMLG places water at the landing (use, phase 0)");

    // Same long drop but NO bucket → must NOT MLG (falls through to ReRoute, no pickaxe to staircase).
    RecoveryState st2{}; sh::RawCommand out2{};
    Maneuver m2 = recovery_tick(mk_nav(Obstruction::Gap, false, 2,64,0, 1,0, /*goal_dy=*/-1),
                                mk_perc(false, 0, 0), map, st2, out2);
    check(m2 != Maneuver::WaterBucketMLG, "T12 no water_bucket → NOT MLG (feasibility gate holds)");
    check(m2 == Maneuver::ReRoute, "T12 no bucket + no pickaxe → ReRoute");
}

void test_scaffold_over_wall() {
    // A Wall you cannot dig (no pickaxe) but you HAVE blocks → Scaffold (place-and-climb over it).
    sh::LocalMapPayload map{}; RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Wall, true, 1,64,0, 1,0),
                               mk_perc(/*pickaxe=*/false, /*stone=*/32, 0), map, st, out);
    check(m == Maneuver::Scaffold, "T13 Wall, no pickaxe, has blocks → Scaffold (climb over)");
    check(out.use == 1u && out.jump == 1u, "T13 Scaffold places + rises (use + jump, phase 0)");
}

void test_cobble_over_lava() {
    // HazardAhead whose obstructing cell is perceived LAVA + blocks → CobbleOverLava (lava bridge).
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    set_cell(map, 1, 64, 0, sh::block::LAVA);
    RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::HazardAhead, false, 1,64,0, 1,0),
                               mk_perc(false, 32, 0, 0.0f, 64.0f, 0.0f), map, st, out);
    check(m == Maneuver::CobbleOverLava, "T14 HazardAhead is LAVA + blocks → CobbleOverLava");
    check(out.use == 1u, "T14 CobbleOverLava places a solid block over the lava (use, phase 0)");

    // Same hazard but NOT perceived lava (all-UNKNOWN) → the generic Bridge (back-compat).
    sh::LocalMapPayload map2{}; RecoveryState st2{}; sh::RawCommand out2{};
    Maneuver m2 = recovery_tick(mk_nav(Obstruction::HazardAhead, false, 1,64,0, 1,0),
                                mk_perc(false, 32, 0), map2, st2, out2);
    check(m2 == Maneuver::Bridge, "T14 HazardAhead, unseen cell → generic Bridge (unchanged)");
}

void test_dig_up_to_light() {
    // Trapped underground in the dark (can_see_sky==0), no path, a pickaxe, and a BRIGHTER localmap
    // direction in sight (+x, light 12 vs the agent's 4) → DigUpToLight carves a staircase toward it.
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    for (int s = 1; s <= 6; ++s) {                       // a lit corridor toward +x (a cave mouth)
        set_cell (map, s, 64, 0, (std::uint8_t)(sh::localmap::kWalkable | sh::block::STONE));
        set_light(map, s, 64, 0, 12u);
    }
    sh::RawPerception p = mk_perc(/*pickaxe=*/true, 0, 0, 0.0f, 64.0f, 0.0f);
    p.vitals.can_see_sky = 0;       // underground / roofed
    p.vitals.light_level = 4;       // dim where I stand
    RecoveryState st{}; sh::RawCommand out{};
    Maneuver m = recovery_tick(mk_nav(Obstruction::Unreachable, /*breakable=*/true, 7,64,8, 1,0), p, map, st, out);
    check(m == Maneuver::DigUpToLight, "T15 underground+dark+pickaxe+lit-dir → DigUpToLight");
    check(out.attack == 1u, "T15 DigUpToLight mines toward the light");
    check(out.has_move == 1u && out.move_x > 0.0f, "T15 DigUpToLight heads toward the BRIGHTER (+x) direction");
    check(out.hold_slot != 0u, "T15 DigUpToLight holds a pickaxe (tool-aware)");

    // Honesty: with NO brighter cell visible (all-UNKNOWN), DigUpToLight is NOT chosen (can't 'prefer
    // higher light' you don't perceive) — falls back to the ordinary Unreachable chain.
    sh::LocalMapPayload dark{}; RecoveryState st2{}; sh::RawCommand out2{};
    Maneuver m2 = recovery_tick(mk_nav(Obstruction::Unreachable, true, 7,64,8, 1,0), p, dark, st2, out2);
    check(m2 != Maneuver::DigUpToLight, "T15 no perceived brighter cell → NOT DigUpToLight (honest)");
}

// ── ACCESS · vertical-access build-to-reach (pillar_up / BuildStair) ────────────────────────────

void test_pillar_closed_loop() {
    // CLOSED-LOOP pillar_up — STATE-gated on py, NOT a timed replay. Feed a synthetic RISING-py series
    // (a tower jump: grounded → airborne → land one higher) and assert a block is placed EXACTLY ONCE
    // per rise level — only AFTER the feet clear the base cell — never every tick (the old PillarOut
    // spammed use=1 every tick, and never even selected a block, so it was structurally inert).
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);   // all UNKNOWN above → no ceiling cap
    RecoveryState st{}; sh::RawCommand out{};
    const std::int32_t target_y = 74;   // well above → keep building (never "high enough" during the series)
    struct Step { float py; std::uint8_t og; bool expect_place; };
    const Step series[] = {
        {64.0f, 1u, false},   // grounded: jump + select a block, NO place (feet clearance 0)
        {64.3f, 0u, false},   // rising, clr 0.3 < 0.5 → no place
        {64.6f, 0u, true },   // feet CLEARED the base (clr 0.6 ≥ 0.5) → PLACE (level 64)
        {64.9f, 0u, false},   // still clr ≥ 0.5 but already placed at 64 → NO double place (de-dup)
        {65.0f, 1u, false},   // landed one higher (grounded at 65): clr 0 → no place
        {65.7f, 0u, true },   // rose again → PLACE (level 65)
        {65.9f, 0u, false},   // already placed at 65 → no place
        {66.0f, 1u, false},   // landed at 66
    };
    int places = 0;
    for (const Step& s : series) {
        sh::RawPerception p = mk_perc(/*pickaxe=*/false, /*stone=*/64, 0, 0.0f, s.py, 0.0f);
        p.on_ground = s.og;
        out = sh::RawCommand{};
        const Maneuver m = access_build_up(target_y, /*gdx=*/0.0f, /*gdz=*/0.0f, p, map, st, out);
        check(m == Maneuver::PillarUp, "TP straight-up target → PillarUp (closed-loop)");
        check(out.jump == 1u && out.pitch > 80.0f && out.has_move == 0u,
              "TP pillar looks straight down + jumps each tick");
        check(out.hold_slot != 0u, "TP pillar SELECTS a placeable block first (the missing piece in old PillarOut)");
        const bool placed = (out.use == 1u);
        if (placed) ++places;
        check(placed == s.expect_place, "TP place fires ONLY when feet clear the base (state-gated on py)");
    }
    check(places == 2, "TP closed-loop places EXACTLY ONE block per rise level (no per-tick spam)");
}

void test_pillar_honest_abort() {
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    RecoveryState st{}; sh::RawCommand out{};
    // (a) NO placeable block → None (fall through; never a dead flail).
    sh::RawPerception noblk = mk_perc(/*pickaxe=*/true, /*stone=*/0, /*wood=*/0, 0.0f, 64.0f, 0.0f);
    noblk.on_ground = 1u;
    Maneuver m = access_build_up(70, 0.0f, 0.0f, noblk, map, st, out);
    check(m == Maneuver::None, "TP abort: no placeable block → None (honest; caller falls through)");
    check(out.use == 0u, "TP abort: never emits a place without a block");

    // (b) SOLID ceiling caps the rise AND every horizontal foot cell is blocked → fully boxed → None.
    sh::LocalMapPayload boxed{}; center_origin(boxed, 0, 64, 0);
    set_cell(boxed, 0, 66, 0, sh::block::STONE);   // cap directly above the head (stand+2)
    set_cell(boxed, 1, 64, 0, sh::block::STONE); set_cell(boxed, -1, 64, 0, sh::block::STONE);
    set_cell(boxed, 0, 64, 1, sh::block::STONE); set_cell(boxed, 0, 64, -1, sh::block::STONE);
    RecoveryState st2{}; sh::RawCommand out2{};
    sh::RawPerception blk = mk_perc(false, 64, 0, 0.0f, 64.0f, 0.0f); blk.on_ground = 1u;
    Maneuver m2 = access_build_up(70, 0.0f, 0.0f, blk, boxed, st2, out2);
    check(m2 == Maneuver::None, "TP abort: capped ceiling + no horizontal room → None (fully boxed, honest)");

    // (c) capped ceiling BUT horizontal room (+x open) → switch to BuildStair (still reaches).
    sh::LocalMapPayload capped{}; center_origin(capped, 0, 64, 0);
    set_cell(capped, 0, 66, 0, sh::block::STONE);   // cap straight up only
    RecoveryState st3{}; sh::RawCommand out3{};
    sh::RawPerception blk3 = mk_perc(false, 64, 0, 0.0f, 64.0f, 0.0f); blk3.on_ground = 1u;
    Maneuver m3 = access_build_up(70, 0.0f, 0.0f, blk3, capped, st3, out3);
    check(m3 == Maneuver::BuildStair, "TP capped pillar + horizontal room → BuildStair fallback (still reaches)");
}

void test_access_build_up_selects_branch() {
    // The TRIGGER's primitive: a committed target ABOVE + blocks → access_build_up drives a BUILD
    // maneuver (pillar straight up / stair up-and-aside) — the goal-directed branch that REPLACES
    // abandoning an unreachable-above target. Never a dead stand.
    sh::LocalMapPayload map{}; center_origin(map, 0, 64, 0);
    RecoveryState st{}; sh::RawCommand out{};
    sh::RawPerception p = mk_perc(/*pickaxe=*/false, /*stone=*/64, 0, 0.0f, 64.0f, 0.0f);
    p.on_ground = 1u;

    Maneuver m = access_build_up(/*target_y=*/68, /*gdx=*/0.0f, /*gdz=*/0.0f, p, map, st, out);
    check(m == Maneuver::PillarUp, "TA target straight up + blocks → PillarUp (access branch, NOT abandon)");
    check(out.hold_slot != 0u && out.jump == 1u, "TA pillar selects a block + jumps");

    RecoveryState st2{}; sh::RawCommand out2{};
    Maneuver m2 = access_build_up(/*target_y=*/68, /*gdx=*/1.0f, /*gdz=*/0.0f, p, map, st2, out2);
    check(m2 == Maneuver::BuildStair, "TA target up-and-aside + room → BuildStair (access branch)");
    check(out2.hold_slot != 0u && out2.use == 1u, "TA stair selects a block + places (phase 0)");

    RecoveryState st3{}; sh::RawCommand out3{};
    sh::RawPerception hi = mk_perc(false, 64, 0, 0.0f, 67.0f, 0.0f); hi.on_ground = 1u;  // target-1 reached
    Maneuver m3 = access_build_up(68, 0.0f, 0.0f, hi, map, st3, out3);
    check(m3 == Maneuver::None, "TA feet already reach target_y-1 → None (high enough; strike in place)");
}

void test_climb_ladder_remains_stub() {
    // ClimbLadder is DECLARED + NAMED but never SELECTED — the coarse localmap has no ladder/vine
    // category to perceive one. It stays an honest stub until a future mod change adds the category.
    check(std::strcmp(maneuver_name(Maneuver::ClimbLadder), "climb_ladder") == 0,
          "T16 ClimbLadder is named (declared) but remains an honest, never-selected stub");
    check(std::strcmp(maneuver_name(Maneuver::DigUpToLight), "dig_up_to_light") == 0,
          "T16 DigUpToLight is named");
}

} // namespace

int main() {
    std::puts("=== voyager_recovery_test (Foundation B1b — recovery maneuver toolkit) ===");
    test_per_obstruction();
    test_pit_arbitration_and_feasibility();
    test_gap_and_hazard();
    test_water_swims_toward_goal();
    test_unreachable_chain_and_abandon();
    test_escalation_on_repeated_stall();
    test_honesty_never_mine_lava();
    test_descent_controlled_drop();
    test_descent_staircase_down();
    test_descent_water_bucket_mlg();
    test_scaffold_over_wall();
    test_cobble_over_lava();
    test_dig_up_to_light();
    test_pillar_closed_loop();
    test_pillar_honest_abort();
    test_access_build_up_selects_branch();
    test_climb_ladder_remains_stub();
    if (failures == 0) {
        std::puts("\nvoyager_recovery_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_recovery_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
