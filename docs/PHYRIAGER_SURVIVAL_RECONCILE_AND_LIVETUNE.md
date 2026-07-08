# SURVIVAL — supervisor reconcile notes + HARD live-tune checklist

Captured during a self-review of the (integrated but NOT yet live-tested) survival arbiter, while
the Smelt + Shelter Opus run. **Apply Part 1 the next time `phyriager_brain.cpp` is edited** (after
the Opus land, to avoid a same-file race). Part 2 is the live pass when MC reopens on HARD.

## Part 1 — fixes to apply at the next brain.cpp edit

1. **BUG — `SeekFood` drives a walk to world origin (0,0).** In the survival arbiter,
   `has_act = vitals_win ? true : (cd.act != CombatAct::None)` lets `SeekFood` (urgency 12) win the
   override when the agent is idle/exploring (action ≤ 10). It is neither `Eat` nor `FleeTo`, so it
   falls into the `FleeTo` else-branch and moves toward `vd.tx/tz` which are `0,0` for SeekFood.
   **Fix:** exclude SeekFood from the override —
   `const bool has_act = vitals_win ? (vd.act != VitalsAct::SeekFood) : (cd.act != CombatAct::None);`
   With SeekFood non-overriding, the explore drive / planner runs instead (the agent wanders and may
   find food). A proper FORAGE/HUNT behaviour (walk to a seen `ent::PASSIVE`, kill it, eat) is a
   separate follow-up — note it; today the agent cannot actively acquire food it doesn't have.

2. **Minor — survival moves bypass the B1 nav (raw move toward `tx/tz`).** The arbiter sets
   `move_x/z` AFTER the B1 nav ran, so Fight/Flee/Backoff/FleeTo are straight-line, not path-routed.
   Fine for short reactive combat; a 12-block low-health `FleeTo` could walk into a wall. Consider
   routing survival moves through `local_nav` too, or accept reactive re-evaluation each tick.

3. **Minor — `jump = 0` on every survival override.** A fleeing/fighting agent can snag on a
   1-block step (the B1 nav normally sets jump). Consider `jump = 1` for Flee/Backoff to clear small
   steps, or route through B1 (see #2).

4. **OK (no fix) — `face_yaw` vs has_move auto-yaw.** `RawCommand.has_move` auto-yaws toward the
   move target, overriding `command.yaw`. For Fight (move = toward mob) that yields correct facing
   for the strike. For Backoff the "track the creeper" face is lost (auto-yaw faces the escape
   direction) — acceptable. No change needed; just don't rely on `face_yaw` while `has_move`.

## Part 2 — HARD live-tune checklist (when MC reopens)

Set the world to HARD first. Watch `/tmp/brain.log` for the `[brain] SURVIVAL override:` lines.

| Scenario | Expected | Tunable if wrong |
|---|---|---|
| Idle deep underground (the old move=0) | heads to surface (light-frontier) or digs up; not inspect-in-place | ExploreDrive `kSurfaceFar`, recovery dig-up |
| Idle on surface | fans out exploring (moves), not stuck | `kExploreDist`, `kLegTimeout` |
| Food drops below ~17 with food in hotbar | holds food + eats (food rises); no on/off thrash | `vitals_th::kEatBelow/kEatUntil` |
| Food ~0 (starving) | eats NOW (URG_HUNGER_CRIT 75) even mid-task | `kStarving`, `URG_HUNGER_CRIT` |
| Hungry, NO food in hotbar | does NOT walk to (0,0) (after Part-1 fix); explores | — (forage is a follow-up) |
| Zombie approaches + has a sword | Fight: faces it, holds sword, attacks in range | `combat::kFightHealth/kMeleeRange` |
| Zombie, NO sword (or 3+ mobs / low HP) | Flee | `kMaxFightable`, `kFightHealth` |
| Creeper within ~5 blocks | Backoff, never melee; survives (no boom) | `combat::kCreeperDanger` |
| "Creeper hisses" behind, none seen | Backoff toward the bearing (honest: heard-only) | — |
| HP critical | disengage / eat-for-regen | `vitals_th::kLowHealth/kRegenFood` |
| On fire / lava ahead | flees away / toward water | `vitals_th::kLavaAhead/kFleeDist`, `URG_FIRE` |
| Mining when hungry (25) | keeps mining (hunger < VAL_MINE 50) | the ladder in `arb::` |
| Mining when a creeper (90) appears | drops mining, backs off | the ladder |
| **Shelter** (after Opus B lands + wired) | night + no bed → dig-in / wall-up | `shelter_urg::SHELTER`, the trigger |
| **Smelt** (after Opus A lands + relaunch) | raw_iron + fuel + furnace → ingot → iron tool | the SMELT plan / furnace path |

Also verify the honest line LIVE: the agent must NOT react to a mob it cannot see or hear (no
through-wall tracking), and Eat must use a REAL held food (not conjured).

## Part 3 — remaining supervisor wiring (brain.cpp, after the Opus)
- Wire the **Shelter** module (Opus B) into the arbiter (like Vitals/Combat): execute DigIn/WallUp
  as a multi-tick block-place; order it below combat, above explore.
- **Sword milestone**: add a weapon to `goal_milestones[]` so the agent crafts a `stone_sword`
  (Combat fights instead of always fleeing). Requires the milestone supersession to be
  **category-aware** (a sword is not superseded by a pickaxe — today's supersession assumes one
  tier-chain).
- **Food data-dump**: replace the built-in `food_ids` list with an edible-id dump from the mod
  (mirroring `fuels_<ver>.json`); point `vitals_state.food_ids` at it.
- Apply Part 1 fixes in the same edit.
