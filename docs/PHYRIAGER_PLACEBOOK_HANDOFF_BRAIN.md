# HANDOFF — Foundation C / Front C2: populate + recall (brain wiring)

**You are a clean-context Opus.** You give Phyriager its **senses and recall** for the landmark memory:
each tick you write the places it honestly perceives into the store, and in the plan you recall a known
place instead of searching blind. You **consume** the `LandmarkMemory` engine (Front C1) — you do not
build it. The headline behaviour: the agent sees an ore it can't mine yet, remembers it, and **returns to
it once it has the right pickaxe**.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_PLACEBOOK_MASTER_PLAN.md` — §1 the criterion (esp. the **DeferredOre**
  killer case), §2 lifecycle, §0 honesty (only perceived coords; correct on revisit).
- `apps/voyager_agent/docs/PHYRIAGER_PLACEBOOK_IMPLEMENTATION_STRATEGIES.md` — **§1 the PINNED API you
  call (verbatim)**, §4 populate triggers, §5 recall-in-the-plan, §6 C2 tests.
- **The engine you consume:** `include/voyager/LandmarkMemory.hpp` (Front C1 ships it = IMPL §1). If C1
  hasn't landed yet, code against the pinned §1 signatures and coordinate the compile at the seam (the
  supervisor reconciles, as with WORLDMODEL). Do NOT re-declare the API.
- **What you wire into:** `src/phyriager_brain.cpp` — the perceive→plan→command loop (it already holds a
  `WorldGraph world_graph`, `ItemTable item_tbl`, `block_table` via `block_props`, the live
  `ctx.perception`, the `localmap.v1` reader, and the **existing nav memory** `ctx.has_seen_resource` /
  `ctx.seen_resource_x/z`). Foundation B's `localmap.v1` is **live** (origin + cells, LoS-honest).

## Deliverables (all brain-side, additive)
1. **Own a `LandmarkMemory` in the brain** (alongside `world_graph`); `load("…/data/landmarks.json")` at
   startup, `save(...)` every ~N ticks + on shutdown (survives restart/MC-restart/death — the point).
2. **Populate each tick from honest perception** (IMPL §4):
   - **DeferredOre (proactive):** scan the live `localmap` known cells (`cat==block::ORE`) + the FOV fan's
     fine `block_id`s. For each ore block, `block_table.block_props(id)` → its mine tier; if `tier >
     agent_best_pickaxe_tier` → `upsert(DeferredOre, ref=id, need_tier=tier, world-coord)`. World coord =
     `localmap origin + (lx,ly,lz)`. Best pickaxe tier: scan the hotbar (the hold_slot drive already finds
     pickaxes) → wooden/stone→1, iron→2, diamond/netherite→3.
   - **Station/Chest/Bed:** fine `block_id ∈ {crafting_table, furnace, anvil, chest, *_bed}` perceived (or
     placed by the agent) → `upsert(…)`. Bed → `lmflag::PINNED`.
   - **Hazard:** `localmap cat==block::LAVA` → `upsert(Hazard, coord)`.
   - **Correct on revisit:** within ~3 blocks of a landmark whose perceived cell no longer matches →
     `mark_consumed`. (Honesty maintenance.)
3. **Recall in the plan** (IMPL §5) — **before** a blind Locate/explore leg:
   - WorldGraph wants `Mine(ore)` and the agent now has the tier → `nearest(DeferredOre, agent, range,
     ref=ore, have_tier)`; on a hit, set the nav goal to it (feed `ctx.seen_resource_x/z` +
     `has_seen_resource = true` — so it works **before B1**; B1 later A\*-paths to it).
   - Wants a crafting table → `nearest(Station, …, ref=crafting_table)` → go there, don't re-craft.
   - Night / low HP → `nearest(Bed, …)` → head to the bed.

## Constraints
- **Efficiency (CLAUDE.md):** the per-tick populate+query path is **zero-alloc** (D-2) — `upsert`/`nearest`
  are the engine's fixed scans; don't allocate in the loop. Measure it (operator-new count == 0).
- **Honesty (operator-vetoed):** every `upsert` coord must come from a **perceived** cell (localmap known
  / FOV fine id) — never a worldgen or inferred coordinate. Revisiting corrects; nothing is fabricated.
- Additive: keep FR-11/WorldGraph behaviour intact; recall only *redirects* the existing nav goal.
- §9 footer on any new in-repo file; **update `INVENTORY.md`**; `ctest` green.

## Done bar
`ctest` green incl. the C2 case (synthetic `iron_ore` + wooden pickaxe → `DeferredOre` recorded; + stone
pickaxe → recall returns it as the nav goal; placed table → `Station`; mined-out ore revisit → `CONSUMED`).
Live (operator): the agent passes an iron vein it can't mine, later crafts a stone pickaxe, and **walks
back to the remembered vein** instead of re-searching. Report verified-live vs. only-built.
