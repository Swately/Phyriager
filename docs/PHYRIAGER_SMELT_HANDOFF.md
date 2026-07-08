# HANDOFF — SMELT seam (furnace: raw ore → ingots; the one planned ABI break)

**You are a clean-context Opus.** You give Phyriager the ability to **SMELT** — the gateway to
iron tools + armour (survival on HARD needs armour). This is a VERTICAL slice: grow the SHM
command contract, implement the mod's honest furnace interaction, emit the smelt from the brain,
and turn on the WorldGraph's already-modelled SMELT edge. This is the **one planned ABI break** —
the supervisor does the coordinated mod+brain relaunch; you implement against the pinned layout.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` §0 (honesty) + the SMELT note in
  `phyriager_brain.cpp` ("WorldGraph built — informational; drives once the SMELT/hold_slot seams
  land"). `src/WorldGraph.cpp` already models SMELT (find the SMELT node/edge).
- `include/voyager/ShmChannels.hpp` — `RawCommand` (the layout below), `namespace recipe`,
  `kChannelVersion`, the `static_assert(sizeof(RawCommand) == …)`.
- The mod's CRAFT path (the PATTERN to mirror for SMELT): `phyriager_mod/src/main/java/swately/dev/
  phyriager/Voyager.java` — the `craft_item` decode @100 + `tryCraft` (uses the game's RecipeManager).
- The brain's CRAFT emit (the PATTERN): `src/phyriager_brain.cpp` the `plan_kind == PlanKind::Craft`
  block (`command.craft_item = plan_craft_item_id`).

## 1) Contract change (PINNED — implement exactly; this is the ABI break)
In `RawCommand`, AFTER `map_range` (offset 103):
```cpp
    std::uint16_t smelt_item;   // @104: SMELT-by-RESULT (mirror of craft_item) — item-table id of the
                                // ingot/result to smelt. The mod finds a furnace recipe producing it,
                                // ensures a furnace + fuel + input, runs a REAL furnace cook. 0 = none.
```
- `sizeof(RawCommand)` grows **104 → 112** (uint16 @104 → 106, then alignas(8) tail pad). Update the
  `static_assert`.
- Bump `kChannelVersion` **1 → 2** (the command ABI changed; mod + brain must agree — the supervisor
  rebuilds + relaunches both together). Note it in the file's change log comment.
- The mod must decode `smelt_item` at offset 104 (mirror the `craft_item`@100 decode).

## 2) Mod — honest furnace smelt (Voyager.java + the bridge if needed)
When `smelt_item != 0` and not already smelting: drive a REAL furnace (parity, not a handicap — a
player waits for the cook; **no instant/free smelt**):
1. Find the smelting recipe producing `smelt_item` (RecipeType.SMELTING) and its input item; verify
   the input is in inventory. If not → no-op (the brain re-plans / mines the ore first).
2. Ensure a furnace: if one is placed within reach use it; else place one from inventory (the agent
   has a `furnace` — it crafted it) on a valid spot in front.
3. Insert the input + the cheapest available **fuel** (reuse the runtime FuelValues dump the mod
   already writes — `fuels_<ver>.json`; coal/charcoal/planks/logs). Let the furnace tick and COOK
   (real cook time ~200 ticks/item). Collect the output back into inventory when done.
4. Be a thin data tap: the brain decides WHAT to smelt; the mod runs the furnace lifecycle + reports
   the result via the normal inventory in `perception` (the brain sees the ingot appear → progress).

Keep the agent stationary/near the furnace while it cooks (the brain holds position; coordinate via
a simple "smelting in progress" so the brain doesn't fight it — expose it through perception if you
need a flag, additively).

## 3) Brain — emit + enable the WorldGraph SMELT drive
- Mirror the CRAFT block: when the data-driven plan is a SMELT step (the result is producible only by
  smelting and the input is in inventory) → `ctx.command.smelt_item = <result id>` (and 0 it
  otherwise). Add a `PlanKind::Smelt` (or reuse the WorldGraph SMELT verdict) so the planner returns
  it; mirror how `plan_craft_item_id` flows.
- Turn the WorldGraph SMELT edge from informational → driving (it is already modelled). iron_ingot =
  smelt(raw_iron) + fuel; the chain raw_iron → iron_ingot → iron_pickaxe/iron_sword/armour becomes
  reachable.

## Constraints
- **Honesty (operator-vetoed):** a REAL furnace + real fuel + real cook time. No instant smelt, no
  conjured ingots. The agent perceives the result via its own inventory (the HUD), like a player.
- **Efficiency (CLAUDE.md):** brain side zero-alloc / fixed-cap / noexcept on the hot path; the mod
  side reuses the existing fuel dump (don't re-read the jar per tick).
- **§9 footer** on every touched in-repo C++ file; `INVENTORY.md` in sync for any added file;
  `ctest -L voyager` green (add a planner/worldgraph test that a SMELT plan is produced for
  iron_ingot when raw_iron + fuel are held).

## Validation gates
1. Build: the C++ contract + brain compile (`cmake --build build-voyager`); `static_assert` passes at
   112; the mod jar builds (`phyriager_mod` gradlew).
2. Unit: a WorldGraph/planner test — goal iron_pickaxe with raw_iron + coal + furnace held → the plan
   step is SMELT(iron_ingot), and `command.smelt_item` is set.
3. **Live (supervisor only):** with raw_iron + fuel + a furnace, the agent smelts → an iron_ingot
   appears in inventory → it crafts an iron tool. Report verified-built vs the live pass (yours is
   built; the supervisor relaunches v2 mod+brain together and runs the live smelt).

## Do NOT
Touch the survival modules (SurvivalVitals/Combat), ExploreDrive, or the localmap contract. Keep the
change to: ShmChannels (smelt_item + version), the mod smelt path, the brain smelt emit + WorldGraph
SMELT drive, and the one new test. Report the exact final `sizeof(RawCommand)` + version you shipped.
