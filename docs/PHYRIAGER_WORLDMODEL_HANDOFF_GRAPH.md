# HANDOFF — WORLDMODEL Foundation A (brain side): the unified game-knowledge graph

**You are a clean-context Opus.** You implement the **C++ brain side** of Phyriager's
unified, deep, decomposing game-knowledge graph: ANY goal (an item, up to a full MC
advancement) resolves to an ordered list of **primitive actions**, with the **implicit
mechanics a player knows but the JSON omits** (smelting needs FUEL + a FURNACE; mining
needs the right TOOL TIER + a LOCATION) as first-class graph edges. You **generalise**
the FR-11 crafting planner — you do not rewrite the `search` pillar or the SHM contract.

## Read first (self-contained context)
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` — §1 (the typed
  node/edge table + the implicit-prereq idea), §0 honesty reframe (public rules = honest;
  a specific unseen vein = NOT → emit a `Locate` strategy, never a fake coordinate).
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_IMPLEMENTATION_STRATEGIES.md` — §A.1
  (`PNode`/`PEdge` schema), §A.3 (builder + the count-aware deep demand resolver sketch).
- **The generalization base (READ — you extend these):** `src/ItemTable.{hpp,cpp}`,
  `src/RecipeBook.{hpp,cpp}`, `src/RecipePlanner.{hpp,cpp}` (FR-11: PIMPL, an AND-OR graph
  over `search::plan_backward` + a recursive demand resolver that counts Σ inv by `item_id`).
  Your WorldGraph is this, widened from CRAFT-only to every edge type.
- **The `search` pillar you consume:** `framework/search/include/phyriad/search/` —
  `Graph.hpp` (CSR: add_node/add_edge/finalize/neighbors), `SearchArena.hpp` (caller work
  memory), `Plan.hpp` (`plan_backward`, AND-OR). Built cold; planned on a per-call arena.

## Data (all already extracted, version-exact, honest — `apps/voyager_agent/data/`)
`item_table_26.1.2.json` (index↔name) · `block_table_26.1.2.json` (mine tool + tier +
drops) · `recipes_26.1.2.json` (tag-resolved) · `block_drops_26.1.2.json` ·
**`entity_drops_26.1.2.json`** (mob→drops, count, `cond` flag = situational) ·
**`advancements_26.1.2.json`** (1617: `{parent, icon, criteria:{trigger, ids[]}, requirements}`)
· **`resource_depth_26.1.2.json`** (ore→`[{dist,y_min,y_max,peak?}]` depth distribution).
- **`fuels_26.1.2.json` is produced by the MOD Opus** (a runtime `FuelValues` dump) — it may
  not exist yet. Write the loader against its schema (`{"fuels":{"<item>":<ticks>}}`) and
  **unit-test with an inline fixture**, not the file; the real file lands when the mod runs.

## Deliverables

### A1 — the WorldGraph builder (cold, zero-alloc per D-2)
- A `WorldGraph` (PIMPL, mirroring `RecipeBook`) that loads the tables and builds one
  `search::Graph<PNode, PEdge, MaxN, MaxE>`: typed nodes (item/block/mob/advancement +
  `AndStep` per recipe/smelt/mine/mobdrop); typed edges carrying `count` + the implicit
  prereq (`prereq_id`/`prereq_kind`): SMELT step → `Needs` a fuel member-group + a furnace
  prereq; MINE step → a tool-tier prereq + a location strategy; CRAFT 3×3 → a table prereq.
  Resolve item tags to Or-groups (FR-11 already does `#planks`). Size `MaxN/MaxE` fixed (D-4)
  from the table sizes (measure; ~a few k nodes).

### A2 — the deep, count-aware demand resolver + advancement goals
- `plan(Goal)` where `Goal` is an **item** OR an **advancement** → `search::plan_backward`
  (reachability + the digest chain) + a recursive resolver over EVERY edge that counts
  Σ inv by `item_id` (the FR-11 bug-2 fix, generalised), recursing into the SHORT slot first
  and adding each unmet implicit prereq as a sub-goal. Output = an ordered list of primitives:
  `Gather(block)` · `Mine(block, toolTier)` · `Smelt(input, fuel)` · `Craft(item)` ·
  `Hunt(mob)` · `Locate(strategy: dig-to-y<X from resource_depth / find-biome)`. **Never emit
  a step whose counted prereqs aren't met** (the honest fix). Unreachable goal → **NoPlan**
  (honest, not a guess). An advancement decomposes via its `criteria.ids` → items → the graph.
- **Worked target (the validation case):** `goal = advancement story/obtain_armor` (or item
  `iron_chestplate`) must decompose to the full ordered chain incl. **craft furnace (8 cobble
  → mine stone with a pickaxe of tier ≥ wooden) + obtain fuel (coal OR charcoal OR #planks) +
  smelt raw_iron → iron_ingot + craft the armor**, with counts, never firing a step short.

### Wire-in
- Extend `phyriager_brain.cpp` so the planner is the WorldGraph (any goal decomposes), not
  the CRAFT-only FR-11 path. Keep FR-11's crafting behaviour working (it's a subset now).

## Constraints
- **Efficiency mandate (CLAUDE.md, non-negotiable):** graph built cold; the resolver runs on
  a caller `search::SearchArena` — **zero alloc on the plan hot path** (D-2). Measure, don't assume.
- Every in-repo (G:/phyriad) code file ends with the §9 line `// Made with my soul - Swately <3`.
- **Update `INVENTORY.md`** for every added/renamed code file (regen:
  `python scripts/generate_inventory.py --refresh`) — CI `check-inventory` blocks drift.
- Honest: public extracted data only (no privileged world state).

## Done bar
`ctest` green (existing 15/15 + your new graph tests); the obtain_armor goal decomposes to
the full chain above; an unreachable goal returns NoPlan; FR-11 crafting still works; the
zero-alloc plan path is verified (not assumed). Report what you verified vs. only built.
