# HANDOFF — Foundation A quality: species-selection + needs_table grid-width

**You are a clean-context Opus.** You fix two real correctness bugs in Phyriager's game-knowledge
planner (Foundation A), brain-side only. You work ONLY in the graph/planner files + the recipe
extractor — do **NOT** edit `phyriager_brain.cpp`, `LocalNav.*`, `Recovery.*`, or the mod (those are
other fronts / the supervisor).

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` (Foundation A) +
  `..._IMPLEMENTATION_STRATEGIES.md` §A.3 (the demand resolver).
- The code you fix: `src/RecipePlanner.cpp` (the count-aware demand resolver), `src/WorldGraph.cpp`
  (the unified graph + resolver), `src/RecipeBook.cpp`, `tools/extract_recipes.py`. Tests:
  `tests/voyager_worldmodel_test.cpp`, `tests/voyager_planner_test.cpp`.

## Bug 1 — species-selection (the resolver picks a wrong species)
Observed live: the agent sought `birch_log` to make a crafting_table while holding `oak_log ×14`. When
the resolver expands an Or-group (a tag like `#planks`/`#logs`, or "any log family"), it picks
arbitrarily instead of the BEST species. **Fix the choice order:**
1. a species the agent ALREADY HOLDS (count its inventory by fine `item_id` — the resolver already does
   Σ-by-item_id), then
2. a species already reachable cheaper (fewer steps), then
3. a canonical default (oak) for determinism.
This must apply wherever the resolver/graph resolves a tag/family to a concrete item (planks, logs,
sticks, stone-tool-materials, etc.). Keep it honest + deterministic (no randomness).

## Bug 2 — needs_table by grid WIDTH, not item count
The `needs_table` heuristic (`Σ slot.count > 4 → needs a 3×3 table`) misses 3-wide recipes with ≤4
items (e.g. `iron_boots` = 4 ingots in a 3-wide pattern → says "no table" but needs one). **Fix:**
- `tools/extract_recipes.py`: for `crafting_shaped`, also emit the **grid `width` and `height`** (from the
  `pattern` rows: width = longest row length, height = row count). Re-run it → `data/recipes_26.1.2.json`
  carries width/height per shaped recipe. (Shapeless: no grid → keep the count rule, ceiling 4 for 2×2.)
- `RecipePlanner`/`RecipeBook`: `needs_table = shaped ? (width > 2 || height > 2) : (total_items > 4)`.
  A recipe that fits in 2×2 (width≤2 ∧ height≤2 ∧ shapeless≤4) does NOT need a table.

## Constraints
- **Efficiency (CLAUDE.md):** the resolver/plan stays zero-alloc on the hot path (D-2 — it runs on a
  `search::SearchArena`); the extractor is cold (offline). Honest: public game data only.
- §9 footer on any changed/added in-repo file; **update `INVENTORY.md`** if files are added (regen:
  `python scripts/generate_inventory.py --refresh`); `ctest -L voyager` green.

## Done bar
`ctest -L voyager` green incl. updated/new cases: a resolver that, given `oak_log` in inventory, picks
oak (not birch) for the table chain; `iron_boots` (and any 3-wide ≤4-item recipe) correctly reports
`needs_table = true`; a 2×2 recipe (e.g. 4 planks → table) reports `needs_table = false`. Report what
you verified (ran) vs. only built.
