# HANDOFF — Foundation B1b: Recovery (the maneuver toolkit)

**You are a clean-context Opus.** You build Phyriager's **recovery toolkit**: when the pathfinder (B1a)
says there's no path, you DIAGNOSE the geometry and apply the cheapest feasible **human maneuver** —
staircase out of a pit, pillar up, bridge a gap, dig through a wall, re-route — instead of the old blind
spin. You **consume** B1a's `NavResult`; you do **NOT** build the pathfinder, and you do **NOT** edit
`phyriager_brain.cpp` (the supervisor wires it). You DO retire the blind-spin in `ReflexHolon.cpp`.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_LOCOMOTION_MASTER_PLAN.md` — §0 the reframe, §2 the **complete
  toolkit** (every maneuver, none removed; advanced ones declared+stubbed), §1 the fronts.
- `apps/voyager_agent/docs/PHYRIAGER_LOCOMOTION_IMPLEMENTATION_STRATEGIES.md` — §3 (the `Maneuver` enum,
  `recovery_tick`, the diagnosis→category→cheapest-feasible map, feasibility gates, arbitration, the
  ReflexHolon retire), §5 B1b tests.
- **The seam you consume (do NOT re-declare):** `include/voyager/LocalNav.hpp` (B1a ships it = IMPL §1) —
  `NavResult` + `Obstruction`. If B1a hasn't landed, code against the pinned IMPL §1 and flag the seam.
- **What you touch:** `src/ReflexHolon.cpp` (+ `.hpp`) — you DELETE the speed-based stuck trigger
  (`moved<0.25`/30-tick) and the `set_escape_heading` blind 120° spin; you **KEEP** the survival overrides
  (drowning `air<kAirReact`, lava, fire — the top veto). The new "stuck" is `NavResult::Unreachable`,
  handled by your toolkit.
- `include/voyager/ShmChannels.hpp` — `RawCommand` (`walk/jump/attack/use/yaw/pitch/move_*`, **`hold_slot`**
  for tool-aware mining, the `localmap` cell encoding), `RawPerception` (inventory for block/tool counts).

## Deliverables
1. **`include/voyager/Recovery.hpp` + `src/Recovery.cpp`** — the `Maneuver` enum (IMPL §3, the full set;
   advanced = `WaterBucketMLG/Scaffold/CobbleOverLava/StaircaseDown` declared + stubbed) + `RecoveryState`
   + `recovery_tick(NavResult, RawPerception, LocalMapPayload, RecoveryState&, RawCommand& out)`:
   - Map `Obstruction` → category → **cheapest feasible** maneuver (IMPL §3): Ledge→StepUp; Pit→Staircase
     Out/PillarOut/DigToOpening; Wall→DigThrough/ReRoute; Gap→SprintJump/Bridge/ReRoute; HazardAhead→Bridge/
     ReRoute; Water→**Swim toward goal_dir (NOT escape)**; Unreachable→Backtrack→ReRoute→FrontierExplore→
     AbandonGoal.
   - Each maneuver is a tiny FSM filling the command (e.g. StaircaseUp = aim+mine the head block in goal_dir,
     mine the one above, walk-up, repeat). Set `hold_slot` (0x80|pickaxe-slot) for any mining maneuver.
   - **Feasibility:** pickaxe of the obstruction's tier in the hotbar; `block count ≥ height/length` for
     Pillar/Bridge (else fall through). **Arbitration:** free < mine < place < re-plan; escalate on repeated
     failure of the chosen maneuver. `AbandonGoal` emits the place-book "unreachable" mark (Foundation C
     seam — a small hook the supervisor connects; expose it as a `bool out_abandon` or a callback).
2. **`src/ReflexHolon.cpp`/`.hpp`** — retire the blind-spin + speed-stuck; keep the survival reflex.
3. **`tests/voyager_recovery_test.cpp`** — IMPL §5 B1b: each `Obstruction` → the expected maneuver;
   feasibility fall-through (Pit + no pickaxe + no blocks → DigToOpening/Backtrack); arbitration cheapest;
   Water→Swim-toward-goal (never escape); AbandonGoal sets the unreachable mark. Register the test target.

## Constraints
- **Efficiency (CLAUDE.md):** `recovery_tick` is branch + small-FSM logic — **zero heap alloc** (D-2),
  `noexcept`. **Honesty:** maneuvers act only on perceived localmap cells; never place/mine into an unseen
  or hazard cell; Water is a medium to swim through, not a trap. §9 footers; **update `INVENTORY.md`**;
  `ctest` green. Keep the survival reflex behaviour identical — only the blind-spin/speed-stuck is removed.

## Done bar
`ctest` includes a green `voyager_recovery_test`; the toolkit covers §2 (core implemented, advanced
stubbed-not-deleted); the ReflexHolon keeps survival + drops the spin; consumes `NavResult` unchanged.
Report verified vs. only built — and note any maneuver you stubbed.
