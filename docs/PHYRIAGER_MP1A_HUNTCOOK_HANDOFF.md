# HANDOFF — MP-1a: Food via HUNT & COOK (the fast food route)

**You are a clean-context Opus.** You give Phyriager the fastest renewable food loop: kill a seen
passive animal for raw meat, then cook it. One self-contained pure decision module per the MP-0
pattern; the supervisor wires the `KillForDrop` primitive + the cook step + registers the goal.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_LOOPS_MASTER_PLAN.md` — **§1a maintenance goal, §1c primitives
  (KillForDrop), §2 the module pattern, §4 the arbiter rank, §0 honesty.**
- The landed survival modules as the EXACT style: `Combat.hpp`/`.cpp` (it already finds the nearest
  SEEN entity + ranges it — copy that honest scan; here you target `ent::PASSIVE`, not HOSTILE).
- `ShmChannels.hpp` — `entities[]` (cat=PASSIVE, dx/dy/dz, flags baby/breedable from W1b), `food`,
  `inv[]`; the **smelt seam** (`RawCommand.smelt_item`) which already COOKS food (cooking = a SMELTING
  recipe; e.g. beef → cooked_beef).

## Deliverable — `include/voyager/HuntCook.hpp` + `src/HuntCook.cpp` + test
```cpp
enum class HuntCookAct : std::uint8_t { None, Hunt, Cook };
struct HuntCookDecision {
    HuntCookAct  act = HuntCookAct::None;
    float        urgency = 0.0f;          // arb-scale (propose; ≈ above Explore, below survival)
    float        tx=0, ty=0, tz=0;        // Hunt: the target animal (close + attack via the primitive)
    std::uint16_t cook_result = 0;        // Cook: the cooked-food item id to smelt (→ RawCommand.smelt_item)
};
struct HuntCookState { /* target-lock hysteresis, like CombatState */ };
HuntCookDecision huntcook_decide(const shm::RawPerception& p, HuntCookState& st) noexcept;
// EXPORT: static const MaintenanceGoal kFoodGoals[] = { {FoodStock, <cooked food>, N, 0, prio} };
```
Behaviour: (1) **Cook** — if raw food (beef/mutton/chicken/porkchop…) is in inventory AND a furnace
is reachable (interactables, W1b) AND fuel exists → `Cook` (set `cook_result` to the cooked variant).
Prefer cooking before hunting (don't waste raw). (2) **Hunt** — else if the food-stock goal is unmet
and a `ent::PASSIVE` is SEEN within range → `Hunt` (target it; the supervisor's `KillForDrop`
approaches + attacks + collects). Skip babies (W1b flag). (3) else `None`.

## Constraints
- **Honesty (§0):** hunt only SEEN animals; real cook (real fuel/time via the smelt seam); no
  conjured meat. **No needless slaughter** — hunt only toward the food-stock deficit.
- §2: NEW files only; do NOT edit the brain/contract/MaintenanceGoals/WorldGraph/siblings. Propose
  the urgency + the food-stock N in your report. Zero-alloc test (operator-new counter), noexcept,
  §9, INVENTORY, `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_huntcook` green: (a) raw beef + furnace + fuel → `Cook(cooked_beef)`;
(b) low food-stock + a cow seen at 4 blocks → `Hunt` it; (c) only a baby cow seen → `None` (no
hunting babies); (d) food-stock satisfied → `None`; (e) nothing perceived → `None`; zero-alloc.
Report verified-built (the supervisor wires KillForDrop + does the live pass).
