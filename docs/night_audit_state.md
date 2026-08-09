# Night audit log — 2026-08-09 (the operator reads this in the morning)

## OBSTACLE COURSE PHASE — session close (2026-08-08, courses 1-6)

| Course | Verdict | What it forced into the general layer |
|---|---|---|
| 1 pillar to -56 | **COMPLETE** (6 placements exact) | F_USE full repair: equip bit 0x10, jump+use same step, attack-only pulse cooldown |
| 2 zigzag 1-wide over void | **COMPLETE** (arrival 1.66) | client arrival radius 0.35, face-before-walk steering, alignment-aware touch, veto-teaches-nav, stale-rebroadcast fix, near-target mark gate, gap-jump flag |
| 3 continuous crossing | **COMPLETE** (~10.6 s, ZERO stalls) | validated the whole stack; first zero-defect course |
| 4 jump pads | **COMPLETE** (after 3 ghost vetoes) | jump-gap-2 + diagonal jump edges, lip-jump, live-landing verification, seenmap purge remedy |
| 5 precision max jumps | **PARTIAL by physics** (max 3-gap landed on the 1×1 pad; the (4,2) knight jumps exceed vanilla standard) | jump-gap-3 (vanilla max), PF1 partial commitment, landing brake, measure-then-leap 10° cone, T14 pinned at its permanent boundary (4-void) |
| 6 bridge + chest cycle | **ARC BUILT, one defect OPEN** | A* PLACE edges (plan §4.5.3), placeable truth bit, sneak toggle + face-point ops, backward-bridge stance (operator's "memoria muscular"), 54-slot double-chest sweep, smart exact withdrawals, lip-approach sneak, jump_run truth (killed the bunny-hop epidemic: distance heuristic read merged walk targets as jumps — 4 deaths) |
| **OPEN #1** | A* returns no-path from the operator-patched cell (-3,-56,22) with 1024 placeables — survives seenmap purge. NEXT SESSION: offline replay (goto_nopath_map.bin auto-dump + local_nav_set_place_blocks in the OC bench) | |
| **OPEN #2** | veto-mark on union-walkable landings does not strip the graph node (edge reborn per tick) — repro offline | |
| **OPEN #3** | SeenMap staleness/eviction policy (2 manual purges this session; removals invisible: air==unknown byte) | |
| **OPEN #4** | chest_withdraw's open step carries a literal look (works only from parking z≥19.4) — neutralize; face-point op is the general replacement | |

Verified working END-TO-END this phase: withdraw 1024→exact-64 cycles, creep+clamp, brain bridge-step emission (sneak+use+equip), backward stance held.

**FINAL MEASURED STATE (session end):** three FULLY AUTONOMOUS attempt cycles ran (die →
respawn TP → exact restock → re-attempt) and **THIRTEEN bridge blocks were placed** across
them (128→123, 64→60, 64→60 — quoted from the loop log); the bridge physically grew z=21→~25
with each attempt inheriting the previous build. The maneuver PLACES and the cycle RECYCLES.
Final open items: (A) a residual platform-lip no-path (fresh freeze at (-1.18,19.5)
pre-maneuver — the rolling dump + offline bench are the tools); (B) the mid-bridge fall
after 4-5 placements with sneak commanded every tick (clamp edge case vs client input gap —
add fall-instant key-state logging); (C) OPEN #3 seenmap eviction graduated to CRITICAL
(THREE purges this session; phantom-SOLID ghosts named: removed structures leave
remembered-solid cells that wall the A* and block place floods). Commits this stretch:
7b89870, 1b82297(prior), 6f29c60. TEMP instrumentation still in the brain: goto-emit +
jump_run confessors, n_place/tn_live no-path lines, rolling dump — strip when (A)+(B) close.

## INPUT-HOLD AUDIT (2026-08-08, operator: "el agacharse fluctúa … como 2 segundos y se suelta")

Two instruments built and used: the client's **input-truth confessor** (`[io]` line — key state read
BEFORE the tick writes, plus the body effects that prove it landed) and **`{"op":"hold","x","z","ticks"}`**
(the bridge stance emitted verbatim with the pathfinder out of the loop).

| Question | Verdict | Evidence |
|---|---|---|
| Can the client HOLD shift+back+use? | **YES** | `held(sh=true bk=true us=true) crouch=true d=0.065 using=false` sustained ~300 ticks; `d` = exact sneak speed; held use placed with no per-block command |
| Does vanilla 26.2 support held use? | **YES** | `Minecraft.handleKeybinds()`: `if (keyUse.isDown() && rightClickDelay==0 && !isUsingItem()) startUseItem()`, `rightClickDelay=4` → 5 places/s (javap on `minecraft-clientonly-deobf-26.2.jar`) |
| Why did the operator SEE it flicker? | **The dead-man, root-caused** | brain alive but not deciding → `seq` frozen → `stale>40` → *"releasing all held inputs"* every **3 s** (measured: releases 10:29:44/47/50/53/56/59…) |

**Fix (4 touchpoints, one change):** `RawCommand._pad_jump @31` → `heartbeat`, bumped every brain tick;
the brain publishes EVERY tick, not only on a decision; native `pollCommand` freshness = seq OR heartbeat;
the client's dead-man watches `Voyager.cmdApplies` (fresh payloads) instead of `cmdSeq` (decisions).
`seq` keeps its de-dupe meaning, so every one-shot keyed on it still fires exactly once. sizeof unchanged
(120); an old brain writes 0 → old behaviour. Also fixed: the bridge latch now counts down on wall-clock
(it froze armed when the move target cleared — a stale latch hijacks the next walk into the backward stance).

**Verified both ways (EMPIRICAL_TEST §3.3):** GREEN — brain alive, ~2 min, `stale=0/1`, **zero** dead-man
releases. RED — brain killed → `[10:38:32] [dead-man] no fresh command (applies=1628) for > 40 ticks —
releasing all held inputs`. Fleet: 84/85 (only the known `voyager_obtain_test`).

**Still open after this:** placements stop at **4** with the three inputs still held and the body still
creeping (the aim/geometry, not the input); and the body left the platform with `crouch=true` — the sneak
clamp did not save it (open item B, now reproduced under measurement).

| # | tick | hp | new records | new routines | verdict | action |
|---|---|---|---|---|---|---|
| 0 (baseline) | 2985620 | 20.0 | — | chop_at, dig_down_hand(✓ran), close_screen, craft_by_result, force_move | PROGRESSING | none — close_screen 3x unknown-routine race, watching |

Made with my soul - Swately <3

> 00:00 op update: server set to PEACEFUL (no hostiles, no hunger drain, hp self-regens) - relayed to the player with strategy guidance (drop survival concerns, pure tech chain, keep narrating; wait ~35 s after installs). Operator Swately is in-game watching.

| 1 (round-1 END + fixes) | ~3.0M | 20 | round 1 FINAL: ZERO chain progress (wood across water; water lethal; swim_out no-op) BUT 14-item audit + 4 lessons + 5 routines (120-124). Supervisor built its top fixes: /items.json, standing goto + float toggles, in_water/on_ground/screen in agent.json, nav aim/tier fixes (cfff7ef, 621c7da). | ROUND 2 LAUNCHED | player relaunched with the inheritance |

| 2 | 3024003 | 20 | chop_at ok x2 (vacuous TimeoutOnly), force_move/hop_to/stair_up aborted have~17-20 | mine_at(125) hop_to(126) stair_up(127) | SOFT THRASHING - bot FELL underground (y51), player correctly discovered hands-break-stone-no-drop and is carving up, but 20-block targets in a pocket = no path; trace: 4.7 net blocks/30min, 5 stalls | corrective sent: 2-3 block chop_at cycles + verify each via trace; morning queue: escape solver tier-0 carve mode (no-drop escape digging) |

| 4 | 3077770 | 20 | /kill executed; respawn(100) ok x2 (runs 22-23); manual re-locked (ack line 209, NEW persisted text); bot FRESH at surface (-22, 76, -33) plains/day, inventory EMPTY, moving (65.9 net blocks / 20 min). INCIDENT: -25.2-block fall at (11.6, 81.2, 6.2)→y56 near the ravine quadrant + 313 s stall + brief auto-layer blip (goal bootstrap, stuck NoMove L1-3) before manual re-lock — hop_to's commanded jump is EXEMPT from the ledge guard, that's the hole it fell through. Lessons 18→19. | — | PROGRESSING (with incident, self-recovered) | corrective sent: stay OUT of the ravine quadrant (x 5..25, z 0..20), F_USE proof FIRST with plains dirt; morning queue: hp-priced drop edges + jump-exemption tightening (hop landing column check), obtain_test (h) pre-existing fail |

| 5 | 3116306 | 20 | **EQUIP HALF OF F_USE PROVEN LIVE**: gear[0]=dirt (item in hand — the 0x10 fix works through mod equip), 11 dirt harvested by hand; 2 NEW self-authored routines run ok (cut_stair 129, escape_east 133 — dug itself out of a y73 hole to y76, environment-as-tool); panorama + standing gotos arriving with records; night now. OPEN: pillar_up run 17 aborted {"gate":"InvLacks","need":1,"have":11} — abort gate fired WITH the item present; smells like the known v1 record-mislabel, placement verdict still pending (y stayed 76). Lessons 19→22. | cut_stair(129) escape_east(133) | PROGRESSING | no corrective (working methodically); watch run-17 shape next cycle; operator directive standing: on round end STOP the loop → superflat course server swap |

| 6 (round-3 END → CYCLE STOPPED) | ~3.12M | 20 | round 3 FINAL: **F_USE verdict split and settled** — equip half FIXED (gear[0]=dirt live), place half STILL DEAD (3 tests: 1/3/11 dirt, two locations, item in hand, zero decrements, trace net 0.0 — fault is downstream of equip, in the use/place branch). **NEW root cause, biggest of the night: F_ATTACK+F_MOVE cannot share a step** (F_MOVE re-aims every tick; re-aim restarts block-break progress) — proven by controlled pair dig_level (move-aimed, dirt 3→3) vs dig_yaw (literal yaw, dirt 3→4). chop_at/chop_tree/mine_at/stair_up ALL mis-built → why 3 rounds obtained zero logs. Self-rescued from its own shaft via aim-then-move escape_east (y73→75→surface). Chain: ZERO items (11 dirt only). | cut_stair(129) place_probe(130) dig_level(131) dig_yaw(132) escape_east(133); 4 lessons (total 22→26 claimed 4 new under player-llm-r3) | ROUND CYCLE STOPPED (operator directive) | executed superflat switch: server world→flat_course (level-type flat, peaceful, old world preserved + properties backup), Done 0.543s, FIFO verified; client restarted to rejoin. BUILD QUEUE for the course phase: (1) F_USE place path + placement/blocks-broken counters in completion records, (2) act.yaw/pitch parameterizable + re-author the 4 mis-built mining routines aim-then-move, (3) hp-priced drops + hop jump-exemption tightening, (4) obtain_test (h) pre-existing. |

| 3 (round-2 END → round-3) | ~3.05M | 20 | round 2 FINAL: operator's ramp = the run's ONLY climb (y 48→50, trace-verified), then a >1-block gap; **F_USE proven DEAD clean** (pillar_up: 16 use pulses, dirt never decremented) → root cause FOUND: compiler/codegen never set equip-by-id bit 0x10 when hold_item declared → mod never equipped → PLACE branch never fired. Also: my redeploy woke the drives (manual was per-process) → boxed-in reflex spun in place 297 s — the "girar" the operator saw, NOT a pathfinding defect. | pillar_up(128) + 12 lessons | ROUND 3 LAUNCHED (fresh respawn, operator /kill) | shipped ee6eedb: 0x10 default in BOTH pipelines + MLG bucket same fix; standing-toggle persistence (state/standing_toggles.json, live-verified); range cruise 16 / explore 24 (=kRMax) + nodes 16384; LEDGE GUARD viability veto (plan §4.6 new). Round-3 opening = F_USE live proof with dirt. KNOWN-BROKEN (pre-existing, verified on clean HEAD): voyager_obtain_test (h) risk pick — auto-layer, no round impact, queued. |
