# HANDOFF — B1b Recovery: advanced maneuvers + dig-up-to-light

**You are a clean-context Opus.** You finish Phyriager's recovery toolkit: implement the maneuvers B1b
left STUBBED, and add a **dig-up-to-light** escape (the honest way out of a dark pit). You work ONLY in
`src/Recovery.{cpp,hpp}` + its test — do **NOT** edit `LocalNav.*` (consume `NavResult` unchanged),
`phyriager_brain.cpp`, the graph files, or the mod (other fronts / the supervisor).

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_LOCOMOTION_MASTER_PLAN.md` §2 (the full toolkit) +
  `..._IMPLEMENTATION_STRATEGIES.md` §3 (the maneuver map + feasibility/arbitration).
- `apps/voyager_agent/include/voyager/Recovery.hpp` (the `Maneuver` enum + `RecoveryState` + the
  `recovery_tick` you extend) and `LocalNav.hpp` (the `NavResult`/`Obstruction` seam — READ-ONLY, do not
  change its shape). `ShmChannels.hpp`: `RawPerception.vitals` (e.g. `can_see_sky`, `light_level`, hotbar),
  `RawCommand` (`hold_slot` for tool-aware mining), the `localmap` cell encoding **and the new
  `light[kCells]`** (FR-HONESTVISION v2 — 0..15 per cell).

## Deliverables
1. **Implement the stubbed maneuvers** (currently declared-but-not-driven) as real per-tick FSMs in
   `recovery_tick`, each behind its feasibility gate (inventory blocks / tool tier / geometry / no hazard
   on the trajectory):
   - **StaircaseDown** — controlled diagonal descent (mine the step + the one below, drop ≤1, repeat) for a
     goal BELOW; never mine straight down over a void.
   - **ControlledDrop** — if the drop is ≤3 (no damage), just step off.
   - **WaterBucketMLG** — for a long descent IF a water_bucket is in the hotbar (place water at the landing,
     descend, pick it up); else fall through to StaircaseDown/ReRoute.
   - **Scaffold** — place-and-climb variant of PillarUp when a lateral wall is wanted.
   - **CobbleOverLava** — the lava-specialised Bridge (place solid blocks over a lava/▒ surface to cross).
   - **ClimbLadder** is DEFERRED (the localmap has no ladder category yet — a future mod change). Leave it
     declared/stubbed + say so.
2. **DigUpToLight** (new, the dark-pit escape) — when the agent is trapped underground in the dark
   (`vitals.can_see_sky == 0` AND no nav path AND the goal/surface is above), mine a **staircase UP**
   toward the surface, preferring the direction of HIGHER `light[]` (toward a cave mouth / the sky). This
   is the honest "get back to the light" a player does. Tool-aware (`hold_slot` a pickaxe). Add it to the
   diagnosis→maneuver map for `Pit`/`Unreachable` when underground+dark.
3. **Arbitration unchanged:** free < mine < place < re-plan; escalate on stall; survival reflex is still
   the top veto (you don't touch it). `AbandonGoal` still sets `RecoveryState.abandon`.

## Constraints
- **Efficiency (CLAUDE.md):** `recovery_tick` is branch + small-FSM, **zero heap, noexcept** (D-2/D-7).
- **Honesty (operator-vetoed):** act ONLY on perceived localmap cells; never mine/place into an UNKNOWN or
  hazard cell; use `light[]` to reason about darkness by NUMBER. Keep `NavResult` shape unchanged.
- §9 footer on changed in-repo files; **update `INVENTORY.md`** if files added; `ctest -L voyager` green.

## Done bar
`ctest -L voyager` green incl. extended `voyager_recovery_test`: each newly-implemented maneuver fires on
its diagnosis + respects feasibility (no bucket → not MLG; no blocks → not Scaffold); **DigUpToLight**
selects a staircase-up toward higher `light[]` when underground+dark; ClimbLadder remains an honest stub.
Report what you verified (ran) vs. only built + which maneuvers you stubbed.
