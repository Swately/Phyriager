# PHYRIAGER — INVENTORY / WORKSPACE ORGANIZATION: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_INVENTORY_UTILITY_MASTER_PLAN.md`. Self-contained. Read the master plan first
(esp. §1 formula, §5 seams). Mirrors the existing pure-module pattern (study `MaintenanceGoals.cpp`).

---

## §0 — Dogma preamble
D-2 zero-alloc (pure ranker over fixed arrays — assert operator-new == 0); D-4 fixed-cap (kMaxInv / 9
hotbar / 8 discard); D-7 noexcept; D-8 POD (`ItemUtility`/`InvRanking`); D-12 reuse (perception +
WorldGraph goal-relevance + the hold-slot/place execution — no second world model); D-13 honesty
(perceived inventory + public-knowledge category data only). §9 footers; ctest green; CMake + INVENTORY.

## §0.1 — Files
- NEW (INV-A, brain): `include/voyager/InventoryUtility.hpp` + `src/InventoryUtility.cpp` +
  `tests/voyager_invutil_test.cpp`.
- EDIT (INV-C, mod, no §9): `phyriager_mod/.../Voyager.java` (a `dropStack(p, itemId)` / generic
  `ensureHotbar`), `PhyriagerClient.java` if a client mirror is needed.
- EDIT (INV-B, supervisor): `src/phyriager_brain.cpp` — the load drive (capacity_tight → drop lowest) in
  the homeostat, the proactive hotbar curation, the obtain self-limit gate.
- READ: `WorldGraph.hpp` (goal prereq membership for goal_relevance — see `plan`/`next_goal_item` + the
  internal demand walk), `ItemTable.hpp` (categories / names), `ShmChannels.hpp` (inv[], inv_count,
  free-slot count), `MaintenanceGoals.cpp` (the module pattern).

---

## §1 — INV-A (Sonnet #1, brain): the marginal item-utility ranker
**Objective:** `rank_inventory(p, wg, goal_item) → InvRanking` — utility per held item (marginal), the
desired hotbar top-K, the discard order, and a capacity-tight flag. Pure, zero-alloc.

**Final API:** the §5 master-plan seam — `ItemUtility`, `InvRanking`, `rank_inventory`, `item_sufficiency`.

**Strategy (`InventoryUtility.cpp`):**
- **role(item)** — a small category→weight table (use `ItemTable` category / name suffix): pickaxe/axe/
  sword/_helmet.../food → HIGH (e.g. 8); torch / planks / cobblestone (build) → MED (4); raw ore/ingot →
  MED (3); seeds/leaf_litter/dirt/gravel/diorite/andesite → LOW (1).
- **goal_relevance(item, goal)** — boost (×2) if `item` is in the goal's prerequisite set. Query the
  WorldGraph (it already decomposes the goal; expose a cheap `is_prereq(goal, item)` or reuse the demand
  walk). If unavailable, ×1.
- **sufficiency(item)** — per category: food≈64, build-block≈128, common-ore≈16, tool≈2 (a spare),
  junk≈8, goal-needed≈the goal's required count. (Tunable constants; document them.)
- **marginal(qty, suf)** — `qty <= suf ? 1.0 : clamp(suf / qty, 0.05, 1.0)` (smooth decay; the Nth unit
  past sufficiency is worth ~suf/qty). → `excess = qty > suf`.
- **utility = role × goal_relevance × marginal.**
- **hotbar_want[]** — the top-K *hand-worthy* items (tools/weapon/food/torch/the goal's active block) by
  utility, capped at 9. `hand_worthy` = role ≥ MED && actionable.
- **discard[]** — items with `excess && low utility`, sorted ASCENDING utility (drop-order), capped 8.
- **capacity_tight** — free slots ≤ a small threshold (e.g. 3).

**Tests (`voyager_invutil_test.cpp`):** (a) copper×4 utility > copper×64 (marginal decay); (b) a
goal-relevant raw (raw_iron when goal=iron_pickaxe) outranks an equal pile of junk; (c) discard list is
lowest-utility-excess first and EXCLUDES tools/food/goal items; (d) hotbar_want holds the pickaxe + food
+ torch; (e) capacity_tight flips at the threshold; (f) zero-alloc.

## §2 — INV-C (Sonnet #2, mod Java): execute organization
**Objective:** keep the desired hotbar at hand + drop the discard items, server-side.
- `ensureHotbar(p, wantIds[], n)` — generalises `ensureHeldSlot`/`ensurePickaxeInHand`: move the wanted
  item_ids into hotbar slots 0..8 (swap from main inventory), preserving order; idempotent.
- `dropStack(p, itemId)` — drop ONE stack of itemId (server `inv.removeItem` + spawn the entity, or the
  vanilla drop) — used for the load-management discard. De-dupe per brain seq (like the place primitive)
  so one brain "drop" command drops one stack.
- Wire to NEW command signals from the brain (reuse a hold_slot hi-bit OR a small lateral field): a
  "curate hotbar" pulse and a "drop item X" pulse. Keep it minimal; no behaviour when inactive.
- Verify: `gradlew build` + live (the pickaxe stays in hand; junk drops when full).

## §3 — INV-B (supervisor, brain): wire the ranking
- **Load drive (homeostat):** when `ranking.capacity_tight`, add a drive (urgency ≈ between SHELTER and
  HUNGER) → drop `ranking.discard[0]` (the lowest-utility excess) via the mod's dropStack. No chest needed.
- **Proactive hotbar:** each tick (or on change), request the mod curate `ranking.hotbar_want`.
- **Obtain self-limit:** in the obtain Mine-in-sight + the maintenance stock selection, SKIP acquiring an
  item whose `excess` is true (satiated) — the agent walks past satiated commons instead of hoarding.
- Reuse the existing arbiter ordering; this sits with the other drives.

## §4 — Acceptance (Q7, honest, live)
Pickaxe/food/torch stay in the hotbar; mining a common past sufficiency, the agent stops grabbing it and,
when slots run low, drops the lowest-utility junk (never a tool/food/needed-ore) → keeps working without
a chest. Unit: §1 tests green; zero-alloc.

## §5 — Parallelism
INV-A (brain ranker) and INV-C (mod) are INDEPENDENT (different files/languages) → parallel against the
§5 master-plan seams. INV-B (the load drive + hotbar curation + obtain self-limit) is the supervisor
reconcile after both.
