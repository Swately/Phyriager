# HANDOFF — MP-5: XP, enchanting & repair (the power loop; Mending closes durability)

**You are a clean-context Opus.** You give Phyriager the strength loop: gather XP, enchant gear, and
repair it at an anvil — crucially **Mending**, which makes gear self-repair from XP and *permanently
closes MP-2's durability loop* (the operator's "encantamientos" example). One self-contained pure
decision module per MP-0; the supervisor wires the station `Interact` primitives + registers the goals.

## Read first
- `PHYRIAGER_LOOPS_MASTER_PLAN.md` — §1a goals, §1b `aim_and_use`, §1c `Interact` (table/anvil/
  grindstone), §1d `interactables[]` (EnchantTable/Anvil) + `gear[]`, §2 pattern, §0 honesty.
- `ShmChannels.hpp` — `vitals.xp_level` (already perceived), `gear[]`, `interactables[]`, `inv[]`
  (lapis, books, the station blocks by item id). `Equipment.hpp` (MP-2 — you extend its upkeep with
  enchant/repair). `WorldGraph`/advancements (the "Enchanter" advancement is the goal hook).
- **New data need:** enchant/anvil XP costs aren't in our dumps. Note it — a small
  `extract_enchant_costs.py` (like recipes/fuels) is a supervisor follow-up; ship the logic that
  CONSUMES it (or a built-in cost table) and flag the gap.

## Deliverable — `include/voyager/Enchanting.hpp` + `src/Enchanting.cpp` + test
```cpp
enum class EnchantAct : std::uint8_t { None, BuildStation, Enchant, AnvilRepair, AnvilCombine };
struct EnchantDecision {
    EnchantAct    act = EnchantAct::None;
    float         urgency = 0.0f;
    float         tx=0, ty=0, tz=0;       // the station to use
    std::uint8_t  gear_slot = 0xFF;       // the item to enchant / repair
    std::uint16_t want_block = 0;         // BuildStation: enchant_table / anvil / bookshelf to obtain
};
struct EnchantState { /* what we're enhancing (hysteresis) */ };
EnchantDecision enchant_decide(const shm::RawPerception& p, EnchantState& st) noexcept;
// EXPORT: static const MaintenanceGoal kEnchantGoals[] (keep key gear enchanted; prioritise MENDING)
```
Behaviour (gated on having the materials + enough XP): **BuildStation** if no enchant table/anvil at
base and craftable; **Enchant** an unenchanted key item when XP + lapis allow (prefer the slot that
yields Mending/Unbreaking/Efficiency/Protection); **AnvilRepair** a worn enchanted item with its
material (cheaper than re-craft, keeps enchants); **AnvilCombine** two items / a book to add an
enchant. Else `None`. Mending-bearing gear → MP-2 stops re-crafting it (it self-repairs) — note this
interplay in your report.

## Constraints
- **Honesty (§0):** real XP, real stations, real lapis/books consumed; no conjured enchants. Read
  only own gear/XP (HUD) + SEEN stations.
- §2: NEW files only; don't edit brain/contract/MP-2/siblings. Propose urgencies + the enchant
  priority order + the cost-data plan in your report. Zero-alloc test, noexcept, §9, INVENTORY,
  `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_enchant` green: (a) no enchant table + craftable → `BuildStation`;
(b) plain diamond pickaxe + XP≥30 + lapis + table → `Enchant`; (c) worn enchanted sword + an anvil +
material → `AnvilRepair`; (d) low XP → `None`; (e) all key gear enchanted+repaired → `None`;
zero-alloc. Report verified-built + the enchant-cost data gap.
