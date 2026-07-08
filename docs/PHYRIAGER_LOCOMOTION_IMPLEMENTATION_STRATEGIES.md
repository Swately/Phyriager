# PHYRIAGER_LOCOMOTION_IMPLEMENTATION_STRATEGIES.md

**Companion to** [`PHYRIAGER_LOCOMOTION_MASTER_PLAN.md`](PHYRIAGER_LOCOMOTION_MASTER_PLAN.md).
The pinned `NavResult` seam, A\*-over-localmap, the obstruction diagnosis, the maneuver toolkit +
feasibility/arbitration, the ReflexHolon retire, tests. Self-contained.

## §0 — Dogma preamble
D-2 zero-alloc per tick (nav graph + A\* on a caller `search::SearchArena`; the toolkit is branch logic,
no heap); D-4 fixed-cap (the nav graph sizes to `localmap::kCells`); D-7 noexcept hot path; D-8 POD seam;
D-13 honesty — both fronts read ONLY `localmap` cells + `RawPerception` (no world handle; X-ray impossible).

---

## §1 — PINNED SEAM: `NavResult` (B1a fills, B1b reads — VERBATIM, the shared spine)

> `include/voyager/LocalNav.hpp` declares this. B1b `#include`s it; do NOT re-shape it.

```cpp
#pragma once
#include <cstdint>
#include "voyager/ShmChannels.hpp"   // shm::RawPerception, localmap
namespace phyriad::voyager {

enum class Obstruction : std::uint8_t {
    None = 0,    // has_path == true; just follow step_*
    Ledge,       // 1-block lip, walkable on top → step-up / jump
    Wall,        // solid between me and the goal-ward frontier (see `breakable`)
    Pit,         // walls around + floor below + goal ABOVE → ascend out
    Gap,         // drop/void ahead, goal across → cross
    HazardAhead, // lava / big-drop on the direct line → route or cross, never into
    Water,       // agent in water (medium; only "blocked" if also no progress/drowning)
    Unreachable, // no path and no obvious maneuver within the localmap → retreat/re-plan
};

struct NavResult {                   // POD; B1a → B1b
    bool         has_path;           // A* reached the goal-ward frontier over walkable cells
    float        step_x, step_y, step_z;   // next waypoint (world) when has_path
    Obstruction  obstruction;        // why blocked (when !has_path)
    std::int32_t block_x, block_y, block_z;// the obstructing cell (wall face / pit lip / gap edge)
    std::uint8_t block_cat;          // block::* category of the obstruction
    bool         breakable;          // obstruction is mineable (not bedrock / not a fluid)
    std::int8_t  goal_dy;            // goal above(+1) / level(0) / below(-1) → ascend/cross/descend
    float        goal_dir_x, goal_dir_z;   // unit horizontal direction toward the goal
    float        dist_to_goal;       // straight-line (for arbitration / frontier decisions)
};

// B1a entry points (LocalNav.cpp):
//   build the nav graph from the latest localmap + run A* to the frontier nearest the goal.
NavResult local_nav(const sh::LocalMapPayload& map, float ax, float ay, float az,
                    float goal_x, float goal_y, float goal_z,
                    phyriad::search::SearchArena& arena) noexcept;
// convenience: write the "walk this step" command from a has_path result (look + walk + jump-if-edge).
void follow_step(const NavResult&, sh::RawCommand& out) noexcept;

} // namespace phyriad::voyager
```

## §2 — B1a: nav graph + A\* + diagnosis (LocalNav)

- **Nav graph** (cold per plan, zero-alloc on a `SearchArena`): a `search::Graph<NavNode,NavEdge,
  localmap::kCells, kCells*6>` over `localmap` cells with the `kWalkable` bit. Edge to a walkable
  neighbour (4-dir + step-up(+1, head room) + step-down(1-3)); cost: flat 1, step-up 2, jump-gap 4,
  drop(2-3) 3, **drop(>3)/lava/fire = ∞** (never traversed — the honesty + safety gate). (This is the
  WORLDMODEL §B.3 sketch, realised.)
- **A\*** (`search::astar`, octile heuristic) from the agent cell to the **frontier cell nearest the goal**
  (the goal may be outside the localmap → aim at the localmap edge toward it = honest frontier-explore).
- **Diagnosis** when A\* finds no path: inspect the cells between the agent and the goal-ward frontier →
  set `Obstruction` + the obstructing cell + `breakable` + `goal_dy`. (Pit = walled with floor + goal
  above; Gap = a ∞-drop edge with walkable across; Wall = solid lateral; Ledge = a single +1 with head
  room; HazardAhead = lava/∞-drop on the line.) Always set `goal_dir_*`, `dist_to_goal`.

## §3 — B1b: the maneuver toolkit + feasibility + arbitration (Recovery)

```cpp
enum class Maneuver : std::uint8_t {
    None, StepUp, SprintJump, Swim, ClimbLadder,                 // move
    StaircaseUp, PillarUp, Scaffold,                             // ascend
    StepDown, StaircaseDown, ControlledDrop, WaterBucketMLG,     // descend (MLG/StaircaseDown = v1 stub)
    Bridge, CobbleOverLava,                                      // cross (CobbleOverLava = v1 stub)
    DigThrough,                                                  // barrier
    StaircaseOut, PillarOut, DigToOpening,                       // pit
    Backtrack, ReRoute, AbandonGoal, FrontierExplore,            // retreat
};
// pick + drive a maneuver from the diagnosis; a maneuver is a tiny FSM (e.g. StaircaseUp = aim+mine the
// head block in goal-dir, then the one above, then walk-up, repeat). Fills the command for this tick.
Maneuver recovery_tick(const NavResult&, const sh::RawPerception&, const sh::LocalMapPayload&,
                       RecoveryState&, sh::RawCommand& out) noexcept;
```
- **Diagnosis → category → cheapest feasible maneuver:**
  `Ledge→StepUp` · `Pit→{StaircaseOut if breakable+pickaxe else PillarOut if blocks≥height else DigToOpening}`
  · `Wall→{DigThrough if breakable+pickaxe-tier else GoAround/ReRoute}` · `Gap→{SprintJump if ≤4 else Bridge
  if blocks else ReRoute}` · `HazardAhead→{Bridge/CobbleOverLava over it else ReRoute}` · `Water→Swim toward
  goal_dir (NOT escape) unless drowning(reflex)` · `Unreachable→{Backtrack→ReRoute→FrontierExplore→AbandonGoal}`.
- **Feasibility gates:** pickaxe of the block's tier in the hotbar (reuse the hold_slot pickaxe scan);
  `block count ≥ needed` for Pillar/Bridge (else gather first or fall through); no hazard on the maneuver's
  trajectory. **Arbitration:** free (StepUp/ReRoute/Jump) < mine (Staircase/Dig) < place (Pillar/Bridge) <
  re-plan (Abandon). Escalate on repeated failure of the chosen maneuver (a real trap).
- **`AbandonGoal`** writes a `mark unreachable` into the place-book seam (Foundation C) so the planner stops
  re-issuing the same dead goal. **`hold_slot`** is set for any mining maneuver (the seam exists).
- **ReflexHolon.cpp change:** delete the speed-based stuck trigger + `set_escape_heading` blind spin; KEEP
  the drowning/lava/fire survival overrides (the top veto). The new "stuck" is `NavResult::Unreachable`.

## §4 — Brain integration (the SUPERVISOR wires this; do NOT edit phyriager_brain.cpp in B1a/B1b)
```cpp
// after C2's recall sets ctx.nav_goal:
NavResult nr = local_nav(localmap_payload, ax,ay,az, gx,gy,gz, arena);     // B1a
if (nr.has_path && !reflex_overriding) follow_step(nr, ctx.command);       // B1a
else if (!reflex_overriding)           recovery_tick(nr, perc, localmap_payload, rstate, ctx.command); // B1b
// survival ReflexHolon runs as today (minus blind spin) and still vetoes on hazards.
```

## §5 — Tests
- **B1a (`voyager_localnav_test`):** craft localmap fixtures → A\* routes around a lava pit + off a cliff;
  a pit fixture → `Pit` + the lip cell + `goal_dy>0`; a thin breakable wall → `Wall` + `breakable`; a void
  edge with land across → `Gap` + the edge; a sealed box → `Unreachable`. Zero-alloc per call (arena).
- **B1b (`voyager_recovery_test`):** each `Obstruction` selects the expected maneuver; feasibility falls
  through (Pit + no pickaxe + no blocks → `DigToOpening`/`Backtrack`); arbitration picks cheapest; `Water`
  → `Swim` toward goal (never escape); `AbandonGoal` emits the place-book unreachable mark.

## §6 — Estimation
B1a ≈ 1 session (nav graph + A\* + diagnosis; consumes `search` + the localmap contract). B1b ≈ 1 session
(toolkit FSMs + arbitration + the ReflexHolon retire). Parallel via the pinned §1 `NavResult`. Supervisor
wires §4 into the brain (merging C2's edit) + tunes live. Both docs readable cold.
