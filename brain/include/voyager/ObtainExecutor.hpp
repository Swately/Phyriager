// apps/voyager_agent/include/voyager/ObtainExecutor.hpp
// OBTAIN · Phase B — the obtain executor (the autonomy fix). See PHYRIAGER_OBTAIN_MASTER_PLAN.md §2.B
// + PHYRIAGER_OBTAIN_IMPLEMENTATION_STRATEGIES.md §1. CONSUMER work (not a Phyriad FR): it turns the
// rich WorldPlan the WorldGraph ALREADY emits into an actual RawCommand sub-decision, so the agent
// EXECUTES Mine/Smelt/Craft/Hunt/Gather + the dig-to-Y descend instead of freezing.
//
// A PURE decision function (the MP-0 / loop-module pattern): it reads the WorldGraph's next Primitive
// (WorldPlan), the HONEST perception (FOV rays + own inventory) and the LoS-culled localmap, plus its
// own reused-strategy sub-states, and returns ONE command sub-decision this tick. It REUSES the landed
// loop modules as the obtain STRATEGIES (D-12 — no hand-rolled mining/hunting): `Mining` for the
// dig-to-Y descend (DescendTo / BranchMine) and `HuntCook` for hunt targeting. It does NOT touch the
// brain, AgentBlackboard, the arbiter, or sibling modules — the supervisor wires it into the brain tick
// (Phase A) below the survival arbiter and above the explore fallback.
//
// HONESTY (§0, operator-vetoed): act only on what is PERCEIVED — mine the ore the FOV/localmap actually
// reveals; out of sight, descend toward the public Y-band (never a fake vein coordinate); the fast
// dig-straight-down is taken ONLY when the localmap shows the cells below are not a perceived lava cell.
//
// Dogmas: D-2 zero-alloc (pure over PODs — the test asserts operator-new == 0), D-4 fixed-cap (FOV /
// localmap neighbourhood / kMaxEnt / kMaxInv), D-7 noexcept, D-8 POD seam, D-12 reuse, D-13 honesty.
#pragma once
#include <cstdint>
#include "voyager/ShmChannels.hpp"     // shm::RawPerception + shm::LocalMapPayload
#include "voyager/WorldGraph.hpp"      // WorldPlan, Primitive, ObtainMethod
#include "voyager/Mining.hpp"          // MineState + mining_decide (reused descend strategy)
#include "voyager/HuntCook.hpp"        // HuntCookState + huntcook_decide (reused hunt targeting)

namespace phyriad::voyager {

// The command sub-decision the executor emits this tick (the brain maps it onto RawCommand). POD (D-8).
struct ObtainAct {
    bool          has_decision = false;   // false → defer to explore/idle this tick (NoPlan/blocked)
    std::uint8_t  has_move = 0u, walk = 0u, attack = 0u, use = 0u;
    std::uint8_t  hold_slot = 0u;         // (0x80 | slot) to force-hold a hotbar tool; 0 = leave as-is
    std::uint16_t craft_item = 0u, smelt_item = 0u;
    float         move_x = 0.f, move_z = 0.f, yaw = 0.f, pitch = 0.f, jump = 0.f;
    float         action_value = 0.f;     // arb:: scale (so the survival arbiter can preempt)
    bool          want_dig_nav = false;   // MINING-NAV B: true → the brain runs the dig-aware A* toward
    std::int32_t  nav_target_y = 0;       //   nav_target_y (< py = descend to a Y-band; > py = ascend),
                                          //   walking where it can + mining where it must (no hardcoded pitch).
    // ACCESS · BUILD-TO-REACH: the committed target is KNOWN 2..6 blocks ABOVE and cannot be struck in
    // place → the brain runs access_build_up (pillar_up / BuildStair) toward build_target_y. build_dir_*
    // is the unit horizontal bearing to the target (≈0,0 = straight up → pillar; aside → stair). This is
    // fired ONLY by a committed obtain target with a seen cell — never by exploration wander (§ trigger).
    bool          want_build_up  = false;
    std::int32_t  build_target_y = 0;
    float         build_dir_x = 0.f, build_dir_z = 0.f;
    char          say[64] = {};
};

// Cross-tick sub-states for the reused strategies + a light anti-thrash commit (D-8 POD).
struct ObtainState {
    MineState     mine{};                 // Mining.hpp — DescendTo/BranchMine campaign + safety hysteresis
    HuntCookState hunt{};                 // HuntCook.hpp — hunt target lock
    std::uint8_t  commit_ticks = 0u;      // hold the chosen Mine sub-strategy a few ticks (anti-thrash)
    // OBSTRUCTION CLEARING (line-of-action honesty): when the committed target is KNOWN from the
    // perceived localmap but the fan ray toward it first-hits a cheap breakable obstructor (leaves
    // in front of a trunk; dirt over shallow stone), the executor breaks the obstructor FIRST. The
    // tick budget bounds how long ONE target may be cleared toward (never strip-mine the forest);
    // it re-arms when the cleared-toward target cell (world coords) changes.
    std::uint16_t obstruct_ticks = 0u;    // remaining per-target clearing budget (0 = unarmed/exhausted)
    std::int32_t  obstruct_tx = INT32_MIN, obstruct_ty = 0, obstruct_tz = 0;  // armed target WORLD cell
    // IN-PLACE MINE aim COMMITMENT (spin fix). Mirrors ExploreDrive's committed-waypoint dwell
    // (kDetourDwell): once a world target cell is chosen for an in-place mine it is HELD and aimed at
    // ABSOLUTELY every tick until it breaks, moves out of reach, or the dwell expires. WITHOUT it the
    // FOV fan re-picked the nearest on-target ray each tick and aimed RELATIVE to the live yaw — when the
    // agent is enclosed in the target category (mining stone to descend) that emits yaw=p.yaw+col_offset,
    // a rotational limit cycle that spun the agent in place, reset the client's break-progress, and froze
    // mining (the operator-observed live stall). A fixed world cell + absolute aim is a stable fixed point.
    std::int32_t  mine_tx = INT32_MIN, mine_ty = 0, mine_tz = 0;  // committed in-place mine target (WORLD cell)
    std::uint16_t mine_aim_ticks = 0u;    // remaining dwell on the committed cell (0 = uncommitted)
    // CRAFT VERIFICATION + escalation (the sterile-craft-loop fix). A craft is fire-and-forget over the
    // SHM: the mod's tryCraftByResult SILENTLY no-ops when it cannot satisfy the recipe HERE — e.g. a 3x3
    // recipe whose crafting_table cannot be placed (the agent boxed in a 1-wide shaft: placeTableNear
    // probes only the 4 horizontal neighbours of the feet and finds no air-adjacent floor). WITHOUT any
    // feedback the Craft case re-emitted craft_item EVERY tick forever (the operator-observed sterile
    // loop: say="Crafting item #N", atk/yaw/move all 0, no progress, no replan). We COMMIT to the craft,
    // watch the result-item count for a delta over a bounded verify window, and on a timeout (no delta)
    // COOL DOWN — deferring so the explore/recovery drives relocate the agent to ground where the craft
    // (and the mod's own placeTableNear) CAN succeed — then retry. Mirrors mine_aim_locked's commit/dwell
    // and the night-arc verifier's bounded retry (D-12 reuse; no parallel mechanism, no mod duplication).
    std::uint16_t craft_item   = 0u;      // committed craft result id (0 = uncommitted)
    std::uint16_t craft_have0  = 0u;      // result-item count at commit (a later rise = the craft LANDED)
    std::uint16_t craft_ticks  = 0u;      // remaining verify window on the committed craft (0 = elapsed)
    std::uint16_t craft_cool   = 0u;      // post-timeout cool-down: Craft defers so the agent relocates
};

// Tunables (the reach/heading scales the executor maps with). PROPOSED — see the report.
namespace obtain {
inline constexpr float       kReach        = 4.5f;   // honest break/attack reach (no superhuman range)
inline constexpr float       kHeadLead     = 8.0f;   // how far ahead to aim the walk-toward waypoint
inline constexpr float       kHuntRange    = 12.0f;  // hunt a SEEN passive within this many blocks (fallback)
inline constexpr float       kDescendPitch = 52.0f;  // look-down angle for a staircase descent
inline constexpr float       kDigDownPitch = 89.0f;  // look-straight-down for a (gated) fast dig-down
inline constexpr std::uint8_t kCommitTicks = 6u;     // anti-thrash hold on the chosen Mine sub-strategy
inline constexpr std::uint8_t kHoldBestPickaxe  = 0x40u;  // hold_slot signal → the mod equips the BEST
                                                          // pickaxe (tier+durability) from ANYWHERE in the
                                                          // inventory (not just the hotbar) before mining,
                                                          // so mined items pushing it out never bare-hand it.
inline constexpr std::uint8_t kPickaxeCriticalPct = 8u;   // ≤ this held-pickaxe durability% → do NOT mine
                                                          // it to death deep underground (strand risk) →
                                                          // retreat toward the surface; maintenance re-makes.
// OBSTRUCTION CLEARING (line-of-action honesty):
inline constexpr float         kObstructScan  = 8.0f;  // localmap radius where a KNOWN target arms clearing
inline constexpr std::uint16_t kObstructTicks = 200u;  // per-target clearing budget (~10 s @20 Hz ≈ a handful
                                                       // of cheap blocks — bounded, never strip-mine the forest)
// IN-PLACE MINE aim COMMITMENT (spin fix): hold the committed mine cell this many ticks before letting a
// re-pick happen (~2 s @20 Hz, mirrors ExploreDrive kDetourDwell). Long enough to break a stone block; the
// commitment releases EARLY the instant the cell is no longer a target within reach (broken / walked off).
inline constexpr std::uint16_t kMineAimDwell = 40u;
// ACCESS · BUILD-TO-REACH: a committed target this many blocks ABOVE (min..max) that could not be
// struck in place arms the build-up branch. Below min it is (nearly) in reach; above max it is too far
// to build to cheaply (defer to descend/re-plan). kBuildHoriz bounds the horizontal search for an
// above-target so a far-sideways ore is not mistaken for "overhead".
inline constexpr int kBuildUpMin = 2;
inline constexpr int kBuildUpMax = 6;
inline constexpr int kBuildHoriz = 6;
// CRAFT VERIFICATION: watch the result-item count for a delta this many ticks before declaring a craft
// STUCK. Sized safely above the mod's 3x3 craft FSM (OPEN 12 + PLACE 16 + TAKE 8 = 36 server ticks ≈ the
// count-rise latency of a LEGITIMATE 3x3 craft) so an in-flight real craft is NEVER falsely timed out;
// ~5 s @20 Hz (the brain tick ≈ the server tick — cf. kMineAimDwell=40≈2 s). Only a genuinely non-landing
// craft (e.g. a 3x3 recipe boxed where no table can be placed) reaches this timeout.
inline constexpr std::uint16_t kCraftVerifyDwell = 100u;
// ...and, once stuck, DEFER (relocate) for this long before re-attempting — long enough for the
// explore/recovery drives to move the agent out of a boxed shaft toward craftable ground (~5 s @20 Hz).
inline constexpr std::uint16_t kCraftCooldown    = 100u;
} // namespace obtain

// Pure, noexcept, zero-alloc. Maps the WorldGraph's plan → a command sub-decision, reusing the loop
// modules as strategies. `lm` may be null (then no localmap-based in-sight mine / lava-gated dig-down —
// it falls back to the Mining descend toward facing, or defers). `pickaxe_ids` is the tier-ordered
// pickaxe id set the supervisor passes (the executor force-holds one to mine a gated block); `n_pick`
// its length. wp.method (Phase C) selects the descent style: MineDigDown → fast straight-down (lava-
// gated by the localmap), else the safe Mining DescendTo/BranchMine.
[[nodiscard]] ObtainAct obtain_execute(const WorldPlan& wp, const shm::RawPerception& p,
                                       const shm::LocalMapPayload* lm, ObtainState& st,
                                       const std::uint16_t* pickaxe_ids, int n_pick) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
