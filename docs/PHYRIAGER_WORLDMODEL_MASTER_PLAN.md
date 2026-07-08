# PHYRIAGER_WORLDMODEL_MASTER_PLAN.md

**Date.** 2026-06-01.
**Status.** PROPOSED — two foundations, no code yet. The plan + the contract; the
code is what's truthful when they disagree.
**Companion.** [`PHYRIAGER_WORLDMODEL_IMPLEMENTATION_STRATEGIES.md`](PHYRIAGER_WORLDMODEL_IMPLEMENTATION_STRATEGIES.md)
— the schemas, contracts, extractor specs + code sketches this plan commits to.
**Parent canon.** [`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md) (honesty contract,
the 3-layer Vista model) · [`CANON.md`](../../../CANON.md) (Phyriad dogmas) ·
consumes the **`search`** pillar ([`SEARCH_MASTER_PLAN.md`](../../../docs/planning/SEARCH_MASTER_PLAN.md)).
**Trigger.** The agent's progression and movement are still patched, not
*reasoned*. Two root subsystems replace the patches: a **deep, decomposing
game-knowledge graph** (so ANY goal — up to a full MC advancement — resolves to
primitive actions, with the implicit mechanics a player knows but the JSON
doesn't state) and an **honest 3-D spatial perception** (so the agent perceives
depth / drops / hazards the way a human does automatically, and pathfinds over
it). Both consume the already-shipped `search` pillar.

> **Project posture.** `0.1.0-experimental`. TARGETS until a phase gate runs.

---

## §0 — The honesty reframe (the axis both foundations turn on)

The honesty contract is **parity with a human, not a handicap below it.** A human
has, for free, automatic 3-D depth perception and instant spatial understanding;
Phyriager (sparse ray-fan + fuzzy VLM) is *below* that baseline. Giving it the 3-D
coordinates of what it **can see** restores the human default — it is not cheating.

| Honest (= human baseline) | Dishonest (= superhuman / omniscient) |
|---|---|
| 3-D structure of what is in **line of sight**, within perceivable range, **lit** | X-ray through walls/ground; the whole map |
| Own position/orientation (the F3 = honest proprioception readout) | Exact location of **unseen** ore veins / structures |
| Visible walkable surface + drops + hazards | The game's internal pathfinder over the full grid |
| **Public game rules** (recipes, drops, fuel list, tool tiers, ore depth distribution) | Seeing in the dark (the luma gate stays) |

One sentence: **"Phyriager perceives in 3-D exactly what a human would looking at
the same scene — no less, no more — and knows exactly what any player knows, not
what only the server knows."**

---

## §1 — Foundation A: the unified, deep, decomposing game-knowledge graph

**The point (the operator's refinement):** MC advancements ARE a graph, but a
*coarse* one for humans ("get iron armor"). Phyriager needs the **full
decomposition to primitive actions**, including the **implicit mechanics the
advancement omits** (smelting needs FUEL + a FURNACE; mining needs the right
TOOL TIER + a LOCATION). It is **one** graph; advancements sit on top as goal
nodes; `search::plan_backward` decomposes recursively (the furnace "sub-graph" is
just the part reachable from the `furnace` node — no special case).

**Typed nodes:** item · block · mob · fluid · effect · advancement · biome ·
structure. **Typed edges (each carrying its implicit prerequisites):**

| Edge | Means | Implicit prerequisites (the "everyone knows, JSON omits") |
|---|---|---|
| `CRAFT` | result ← ingredients (counts, tags) | a 3×3 needs a **table** |
| `SMELT` | output ← input | a **furnace** + **fuel** (coal/charcoal/#planks/log…) |
| `MINE` | item ← break block | a **tool of tier ≥ T**, and the block's **location/depth** |
| `MOB_DROP` | item ← kill/interact mob | a weapon / the mob present |
| `GATHER` | raw ← world (wood from trees, water…) | a **location/biome/strategy** |
| `ADV_REQUIRES` | advancement ← criteria | — (the goal layer) |

`search::plan_backward` (AND-OR) over this graph + a **count-aware demand
resolver** (the FR-11 piece, generalised to every edge) yields an ordered plan of
primitive actions, never firing a step whose counted prerequisites aren't met.

**Data sources (all public → honest; re-runnable extractors):** recipes ✓,
block-drops ✓, block-table (tool/tier) ✓, item-table ✓ (shipped FR-9/10/11) +
**new:** advancements (1617, `data/minecraft/advancement/`), entity-loot (108,
`.../loot_table/entities/`), worldgen ore-placement (221, `.../worldgen/
configured_feature/` → depth/biome distribution), and **fuels** — NOT a clean jar
tag (only brewing/minecart fuel tags exist); the furnace fuel list is runtime
(`FuelValues`) → **a one-shot runtime dump from the mod** (`data/fuels_<ver>.json`
— the game's own COMPLETE table, version-exact, chosen over a hand-curated list).
Honesty boundary: **distribution** (what fuels, what tool, what depth) is
public; the **specific unseen vein/structure** is not — the agent SEARCHES for it.

---

## §2 — Foundation B: honest 3-D spatial perception + nav graph + A\*

**The point:** replace "stuck → spin blindly" (and the lava death) with *perceive
the 3-D terrain, then trace a hazard-aware path*. Root, not patch.

1. **3-D visible-surface model (new grifo region):** the mod publishes, for the
   agent's surroundings within a radius, the blocks it can actually **see**
   (line-of-sight culled — no X-ray), with position + type + walkability. This is
   the machine equivalent of human depth perception (§0). Lit-gated (dark = the
   luma rule). A fixed-capacity POD over `ipc::ShmRegion` (reuses the grifo; no new
   Phyriad primitive — verified).
2. **Nav graph:** from the 3-D model — nodes = reachable cells; edges = step /
   step-up / jump-gap / drop, each with a **cost** (flat = 1, jump = higher,
   drop>3 = high, **lava / big drop / fire = ∞**).
3. **`search::astar`** over the nav graph → a real-time path that **perceives
   depth and avoids hazards** (parkour = jump edges; lava = never traversed).
   "Stuck" now means "A\* found no path" → OBSERVE wider / dig / re-plan, NOT spin.
   The survival reflex remains the top veto (no move into a hazard, ever).

**Tool-selection falls out for free:** the `MINE` edge's prerequisite "hold a tool
of tier ≥ T" becomes a primitive action (`hold_slot` command field) the planner
emits before mining — using `block_table.mine/tier` + the inventory `item_id`.
This ends "mine stone bare-handed → 0 % drop."

---

## §3 — Substrate check (FR-procedure Q6 — done in analysis)

- **No Phyriad spatial/grid/pathfinding primitive exists** → Foundation B is
  Phyriager-local; **A\* comes from `search`**, the 3-D region reuses `ipc`.
- **`search` P3 (incremental re-search) is NOT needed:** the local nav graph is
  small (hundreds of cells); full A\* per tick at ~170 M nodes/s = µs. (A generic
  *spatial-grid* primitive is a **candidate** Phyriad FR only if a 2nd consumer
  appears — e.g. Holonium chunks; deferred per D-12, surfaced if it materialises.)
- **No mandatory Phyriad FR surfaces now.** `search` + `ipc` + `catalog` cover it.

---

## §4 — Phases (parallelism noted — the operator runs fresh Opus)

| Phase | Deliverable | Consumes | Parallel-safe with |
|---|---|---|---|
| **A0** | Extractors: advancements, entity-loot, worldgen-depth, fuel-curated → JSON | — | B0 (disjoint tooling/repo) |
| **A1** | Unified graph builder (all edge types + implicit prereqs) — generalises FR-11's RecipeBook/Planner | `search` | — (brain) |
| **A2** | Deep-decomposition planner (demand resolver over every edge) + advancements as goals | `search` | — (after A1) |
| **B0** | 3-D perception contract (ShmChannels region) + mod fill (LoS-culled, lit, ranged) | `ipc` | A0 (mod-side, F:/phyriager) |
| **B1** | Nav-graph builder (3-D model → cells+costs) + `search::astar` nav + reflex veto | `search` | — (brain; after B0 deploy) |
| **B2** | `hold_slot` tool-selection (the MINE prereq) | — | folds into A2/B1 |

**Parallel now:** A0 (extractors — I/the supervisor own these) + B0 (3-D contract
+ mod) are disjoint (tooling + F:/phyriager) → 2 fronts. The brain consumers
(A1/A2, B1/B2) funnel through `VoyagerPlannerLogic`/`phyriager_brain` → sequenced.

---

## §5 — Validation gates (per phase) + honesty

- A0: each extractor re-runnable, sample-validated (e.g. iron_armor advancement →
  its criteria; zombie → its loot; iron_ore → its depth range; coal → fuel value).
- A2: the iron-armor goal decomposes to the full ordered chain incl. furnace +
  fuel + pickaxe-tier + mine-stone-for-cobble; an unreachable goal → honest NoPlan.
- B0: a probe dumps the 3-D model → a human confirms it matches the visible scene
  (and that occluded/dark blocks are ABSENT — the honesty proof).
- B1: A\* routes around a lava pit / off a cliff in a test world; "stuck" re-plans,
  never spins into a hazard.
- Every gate honest per AGENT_PROTOCOL §7; numbers measured, not estimated.

---

## §6 — What this is NOT (non-goals)

- Not the game's internal mob pathfinder (that knows the full grid — dishonest).
- Not omniscient resource maps (depth *distribution* yes; the *vein* no).
- Not a rewrite of `search` (it consumes the pillar) or of FR-11 (it generalises
  RecipeBook/Planner to all edges).
- Not weight-training — this is the SUBSTRATE auto-expanding to meet the agent's
  goals (the north star), all from public, extracted game knowledge.
