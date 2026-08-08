# FOTO MENTAL — live session thread (write at every compaction boundary)

## LATEST (2026-08-08 — OBSTACLE COURSES 1-6: the nav/manipulation stack forged by unit tests)

**Where we are:** the operator's superflat obstacle-course phase ran SIX courses; each was a
unit test that forced real capability into the GENERAL layer (their explicit requirement:
"los cambios deben ser generales"). Courses 1-4 COMPLETE, 5 partial-by-physics (knight jumps
deferred by the operator), 6 fully built with ONE open defect. The full ledger with the four
OPEN items lives in night_audit_state.md ("OBSTACLE COURSE PHASE — session close") — that
table is the NEXT SESSION'S OPENING QUEUE. Commits this phase: 72a507b, 285f538, d93c6f1,
d33f270, 221bc6e, 1b82297, f17661a, 455d7fd, 7b89870 (+ docs).

**The capability stack now live (all general):** F_USE placement end-to-end (equip 0x10 +
same-step jump+use + attack-only pulse cooldown); precision cell walking (arrival 0.35);
steering (face-before-walk 35°, measure-then-leap 10° for jumps); jump family (1-gap, 2-gap,
diagonal 2,2, 3-gap vanilla max) with lip-jump + landing brake + live-landing verification +
jump_run TRUTH from fill_step (never infer jumps from distance — the bunny-hop epidemic cost
4 deaths); PF1 partial commitment (≥2.5-block progress gate protects Wall/Gap diagnosis);
ledge guard + sneak exemptions + veto-teaches-nav + near-target mark gate; A* PLACE edges
(plan §4.5.3: flood cap 2400, cost 20, placeable truth bit from vanilla BlockItem);
BACKWARD-BRIDGE stance (the operator's "memoria muscular": face away 180°+77°, hold
sneak+use+keyBack — self-building; keyBack newly wired with safety releases); ops sneak/face
(+bridge.py whitelist — it silently rejected unknown ops); chest cycle (54-slot double-chest
sweep + smart EXACT withdrawals via the until-gate, lesson recorded); face-point op
(live-computed look). Toggles persist across restarts; standing_toggles.json.

**Live state at close:** bot SAFE at (-3.4,-56,22.3), manual, 1024 blocks, goto (0,39)
armed-holding on the honest no-path. The operator's redstone respawn-TP contraption recycles
falls. The chest (trapped, (-3,-56,19)) holds the remaining attempt budget. bridge_loop.sh
(scratchpad) = the supply/bridge state machine (learned-id exact withdrawals).

**Method note that worked all phase:** every fix was preceded by a log confession (the
command print now carries j/sn/sp; goto-emit + jump_run confessors are TEMP instrumentation
still in the brain — strip when OPEN #1 closes). Beware: bash timeout caps background loops
at 10 min; PS 5.1 quoting bites — commit -F files, .bat via the share for OMEN reads.

## (superseded) 2026-08-08 night close — ROUND CYCLE STOPPED → SUPERFLAT OBSTACLE-COURSE PHASE

**Where we are:** the operator ended the round cycle after round 3 ("nos detenemos... hare
pruebas unitarias de lo basico"). The server world was switched to a FRESH SUPERFLAT
(`flat_course`, level-type flat, peaceful; old `world/` preserved untouched + properties backup
`.bak-preflat` on the LXC). Verified live: server Done 0.543s; Phyriager logged in at
(10.5, **-60.0**, 6.5) plains, fresh playerdata (EMPTY inventory), tick ~2470; **manual mode
crossed the world switch with zero re-sends** (standing_toggles.json persistence works). The
operator will build simple in-game obstacles = unit tests of the basics; the next session
plays/verifies them channel-by-channel.

**The night's verified knowledge (rounds 2-3, all first-hand or player-quoted evidence):**
1. **F_USE split verdict:** equip half FIXED (0x10 default in compile/codegen/MLG builtins,
   commit ee6eedb; proven live — gear[0]=dirt in mainhand). Place half **STILL DEAD**: 1/3/11
   dirt, two locations, item in hand, ZERO decrements, trace net 0.0. Fault is downstream of
   equip: the client PLACE branch or the use-pulse delivery. #1 build item; the flat world is
   the ideal debug bench (place against a wall face while standing — no jump timing needed).
2. **F_ATTACK+F_MOVE cannot share a step** (round 3's biggest find): F_MOVE re-aims every tick
   and re-aiming RESTARTS block-break progress. Proven by controlled pair dig_level (move-aimed,
   3→3 dirt) vs dig_yaw (literal yaw, 3→4). chop_at(122)/chop_tree(101)/mine_at(125)/
   stair_up(127) are ALL mis-built this way = why 3 rounds never obtained a log. Re-author
   aim-then-move; needs act.yaw/pitch PARAMETERIZABLE (today literal-only).
3. Ledge guard shipped (viability veto at command emission, plan §4.6) — but commanded jumps
   are EXEMPT and a hop chain still took a -25.2 fall near the ravine. Tighten: hop landing
   column check. Range raised (cruise 16 / explore 24 = kRMax; nodes 16384). Toggle
   persistence shipped. Enum APPEND rule enforced (y_above/y_below at END, bytes 22/23).
4. Completion records need **counters** (blocks broken, placements) — one integer would have
   collapsed a 3-round misdiagnosis. Also the v1 mislabel (abort echoes wrong gate) keeps
   biting (InvLacks with have=11).
5. Routines 129-133 (cut_stair/place_probe/dig_level/dig_yaw/escape_east) installed; 26
   lessons total; obtain_test (h) fails PRE-EXISTING (clean-HEAD verified, auto-layer only).

**Build queue for the course phase:** F_USE place path (+counters) → yaw/pitch params +
re-author the 4 mining routines → hop-exemption tightening + hp-priced drops → obtain (h).
Commits this stretch: ee6eedb (fix package), 8c56c7e (plan §4.6 + audit), night_audit_state
entries 3-6. Night-audit wakeup loop: STOP it at next fire (cycle ended).

## (superseded) 2026-08-08/09 — THE REAL TEST WAS RUNNING: a player LLM pursued the IRON PICKAXE

**Pre-flight fixes shipped 621c7da + deployed (brain PID 12340):** dig AIM now targets block
CENTER at the three aim sites (step_y stays base-y — it anchors jump compares; a blanket +0.5
would hop on level steps); local_nav_escape's boxed fallback honors pick tier (tier 0 →
Unreachable, no more bare-hand-mine-stone commands); the census test pin flipped to trap-FIXED.
Suite 88/89 (G-11).

**THE PLAYER AGENT (Opus, background) is operating Phyriager over HTTP toward an iron pickaxe**
— mandate: apply MC knowledge (hand-chop → planks → sticks → table → wooden pick → stone →
iron → furnace → smelt → iron pick), author missing routines (3x3 table crafts, place-block),
record lessons, and AUDIT every gap (its friction list = the next build queue; the operator's
question "do the agents have everything to work comfortably?" answered by lived experience).
It narrates via say ops — the operator watches the cockpit. Bot was pinned hp 0.3 (the agent
may engineer a respawn). Its report lands as a task notification: verify quotes first-hand,
then build its audit list.

**PF1 v2 complete in code (merged 928bb66 module + 6f55617 hook, deployed):** escape_to_surface
(113) / dig_to (114) — the step declares `solver`, the brain hook runs the 20 Hz dig-aware
machinery each Running tick and TRANSLATES SolveStatus into the outcome (Arrived → success via
the new motionscript::end_active explicit-ok ender; NoPath/Stalled → honest fail). Solver byte
sits in a MotionStep padding hole (zero layout drift; old .bins read NONE). Module bench 40/40,
parity MATCH, suite 88/89 on main (G-11). Agent found TWO engine defects RECORDED not fixed:
local_nav_escape digs regardless of pick tier (module works around: tier>=1 only); dig aim
lands ~0.5 blocks low at all four step_y sites — SHARED with the live dig paths, fix must move
both together (operator decision pending). can_see_sky is a weak surface proxy (destapado-shaft
counter-case documented in the header).

**LIVE STATUS, honest:** both demo runs guard-aborted CORRECTLY — the bot is pinned at hp 0.3
(no food, nothing finishing it; 4 min in auto did not resolve). The bail_low_health guard
(hp<3) pre-empts the solver on tick 1: right behavior, wrong moment for a demo. The R2 detail
showed the known v1 limit (reports the success gate TimeoutOnly, not the aborting guard).
**The ONE unverified claim: a live solver SUCCESS run** — retry when the bot is healthy:
manual → run dig_to params [px+4, pz, py-3] → expect solver:arrived + dirt/stone in inventory.
Bot left in AUTO to self-recover. Suite/validator/parity all green; deployed brain PID 9136.

## (superseded) 2026-08-08 night — DRIVE MASK LIVE + solvers agent in flight

**Granular drive control shipped (d584aac, deployed, LIVE-VERIFIED):** the operator's routine-
types insight (one-shot vs TOGGLEABLE) applied where it bit — the autonomous drives are the
built-in toggleables, were all-or-nothing. New op {"op":"drive","drive":X,"on":bool}; 8 bits:
survival shelter homeostat light explore odc curation mlg; manual = master-off. Live proof:
light off + auto → 20 s of night shows survival retreating (alive) and ZERO "Seeking light".
JSON routine "activation":"toggle" (self-re-arming) = designed, lands with the toggle UI.
**Process lesson recorded in the commit:** bulk PS regex on UTF-8 sources DOUBLE-ENCODES
(Get-Content ANSI + utf8 write) — caught, reverted, redone with exact-string edits; bulk
in-place regex via PS 5.1 is now forbidden alongside the ssh-quoting rule.

**IN FLIGHT: the solvers agent** (NavSolvers.hpp/.cpp + escape_to_surface 113 / dig_to 114 +
`solver` act key through schema/validator/codegen/compile + MotionStep.solver byte + fixture
tests). Its hook contract: the brain translates SolveStatus (Arrived/NoPath/Stalled) into the
step outcome (force-success/-fail) — MY wiring after merge, in phyriager_brain.cpp (the
supervisor owns that file; agent forbidden from it).

## (superseded) 2026-08-08 later — PF1 v1 LIVE: routine moves are PATHFOUND

**The generalization lever shipped (92308a2, deployed):** root cause read from the loop order —
the B1 A* seam runs BEFORE the MotionScript block, so routine F_MOVE bypassed it (straight-line
to the mod = the walked-into-a-wall class). NAV-ASSIST: after a script writes its move, the
brain re-routes the step through the same A*-over-union (walk tier, world-y jump); the routine
keeps goal/gates/outcome. goto_xz (112) = the general approach primitive ($x,$z,$radius,
absolute capture, 60 s honest timeout). Validator now REFUSES on_fail:"next" (lesson 2
institutionalized; installed chop_tree_hand needs a respell at next install — behavior same).

**LIVE MEASURE (quoted):** goto_xz from (-20.6,-53) to (7,-39) [26.6 away]: navigated to
have:11.83 then stalled → honest timeout abort {"gate":"ArrivedWithin","need":2.0,
"have":11.828}. PRE-PF1 (run 11): died at 4.8 WITHOUT advancing. Real navigation now; the
remaining stall class = PF1 v2 (resumable wider search + frontier segmentation + dig-through
solvers, batch C). Suite 87/88 (G-11). Validator 8/8.

**NEXT:** PF1 v2 stall-breakers (escape/dig-through as invocable solvers — the cave answer) ·
/terrain.json + dig_at/place_at (TAS hatch) · cockpit diagrams · then the FULL chain demo
(goto→chop_hand→craft) needs trees within nav reach — pick coordinates from a panorama sweep.

## (superseded) 2026-08-08 — THE TEACHING LOOP CLOSED

**The operator's test passed by its own consumer (ae292f7):** chop_tree failed on
HoldingItem(axe); the session LLM applied WORLD KNOWLEDGE — wood chops by hand; chop_tree also
hardcoded oak 894 in an ACACIA biome, pulsed a sustained action, used axe timeouts — authored
chop_tree_hand (111) through the live loop (validator refused tick_bound 740→fixed 640 in one
turn — the surgical-error cycle working on its own author), hot-loaded, ran: the failure
MIGRATED from knowledge (HoldingItem) to navigation (ArrivedWithin 4.8>1.5 — PF1's layer).
**/lessons shipped**: POST (diagnosis required) → state/llm_lessons.jsonl → GET /lessons.json →
the last 10 INLINED IN /schema.json — future authors inherit corrections. THREE lessons live:
the chop correction · **on_fail:"next" ENCODES ABORT** (no fail-side advance verb; validator
accepts silently — fix: warn in validator, or add a real fail-next verb; authoring rule
meanwhile: fail-forward = goto+budget) · the install→hot-load race (run-by-name inside the
≤30 s rescan window rejects honestly; don't gate on /playbook.json). Bot died to a night zombie
during (manual, no defenses) — auto-respawn recovered it again.

## (superseded) 2026-08-08 — THE COMPOSITE AUTOMATON IS LIVE

**§4.5 COMPLETE end-to-end (merged 81d8591 module + c6c3197 wiring, deployed, LIVE-PROVEN):**
the operator's coursework triples [from],[on],[to] execute in vivo. The demo cascade, quoted:
run wood_bootstrap BY NAME → ack kind:"composite" → chop_tree ×4 attempts (1 + budget 3 on the
[find_wood, fail, find_wood] arc), each ok:false gate HoldingItem item 1248 (no axe held — the
LLM-readable replan detail) → composite record {"run":1,"routine":"wood_bootstrap","id":200,
"ok":false,"why":"budget"} — the honest deadlock-abort. Module facts: pure runner (81 bench
checks), 432-B Python/C++ .bin parity, validator selftest rejects 10 composite violations,
composites hot-load as .composite.bin (magic BNTC) from routines_compiled, cadence rescan
guards on composite-idle too. The agent CAUGHT a defect in my §4.5 sketch (unbudgeted success
arc on a cycle breaks the tick-bound formula) — wood_bootstrap ships budgeted, deviation noted
in its _note. stop kills the automaton FIRST (never fail-transitions it). Suite 87/88 (G-11;
the motion perf test is marginal-under-load on this box — recorded).

**THE STACK NOW (all live):** observe /agent.json (~700-token briefing, named, compass, events
cursor) · act /control (run by name/id, manual/auto, stop) · author POST /routines (validate→
install→compile→hot-load, surgical errors in-band) · results /outbox.json (typed completion
records, R2) · compose type:composite automata (triples + budgets) · the cockpit dashboard.
TAS-core design recorded (§4.9): solver-routines (PF1/PF3) FIRST, LLM block-composition as the
typed-failure escape hatch (/terrain.json + dig_at/place_at pending).

**NEXT (operator directs):** PF1 NavProgram + PF3 solver-routines (goto_xz/escape_to_surface —
the cave example in ONE call) · /terrain.json + coordinate primitives (the TAS hatch) · cockpit
state-diagram SVG (both automaton levels; body serving now possible via /schema.json patterns) ·
live waiting-on export · damage src attribution · ANTHROPIC_API_KEY on the OMEN for the real
operator_loop. All local, NOT pushed (operator's call). Manual-mode discipline: re-arm after
every brain restart.

## LATEST (2026-08-07 evening — PATHFINDING researched+decided; PF0+policy DEPLOYED; supersedes below)

**The pathfinding arc closed its research phase and shipped its first increment.** Inputs (all
verified): a first-hand code map (LocalNav A*/SeenMap/RouteGraph exist but DISCONNECTED; map_range
was hardcoded 12 → 2.5 Hz map vs 20 Hz planner; x-ray line = ONE line Voyager.java:1257; two live
honesty leaks), an evidence-graded literature sweep (JPS/D*Lite/Theta*/HPA* all REJECT with cited
preconditions — falls are one-way, costs 3.5-20+ ticks; the right family = real-time bounded
search, Koenig&Sun 2009), and a primary-source study of Baritone/mineflayer/SwarmBot (convergent
shape: flat weighted A*, resumable deadline slices, Baritone's 7-coefficient commitment ladder —
spot-verified verbatim — two-tier live/remembered trust, frontier-stall segmentation; Baritone
reads FULL chunk columns, zero LoS filtering, load-bearing).

**Synthesis: docs/planning/PATHFINDING_MASTER_PLAN.md (147c645, T2)** — PF0 reconnect → PF1
NavProgram (resumable A* + ladder + two-tier trust) → PF2 RouteGraph macro → PF3 the `nav` act
channel for goto_xz routines. Sequencing vs routine library: PF0 → R2 (typed results) → PF1 →
PF3(+goto/chain) → PF2.

**OPERATOR DECISIONS (explicit, 2026-08-07): x-ray policy = (c) FULL BARITONE PARITY for terrain**
(cost named and accepted: ORE crosses walls in the terrain channel; a "seen-honestly bit"
refinement is noted if resource-honesty is ever wanted back) **+ fix both leaks** (consistency).

**SHIPPED aa99f90 + deployed (brain+jar, AUTOSTART re-verified 19:33:39):** LoS cull REMOVED from
the localmap fill (terrain = full loaded chunks; seen() stays the law for perception streams);
biome now canSeeSky-gated; CAP_TABLE scan LoS-gated; PF0.1 dynamic map_range (threat→8 = 20 Hz
refresh, explore→20, cruise 12; R=24 gated on the nav_walk node-cap measurement); PF0.3 the
follow_step jump bug fixed at the two uncorrected call sites. PF0.2 (SeenMap union first-class)
DEFERRED one increment — synthesize() cost unmeasured, the 50 ms loop demands measure-first.
Earlier same arc: move $param bindings + absolute capture mode (139129f) — the goto plumbing.

**PF0.2 SHIPPED (a84a790):** measure-first gate passed — voyager_seenmap_test T12: synthesize()
160.3/160.4 µs/call, two runs, spread 0.06% → the SeenMap union is FIRST-CLASS at the B1 main
nav seam (every tick, live-pisa-memoria; degenerate trigger retired; nav_walk census kept for
the R=24 gate). Micro/escape entry points stay live-only (PF1 work, declared).

**R2 SHIPPED (0b63a88) + LIVE-VERIFIED:** typed completion records — every script end emits
routine_e telemetry + an outbox record {run, routine, id, ok, why, step, detail:{gate, need,
have, item}}; detail = the ended step's success-gate spec + the measured value (mechanical,
never invented). Live quote: run 104 without logs → {"run":1,...,"ok":false,"why":"aborted",
"step":0,...}. Declared v1 limit: an enter-gate abort reports the success gate (StepResult
cannot distinguish post-reset) — refine with the composite's fail:<gate> symbols.

**THE COMPOSITE AUTOMATON designed (ROUTINE_LIBRARY §4.5, operator's coursework notation):**
routines as NODES, completion records as the ALPHABET, triples [from],[on],[to] with budgets on
backward arcs (deadlock-abort lifted one level); shape routineautomaton.v1, type:composite (the
envelope always reserved it); supersedes the linear chain (= degenerate case). Prior art
acknowledged [GK]: Harel statecharts/SCXML; ours stays flat DFA + budgets per the §5-tournament
verdict one level up. UI DEBT registered: the playbook strips routine bodies — NEITHER automaton
level renders in the cockpit; hand-rolled SVG state diagrams queued (no external libs).

**MANUAL DISCIPLINE:** every brain redeploy now re-arms manual seconds after restart (the
operator reads the log clean; cps 0.0 / yvar 0.0 is the stillness proof, say = frozen label).

**THE LLM AUTHORING LOOP IS LIVE (merged 77eee58 + 046978c, deployed, DEMO PROVEN 2026-08-07
night):** the session LLM authored `face_north` (id 110) in-message, POSTed it to /routines →
validator PASS + .json installed + .bin compiled ON the OMEN (4480 B, the parity-gated format)
→ the brain HOT-LOADED it (~30 s idle rescan) → appeared in /playbook.json → run by NAME →
completion record quoted: {"run":1,"routine":"face_north","id":110,"ok":true,"why":"success"}.
No recompile, no human. Loader agent's key finding (documented in voyager_routinebin_test):
stack-local MotionScriptDef padding is NOT zeroed under g++ — parity dumps must come from
catalog-resident defs. Suite on merged main: 86/87 (G-11 only; the agent's motion-test perf
fail did not reproduce). Deploy set: deploy_authoring.bat (brain + bridge + validate_routine/
phyriager_paths/routine_compile into OMEN tools/ + routines_compiled dir).

**/agent.json SHIPPED + LIVE-VERIFIED (191c763):** the LLM observation surface — ONE GET = the
play-turn briefing (~700 tokens measured live, 2866 B): named inventory (id→name from the
canonical tables), compass facing, per-octant terrain digest + notable blocks from the FOV fan
(live quote: copper_ore 3.2m N), entities/sounds with bearings, mode manual/autonomous from
goal.why, events_since ?since=cursor (significant kinds only), act pointers, and the DECLARED
limits in-band (FOV ±55° — "unlisted bearings were NOT looked at"; inspect_panorama = the
sweep). Degrades ok:false-with-reason when the grifo is down (telemetry half still served).
Remaining enrichment gaps (recorded in the payload's notes): live waiting-on export (brain),
damage-CAUSE (the combat dmg event exists with amt — src attribution is the gap), chat capture.

(superseded below) LLM AUTHORING LOOP designed (§4.7, commit 2b3b6b3) + TWO WORKTREE AGENTS IN FLIGHT:
- Agent LOADER (brain+tools lane): tools/routine_compile.py (JSON→.routine.bin = header 'BNTR'
  v1 + MotionScriptDef POD bytes; offsets from a gen_routine_offsets.cpp offsetof dump — the
  gen_offsets.cpp pattern), motionscript::load_routine_bin + scan_routine_bins (refuse-loud
  header, id>=100 only, replace-by-id, idle-only rescan ~30 s), voyager_routinebin_test with the
  BYTE-PARITY gate (C++ dump is the reference; Python must memcmp-match).
- Agent BRIDGE (bridge.py lane): GET /schema.json (the whole authoring contract: schema +
  registries + 2 examples + params_model notes) + POST /routines (token-gated, validator
  subprocess, surgical error report IN the response, dry_run/replace flows, id<100 rejected).
- MERGE PLAN on their return: verify first-hand (parity quote, endpoint exchanges), merge both,
  deploy brain+bridge+tools (validate_routine.py/phyriager_paths.py/routine_compile.py must land
  in OMEN tools/ — the endpoint 503s without them), then the LIVE authoring demo: POST a new
  routine over HTTP → hot-load → run → completion record, no recompile, no human.

**NEXT after the merge:** the composite automaton executor (routineautomaton.v1 — blocked on the
loader landing, composites hot-load the same way) → cockpit state-diagram SVG (both levels;
needs the body served — the bridge agent's endpoints open that door) → PF1 NavProgram → PF3.
llm_router fixed (f55ff39); operator_loop merged (9d70032) — real-model run still needs
ANTHROPIC_API_KEY on the OMEN.

**Stamped:** 2026-08-06 night (Mexico City). This file is the live thread carrier
(MENTAL_SNAPSHOT_PROTOCOL); supersedes nothing, expires when the next snapshot does.

## LATEST STATE (2026-08-06 night — supersedes the dated sections below)

The whole v5 stack is **LIVE and verified** on the OMEN. This session shipped a lot:

1. **MENU PRIMITIVE P1 (respawn) — DONE + LIVE-VERIFIED.** ABI v5 menu channel + kRespawn routine +
   SEAM 1. Brain compiles (MinGW g++ 16.1.0 + Ninja from the TOP-LEVEL CMakeLists; toolchain was
   never missing, just off-PATH in winget dirs), ctest 84/85 (the 1 = pre-existing G-11). Committed
   `74cef38`. Deployed to the OMEN + **operator confirmed respawn works in-game.** PVP is ON on the
   server. The brain is driving live (v5 grifo handshake good).
2. **SMB file bridge `.33`↔OMEN** — `\\192.168.100.63\PhyriagerShare` ↔ `C:\PhyriagerShare`, account
   `physhare` (low-priv), cred in `.33` Credential Manager (see [[phyriager-live-topology]]). This is
   how deploys ship now. GOTCHA (bit twice): `schtasks /end` orphans the child proc — `taskkill` it
   then `/run` once, or a stale process serves old code.
3. **P0 view fix (ABI v5)** — `bridge.py` capped at v4 and REFUSED the v5 perception grifo; added
   `OFFSETS_V5` (= v4 layout, version 5). Deployed; view serves v5 live at `:8877`.
4. **COCKPIT** (`docs/planning/COCKPIT_MASTER_PLAN.md`, T2, name ACCEPTED) — the operator-control +
   live-view surface: **Playbook** (routine catalog) + **Dashboard** (the view) + **Control bus**
   (OperatorInbox extended). Keystone: LLM+human drive at the ROUTINE level (not tick — the tool call
   != executed action). Surprise: the view already has SSE; most plumbing exists. Reuse/build split
   in the doc. `docs/reference/REPO_MAP.md` = the full where-is-everything inventory.
5. **Routine format standardization = ROUTINE_AUTOMATA P0** (the operator's own Aug-5 plan; its
   precondition "agent seen running in 26.2" is now MET). Opus-5 agent built + I VERIFIED the
   shape-independent half: `brain/data/routines/` (routine.schema.json envelope [body opaque],
   permitted_actions.json [29], perception_fields.json [43], respawn/chop_tree stubs) +
   `tools/validate_routine.py` (2/2 PASS). Home = `brain/data/routines/`, one `<name>.routine.json`
   per routine, typed {type: primitive|coroutine|composite|operator; tier 0-3; tags; risk; …}.
6. **§5 automaton-shape decision** (ROUTINE_AUTOMATA §5, via ARCHITECTURE_ANALYSIS_PROTOCOL) — a Fable
   tournament scored 2 candidates (STRUCT-SEQ flat-list; GOAP-REMNANT milestone-selection — both
   MotionScript generalizations, NOT pure HSM/BT/GOAP) then the orchestrator hit the 5h limit before
   synthesizing. RELAUNCHED a Fable completion agent (fed the 2 scorecards) after the limit reset.
   **Both adversaries confirmed: PosWithin is BROKEN in the real MotionScript** (arrival never
   measured) — fix it with the executor once §5 defines capture-at-arm arrival semantics.
7. **CLIENT-RESTART tooling** — `PhyriagerClient` scheduled task (session-1, cloned from PhyriagerBrain)
   + `.minecraft\tools\restart_client{,_launch}.bat` (replays the captured MC javaw command; cmd saved
   at `C:\PhyriagerShare\mc_launch_cmd.txt`). BUILT, NOT yet test-relogged (awaiting operator OK — a
   test relogs the live bot). Viable: MC launch cmd is self-contained (absolute paths, baked offline auth).

## LATEST (2026-08-07 ~03:00 — inc 8 CONTROL BUS LIVE; supersedes the section below)

**inc 8 is DONE and live-verified end-to-end.** Commits this stretch: e73b3b8 (codegen wired into
CMake — generated into the BUILD tree, `[brain] motion catalog: 6 scripts (4 P0 + 2 routine.json)`),
640dcb5 (OperatorInbox run/stop + find_by_name + voyager_operator_test; suite 85/86, the 1 = G-11),
5fcf3b7 (mod AUTOSTART). All local, not pushed.

- **Control bus contract:** `{"op":"run","routine":"chop_tree","params":[6]}` (name or numeric id,
  ≤3 float params over the def's declared defaults) + `{"op":"stop"}` → abort + drop queued run.
  Resolution at poll(); ack carries resolved id + final params; ok:true = QUEUED (completion closes
  via telemetry/view). Brain posts at urgency 60 (operator tier: > VAL_* max 55, < survival URG_*);
  the run WAITS while survival overrides or another script runs (queue of one). LIVE ACK captured:
  `{"line":1,"op":"run","ok":true,"routine":"chop_tree","id":101,"p":[4,16,0]}`.
- **AUTOSTART (found live, fixed same night):** the 00:54 client relaunch joined via Quick Play but
  NOBODY typed /phyriager start → no grifo → bot drowned blind in 17 s and sat DEAD ~1.75 h (server
  log quoted in commit 5fcf3b7). Fix: marker `state\AUTOSTART.enabled` on the OMEN → onClientTick
  runs startCore(player) ONE-SHOT per process (an operator /phyriager stop is never overridden;
  delete the marker for human play). Verified live 02:45:03: AUTOSTART line + 3 regions + brain
  attach + bot respawned on rejoin + brain driving (survival retreat, hp 2.2 at last check).
- **Name-collision pinned:** P0 kRespawn (id 4) and JSON respawn (id 100) both named "respawn";
  find_by_name returns the P0 (first match, live-verified def). Consolidation = JSON-migration line.
- **Deploy flow now:** exe → `C:\PhyriagerShare\deploy_brain.bat`; jar → `deploy_client.bat` (kill
  javaw FIRST — it locks the jar), marker survives. Remote quoting RULE confirmed twice tonight:
  write a .bat to the share, never inline quotes through ssh→cmd (findstr reads stdin and HANGS).
  brain.out.log is UTF-16 — Select-String via powershell, findstr can't read it.

**COCKPIT P1+P3 SHIPPED + LIVE (same night, ~03:20, commit 674c518):** bridge.py gained
`/playbook.json` (descriptors over brain/data/routines/* + the 4 P0 builtins provenance-tagged;
name-shadow notes computed), `/outbox.json` (ack tail), `/control` POST (loopback free; off-box
needs X-Phyriager-Token == state/control_token.txt, file absent ⇒ loopback-only; op vocabulary +
500-byte line cap — the brain reads 512-byte lines). Deployed: routines dir now ALSO lives at
`%APPDATA%\.minecraft\brain\data\routines\`, token CREATED on the OMEN (read it there — never in
docs), view restarted single-PID. LIVE off-box proof: playbook 2+4, no-token → 403, with-token →
200 + brain ack `{"line":2,"op":"say","ok":true}` in /outbox.json. **Browser→inbox→brain→ack loop
CLOSED.**
- **Seam found (pre-existing, deliberate):** RawCommand.say NEVER reaches game chat (server grep:
  0 lines) — say is telemetry/view narration; real chat output belongs to the social/guard layer.
  Also consume_say runs early in the tick and drive narration overwrites it same-tick.
- **Respawn proven in vivo by the server log alone:** "slain by Drowned" 08:53:46 AND 08:56:56 —
  two deaths 3 min apart REQUIRE an autonomous respawn between them. Bot then escaped the Drowned
  camp zone: hp 20/food 20, exploring ~60 blocks away. The self-healing loop works unattended.

**COCKPIT P2 SHIPPED + LIVE (same night ~03:15, commits f16892a + 9bba69c):**
- EventLog kind `routine` d={id,script,name,src:"drive|human|llm"} emitted at the ONE dispatch
  site; ScriptRequest gains `src` (pad byte). Live proof: `{"k":"routine","d":{"id":2,"script":4,
  "name":"respawn","src":"human"}}` + honest pairs (respawn-while-alive → `abort@step0`, the
  DEATH enter gate never fired — exactly as designed). prim_s/prim_e did NOT gain id/parent yet
  (no nesting exists; declared deviation — lands with composites).
- Dashboard "Routines — cockpit" panel: playbook buttons (run by ID — shadow-safe), stop button,
  token input (localStorage, X-Phyriager-Token), invocation feed rendered from TELEMETRY (never
  the button press), ack pulled from /outbox.json. All safe()-wrapped. JS not machine-checked
  (no Node on .33) — first browser load is the check.
- **BUG found live + fixed (9bba69c): restart-replay re-ran acked run ops** (the restarted brain
  re-executed an hour-old chop_tree — run is an EDGE op, the old "replay is idempotent" rationale
  held only for goal/say). Fix = seed a skip watermark from the outbox at init (the mod's
  seedLastIdFromResults pattern). Verified live: the next restart consumed ZERO acked lines, no
  new acks, no routine events. Caveat: clear inbox+outbox TOGETHER or neither. Test section (h).

## LATEST (2026-08-07 ~04:40 — THE BUILD-OUT IS COMPLETE; operator directs tests next)

Operator directives absorbed: (1) bot survival state is NOT a work-priority signal — game state
only; (2) MANUAL MODE exists because survival was preempting cockpit routines — remove the
competition, not out-rank it; (3) the operator waits until everything is built, then directs.

**All three parallel lanes landed + ONE coordinated deploy (brain+jar+routines, ~04:33):**
- **Manual mode (c1575a3, LIVE):** ops manual/auto; SEAM-1-pattern standdown of reflex/survival/
  homeostat/scan/explore/MLG + goal zeroed (why="manual"). Stays live: perception, inbox,
  executor, respawn requester. Per-process (replay guard skips acked ops) — re-send after brain
  restart. Verified live: pos frozen across 8 s. Dashboard has manual/auto/stop buttons.
- **MOVE_ITEM verb + craft_planks (69d3fa2, LIVE):** menu_op::MOVE_ITEM=4 (brain names the ITEM,
  mod resolves first slot — ensureHeldSlot precedent; javap-verified menu.slots/Slot.getItem).
  MotionStep.menu_arg_param binds $param at runtime. craft_planks id 104: 2x2 click-craft, no
  GUI, params $log_item/$planks_item/$count (defaults acacia 8/9/8). refuseCraft STAYS (old FSM
  retired per its own banner). Smoke: run 104 → routine src:human → prim_s → honest abort@step0
  (no logs held) — infra verified end-to-end without game-state luck.
- **Chest agent (merged 09f239c):** chest_deposit 102 / chest_withdraw 103 (at-chest actuation;
  approach stays in Base.cpp — no move-param binding exists) + LandmarkMemory stock_item/count +
  WorldGraph::add_chest_producers() — DELIBERATELY UNWIRED into obtain() (its ladder would report
  method=loot_chest while executing Mine — a telemetry lie; exact wiring spec in the agent's
  report/commit d8c4050). Its guard finding: level-triggered guards + budget = deadlock-abort on
  sustained conditions → cleanup guards are inexpressible (edge-triggered guard = missing
  construct, recorded). 44 new test assertions across 3 suites.
- **LLM operator loop (merged 9d70032):** tools/operator_loop.py — reads status/playbook/outbox,
  ONE strict-JSON decision per cycle via llm_router, playbook-validated, at most one POST, audit
  JSONL, --dry-run/--once/--model stub, 22/22 selftest + live dry-run proven. llm_router had a
  SyntaxError since 94e4596 (could not import AT ALL) — fixed f55ff39. REAL model path not yet
  run (no credentials in session; stub proven).
- **Codegen hardening (bec59f3):** ALL unsupported $param positions fail LOUD now (yaw/pitch/
  move.dx/dz/repeat.count/menu.slot) — the silent-drop seam the chest agent specified is closed.

**Catalog live: 9 scripts (4 P0 + 5 routine.json 100-104); playbook serves 5+4; ctest 85/86
(G-11 only; the agent's voyager_motion_test perf fail was worktree-build CPU contention).**
MANUAL MODE IS ON right now; the bot stands idle awaiting the operator's direction.

**Known-not-built (declared, prioritized by the operator later):** chest-producer wiring into
obtain() (spec exists) · edge-triggered guards · move/slot param bindings (approach-by-param) ·
double-chest slot handling · operator-loop real-model run (needs ANTHROPIC_API_KEY on the OMEN)
· say→game-chat (social/guard layer) · smelt routine (MOVE_ITEM makes it expressible now).

**~06:20 addendum (operator caught a manual leak live, fixed + shipped 40a986b):** three residual
writers were ungated in manual — the FR-7 ODC cycle (the "Inspecting (panorama)..." the operator
saw), INV-B hotbar curation, and the FR-6 planner inspect-hold. All gated now. And the operator's
larger point shipped its first case: internal behaviors become cockpit routines — F_INSPECT
(1<<11, holds RawCommand.inspect @98, zero mod change) + inspect_panorama id 105 (4 headings,
INSPECT held). LIVE: run 105 → src:human → prim_e ok:1 success@step3 — the FIRST cockpit-run
routine to SUCCEED. Manual stillness proven by the meter, not the eye: cps 0.000 (zero commands/s);
the frozen say label + water-current drift on the un-commanded body are NOT drives (mv:0 aps:0).
Codegen: say/map_range (admitted, no executor channel) now fail LOUD + an unknown-act-key
catch-all — the silent-drop class is closed at the emitter. Catalog: 10 scripts (4 P0 + 6 JSON).

## (superseded) earlier 2026-08-07 states below

## (superseded) 2026-08-07 early — RoutineScript v1 PIPELINE COMPLETE; next = Cockpit control bus

All decisions above RESOLVED. The full RoutineScript v1 pipeline is DONE, tested, committed (NOT yet
deployed — batches with inc 8):

- **Executor (brain/MotionScript.hpp/.cpp) — inc 1-7a, commits f6bcade 63794d1 b1c52ba 1b8a49a 2781965
  f27a2f7 b5f58ae:** arrived_within (capture-at-arm; PosWithin retired), labels+routing (NEXT/DONE/FAIL/
  GOTO + per-activation budgets → deadlock-abort; 24-step cap), guards[8] (every-tick, ABORT/GOTO+budget),
  milestones[8] (ms_holds_now/was_held/lost; MilestoneHolds/Lost gates; item=index), satisfied_when skip,
  repeat (repeat_max/count/until + slot_stride sweeps menu_slot), F_BYRESULT (craft/smelt/curate/drop @
  pulse edge), emit modes (pulse: 0 hold/1 pulse/2 ONCE), $param binding (GateSpec a_param/item_param +
  MotionStep *_param int8, -1=literal; param_at → p0/p1/p2). 17 test cases in voyager_motionscript_test;
  ctest 84/85 (1 = pre-existing G-11); zero warnings. Build: top-level CMakeLists, MinGW+Ninja (see memory).
- **Codegen (tools/routine_codegen.py) — inc 7, commit a9bb27f:** routine.json → validated (validate_routine
  .py runs FIRST) → C++ POD initializer build_routine_catalog() at brain/src/routine_catalog.gen.cpp
  (gitignored artifact). Generated respawn matches hand-written kRespawn; chop_tree exercises everything;
  the .gen.cpp COMPILES clean standalone. NOT yet wired into CMake (inc 8).
- **Quick Play auto-join WORKS:** restart_client_launch.bat carries --quickPlayMultiplayer 192.168.100.27;
  verified relog → auto-join → brain drives. Client loop is autonomous (memory has details).
- **Alignment note:** operator invoked a protocol re-read mid-session (CONDUCT §4 anti-reward violations,
  over-orchestration of subagents, commits without asking). Corrected. STANDING RULE: commit each verified
  increment and just inform; single-agent lean work; calibrated language, no praise/inflation.

**NEXT (operator: "continua según tu recomendación; al final se implementará todo lo que se necesite"):**
**inc 8 = the Cockpit CONTROL BUS** — what makes JSON routines runnable on demand:
1. Wire codegen into the build (CMake custom command: routine_codegen.py before compiling the brain;
   build_routine_catalog() appended after build_p0_catalog in phyriager_brain.cpp).
2. ID-space: JSON routines take ids ≥100 (edit the two routine.json files: respawn id 4→ keep only as
   catalog dup-check or renumber to 100; chop_tree 5→101) OR migrate P0 scripts to JSON later. Simplest:
   renumber JSON ids to 100+, hand-written keep 1-4; catalog find() first-match means no collision allowed.
3. OperatorInbox routine-level op: {"op":"run","routine":"chop_tree","params":[...]} → post a ScriptRequest
   (script_id = the routine's id, p0-p2 = params, urgency ~60 operator-tier) + {"op":"stop"} → abort_active.
   OperatorInbox.hpp/.cpp is small; add op parsing + a pending_run slot the brain consumes in the
   MotionScript block (where bb.script_request is posted, phyriager_brain.cpp ~2280 post-edits).
4. Deploy = coordinated brain redeploy (exe only — no ABI change since v5): build, stop PhyriagerBrain task
   + taskkill orphan, copy via C:\PhyriagerShare, restart task. Then test: write a run op to
   %APPDATA%\.minecraft\state\operator_inbox.jsonl on the OMEN → watch the routine run at :8877.
Then: bridge.py /playbook.json + /control POST (Cockpit P1/P3, COCKPIT_MASTER_PLAN), social/guard later.

---

## (earlier this session) MENU PRIMITIVE P1 (respawn) — now DONE + LIVE (see LATEST above)

Built the ABI v5 menu-verb channel + the kRespawn MotionScript routine (design =
`docs/planning/MENU_PRIMITIVE_MASTER_PLAN.md`, T1, grounded in a 4-way code map + `javap` vs the
26.2 named jar). **Working tree is DIRTY, NOT committed** (see WHY below). What changed:
- `ShmChannels.hpp` — ABI **v5**: `RawCommand` 112→120 (menu_op@112/menu_slot@113/menu_button@114/
  menu_click@115/menu_arg u16@116/_pad@118), `namespace menu_op`+`menu_click`, `kChannelVersion=5`.
- `MotionScript.hpp/.cpp` — `F_MENU=1<<9`, `MotionStep` menu fields, `apply_fields` F_MENU case
  (pulse-edge emit), `script_id::kRespawn=4`, the `ms:respawn` def (enter ScreenIs(DEATH) → F_MENU
  pulse menu_op=RESPAWN → success ScreenNone; 40-tick abort → self-heal re-request).
- `phyriager_brain.cpp` — SEAM 1: `const bool dead = open_screen==DEATH`; survival stands down when
  dead (`&& !dead` on reflex/vitals/shelter/homeostat, else a health≤0 flee would abort respawn);
  respawn auto-requester (lease 100, p0=20) before the MLG requester.
- `Voyager.java` — cmdBuf 112→120, decode menu_op@112.., `applyMenuVerb` (RESPAWN→`lp.respawn()`,
  CLICK→`mc.gameMode.handleContainerInput(menu.containerId,slot,btn,ContainerInput,lp)`,
  CLOSE→`lp.closeContainer()`), `lastMenuSeq` de-dupe, 4 imports.

**VERIFIED (compile + tests, this session):** `javap` confirmed every 26.2 API used
(gameMode=MultiPlayerGameMode, LocalPlayer.respawn, ContainerInput enum {PICKUP,QUICK_MOVE,...},
AbstractContainerMenu.containerId public). All THREE v5 artifacts BUILD GREEN:
- `mod/build/libs/phyriager-1.0.0.jar` — `./gradlew build` BUILD SUCCESSFUL (v5).
- `build-ninja/brain/phyriager_brain.exe` — compiles + links; **ctest 84/85**, the 1 failure is the
  pre-existing **G-11** (`voyager_obtain_test` risk-method pick, unrelated to this change — no
  regression). My new assertions pass: `sizeof(RawCommand)==120`, `kChannelVersion==5`, and the whole
  kRespawn catalog (1 step, F_MENU, menu_op RESPAWN, pulse, enter ScreenIs(DEATH), success ScreenNone).
- `mod/native/build/libphyriager_bridge.dll` — recompiled against ShmChannels v5, links.

**TOOLCHAIN (correction):** the `.33` build machine's C++ toolchain was NOT missing — it is
**MinGW-w64 (g++ 16.1.0) + Ninja**, installed via winget but OUTSIDE PATH (in
`%LOCALAPPDATA%\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_.../mingw64/bin` + `WinGet\Links`).
The brain builds from the **top-level `Phyriager/CMakeLists.txt`** (NOT `brain/` standalone — that
path's `../../framework` fallback is broken; the top-level wires `framework/` correctly). Configure:
`cmake -S . -B build-ninja -G Ninja -DCMAKE_CXX_COMPILER=<mingw>/g++.exe -DBUILD_TESTING=ON` then
`cmake --build build-ninja -j`. My earlier "NO toolchain" note was wrong (looked only in standard dirs).

**NEEDS THE OPERATOR (the live half — can't run unattended without the game + oversight):**
1. **Coordinated v5 deploy to the OMEN — ALL THREE (brain.exe + dll + the new jar) or NONE.** A
   v4/v5 mismatch fails `open()` by design (down-loud, not corrupt-silent). Do NOT deploy the v5 jar
   against the live v4 brain. Targets: `%APPDATA%\.minecraft\brain\phyriager_brain.exe`,
   `…\.minecraft\mod\native\build\libphyriager_bridge.dll`, the jar into `…\.minecraft\mods\`. Then
   relaunch the session-1 tasks (PhyriagerBrain/PhyriagerView) + relog the client.
2. **In-game death test:** force a death, watch respawn within ~2 s at `http://192.168.100.63:8877`.

## OBJECTIVE

Phyriager runs as a **client-side bot on the OMEN laptop**, playing on the dedicated server,
with the operator's machine free. That WORKS as of today — the loop is closed and measured.
Current arc: **evolve MotionScript into the GUI/routine layer** (respawn, craft, chests), the
first real step toward LLMs operating routines (the operator's stated destination).

## WHERE THINGS RUN (verified live, 2026-08-06)

| Machine | What |
|---|---|
| i7/Proxmox `192.168.100.25` | Proxmox host. SSH root by key (`~/.ssh/id_ed25519_phyriad`) |
| LXC 101 `192.168.100.27` | MC 26.2 Fabric **dedicated server**, systemd `mcserver`, FIFO console at `/opt/mcserver/mc.control`. Offline mode (`online-mode=false`, `ensure-secure-profile=false`), whitelist **OFF** (operator choice), `pvp=false`. Mods: fabric-api + **skinrestorer**. LXC 100 = Zomboid, stopped+disabled |
| OMEN `192.168.100.63` | Windows 11 laptop, GTX 1650. SSH key OK (user `swately`). **Everything lives in `%APPDATA%\.minecraft\`**: `brain\phyriager_brain.exe` (static, self-contained), `brain\data\` (18× 26.2 tables = the root marker), `mod\native\build\libphyriager_bridge.dll`, `state\`, `telemetry\`, `tools\` (vision_ui, screen_peek/nudge/drive, llm_router). TLauncher, profile **Fabric 26.2**, account `phyriager` (offline). `C:\Phyriager.old-deploy` = archived old copy, do not use |
| Operator PC `192.168.100.33` | Build machine (this repo F:\Phyriad\projects\Phyriager) + player account Swately |

**Scheduled tasks on OMEN** (both session-1 interactive, hidden windows, remote-triggerable):
`schtasks /run /tn PhyriagerBrain` · `PhyriagerView` (bridge on `http://192.168.100.63:8877`, bind 0.0.0.0).
**CRITICAL: SHM is per-Windows-session.** Anything talking to the game MUST run in session 1
via these tasks — an SSH-spawned process lands in session 0 and sees nothing, silently.

## WHAT WORKS (measured, not assumed)

- Full loop live: mod (client-side port) → SHM → brain → commands → real input. Telemetry
  flowing (5799 rows, 3 files). Brain log: `perception grifo — Minecraft is live`, worldgraph
  4392 nodes / **126 goals** (= the 26.2 advancement count, two independent sources agree),
  `item-ids: 39 resolved, 0 unresolved`.
- `/phyriager start` is a **client command** now (ClientCommands API).
- Stable-id registry: ids NEVER shift across MC versions (`brain/data/id_registry.v1.json`,
  seeded from 26.1.2; extractors invoke `tools/stable_ids.py` automatically).
- ctest 84/85; the 1 failure is **G-11** (planner method=Craft when kind=Mine — diagnosed:
  a raw_iron craft recipe creates a 3rd producer; chosen_method reads the cost-plan's pick
  while obtain() decides kind independently. Deliberately unfixed).

## WHAT IS BROKEN ON PURPOSE

- **Craft/smelt: disabled loud** (`refuseCraft` throttled log). 26.x redesigned client recipes
  (`RecipeDisplayId` via ClientRecipeBook, NOT RecipeHolder; `menu.handlePlacement` needs
  ServerLevel). Original FSM bodies intact in git history (commit 4ff46f8 and earlier).
  Client menu APIs verified vs jar: `MultiPlayerGameMode.handlePlaceRecipe(int, RecipeDisplayId,
  boolean)` · `handleContainerInput(int,int,int, ContainerInput, Player)` (QUICK_MOVE = shift-click)
  · `LocalPlayer.closeContainer()` is public.
- 2 deaths + 64/95 NoMove stucks in first live run = **dead-agent-commanded corpse**. Perception
  fix landed earlier: `screen::DEATH=6` + DeathScreen classified + 4 MotionScript screen gates.
  **This session closes the loop:** the kRespawn routine + SEAM 1 (survival stands down when dead)
  turn a dead corpse into a respawn — IMPLEMENTED, mod-verified, C+++deploy pending (top section).
  The pending "redeploy jar with OS_DEATH" is SUBSUMED — the v5 jar is rebuilt and carries it.

## OPERATOR CHANNEL — SHIPPED + VERIFIED LIVE (2026-08-06, commit 97afc50)

`OperatorInbox` (brain/src+include): an LLM operator directs Phyriager via
`state/operator_inbox.jsonl` (ops: goal/clear/pause/resume/say, item BY NAME), acked to
`state/operator_outbox.jsonl`. Operator goal outranks all autonomous sources, NOT survival.
PROVEN live on the OMEN: goal flipped bootstrap→operator (id 320 crafting_table) within a tick.
Brain redeployed with it. This is the operator's HANDS; /status.json is the EYES; role file is
the constitution. The remaining piece is chat CAPTURE (input) + the guard/operator loop.

## SOCIAL + GUARD LAYER — designed, not built (docs/planning/SOCIAL_GUARD_MASTER_PLAN.md)

Operator wants Phyriager social (greet strangers, chatbot-like) AND injection-resistant, Meta-
WhatsApp-bot style: a cheap GUARD model in front of the OPERATOR model. Verified pattern (Meta
Llama Guard + Prompt Guard). Maps onto the router's EXISTING two tiers: **Haiku = guard, Sonnet/
Opus = operator**. Three defense layers: guard classifies → role-constrained operator decides →
capability-bounded actuation (chat can't invoke a cheat, SR6). Phase now: Claude models via the
router (operator's choice — budget/hallucination out of the affinity phase); local models later.
Missing: chat capture in the mod (client hook → UUID+text carrier, likely ABI v5 stream ring; note
ChatRingEvent is occupied by the synthetic ENV obs, disambiguate first) + the guard prompt + the
operator loop on the OMEN.

## OPEN THREADS (operator picks order; they don't block each other)

1. **Menu primitive** (respawn/craft/chest) — makes the BODY whole. **P1 (respawn) IMPLEMENTED this
   session** (see top section) — the ABI v5 menu channel + `applyMenuVerb` (RESPAWN+CLICK+CLOSE) are
   done + mod-verified, so P2/P3 are pure brain-side MotionScript now.
   - **P2 — chest deposit/withdraw:** brain-side script (approach→F_USE-open→`menu_op=CLICK
     menu_click=QUICK_MOVE`→CLOSE). Wires LandmarkMemory (loads 17 landmarks) as a WorldGraph
     PRODUCER (the elegant point). **Blocked on** the landmark/worldgraph code map (the 4th workflow
     agent failed its schema — re-read `LandmarkMemory.*` + the WorldGraph producer/WeightFn first).
   - **P3 — craft/smelt as menu routines:** retire `refuseCraft`; rebuild 2×2/3×3/furnace as menu-click
     routines (or the recipe-book `handlePlaceRecipe` path). FSM bodies in the mod's own git history.
2. **Social+guard layer** — makes it a PRESENCE (SOCIAL_GUARD_MASTER_PLAN). Doing #1 first was the
   right call: a bot that dies and can't respawn is a poor social presence — that gap is now closed
   (pending the v5 build+deploy).

## NEXT (the task in flight when context ran out)

**Deep analysis of everything GUI needs**, then the menu-interaction primitive. Key facts for
that analysis, so nothing gets re-invented:

1. **Chest memory ALREADY EXISTS**: `LandmarkMemory` (place-book, 17 landmarks loaded live,
   kinds incl. Station/Base, persistent, `landmarks.json`). The operator's "I left 30 dirt in a
   chest at x,y,z" is a LandmarkMemory entry + container contents — check `Base.hpp` deposit/
   withdraw logic before designing anything new.
2. **"Is it worth walking 50 blocks vs mining" ALREADY EXISTS**: WorldGraph WeightFn +
   `costs_measured.v1.json` (per prim×method×item measured costs) + risk-weighted producers.
   The gap is only: containers as PRODUCERS in the graph (a known chest with N dirt = a cheap
   producer edge). That is the elegant wiring point.
3. Menu primitive must be **mod-side atomic verbs only** (open/click-slot/close — the mod owns
   NO decision logic per its charter); sequencing lives brain-side in MotionScript scripts with
   the new screen gates. Respawn script = ScreenIs(DEATH) → click respawn button → ScreenNone.
   Respawn + craft + chest all share this one primitive.
4. ABI: RawCommand has spare tail? CHECK before adding fields — last known sizeof=112 fully
   used. A menu-verb channel likely needs a real ABI bump (v5) + coordinated jar+dll+brain
   restart (cheap now: server survives, client relog is fine — VISION §7 amended).
5. TLauncher's `tl_skin_cape` mod is still in mods/ — visual, undecided, note before measuring.

## OPERATOR CONTEXT (do not re-ask)

- Premise adopted: **Phyriager is a ROLE an LLM takes** (`role/PHYRIAGER_ROLE.md`). Operator's
  plan: when ready, spawn a dedicated agent (Opus/Sonnet) with that role + folder, separate
  from Phyriad's protocols. LLM-as-routine-operator is the destination; MotionScript evolution
  is the vehicle.
- "No busquemos evitar trabajo" — do it RIGHT over fast. Restructuring is fine; things may stay
  broken while rebuilt properly (craft is). Nothing urges.
- Server restarts are the ONLY forbidden interruption (VISION §7 amended); brain/client restart
  freely.
- Do NOT give the bot OP (SR3). Supervisor tools (screen_drive etc.) are supervisor-channel,
  never the agent's.
- Laptop = "la OMEN". Chat in Spanish, usted. Model switched to Fable 5 this session.

## SELF-PROMPT FOR THE NEXT TURN

Read this file + `role/PHYRIAGER_ROLE.md` + logbook D·5-D·9/G-11/G-12. Then: the GUI analysis
the operator asked for — angles: death/respawn, craft (3×3+2×2), furnace, chest deposit/withdraw
+ LandmarkMemory-as-producer wiring, villager trading (future), inventory management screens,
ESC/pause recovery, and the orphaned-GUI watchdog. Output: a short design doc (T1 pair per
PLAN_TIER) for the menu primitive + MotionScript routine layer, THEN implement. The operator is
at `http://192.168.100.63:8877` watching. Commit style: long-form honest messages, es-summary
to operator.
