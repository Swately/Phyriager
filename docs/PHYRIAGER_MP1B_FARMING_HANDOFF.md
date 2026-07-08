# HANDOFF — MP-1b: Food via AGRICULTURE & HUSBANDRY (the sustainable route)

**You are a clean-context Opus.** You give Phyriager renewable food that does not deplete the world:
grow crops and breed animals. One self-contained pure decision module per MP-0; the supervisor wires
the `Interact` primitive (till/plant/harvest/breed) + registers the goals. **Depends on the W1b
perception bump** (crop maturity + animal breed state) — author against the pinned fields; note in
your report that full live behaviour needs W1b landed.

## Read first
- `PHYRIAGER_LOOPS_MASTER_PLAN.md` — §1a goals, §1b the `aim_and_use` INTERACT verb, §1c `Interact`
  primitive, §1d the perception fields you READ (`interactables[]` with crop maturity; `Ent` baby/
  breedable flags), §2 pattern, §0 honesty.
- `Shelter.cpp` / `HuntCook.cpp` (sibling style). `ShmChannels.hpp` — `interactables[]`, `Ent.flags`,
  `inv[]` (hoe + seeds + crops by fine item_id).

## Deliverable — `include/voyager/Farming.hpp` + `src/Farming.cpp` + test
```cpp
enum class FarmAct : std::uint8_t { None, Till, Plant, Harvest, Breed };
struct FarmDecision {
    FarmAct      act = FarmAct::None;
    float        urgency = 0.0f;
    float        tx=0, ty=0, tz=0;        // the soil / crop / animal to Interact with
    std::uint8_t hold_slot = 0xFF;        // hoe (Till) / seed (Plant) / breeding food (Breed)
};
struct FarmState { /* which plot/animals we tend (hysteresis) */ };
FarmDecision farm_decide(const shm::RawPerception& p, FarmState& st) noexcept;
// EXPORT: static const MaintenanceGoal kFarmGoals[] (sustainable crop + breeding-pair upkeep)
```
Behaviour, priority high→low: **Harvest** a ripe crop (interactables Crop, maturity == 7) → collect +
it frees the soil; **Plant** a seed on empty tilled soil (hold seed, aim_and_use); **Till** grass/dirt
near water with a hoe to make new soil; **Breed** two adult breedable animals (hold their food, feed
both → baby → future meat + leather for MP-2 armour). Else `None`. Skip if lacking the tool/seed.

## Constraints
- **Honesty (§0):** act only on PERCEIVED soil/crops/animals (W1b interactables/flags); real
  till/plant/harvest/feed at real targets; no instant growth, no conjured crops.
- §2: NEW files only; don't edit brain/contract/siblings. Propose urgencies + the crop/herd targets
  in your report. Zero-alloc test, noexcept, §9, INVENTORY, `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_farming` green: (a) ripe wheat in interactables → `Harvest`; (b) empty
tilled soil + wheat_seeds in hotbar → `Plant`; (c) grass near water + hoe → `Till`; (d) two adult
cows + wheat → `Breed`; (e) a baby present → not bred again; (f) no tool/seed → `None`; zero-alloc.
Report verified-built + the W1b dependency.
