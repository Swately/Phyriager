# PHYRIAGER — GOAL-DIRECTED MICRO-PATH NAV + REACH/ADVANCE AWARENESS: MASTER PLAN

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** A redesign of how the agent MOVES through a
dig: stop requiring a complete, strictly-improving path and instead take the **best LOCAL step toward the
goal every tick** (the operator's "micro-paths / fractal" insight), with **reach awareness** (mine only
what is in arm's reach, then STEP into the cleared space; never hold the click on an out-of-reach block)
and a **goal-directional unblock** (escape toward the GOAL, not unconditionally toward light).

Companion: `PHYRIAGER_MICROPATH_NAV_IMPLEMENTATION_STRATEGIES.md`.

---

## §0 — The problem (live, observed 2026-06-03, AFTER the floor fix)

The negative-coord floor fix (commit c648b8f) unblocked mining: `attack` 0 → 147, the agent digs for
real. But it still does not reach iron, and the operator pinpointed why:

1. **Mines stationary, never advances.** Of **5053** `attack=1` commands, **0** also carry `move=1`.
   `follow_step` sets `has_move=0` on every dig step ("mine in place, don't walk into rock"). The design
   assumes the block breaks and *next* tick becomes a walk — but the agent never steps into the cleared
   cell, so a staircase never progresses. It mines the one reachable block, then the next is out of
   reach and it just keeps holding the click. Y stays 59 (goal Y16).
2. **No reach awareness.** The mod (`PhyriagerClient`) holds `keyAttack` gated only on `onGround`, using
   `mc.hitResult` (crosshair raycast, ~4.5-block reach). When the brain aims at an out-of-reach block,
   `hitResult` MISSes → the click holds but nothing breaks, and the brain gets no feedback. (Compounded
   by the smooth MAX_TURN aim: the crosshair may not be on the target yet while turning.)
3. **The unblock fights the goal.** When the descend stalls, the watchdog escalates UNBLOCK, whose
   escape heads toward the brightest light (= UP/surface) while the goal is DOWN — "Boxed in — mining out
   toward the light" (140×) undoes the descent. Net progress ≈ 0.

Underneath all three is the operator's core diagnosis: the nav acts only when it has a *complete viable
path*; with limited perception (UNKNOWN beyond the immediate shell) it finds none "strictly better" and
either freezes or pulls the wrong way. **MC is fully manipulable + perception is always partial — the
agent must advance with local steps toward the goal and re-analyse, the way a human walks A→B without
seeing the whole route.**

## §1 — The principle

Navigation is an **incremental, goal-directed, reach-bounded local decision**, re-evaluated every tick:
- The agent always knows the GOAL direction (toward B — e.g. descend toward Y16, or a resource).
- Each tick it takes the **single best LOCAL step toward B** it can actually execute now:
  - a perceived **walkable** cell toward B → step into it;
  - a perceived **breakable** cell toward B that is **in reach (adjacent)** → mine it, then step in;
  - the **exploration frontier** (a walkable cell adjacent to UNKNOWN, toward B) → advance to reveal more.
- It **never** holds the mine key on a block out of reach — if the goal-ward block is not adjacent, it
  MOVES to close the gap first.
- Partial perception is normal: it does not need a full path; it commits to the local step and re-plans.

This is the same means-end / instrumental philosophy already established, now applied to MOVEMENT: don't
freeze for a perfect plan — take the locally-best, executable step toward the goal and iterate.

## §2 — Components (3; 2 parallel pieces + supervisor)

1. **NAV-A** (Sonnet — `LocalNav`): a goal-directed, reach-aware **local-step** producer. Given the
   localmap + agent + a GOAL point, return the next `NavResult` step that is *executable now*: walk
   toward B, or **dig an ADJACENT (in-reach) breakable cell** toward B, or advance toward the frontier
   toward B. Crucially: after a cell on the path is cleared, the step becomes a **walk into it**
   (advance); a dig is emitted ONLY for a cell within reach. Reuses the dig-aware A* + `escape_score`
   machinery; adds reach-bounding + a "step-into-cleared / advance" rule and a goal-biased target.
2. **NAV-B** (SUPERVISOR — brain): wire NAV-A into `run_dig_nav` and the UNBLOCK escape so the escape is
   **goal-directional** (toward the obtain target Y / resource, not just toward light); emit a follow-up
   **step into the cleared cell** (dig-and-advance) so a staircase descends; have the watchdog clear on
   ANY local progress (Δpos OR a freshly-cleared cell), so UNBLOCK stops fighting a working descent.
3. **NAV-C** (Sonnet — mod `PhyriagerClient`): **reach/aim gate** — hold `keyAttack` only when the
   crosshair actually hits a **BLOCK within reach** (`mc.hitResult` is a BLOCK, not MISS) **and** the aim
   has settled near the brain's target (within a small angle). Never hold the click on a MISS, an
   out-of-reach target, or while still turning. (Optional: log when the brain's target is out of reach so
   the supervisor can confirm the brain then moves closer.)

## §3 — Pinned seams (contracts)

```cpp
// ── NAV-A: LocalNav.hpp (additive; FROZEN once agreed) ────────────────────────────────────────
// Best LOCAL step toward (gx,gy,gz), reach-bounded. has_path=false only when no executable local step
// exists at all (then the supervisor reveal-sweeps). dig_step is emitted ONLY for an ADJACENT cell.
[[nodiscard]] NavResult local_nav_micro(const shm::LocalMapPayload& m, float px, float py, float pz,
                                        float gx, float gy, float gz, NavArena& arena) noexcept;
// kReachCells = 1 (a dig target must be a cardinal/▽diagonal NEIGHBOUR of the agent's cell — in arm's
// reach); if the best goal-ward breakable cell is farther, local_nav_micro returns a WALK toward it.
```
```java
// ── NAV-C: PhyriagerClient (mining branch) ────────────────────────────────────────────────────
//   keyAttack.setDown(onGround && hr != null && hr.getType()==BLOCK && aimSettled(lookYaw,lookPitch));
//   aimSettled := |yaw-lookYaw| < AIM_EPS && |pitch-lookPitch| < AIM_EPS  (don't swing mid-turn)
```

## §4 — Honesty + dogmas
Honesty (D-13): the local step only walks/digs **perceived** cells (UNKNOWN/LAVA never targeted or
cleared); reach is the player's real ~4.5-block arm (no superhuman mining). D-2 zero-alloc (reuse the
BSS graph/arenas), D-4 fixed-cap, D-7 noexcept, D-8 POD, D-12 reuse (`search::astar` + the localmap).
§9 footer; `ctest -L voyager` green.

## §5 — Validation
- **Live (the killer case):** from Y59 the agent **descends a real staircase** toward Y16 — mine the
  adjacent forward-down block, **step into it**, repeat — reaching the iron band and mining `raw_iron`.
  The dashboard shows `current_y` falling and the `ESTANCADO`/watchdog clearing as it advances; no more
  "mining out toward the light" fighting the descent.
- **Unit:** NAV-A returns a walk when the goal-ward block is out of reach, a dig when it is adjacent, a
  step-into-cleared after a dig; never targets UNKNOWN/LAVA; zero-alloc; no regression in the nav suite.

## §6 — Decomposition
- **NAV-A** (Sonnet): `local_nav_micro` in `LocalNav.{hpp,cpp}` + tests. Touches only those + the test.
- **NAV-C** (Sonnet): the mining-branch reach/aim gate in `PhyriagerClient.java` (+ AIM_EPS const).
- **SUPERVISOR** (Opus): wire NAV-A into `run_dig_nav` + the UNBLOCK escape (goal-directional) +
  dig-and-advance + the watchdog progress signal, in `phyriager_brain.cpp`. Lands after NAV-A + NAV-C.
