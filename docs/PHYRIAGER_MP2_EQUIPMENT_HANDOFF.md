# HANDOFF — MP-2: Equipment economy (durability → repair/replace, armour, tiers)

**You are a clean-context Opus.** You make Phyriager keep its gear working forever: re-craft a tool
before it breaks, wear and replace armour, and tier up as resources allow. This is the operator's
"recover broken armour by crafting a new one" loop. One self-contained pure decision module per MP-0;
the supervisor wires the `Equip` primitive + registers the goals.

## Read first
- `PHYRIAGER_LOOPS_MASTER_PLAN.md` — **§1a maintenance goals (the heart of MP-2), §1c `Equip`
  primitive, §1d `gear[]` durability fields, §2 pattern, §4 arbiter, §0 honesty.**
- `ShmChannels.hpp` — `gear[]` (W1b: per-slot item_id + durability_pct), `vitals.held_durability`
  (ships partial on the held tool even before W1b), `caps` (SWORD/…), `inv[]`. The `RecipePlanner`
  already computes how to CRAFT any item (you only decide WHAT to keep).
- `SurvivalVitals.hpp` (style). The sword item ids + armour item ids resolve via the item table.

## Deliverable — `include/voyager/Equipment.hpp` + `src/Equipment.cpp` + test
```cpp
enum class EquipAct : std::uint8_t { None, CraftReplace, Equip, TierUp };
struct EquipDecision {
    EquipAct      act = EquipAct::None;
    float         urgency = 0.0f;
    std::uint16_t want_item = 0;          // CraftReplace/TierUp: the item to obtain (→ the planner)
    std::uint8_t  equip_slot = 0xFF;      // Equip: inventory slot of armour/weapon to wear/hold
};
struct EquipState { /* low-durability latch so we don't thrash */ };
EquipDecision equipment_decide(const shm::RawPerception& p, EquipState& st) noexcept;
// EXPORT: static const MaintenanceGoal kEquipGoals[] = {
//   {Tool,  best_pickaxe, 1, 25, prio},   // re-acquire if missing OR best held pickaxe durability < 25%
//   {Weapon, best_sword,  1, 25, prio},
//   {Armor, <each armour slot>, 1, 20, prio} };
```
Behaviour: (1) **CraftReplace** — a maintenance durable is missing OR its best `gear[]` durability %
< its threshold → set `want_item` to the best craftable tier (RecipePlanner/WorldGraph produce it;
prefer iron once smelt supplies ingots, else stone, else wood). (2) **Equip** — own armour/weapon
in inventory but not worn/held → `Equip` it. (3) **TierUp** — a better tier is now craftable
(materials on hand) than what's worn → upgrade. Else `None`. (Anvil/grindstone REPAIR + Mending come
in MP-5; MP-2 = craft-new replacement.)

## Constraints
- **Honesty (§0):** read only own `gear[]`/inventory (HUD); real craft + real equip; no conjured
  gear. Replace BEFORE break (durability %), not after (so the agent is never caught bare).
- §2: NEW files only; don't edit brain/contract/MaintenanceGoals/siblings. Propose thresholds +
  urgencies in your report. If W1b `gear[]` isn't landed yet, fall back to `held_durability` for the
  held tool and say so. Zero-alloc test, noexcept, §9, INVENTORY, `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_equipment` green: (a) no pickaxe held/owned → `CraftReplace` best tier;
(b) held pickaxe at 10% durability + materials → `CraftReplace` (before it breaks); (c) iron armour
in inventory, none worn → `Equip`; (d) stone tools but iron now craftable → `TierUp`; (e) full
durable gear worn → `None`; zero-alloc. Report verified-built + any W1b fallback.
