# HANDOFF — Foundation B1a: LocalNav (pathfind + diagnose)

**You are a clean-context Opus.** You build Phyriager's **path analysis**: a nav graph from the live,
honest 3-D localmap + `search::astar` to the goal-ward frontier, plus an **obstruction diagnosis** when
no path exists. This is the engine that lets the agent *analyse its paths instead of getting stuck*. Pure
brain-side C++ + a unit test. You produce a `NavResult`; the **recovery** maneuvers are a separate front
(B1b) that consumes it. You do **NOT** edit `phyriager_brain.cpp` (the supervisor wires it).

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_LOCOMOTION_MASTER_PLAN.md` — §0 the reframe (stuck = no A\* path, not
  slow movement; bounded honest perception), §1 the fronts.
- `apps/voyager_agent/docs/PHYRIAGER_LOCOMOTION_IMPLEMENTATION_STRATEGIES.md` — **§1 the PINNED `NavResult`
  + entry points (implement VERBATIM — the shared spine B1b codes against)**, §2 the nav-graph + A\* +
  diagnosis spec, §5 B1a tests.
- The realised sketch: `PHYRIAGER_WORLDMODEL_IMPLEMENTATION_STRATEGIES.md` §B.3 (nav graph + astar).
- **The map you consume (live + validated):** `include/voyager/ShmChannels.hpp` — the `localmap` namespace
  + `LocalMapPayload` (origin + `cell[]`, each cell = `block::*` cat in low 7 bits | `kWalkable 0x80`;
  0 = UNKNOWN). World cell = `origin + (lx,ly,lz)`, index `((ly*kSide+lz)*kSide+lx)`.
- **A\* you consume:** `framework/search/include/phyriad/search/` — `Graph.hpp`, `SearchArena.hpp`,
  `Search.hpp` (`astar`). Built cold per call on a caller arena (zero-alloc, D-2).

## Deliverables
1. **`include/voyager/LocalNav.hpp`** — exactly the pinned API (IMPL §1): `Obstruction`, `NavResult`,
   `local_nav(...)`, `follow_step(...)`. `static_assert` `NavResult` is standard-layout.
2. **`src/LocalNav.cpp`:**
   - Build a `search::Graph<NavNode,NavEdge, localmap::kCells, localmap::kCells*6>` over `kWalkable` cells;
     edges to walkable neighbours (4-dir + step-up(+1, head room) + step-down(1-3)); costs: flat 1, step-up
     2, jump-gap 4, drop(2-3) 3, **drop(>3)/lava/fire = ∞** (never traversed — honesty + safety).
   - `astar` (octile heuristic) from the agent cell to the **frontier cell nearest the goal** (goal outside
     the localmap → aim at the localmap edge toward it = honest frontier-explore). Fill `step_*` from the
     first path hop.
   - When no path: **diagnose** — set `obstruction` + the obstructing cell + `block_cat` + `breakable` +
     `goal_dy` per IMPL §2 (Pit/Wall/Gap/Ledge/HazardAhead/Water/Unreachable). Always set `goal_dir_*`,
     `dist_to_goal`.
   - `follow_step`: from a `has_path` result, set the command to look at + walk toward `step_*` (+ jump if
     the hop is a step-up/gap). Zero-alloc.

## Constraints
- **Efficiency (CLAUDE.md):** the graph build + A\* run on the caller's `SearchArena` — **zero heap alloc
  per tick** (D-2); fixed cap from `localmap::kCells` (D-4); `noexcept`. Measure (operator-new == 0).
- **Honesty (operator-vetoed):** path ONLY over perceived `kWalkable` cells; UNKNOWN cells are NOT
  walkable; never route into a hazard (∞ cost); a goal beyond the localmap → frontier toward it, never an
  omniscient path to an unseen coord.
- §9 footer on new files; **update `INVENTORY.md`**; `ctest` green.

## Done bar
`ctest` includes a green `voyager_localnav_test` (routes around lava/cliff; Pit/Wall/Gap/Unreachable each
diagnosed with the right cell; zero-alloc measured); the pinned `NavResult` is implemented verbatim (B1b
compiles against it unchanged). Report verified vs. only built.
