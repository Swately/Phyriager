# HANDOFF — SURVIVAL · VITALS (hunger / low-health / fire-lava)

**You are a clean-context Opus.** You implement Phyriager's **vital-maintenance** survival layer
so it can play on HARD without starving or burning to death: eat when hungry, disengage when
health is critical, escape fire/lava. You deliver ONE self-contained, unit-tested module — a pure
decision function. The supervisor wires it into the brain's arbiter.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_SURVIVAL_MASTER_PLAN.md` — **§0 honesty, §1 substrate (do
  not re-add), §3 the PINNED seam you must deliver, §4 urgencies, §5 constraints.**
- `include/voyager/ShmChannels.hpp` — `RawPerception` (`health`, `food`, `inv[kMaxInv]` with fine
  `item_id`; **`inv[0..8]` are the hotbar, slot-indexed**, empties = id 0), `RawVitals`
  (`on_fire`, `air`, `vitals`), `VisRay vision[]` (`cat` per ray — to spot lava ahead),
  `caps::FOOD`. `block::*` categories (find the LAVA category).
- `include/voyager/AgentBlackboard.hpp` — `Threat` (use `LowHealth`, `Lava`), `arb` urgencies.
- `src/ReflexHolon.cpp` — the EXISTING drowning reflex: copy its STYLE (detect → urgency), and
  note **drowning stays there — do NOT duplicate it.**

## Deliverable — `include/voyager/SurvivalVitals.hpp` + `src/SurvivalVitals.cpp`
Implement exactly the seam pinned in master-plan §3:
```cpp
struct VitalsState {                 // your hysteresis lives here (no globals)
    bool   eating = false;           // latched until food is topped up (don't thrash)
    const std::uint16_t* food_ids = nullptr;  // edible item-id set (supervisor populates from a
    std::uint16_t        n_food   = 0;        // data dump; for your TEST, seed a few known ids)
};
VitalsDecision survival_vitals_decide(const shm::RawPerception& p, VitalsState& st) noexcept;
```
Behaviours (priority high→low; return the single highest-urgency act this tick):
1. **Fire / lava** — `vitals.on_fire != 0`, OR a `vision[]` ray hits the LAVA category within
   ~3 blocks ahead → `FleeTo` AWAY from it (toward water if a water ray/entity is seen, else
   opposite the hazard bearing), `urgency = URG_FIRE`, `threat = Lava`.
2. **Low health** — `health <= kLowHealth` (≈6): if `food < 18` and an edible item is in the
   hotbar, prefer `Eat` (full hunger enables regen — the real fix); else `FleeTo` a safe spot
   (away from any seen `ent::HOSTILE`/`CREEPER`, toward open/lit), `urgency = URG_LOW_HEALTH`,
   `threat = LowHealth`.
3. **Hunger** — scan `inv[0..8]` for an edible item (`st.food_ids` membership). If `food <=
   kEatBelow` (≈17) and one exists → `Eat`, `food_slot` = that hotbar slot, `urgency =
   URG_HUNGER` (or `URG_HUNGER_CRIT` if `food <= kStarving` ≈3). **Hysteresis:** once `eating`,
   keep returning `Eat` until `food >= kEatUntil` (≈19), then clear `eating`. If hungry but NO
   food in hotbar → `SeekFood` (the planner will route to hunt/harvest), low urgency.
4. Otherwise `None` (urgency 0).

## Constraints
- **Honesty (master-plan §0):** read only `p` (own HUD + seen/heard). No world scan.
- **Efficiency:** `noexcept`, **zero heap** (D-2 — assert operator-new == 0 in the test), fixed
  loops over `kMaxInv`/`kVisRays` (D-4), POD structs (D-8). No per-tick allocation.
- **Do NOT** edit `AgentBlackboard.hpp`, `phyriager_brain.cpp`, `ReflexHolon.*`, or `arb::`
  (propose `URG_*` values in your report; the supervisor adds them). New files only.
- §9 footer on both files; add them to `INVENTORY.md`; register the new test in CMake under the
  `voyager` label.

## Validation gates (build + unit test — you cannot run MC)
`ctest -L voyager -R voyager_vitals` green, with fixtures: (a) `food=10` + cooked_mutton in slot
2 → `Eat`, `food_slot==2`, `URG_HUNGER`; (b) `food=1` → `URG_HUNGER_CRIT`; (c) `health=4`,
`food=8`, food in hotbar → `Eat` (regen); (d) `health=4`, no food → `FleeTo`, `LowHealth`;
(e) `on_fire=1` → `FleeTo`, `URG_FIRE`; (f) `food=20`, `health=20`, none → `None`; (g) hunger
hysteresis does not thrash across a food=16↔18 oscillation. Assert zero-alloc. Report
verified-built (you can't go live; the supervisor does the live pass).
