# PHYRIAGER — ASCEND-MINING MASTER PLAN: dig-up geometry in the dig-aware A*

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** A focused extension of the dig-aware A*
(`PHYRIAGER_MINING_NAV` Piece A, in `LocalNav`): model **mining a staircase UP** the way it already
models mining DOWN, so the agent can climb out of a mine / reach the surface honestly.

Companion: `PHYRIAGER_ASCEND_MINING_IMPLEMENTATION_STRATEGIES.md`.

---

## §0 — The problem (live)
The dig-aware A* added "dig" edges to perceived-solid neighbours, and DESCEND works (dig the floor-
forward cell → drop in). But ASCEND does not: rising requires clearing the **2-tall body+head column** at
the step-up position AND **jumping** onto the new floor. The current edges don't model that, so the
ascend A* finds no path → the agent loops "looking for a way up". (Surfaced live: inventory pressure →
ReturnUp → stuck.)

## §1 — The design: a "dig-step-up" edge (mirror of the descend)
In LocalNav's neighbour builder, add a **dig-step-up edge** from a stand cell C to the stand cell C'
one block UP and one forward, valid when (honest, perceived-only):
- the destination body cells — C' (feet) and the cell ABOVE C' (head) — are perceived **air OR
  breakable** (we mine them if solid), and NOT lava/unknown;
- the floor under C' is a perceived solid (something to stand on after the rise);
- cost = (dig cost of the cells to clear) + a jump cost (mirror `kCostStepUp`/`kCostJump`).
Symmetric to the existing safe-drop / dig-down: descend drops into a dug floor; ascend mines the forward
column and jumps onto the step. `astar(target above)` then yields a real upward staircase. Honesty
preserved: UNKNOWN (byte-0) and LAVA are never traversed/cleared.

## §2 — Execution (already landed)
The mod (`PhyriagerClient`, Piece C) already mines on the move + the brain's `run_dig_nav` aims at the
dig cell + the look-to-reveal frontier discloses the column when lit (the light drive provides the light).
So only the BRAIN A* needs the new edge; the execution path is in place — a dig-up step becomes a
`dig_step` aimed up + a jump.

## §3 — Pinned seams
```cpp
// LocalNav.cpp — add the dig-step-up edge alongside the existing step-up / dig edges (Piece A's helpers:
//   walkable / passable / is_breakable / dig_edge_cost / link). NavResult.dig_step (exists) carries it.
//   follow_step (exists) emits the dig; the brain aims yaw/pitch up + the mod jumps on the step.
// local_nav signature UNCHANGED; local_nav_set_pick_tier gates the dig cost (Piece A).
```

## §4 — Validation + dogmas
- **Live:** from a deep mine the agent climbs a real **upward staircase** (mine the forward column → jump
  → repeat) to the surface; combined with the light drive it does this lit + retraceable.
- **Unit (extend `voyager_localnav_test`):** a perceived solid wall ABOVE-forward → A* finds an upward
  dig path (dig-step-up edges); UNKNOWN/LAVA above → no path (honest); a walkable ramp is still preferred
  over mining; zero-alloc.
- **Dogmas:** D-2/D-4/D-7/D-8 (as Piece A), D-12 reuse (search::astar + the localmap), D-13 honesty.
