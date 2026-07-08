# HANDOFF — port the SMELT furnace FSM into phyriager_mod (the repo copy)

**You are a clean-context Opus.** The smelt furnace FSM lives only in the RETIRED `F:/phyriager`
copy; the in-repo `phyriager_mod` got the v3 perception bump + the `cmdBuf` resize but NOT the
furnace logic, so the repo cannot smelt. **Port the smelt pieces surgically** from
`F:/phyriager/.../Voyager.java` into `phyriager_mod/.../Voyager.java` — do NOT overwrite the whole
file (it has the W1b perception fill the F: copy lacks). phyriager_mod is free (no other session
touches it now). This is honest (real furnace + fuel + cook) and an in-repo change only.

## Source (READ from F:/phyriager — do not modify F:/)
`F:/phyriager/src/main/java/swately/dev/phyriager/Voyager.java`:
- **Enum + state**: `enum SmeltStage`, `smeltStage`, `furnacePos`, `smeltTimer`, `SMELT_TIMEOUT`,
  `lastSmeltSeq` (~lines 219–230).
- **Decode + gate** in `applyCommand`: the `smelt_item u16 @104` read + the gate that calls
  `trySmeltByResult` once per seq when both smelt & craft stages are IDLE (~lines 581–589). Mirror
  exactly how the EXISTING `craft_item @100` gate is written in phyriager_mod.
- **Tick hook**: `stepSmeltFsm(p);` in `onServerTick` (~line 427).
- **stop() reset**: `smeltStage = IDLE; furnacePos = null; lastSmeltSeq = -1L;` (~lines 399–400).
- **Methods**: `trySmeltByResult`, `recipeProduces`, `stepSmeltFsm`, `findFurnaceNear`,
  `placeFurnaceNear` (~lines 1171–1360). `placeFurnaceNear` mirrors the existing `placeTableNear`;
  `findFurnaceNear` mirrors `findTableNear` — both already exist in phyriager_mod, reuse their style.
- **Imports**: `AbstractFurnaceBlockEntity`, `SingleRecipeInput`, `Recipe`, `RecipeType`,
  `FuelValues`, `SlotDisplayContext`, `Blocks.FURNACE`, `Items.FURNACE` (add only the ones
  phyriager_mod doesn't already have).

## Target (EDIT phyriager_mod — in-repo)
`phyriager_mod/src/main/java/swately/dev/phyriager/Voyager.java` — already has `cmdBuf=112` (W1b) +
the v3 perception fill. Insert the smelt enum/state, the @104 decode+gate (next to the craft gate),
the `stepSmeltFsm(p)` tick call, the stop() reset, and the methods. Keep the W1b perception code
intact. `bridge/VoyagerBridge.java` javadoc may note `smelt_item@104` (no signature change). Do NOT
touch `native/src/phyriager_grifo.cpp` (it uses `sizeof(RawCommand)` → already 112).

## Constraints
- **Honesty (master-plan §0):** real furnace, real fuel (`Level.fuelValues().burnDuration`), real
  cook (~200 t/item via the block-entity's own server tick) — NO instant smelt, NO conjured ingots;
  input+fuel really consumed; the agent is pinned at the furnace while it burns.
- In-repo change only (no F:/ edits → no SESSION_LOG entry needed). The mod has NO §9 footers (its
  separate-repo convention) — match the file.
- Build gate: `cd phyriager_mod && ./gradlew build` → BUILD SUCCESSFUL, jar produced. (The native
  dll relink + the live cook test are the SUPERVISOR's, at the coordinated v3 relaunch.)

## Validation
`./gradlew build` succeeds; a grep confirms `trySmeltByResult`/`stepSmeltFsm` now exist in
phyriager_mod. Report verified-built (the live smelt is the supervisor's v3 relaunch).
