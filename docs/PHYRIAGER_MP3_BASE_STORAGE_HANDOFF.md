# HANDOFF — MP-3: Base, storage & inventory (chests, home, lighting)

**You are a clean-context Opus.** You let Phyriager operate beyond a 16-slot inventory and a single
night's shelter: keep a HOME base (infra cluster), offload excess to chests, restock on demand, and
light the area so it stays safe. The operator's "chests / base / torches" loop. One self-contained
pure decision module per MP-0; the supervisor wires the `PlaceBlock`/`Interact` primitives + the
placebook base-site + registers the goals. **Reads W1b** (chest contents, interactables).

## Read first
- `PHYRIAGER_LOOPS_MASTER_PLAN.md` — §1a goals, §1b `aim_and_use`, §1c `PlaceBlock`/`Interact`,
  §1d `interactables[]` (Chest) + opened-container contents, §2 pattern, §0 honesty.
- `LandmarkMemory.hpp` / the placebook (a base = a pinned landmark site) — REUSE it for the base
  coord; do not duplicate. `Shelter.cpp` (sibling style — the night defensive build is MP-3-adjacent).
- `ShmChannels.hpp` — `inv[]`/`inv_count` (fullness), `interactables[]` (Chest), container contents.

## Deliverable — `include/voyager/Base.hpp` + `src/Base.cpp` + test
```cpp
enum class BaseAct : std::uint8_t { None, PlaceChest, Deposit, Withdraw, PlaceTorch, ReturnToBase };
struct BaseDecision {
    BaseAct       act = BaseAct::None;
    float         urgency = 0.0f;
    float         tx=0, ty=0, tz=0;       // where to place / the chest to use
    std::uint8_t  slot = 0xFF;            // Deposit: inv slot to offload / PlaceTorch|Chest: the block slot
};
struct BaseState { bool has_base=false; float base_x=0,base_y=0,base_z=0; /* + hysteresis */ };
BaseDecision base_decide(const shm::RawPerception& p, BaseState& st) noexcept;
// EXPORT: static const MaintenanceGoal kBaseGoals[] = {
//   {BaseInfra, crafting_table,1,0,prio},{BaseInfra,furnace,1,0,prio},{BaseInfra,chest,1,0,prio},
//   {Light, torch, N, 0, prio} };  // keep torches stocked + the base lit
```
Behaviour: (1) **Deposit** — inventory near-full (`inv_count` high) AND a chest reachable → offload
the lowest-priority items (keep tools/food/blocks; dump cobble/dirt excess). (2) **PlaceChest** —
near-full and NO chest at base + has a chest → place one. (3) **Withdraw** — a maintenance goal needs
an item that's in the base chest (W1b contents) → take it. (4) **PlaceTorch** — at/near base, light
level low + has torches → place one (suppress spawns). (5) **ReturnToBase** — far from base + need to
offload/restock → set the base coord as the goal. Else `None`. A base SITE = a placebook landmark
(the supervisor pins it; you read `st.base_*`).

## Constraints
- **Honesty (§0):** chest contents only via `interactables`/opened container (no through-wall read);
  real place/open/deposit. Item-priority is the agent's own inventory (HUD).
- §2: NEW files only; don't edit brain/contract/placebook internals/siblings. Propose the fullness
  threshold + the keep/dump priority + urgencies in your report. Zero-alloc test, noexcept, §9,
  INVENTORY, `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_base` green: (a) inventory full + chest reachable → `Deposit` the dump
items (not tools); (b) full + no chest + has a chest item → `PlaceChest`; (c) base dim + has torches
→ `PlaceTorch`; (d) need an item stored in an open chest → `Withdraw`; (e) inventory roomy, lit base
→ `None`; zero-alloc. Report verified-built + the W1b dependency.
