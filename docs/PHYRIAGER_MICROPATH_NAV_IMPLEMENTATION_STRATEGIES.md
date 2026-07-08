# PHYRIAGER — MICRO-PATH NAV + REACH/ADVANCE: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_MICROPATH_NAV_MASTER_PLAN.md`. Self-contained. Read the master plan first. Two
parallel pieces (NAV-A brain, NAV-C mod) + a supervisor wiring pass. The contracts in §1/§2 are PINNED.

---

## §0 — Dogma preamble
D-2 zero-alloc (reuse the existing BSS `s_graph`/`s_arena`/`s_path` + caller `NavArena`; MEASURE),
D-4 fixed-cap, D-7 noexcept, D-8 POD, D-12 reuse (`search::astar`/`bfs` + the localmap + the dig-edge
model — NO new planner), D-13 honesty (perceived-only; UNKNOWN byte-0 + LAVA never targeted/cleared).
§9 footer last line of every in-repo code file (the mod has NO §9). `ctest -L voyager` green.

---

## §1 — NAV-A: `local_nav_micro` (LocalNav, brain)

**Files:** `src/LocalNav.cpp`, `include/voyager/LocalNav.hpp` (+ the decl), tests in
`tests/voyager_localnav_test.cpp`. Touch nothing else. STUDY the existing dig-aware A* first: the graph
build, `walkable`/`passable`/`is_breakable`/`clearable`/`dig_edge_cost`, `cell_of`/`coord_of`/`in_bounds`,
`fill_step_from_path`, `escape_score_of`, `NavResult`, and the **floor-based** agent-cell computation
(commit c648b8f — use `static_cast<int>(std::floor(px))`, NOT truncation).

**The idea:** today `local_nav` plans a full A* path to a far goal and `fill_step_from_path` emits the
first step — but a dig step keeps `has_move=0` and is emitted even when the path's first DIG cell is not
adjacent (out of reach). `local_nav_micro` instead returns the **best executable LOCAL step toward the
goal**, reach-bounded:

```cpp
// LocalNav.hpp — additive, signature FROZEN.
[[nodiscard]] NavResult local_nav_micro(const shm::LocalMapPayload& m, float px, float py, float pz,
                                        float gx, float gy, float gz, NavArena& arena) noexcept;
```

**Algorithm:**
1. Floor agent cell `(alx,aly,alz)` + goal cell `(glx,gly,glz)` (floor, clamp to bounds). If the agent
   cell is out of bounds / not walkable → `has_path=false`.
2. Build the dig-aware graph (reuse `build_graph`). Run `astar` (or `bfs`) from the agent toward the goal
   cell (or the in-bounds cell nearest the goal). This gives a path of cells if one is perceivable.
3. **Reach-bounded first step.** Look at the FIRST cell on the path (the agent's immediate neighbour):
   - If it is **walkable** (already clear) → emit a **WALK** into it (`has_move=1`, `step_*`=cell,
     `dig_step=false`; jump if `step_y` rises). This is the *advance* — stepping into cleared space.
   - If it is a **breakable solid** AND **adjacent** (a cardinal or down-diagonal neighbour of the agent
     — `kReachCells=1`) → emit a **DIG** (`dig_step=true`, `step_*`=cell). In reach → the mod can break
     it.
   - If the path's first actionable cell is **not adjacent** (a gap of walkable cells, or the dig target
     is >1 away) → emit a **WALK** toward it to close the distance (never a far dig).
4. **No full path? Take a greedy goal-ward local step** (the operator's "advance with partial
   knowledge"): among the agent's neighbours, pick the one that most reduces distance-to-goal AND is
   executable — a walkable neighbour toward the goal (walk), else an adjacent breakable neighbour toward
   the goal (dig). Prefer a neighbour that opens toward UNKNOWN in the goal direction (the frontier — go
   reveal). Honest: skip UNKNOWN/LAVA neighbours as targets.
5. `has_path=false` ONLY when no neighbour toward the goal is walkable OR adjacent-breakable (every
   goal-ward neighbour is UNKNOWN/LAVA) → the supervisor reveal-sweeps.

Notes: keep `local_nav` + `local_nav_escape` intact (the supervisor chooses which to call). `dig_step`
is emitted ONLY for an adjacent cell (`|d| ≤ 1` on each axis, and not a pure-up dig beyond the head).
Reuse `dig_edge_cost`/`s_pick_tier` to skip dig steps when no pickaxe (tier 0 → walk/none, never a
useless dig). Down-diagonal (forward+down) digs are the staircase-descend primitive — allow them.

**Tests (extend `voyager_localnav_test`, ~6 checks):**
- (mp-1) goal straight down through solid stone, agent on top → first step is a DIG of the **adjacent**
  floor/forward-down cell (`dig_step=true`, step is a neighbour), NOT a far cell.
- (mp-2) after that cell is AIR (walkable) in the fixture → next call returns a **WALK** into it
  (`has_move=1`, advancing) — the dig-and-step staircase.
- (mp-3) goal-ward block is 3 cells away behind air → returns a **WALK** to close distance, never a
  far dig (reach bound).
- (mp-4) goal-ward neighbour is UNKNOWN (byte-0) → not targeted; if another goal-ward breakable neighbour
  exists, dig that; else `has_path=false`.
- (mp-5) LAVA in the goal direction → never targeted/cleared (routes around or no-path).
- (mp-6) zero-alloc; T1–T18 + asc-* + esc-* still green (no regression).

---

## §2 — NAV-C: reach/aim gate (mod `PhyriagerClient`)

**File:** `src/client/java/swately/dev/phyriager/client/PhyriagerClient.java` — the MINING branch only
(around the `keyAttack.setDown(onGround)` line). Plus an `AIM_EPS` constant. Touch nothing else.

Today the client holds `keyAttack` whenever `onGround`, regardless of whether the crosshair actually hits
the target block in reach. Fix: only swing when the crosshair is **on a block within reach** AND the aim
has **settled** near the brain's commanded look:

```java
private static final float AIM_EPS = 12.0f;   // degrees — don't swing while still turning toward the cell
...
// MINING: hold keyAttack ONLY when on the ground, the crosshair hits a BLOCK in reach, and the aim has
// arrived (within AIM_EPS of the brain's look). Out-of-reach (hr MISS) or mid-turn → don't hold the key.
final boolean onGround = p.onGround();
final boolean onBlock  = (hr != null && hr.getType() == HitResult.Type.BLOCK);
final boolean settled  = Math.abs(Mth.degreesDifference(p.getYRot(), Voyager.lookYaw))   < AIM_EPS
                      && Math.abs(Mth.degreesDifference(p.getXRot(), Voyager.lookPitch)) < AIM_EPS;
keyAttack.setDown(onGround && onBlock && settled);
if (onGround && !onBlock) {
    Phyriager.LOGGER.info("[Phyriager] [mine] target out of reach / no block at crosshair — not swinging "
        + "(brain should move closer)");
}
```
`Mth.degreesDifference(a,b)` returns the signed shortest angular delta (handles wrap). Keep the existing
`onGround` airborne-skip rationale (the 5× penalty) — this only ADDS the in-reach + settled conditions.
This makes "holding the click on an unreachable block" impossible: out of reach → no swing → the brain's
nav (NAV-A/B) sees no progress and steps closer. Do NOT change the COMBAT branch.

## §3 — SUPERVISOR (Opus, after NAV-A + NAV-C land)

In `phyriager_brain.cpp`:
- **`run_dig_nav` → micro-step:** replace the body's `local_nav(...)` call with `local_nav_micro(m,
  px,py,pz, gx,gy,gz, arena)` where the goal is the forward-biased target at `target_y` (descend/ascend).
  `follow_step` already emits walk vs dig from `NavResult`; with NAV-A the dig is in-reach and the
  next-tick walk advances. **Dig-and-advance** now emerges from the per-tick micro-step (no separate
  logic needed) — verify it live; if the agent still doesn't fall into a cleared down-cell, add a small
  forward `has_move` nudge on the tick AFTER a dig.
- **Goal-directional UNBLOCK:** the `which==7` escape should head toward the GOAL, not just the light.
  Pass the obtain target as the escape goal: call `local_nav_micro(... gx,gy,gz = the forward target at
  target_y ...)` when a goal exists, and only fall back to `local_nav_escape` (toward light) when there
  is NO goal (genuinely lost). So a stalled DESCENT escalates into "mine harder DOWNWARD", not "mine up".
- **Watchdog progress:** count a freshly-cleared cell / any `dig_step` that the mod confirmed (or simply
  any Δdepth toward target across a short window) as progress so UNBLOCK stops firing once the staircase
  moves. (The depth signal already exists — verify it clears now that the descent actually advances.)

## §4 — Acceptance
- **Live:** the agent descends Y59→Y16 as a real staircase (mine adjacent → step in → repeat), reaches
  iron, mines `raw_iron`; never holds the click on an out-of-reach block; the escape no longer pulls it
  up during a descent. Dashboard `current_y` falls steadily.
- **Unit:** §1 mp-1..mp-6 green; mod compiles (`gradlew build`); no regression.
