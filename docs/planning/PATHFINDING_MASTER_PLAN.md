# PATHFINDING_MASTER_PLAN — the better pathfinder, synthesized from three verified inputs

> **What this is:** the operator's directive ("implementaremos un pathfinding mejor") answered with
> evidence: a first-hand map of our own nav stack, an evidence-graded literature sweep, and a
> primary-source study of the three shipping Minecraft pathfinders (Baritone / mineflayer-pathfinder
> / SwarmBot). **Tier:** T2 (hot-loop + trust-boundary risk). **Status:** `designed` — awaiting the
> operator's x-ray policy decision (§4) and green light. Companion: ROUTINE_LIBRARY_MASTER_PLAN
> (the goto/chain surface this feeds).
> **Evidence provenance:** internal facts = agent code-map, spot-verified by the supervisor (3/3
> exact); external facts = research agent [V1] from raw sources/PDFs, supervisor spot-verified the
> two most load-bearing (Baritone's COEFFICIENTS array; pathThroughCachedOnly) — both exact.

---

## §1. What we learned (the compressed evidence)

**About ourselves:** we already own three pathfinding assets, DISCONNECTED: `LocalNav` (real A*,
dig edges, 8192-node arena, horizon = the 49-cube); `SeenMap` (persistent seen-voxel store with a
no-inference merge rule — our honest analogue of Baritone's chunk cache); `RouteGraph` (waypoint
graph with MEASURED tick costs — consumed today by ONE narrowly-gated call site). The localmap
refreshes at 2.5 Hz against a 20 Hz planner because `map_range` is hardcoded to 12. The A* never
reads SeenMap except as a crisis fallback. Known defect: `follow_step`'s jump bug is corrected at
1 of 3 call sites.

**About the field:** three independent shipping bots (Java in-process, JS, Rust external-process)
converged on the SAME shape — flat weighted A*, no hierarchy, no incremental reuse, hard time
budget, best-effort partial commitment. Baritone's core has been byte-stable across ~8 years and
20+ MC versions. The academic sweep REJECTS the fancy alternatives for our world with cited
preconditions: JPS needs undirected uniform-cost grids (ours is directed — falls are one-way —
with 3.5→20+ tick costs); D* Lite/LPA* search backward and need a predecessor function (inverting
a fall is ill-posed) and lose their advantage exactly in our regime; Theta*'s ≤13% prize is not
collectable by block-quantized actuation. The right family is real-time bounded search (Koenig &
Sun 2009 — literally our setting: situated agent, remembered locally-observed map, hard per-search
time limit, proofs surviving non-uniform costs).

## §2. Algorithm verdicts (one line each; full evidence in the research reports)

| Candidate | Verdict | Why (cited) |
|---|---|---|
| Flat weighted A* over an explicit move set | **ADOPT** | what all three shipping bots do; our LocalNav already is one |
| Resumable deadline-bounded search + commitment ladder | **ADOPT** | convergent in 3 codebases; ARA*-equivalent bounds; Cserna: real-time beats anytime on goal-achievement time |
| Tick-denominated costs + policy penalties | **ADOPT** | Baritone ActionCosts (constants cross-check vs wiki exactly); mineflayer's unit costs are the counter-example |
| Two-tier trust (live vs remembered edges) | **ADOPT** | Baritone `calculatedWhileLoaded` + maxCostIncrease — the layer that makes stale memory SAFE |
| Frontier-stall segmentation + goal-precision degradation | **ADOPT** | Baritone numEmptyChunk<50 + GoalBlock→GoalXZ on unseen regions |
| RouteGraph as measured long-range memory | **ADOPT (ours)** | HPA* precomputes over KNOWN maps — contradiction with honest holes; Baritone is flat even at 300+ blocks; measured edges degrade as hypotheses, not lies |
| JPS / JPS-3D / JPSW | reject | undirected+uniform preconditions, each repair cost a paper; Warframe: 10× SLOWER in 3D |
| D* Lite / LPA* / AD* | reject (main loop) | backward search needs predecessors; falls are one-way; advantage vanishes at our scale. Exception noted: fixed-destination commute mode |
| Theta* / Field D* | reject | prize not executable by block-quantized movement |
| HPA* literal | reject | precomputation over unseen terrain is a contradiction; DHPA* cache O(b·n²·c²) |

## §3. The design — four phases

### PF0 — reconnect what exists (no new algorithm; immediate)
1. **Dynamic `map_range`**: combat ≈6-8 (buys 20 Hz refresh — 8× fresher), cruise 12, explore
   20-24. Guard: measure `nav_walk` vs the 8192-node cap before widening (the silent-truncation
   risk the map flagged); raise `kNavMaxNodes` if walkable density demands it.
2. **SeenMap union first-class**: feed the union payload to ALL nav entry points every tick (today:
   crisis-only, `local_nav` path only). Honesty cost zero — the union only fills live-UNKNOWN cells
   with previously OBSERVED cells.
3. **Fix the `follow_step` jump bug** at the two uncorrected call sites (real defect, known).

### PF1 — the NavProgram: resumable deadline-bounded A* (the core build)
A persistent search object across ticks: `iterate_until(deadline) → InProgress | Finished |
BestEffort`. Per-tick slice ~2-4 ms of the 50 ms budget + a cumulative cap. On exhaustion, the
**commitment ladder**: track best-so-far under cost discounts {1.5, 2, 2.5, 3, 4, 5, 10}, return
the smallest coefficient whose node is ≥5 blocks out, log loud past 3 (Baritone's mechanism,
verified verbatim, independently copied by SwarmBot).
- **Search space** = SeenMap ∪ live localmap (plan through memory); truly-unknown cells are
  REFUSED, counted, and the frontier counter (≈50) ends the search → commit segment → walk →
  observe → re-search. Optimism about memory, refusal about the unknown.
- **Cost model in ticks** (Baritone's constants as the seed; our RouteGraph measures reality and
  can correct them over time) + policy penalties (place = scarcity, jump = hunger/risk). Fused
  successor+cost writing a reused MoveResult (zero-alloc). Move set: LocalNav's edges extended
  toward Baritone's 22 (parkour stays OFF — Baritone ships it off; the 3-vs-4-gap disagreement is
  unresolved in the sources).
- **Goal vocabulary** (mineflayer's, the useful part): GoalXZ / GoalNear / GoalBlock (+ hasChanged/
  isValid so a goal can declare itself stale); **precision degradation** — a goal in unseen terrain
  downgrades to GoalXZ (a Y in unseen terrain is fiction).
- **Two-tier trust at execution**: every edge tagged LIVE vs REMEMBERED; forward re-cost next ~5
  edges; REMEMBERED cost blow-up >10 ticks → replan (the memory lied); stall/off-path/resync
  ladder integrated with the EXISTING Recovery maneuvers. Backtrack discount for splicing gated on
  the heuristic decreasing (Baritone issue #114's oscillation lesson).

### PF2 — long range: RouteGraph as the macro layer
Seed the heuristic + supply intermediate goals when the frontier stalls the direct search. Needs an
eviction policy before write-heavy use (1024-edge cap, reject-loud today). Explicitly NOT HPA*.

### PF3 — the routine seam (marries ROUTINE_LIBRARY)
A new act channel `nav: {x, z, r}` (F_NAV): the step COMMANDS a nav goal; the brain runs the
NavProgram under the routine's lease; success = arrived_within(r); failure = a typed completion
record carrying the nav verdict (frontier-stalled / no-path-in-memory / budget) — the LLM replans
on it. `goto_xz` (the routine) becomes a one-step script over this channel. The dig-nav "program
not step-list" problem dissolves the same way.

## §4. The x-ray policy decision — OPERATOR'S CALL (evidence attached)

Baritone reads the ENTIRE loaded chunk column with zero visibility filtering — verified in source;
it is load-bearing, not incidental (its budget affordability and cache density depend on it). Its
authors implemented the honest mode (`pathThroughCachedOnly`) and documented it "Never turn this
on" — a real cost signal. Our doctrine is LoS honesty; the line is held by ONE line of code
(Voyager.java:1257), and two live leaks already breach it (ungated biome; through-wall CAP_TABLE).

| Option | What it buys | What it costs |
|---|---|---|
| **(a) Strict LoS (today)** | doctrine intact; we are squarely in Koenig&Sun's problem class, and §3 is DESIGNED for it | shorter segments, more replans; the field's best bot considers this mode unusable — though it lacks a SeenMap as good as ours |
| **(b) Terrain-shape widening** | heightmap + explored-geometry (things a player could infer) feed nav; no ore/cave/chest x-ray | a doctrine amendment, per-stream, explicit |
| **(c) Full Baritone parity** | maximum nav power; drop one line | crosses the doctrine: ore-through-stone, cave voids — the bot stops perceiving like a player |

**Recommendation:** start with (a) — the design does not need (c) to work — and measure; move to
(b) only if replan cost proves painful in the field. EITHER WAY fix the two existing leaks (or
amend the doctrine to bless them explicitly): consistency is the point of having a doctrine.

## §4.5 ENVIRONMENT-AS-TOOL (operator insight 2026-08-09, from the ravine screenshot)

The trapped-in-a-ravine case exposed the missing edge class: the agent's affordances are a
FUNCTION OF WORLD STATE + INVENTORY, and the terrain itself is a toolkit. Concretely in MC:
hand-mining STONE breaks (8 s) with NO drop; DIRT/sand/gravel harvest FAST (~0.75 s) WITH
drops — so every reachable soft block is both PASSAGE and AMMO: harvest dirt → pillar-jump
(look down, jump, place beneath: +1 y per block — the cheapest vertical mobility in the game)
or stair-place over obstacles. Design consequences, ranked:
1. **y_above / y_below gates** (SHIPPED 2026-08-09 with this insight): a pillar routine's
   success is "I reached height H" — now expressible; pillar_up is authorable TODAY (act:
   pitch down + jump hold + use pulse + hold_item $block; success y_above $h).
2. **Tier-0 escape mode for the solver** (queued): escape does not need DROPS, only passage —
   allow hand-carve dig edges through soft cats (and slow-carve stone) when escaping.
3. **PLACE edges in the A*** (queued, the Baritone-parity ingredient — blockPlacementPenalty
   20 as scarcity pricing): pillar/bridge/staircase cells become path edges when holding
   placeables. The research already graded this transferable; this is its entry point.

## §4.6 VIABILITY ≠ TRAVERSABILITY (operator insight 2026-08-08, the 30-block-fall question)

A path can be geometrically walkable and still kill: viability is traversability priced by
resources and survival. The operator's canonical case — "un camino es transitable si existe una
caída de 30 bloques, pero si Phyriager se avienta sin más moriría." Verified state of every
death-by-motion vector, by layer:

| Vector | Layer | Status (verified in source) |
|---|---|---|
| Death fall routed by the planner | A* graph | **closed by construction** — safe-drop edges are 1..3 only (zero-damage envelope; MC damage = fall−3), hazard-checked per fall column; the direct-line diagnoser flags ≥4-block voids as `Gap` |
| Lava contact | A* + diagnoser | **closed** — LAVA never entered/dug (D-13); `HazardAhead` |
| Death fall from a RAW walk (drives, force-move routines, blind pursuit) | command emission | **closed 2026-08-08** — LEDGE GUARD: single choke point vetoes a plain walk (walk=1, no jump/attack, on ground) whose destination column shows no standable floor ≤3 below, no wall, no water in the fall column. Localmap honesty note: seen-void and unseen both read byte 0 (AIR==UNKNOWN) — the guard deliberately vetoes blind steps too; that blind step is how the agent entered the ravine. Commanded jumps exempt (A* jump-gap and hop routines are deliberate). |
| Survivable-but-damaging drops taken ON PURPOSE (hp-priced 4..H edges) | A* cost model | **open, queued** — opportunity, not risk: needs hp plumbed into build_graph + damage-scaled cost (PF1's policy-penalty slot). Water-landing drops idem (landing cell is water → refused today). |
| Drowning on a submerged path | A* | closed conservatively — water cells refused (R2 verified live: goto parks on shore); air-budget pathing = open/queued |
| Knockback/momentum carrying over a lip | physics | **open** — no guard can veto the tick after impact; mitigation = the 1..3 envelope keeps planned routes off lethal lips. PEACEFUL makes it moot for now. |
| Irreversible descent (can't climb back without blocks) | plan structure | open — one-way edges are costed but not flagged as commitments; PLACE edges (§4.5.3) are the honest fix |
| Resource-gated dig (tier 0 vs stone) | A* dig edges | closed — dig edges skip at pick tier 0 (census defect #1, fixed) |

**Navmesh verdict (operator question 2026-08-08, answered with evidence):** wrong abstraction for
mutable voxel terrain — meshes precompute static walkable polygons (every dig/place invalidates →
re-bake), and block-quantized actuation cannot execute polygon paths (same reason Theta* was
rejected). Field evidence: all three shipping MC pathfinders (Baritone / mineflayer / SwarmBot)
are flat voxel A*, none uses a navmesh; Baritone runs 300+ block paths flat. What a mesh would
buy (long-range abstraction) is PF2's RouteGraph, voxel-native with measured edges. The REAL
long-path weaknesses are horizon (addressed: cruise 12→16, explore 20→24 = kRMax, node cap
8192→16384 shipped 2026-08-08 — note: shipped on the analytic bound, live nav_walk census at the
new R still pending, quote it when the union log fires), missing segment commitment (PF1's
commitment ladder — the designed fix, not yet built), and missing replan hysteresis.
**Steering Behaviors (operator proposal 2026-08-08):** complementary execution-layer polish —
local avoidance between committed A* waypoints, on top of follow_step/Recovery; NOT a planner
replacement. Queued behind PF1.

## §5. Risks (T2 register, compact)

| Risk | Mitigation |
|---|---|
| Search slice blows the 50 ms tick | hard deadline checked every N expansions (Baritone: 64); slice budget measured in CI-style test before deploy |
| Node-cap silent truncation at wide R | measure nav_walk first (PF0.1); raise cap knowingly |
| Ladder commits into a dead-end fall | dead-ends are real (falls irreversible — the literature's named failure); lookahead must cost fall damage; the drop edges already do |
| Oscillation (scrubbing) in h-minima | frontier segmentation + RouteGraph intermediate goals + Recovery escalation (already exists) |
| SeenMap staleness lies | the two-tier trust contract IS the mitigation (execution re-verification, not planning paranoia) |
| Scope creep toward BlockStep's 420-move physics completeness | explicitly out: adopt the 50 ms lift-off-zone INSIGHT (jumps ≤3 blocks lose to walking) as cost-model facts, not as a successor-set rewrite |

## §6. Sequencing vs the routine library

PF0 is independent and immediate (pure reconnection). PF1 is the build; R2 (typed results) can land
before or during it. PF3 requires PF1 + R2 (typed nav verdicts ride completion records). R1's
batch-A routines don't wait on any of this. Proposed order: PF0 → R2 → PF1 → PF3(+goto/chain) → PF2.

Made with my soul - Swately <3
