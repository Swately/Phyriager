# HANDOFF — FR-NAVTOPOLOGY: an MC-WalkNodeEvaluator-style box-aware nav, over the HONEST localmap

**You are a clean-context Opus.** You upgrade Phyriager's local pathfinder (`LocalNav`, B1a) from its
simple edge model to a **box-aware node evaluator modelled on Minecraft's `WalkNodeEvaluator`** — but run
over Phyriager's **honest, LoS-culled localmap**, never the full game grid. Brain-side, one file.

## The idea (and the non-negotiable honesty line)
Minecraft's mob pathfinding (`PathFinder` + `WalkNodeEvaluator`) classifies each block into a **PathType**
(WALKABLE / OPEN / BLOCKED / WATER / LAVA / DAMAGE_* / FENCE / DOOR …) with a cost malus, and generates a
mob's neighbours **aware of the mob's box (width × height)**: cardinal + DIAGONAL walk, step-up
(`maxUpStep`), safe drop, gap jump. That is exactly the "navigate blocks comfortably with a 1×2 body"
mechanism we want — battle-tested by Mojang.
**But MC's evaluator reads the FULL grid (omniscient → dishonest for us).** So:
> **Adapt the ALGORITHM** (the PathType classification + the box-aware neighbour rules), but read ONLY the
> **localmap** (perceived cells). Replace MC's `level.getBlockState(pos)` with `localmap.cell[idx]`; an
> UNKNOWN cell (not perceived) is **not traversable**. Clean-room: implement the known LOGIC, do NOT copy
> Mojang source. This keeps the LoS cull as the honesty boundary (WORLDMODEL §0/§6) while gaining MC-grade nav.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_LOCOMOTION_MASTER_PLAN.md` (§0 honesty, §2 the nav role) + its IMPL §1
  (the **pinned `NavResult` seam — keep its shape unchanged**, Recovery consumes it).
- The code you upgrade: `src/LocalNav.cpp` + `include/voyager/LocalNav.hpp`. Current edges (to replace):
  `walk` (same-Y) + `step-up(+1, head-room)` + `step-down(1-3)` — **no diagonal, no jump-gap, flat costs.**
- `ShmChannels.hpp`: `localmap` cell encoding (`cat = byte & 0x7F`, `kWalkable = 0x80`) **and `light[kCells]`
  0..15** (FR-HONESTVISION v2). `RawCommand` (`hold_slot`, move fields). `block::*` categories.
- The A* engine you keep: `phyriad::search::astar` on the `NavArena` (zero-alloc, D-2).

## Deliverables (in `LocalNav.cpp`/`.hpp`, NavResult/local_nav/follow_step API unchanged)
1. **A PathType-style classifier** per localmap cell (from cat + walkable + light): e.g. `Walkable` (stand =
   kWalkable set), `Open` (passable air, no floor), `Blocked` (solid), `Water` (passable, +malus), `Lava`
   (∞), `Hazard` (a drop >3 / fire — ∞), `Unknown` (cell==0 → not traversable). A small **malus** for cells
   adjacent to a hazard so paths keep a safety margin (MC does this).
2. **Box-aware (1×2) neighbour generation** for each walkable node:
   - **Cardinal walk** (cost 1).
   - **Diagonal walk** (cost ~1.41) with the **corner-cut rule**: both orthogonal cells must be passable for
     a 1-wide body (no clipping a corner).
   - **Step-up (+1)** with head clearance for the 1×2 box (already present — keep, integrate).
   - **Safe drop (1-3)** with no lava/hazard in the fall column (present — keep).
   - **Jump-gap (NEW)**: parkour a single OPEN gap — from A across one `Open` cell to a walkable B two cells
     away (same Y or +1), with head clearance along the arc (cost ~4). This is the 1×2 body's jump.
   All gated on the localmap (UNKNOWN = not traversable). Costs MC-style (free walk < diagonal < step-up <
   drop < jump).
3. **Light-aware exit frontier** (improve beyond MC): in `find_frontier`, when the goal is outside the
   localmap (frontier-explore) AND no graph path heads toward the goal direction (enclosed), choose the
   reachable frontier node with the **highest `light[]`** (the exit toward daylight) — so the agent climbs
   out toward the light, like a player, instead of pressing into a wall. Keep the goal-ward frontier when a
   path toward the goal exists.
4. Keep `search::astar` as the engine; update the heuristic if needed for diagonal (octile). Diagnosis
   (Pit/Wall/Gap/HazardAhead/Unreachable) stays for Recovery (B1b), enriched by the new classifier.

## Constraints
- **Honesty (operator-vetoed):** read ONLY the localmap; UNKNOWN cells are never traversable; never path
  into Lava/Hazard (∞). NO reading the full world. This is the line that separates us from MC's mob nav.
- **Efficiency (CLAUDE.md):** graph build + A* on the caller `NavArena` — **zero heap per tick** (D-2),
  fixed cap (`kNavMaxNodes`), `noexcept`. Measure (operator-new == 0).
- Keep `NavResult`/`Obstruction`/`local_nav`/`follow_step` signatures unchanged (Recovery + the brain
  consume them). §9 footer; `ctest -L voyager` green; INVENTORY in sync if files added.

## Done bar
`ctest -L voyager` green incl. extended `voyager_localnav_test`: a stair-cave fixture → A* finds a path UP
and OUT; a 1-cell gap → jump-gap connects across it; a corner → diagonal respects the corner-cut rule; a
lava/drop → routed around with margin; an enclosed-dark fixture with a bright exit cell → the frontier
goes toward the highest `light[]`; zero-alloc measured. Report verified (ran) vs. only built.
