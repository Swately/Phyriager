# PHYRIAGER_LOCOMOTION_MASTER_PLAN.md — Foundation B1: intelligent locomotion + recovery

**Date.** 2026-06-01.
**Status.** PROPOSED — the design + pinned seams; the code is what's truthful when they disagree.
**Companion.** [`PHYRIAGER_LOCOMOTION_IMPLEMENTATION_STRATEGIES.md`](PHYRIAGER_LOCOMOTION_IMPLEMENTATION_STRATEGIES.md)
— the pinned `NavResult` seam, the maneuver toolkit, A\*-over-localmap, diagnosis, arbitration, tests.
**Parent.** Realises + extends [`PHYRIAGER_WORLDMODEL_MASTER_PLAN.md`](PHYRIAGER_WORLDMODEL_MASTER_PLAN.md)
§2/§B.3 (the deferred "nav graph + astar") · consumes the **live, validated** `localmap.v1` (Foundation B)
and the `search` pillar (A\*) · pairs with Foundation C (the place-book sets the goal).
**Trigger.** The current unstuck defines "stuck" by raw **speed** (`moved<0.25/tick`, 30 ticks) and
escapes by a **blind 120° spin** → measured **76 %** of commands were "Stuck — escaping". Slow ≠ stuck;
a closed path is a *pathfinding* problem, not a reason to spin. With the honest localmap live, the agent
can **analyse its paths** and, when truly blocked, apply a **human maneuver** (staircase/pillar/bridge/dig).

> **Project posture.** `0.1.0-experimental`. TARGETS until a phase gate runs.

---

## §0 — The reframe (root cause of the 76 %)

**"Stuck" is a pathfinding verdict, not a speed reading.** Replace speed-based stuck with: *follow an A\*
path over the live localmap; moving slowly along a valid path (water, stairs) is EXPECTED. Only when A\*
finds NO path to the goal-ward frontier do we engage recovery — and recovery DIAGNOSES the geometry and
picks a maneuver, never a blind spin.* Honest: all from the localmap (LoS, lit) + own inventory; bounded
perception — a goal beyond the localmap means **explore toward it**, not omniscient pathfinding.

The locomotor is **four layers**: **Prevent** (pathfind) → **Diagnose** (why blocked?) → **Recover**
(the maneuver toolkit) → **Arbitrate** (cheapest feasible; survival reflex is the top veto).

---

## §1 — The two fronts (the 3rd + 4th parallel Opus)

| Front | Owns (NEW files) | Produces / the seam |
|---|---|---|
| **B1a · NAV** | `LocalNav.{hpp,cpp}` + test | builds a nav graph from `localmap` walkable cells; `search::astar` to the goal-ward frontier; **reachability + obstruction diagnosis** → a rich **`NavResult`** (path step OR why-blocked + the geometry) |
| **B1b · RECOVERY** | `Recovery.{hpp,cpp}` + test, **and** `ReflexHolon.cpp` (retire the blind spin + speed-stuck; KEEP the survival reflex) | consumes `NavResult` → diagnoses → picks the cheapest feasible **maneuver** (toolkit §3) → emits the move |

**Pinned seam = `NavResult`** (IMPL §1): B1a fills it, B1b reads it. Neither edits `phyriager_brain.cpp`
— they deliver modules + the ReflexHolon change; the **supervisor wires** `local_nav → (follow | recovery)`
into the brain loop (merging with C2's minimal brain edit) and **tunes live** (watch it cross water /
climb out). Goal comes from `ctx.nav_goal` (C2's place-book recall writes it).

---

## §2 — The maneuver toolkit (unified + complete — none removed, see IMPL §3)

By intent; the diagnosis routes to a category, arbitration picks the cheapest feasible inside it:
- **Move** (no terrain change): path-follow · sprint-jump (gap ≤4) · swim · climb ladder/vine · sneak-edge.
- **Ascend:** step-up · staircase 2×1 (mine) · **pillar/tower (place under feet)** · scaffold-climb.
- **Descend (safe):** step-down · staircase-down (mine diagonal) · controlled-drop (≤3) · **water-bucket MLG**
  (long drop) · *never mine straight down over a void*.
- **Cross gap/hazard:** sprint-jump · **bridge (sneak-place forward)** · **cobble-over-lava** · re-route.
- **Through a barrier:** dig-through (toward goal, tool-aware via `hold_slot`) · go-around.
- **Escape pit:** staircase-out · pillar-out · dig-to-nearest-opening.
- **Retreat / re-plan:** backtrack to last-good · re-route (mark the blocked cell) · **abandon → mark goal
  unreachable in the place-book (Foundation C)** · frontier-explore (goal beyond the localmap).
- **Survival reflex (top veto — KEPT):** surface (drown) · flee fire → water · break out of suffocation.

Each maneuver has a **feasibility gate** (tool tier / block count / geometry / no hazard on the trajectory)
and a **cost rank** (free < mine < place-blocks). v1 implements the core; the advanced (MLG, scaffold,
cobble-over-lava, staircase-down) are **declared + stubbed**, not eliminated — activated later, no redesign.

---

## §3 — Substrate check (Q6)

- **A\*** = `search::astar` (shipped). **The map** = `localmap.v1` (live + validated). The nav-graph build,
  the diagnosis, and the maneuver toolkit are **new Phyriager logic**. **No new Phyriad FR** (search +
  localmap + catalog cover it). A generic *terrain-aware locomotor* is a deferred candidate (D-12) only if
  a 2nd embodied consumer appears.
- This **retires** the ReflexHolon blind-spin + speed-stuck; the **survival reflex stays** (it is correct).

---

## §4 — Validation gates + honesty

- B1a: on a synthetic/recorded localmap, A\* routes around a lava pit / off a cliff; a pit yields
  `Pit` + the lip cell; a thin wall yields `Wall` + `breakable`; a gap yields `Gap` + the edge; no-path →
  `Unreachable`. Zero-alloc per tick (arena), measured.
- B1b: each maneuver fires on its diagnosis + passes/fails its feasibility (no blocks → can't pillar →
  fall through to dig/re-route); arbitration prefers cheapest; the place-book gets the unreachable mark.
- Live (supervisor): the agent **crosses water without spinning**, **climbs out of a pit via a staircase**,
  **bridges a gap**, and the "Stuck — escaping" rate collapses from 76 % to near-zero on open terrain.
- Honesty per AGENT_PROTOCOL §7: every nav cell + maneuver target is a perceived localmap cell; goals
  beyond perception are explored toward, never pathfound omnisciently.

---

## §5 — What this is NOT
- Not the FR-4 cortex (the decaying 2D field — superseded for routing by the richer localmap A\*; the cortex
  may stay as a fast fallback or be retired during reconcile).
- Not the game's internal pathfinder (that knows the full grid — dishonest; we path only over what we see).
- Not omniscient (a goal we can't see → explore toward it).
