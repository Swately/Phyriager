# HANDOFF — WAVE 1b: the batched perception bump (substrate for all loops)

**You are a clean-context Opus.** You implement the ONE coordinated contract bump that the loops
(MP-1..MP-5) need to *perceive* their targets honestly. This is an ABI break — batch ALL of it into
a single version bump (do NOT let each loop break the ABI separately). The supervisor does the
coordinated v3 relaunch.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_LOOPS_MASTER_PLAN.md` §0 honesty, **§1d the PINNED field spec**,
  §5 efficiency.
- `include/voyager/ShmChannels.hpp` — `RawPerception` / `RawVitals` / `Ent` / `VisRay`,
  `kChannelVersion` (now **2** after smelt), the `static_assert`s. The smelt handoff is the pattern
  for an additive bump.
- The mod's perception-fill path: `phyriager_mod/src/main/java/swately/dev/phyriager/Voyager.java`
  (how it fills entities/inventory/vision today). **NOTE: edit `phyriager_mod` — the repo copy — NOT
  `F:/phyriager`** (the retired folder).

## Deliverable — additive fields (implement exactly; one bump, `kChannelVersion` → 3)
All ADDITIVE (append; keep existing offsets), honest (only what a player perceives):
1. **`RawPerception.gear[kGearSlots]`** — the agent's own held tool + worn armour, each
   `{ std::uint16_t item_id; std::uint8_t durability_pct; std::uint8_t slot_kind; }` (slot_kind =
   mainhand/helmet/chest/legs/boots). It's the agent's own HUD → no discern gate. (MP-2)
2. **`Ent.flags`** bit1 = `baby`, bit2 = `breedable` (in-love / feedable now). `cat` already gives
   PASSIVE. (MP-1b)
3. **`RawPerception.interactables[kMaxInteract]`** — nearest perceived interaction targets within
   reach + LoS, each `{ std::uint8_t kind; float dx,dy,dz; std::uint8_t state; }` where kind =
   TillableSoil / Crop / Chest / Furnace / Table / Anvil / EnchantTable / Bed, and `state` carries
   crop maturity (0..7) / furnace-cooking / chest-open. (MP-1b, MP-3, MP-5)
4. **opened-container contents** — only while a chest/barrel is OPEN: a small
   `RawPerception.container[kMaxContainer] { item_id, count }` + an `is_container_open` flag. Honest:
   empty/zeroed unless the agent has a container open. (MP-3)
Update every `static_assert(sizeof(...))`, add a changelog comment, and decode all fields in the mod.

## Constraints
- **Honesty (§0):** gear = own HUD; interactables = SEEN within reach; container contents ONLY while
  open. No world scan, no through-wall container reads.
- **Efficiency (§5):** additive POD, no per-snapshot heap; the mod fills with fixed-cap scans of the
  nearby area it already iterates; reuse existing dumps.
- §9 footer on touched in-repo C++; `INVENTORY.md` in sync; the C++ side compiles + `static_assert`s
  pass; the `phyriager_mod` jar builds.

## Validation gates
1. Build: contract compiles, all `static_assert`s pass at the new sizes; `phyriager_mod` gradlew OK.
2. A probe/test reads the new fields as zero/default when nothing is present (back-compat shape).
3. **Live (supervisor):** the fields populate honestly (gear durability matches the HUD; a ripe
   wheat shows in interactables with maturity 7; an open chest shows its contents). Report
   verified-built; the supervisor does the v3 relaunch + live check.

## Do NOT
Touch the loop modules or the brain decision logic — you only grow the perception contract + the mod
fill. Report the final `sizeof(RawPerception)` + `kChannelVersion`.
