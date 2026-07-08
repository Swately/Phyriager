# SUPERVISOR BLUEPRINT — wiring the loops into the brain (execute once Wave-2 lands)

Recon of the LANDED seams (verbatim) — the wiring builds on exactly these, no imagined APIs:

| Module | decide() | decision (act enum) | registry |
|---|---|---|---|
| HuntCook | `huntcook_decide(p, st)` | `HuntCookAct{None,Hunt,Cook}` | `kFoodGoals[]` / `kFoodGoalsCount` |
| Equipment | `equipment_decide(p, st)` | `EquipAct{None,CraftReplace,Equip,TierUp}` | `kEquipGoals[]` / `kEquipGoalCount` |
| Mining | `mining_decide(p, lm, st)` | `MineAct{None,DescendTo,BranchMine,ReturnUp}` | `kMineGoals[]` / `kMineGoalsCount` |
| Shelter | `shelter_decide(p, lm, st)` | `ShelterAct{None,DigIn,WallUp}` | — (reactive) |
| Expedition | `expedition_decide(p, …)` | `ExpeditionAct{None,SeekBiome,…}` | `kExpeditionGoals = nullptr` (reactive) |
| Farming (Wave-2) | TBD | TBD | `kFarmGoals` (TBD) |
| Base (Wave-2) | TBD | TBD | `kBaseGoals` (TBD) |
| Enchanting (Wave-2) | TBD | TBD | `kEnchantGoals` (TBD) |

## Two execution paths (the key design)
1. **Selector-driven (the maintenance loops: HuntCook/Equipment/Mining/Farming/Base/Enchant).**
   `select_maintenance_goal(p, master_registry)` picks the highest-priority UNSATISFIED goal →
   `goal_item`. The brain feeds it to `recipe_planner.plan_next(goal_item)` (the "how"). For steps
   the planner can't express (hunt/cook/till/descend/place-chest), a DISPATCH routes by the goal's
   `MaintainKind` to the owning module's `decide()` → its decision → executed via a NEW primitive.
   These run at the normal action value (VAL_MINE/VAL_CHOP/VAL_PLACE) — survival preempts as usual.
2. **Reactive (Shelter + Expedition).** Evaluated in the arbiter by urgency, like Vitals/Combat —
   not via the selector. Shelter slots into the SURVIVAL arbiter (after Combat); Expedition is the
   lowest idle-filler (below all sustenance).

## Harmonised ladder (reconciling the proposals — supervisor owns ONE scale each)
**arb::URG_* (reactive preemption, vs the current action):**
`Drown 95 ≳ Creeper 90 > Fire 85 > LowHealth 80 > HungerCrit 75 > Hostile 60 > {Chop 55..Mine 50} >
URG_SHELTER 40 > Hunger 25 > URG_EXPEDITION 11 ≳ Explore 10`. (Add only URG_SHELTER + URG_EXPEDITION;
the loop "urgencies" the reports proposed for HuntCook/Equipment/Mining are NOT arb urgencies —
those loops are selector-driven, see below.)
**Maintenance-goal priority (which goal the selector pursues in safe time — a SEPARATE scale in the
`MaintenanceGoal.priority` field):**
`EquipMissing(core tool/weapon absent) 40 > FoodStock 30 > Armor 27 > Light/BaseInfra 25 >
ProcessRaw(ore stock) 22 > TierUp 15`. (Maps the reports' 35/30/28/27/26/18 onto a clean order;
re-craft-before-break uses the same EquipMissing rank when durability < threshold.)

## brain.cpp integration points (the edit list)
1. **MaintenanceGoals.cpp** (new) — implement `select_maintenance_goal`: per goal, satisfied iff
   `inv+gear count of goal.item >= min_count` AND (durable: best gear[] durability% ≥
   min_durability_pct). Return highest-priority unsatisfied. + register in CMake.
2. **Master registry** (in brain): concat `kFoodGoals, kEquipGoals, kMineGoals (+ Farm/Base/Enchant)`
   into one `static const MaintenanceGoal all_goals[]` (mind the per-module count names).
3. **Goal source** (replace the milestone scan ~L300): `select_maintenance_goal(...) → goal_id →
   recipe_planner.plan_next(goal_id)`. Keep the existing supersession only as a fallback.
4. **New primitives** — extend `WorldGraph::Primitive` {KillForDrop, Interact, PlaceBlock, Equip};
   add `aim_and_use(tx,ty,tz, p, hold_slot, cmd)` helper; dispatch each by routing the selected
   goal's kind → the module decide() → map decision (tx/tz/slot/act) to the command.
5. **Shelter** — call `shelter_decide` in the survival arbiter (after Combat); DigIn/WallUp →
   PlaceBlock toward dir; urgency URG_SHELTER. (Resolves the long-pending shelter wiring.)
6. **Expedition** — lowest reactive: `expedition_decide` when sustenance satisfied → SeekBiome
   waypoint via has_move (reuse ExploreDrive).
7. Keep: the SeekFood-fix (done), the explore drive (fallback when no goal + no expedition).

## Pending before execution
- Wave-2 seams (Farming/Base/Enchant decide()+registry) — fill the TBD rows when they report.
- Smelt FSM in phyriager_mod (the modport Opus) — needed for the v3 relaunch, not for the wiring.
- The single v3 coordinated relaunch (mod jar + dll + brain) is the live-test gate.
