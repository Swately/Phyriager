# Phyriager — session handoff / checkpoint (2026-05-30) — HISTORICAL

> **⚠ THIS DOCUMENT IS A DATED SNAPSHOT, NOT CURRENT STATE (banner added 2026-08-02).**
>
> It records where the project stood between 2026-05-30 and 2026-06-03 and is kept because
> it is the honest record of that stretch — the negative-coordinate truncation bug, the
> night-survival arc, the reasoning behind decisions that still shape the code. **Do not
> follow its instructions.** Much of what it describes has since been superseded:
>
> - **Architecture.** It assumes singleplayer with an integrated server. Phyriager is moving
>   to a network client that connects to a dedicated server like any other player.
> - **Game version.** It targets MC 26.1.2. The target is now **26.2**.
> - **Paths.** Every `G:/phyriad`, `G:/Phyriager` and `F:/phyriager` path in it is dead. The
>   code no longer contains absolute paths at all — everything derives from the running
>   executable (`brain/include/voyager/ProjectPaths.hpp`).
> - **Compute.** The split-GPU topology and the local Ollama models it describes no longer
>   apply; the LLM layer goes through `tools/llm_router.py`.
> - **Identity.** The "surpass Voyager" / paper framing is retired.
>
> **For current state read, in this order:** [`VISION.md`](VISION.md) (the governing
> contract) → [`../README.md`](../README.md) → [`planning/SERVERBOT_MASTER_PLAN.md`](planning/SERVERBOT_MASTER_PLAN.md)
> (the live plan and its gates) → [`PHYRIAGER_LOGBOOK.md`](PHYRIAGER_LOGBOOK.md) (what is
> measured versus assumed).

A self-contained snapshot for continuing the work in a fresh session. Read this
first, then `PHYRIAGER_CANON.md` (the identity/pillar layer — what each Phyriager
subsystem is and is not, the 3-layer perception model, the honesty contract),
`PHYRIAGER_DOGMA_EXTENSION.md` (Phyriad's 21 dogmas extended into Phyriager),
`PHYRIAGER_FR.md` (the FR registry — incl. FR-4 perception cortex / Vista-1),
**`PHYRIAGER_LOGBOOK.md`** (the evidence + failures + changes + decisions + the **documentation
protocol** — the honest, reproducible record; READ it to know what is measured/proven and HOW every
finding/failure/fix must be logged), and the live memory.

## ⏸ CONTINUATION — 2026-06-03 (READ THIS FIRST — supersedes the 05-31 sections below)

Branch `phyriager/time-honesty-and-locomotion`. Huge arc since 05-31, all committed.

**Built + committed since 05-31:** OBTAIN (WorldGraph plan executed: descend→mine→smelt→craft),
mining-nav (dig-aware A* in `LocalNav`), CONSTRUCTION (`BuildPlanner` + BUILD-B brain wiring + scaffold-
teardown fix), survival DRIVES homeostat (light/air/footing/exit/rest), the **LIGHT INSTINCT** (validated
live), INVENTORY-utility (load drive + obtain self-limit + hotbar curation), INSTRUMENTAL ESCALATION
(`ProgressWatchdog` + `local_nav_escape` + `arb::URG_UNBLOCK`), MICRO-PATH nav (`local_nav_micro` reach-
aware + mod NAV-C reach/aim mining gate).

**THE root-cause fix (commit `c648b8f`):** negative-coordinate TRUNCATION in `LocalNav` — `static_cast<int>(px)`
truncates toward 0, but the mod's localmap origin floors toward −inf → at negative coords the agent's cell
was off-by-one INTO the adjacent wall → instant no-path before any nav → **this is why the agent never
mined for days**. Fixed with `std::floor`. After it: mining works (attack 0→147), descent reaches Y57→Y50.
Newest commits: `3f1dc43` (UNBLOCK gated to `can_see_sky==0` so it stops blocking night shelter on the
surface), `d0b40e8` (interim guarded straight-down descend + follow_step jump fix + micro-step dig-wins-
when-closer), `c648b8f` (the floor fix).

**OPEN BUGS / next work (priority order):**
1. **NIGHT issue (operator-flagged, REAL):** the agent doesn't advance at night + dies on HARD. NOT a
   perception/lighting bug — the FOV ray is geometric (`RAY_MAX=96`, not light-gated; localmap has no
   light gate either). Most likely night-survival behaviours interfering with explore (shelter latch /
   bed recall / low-health retreat) + the honest entity-visibility gate (`getMaxLocalRawBrightness<4` →
   can't SEE the mob → `mob:none` while beaten → no flee → killed). NEEDS proper diagnosis of the
   `is_day`-dependent code paths. (Two self-corrections today: I wrongly said "explores cleanly" then
   nearly wrongly confirmed "it's the lighting" — measure, don't assume.)
2. **TOPOLOGY TRAP in nav:** the explore/B1-nav CIRCLES against hazards (water/cliff) instead of escaping
   the pocket — the real "navigation broke" the operator saw. Day=explores outward; night=circles+dies.
3. **DESCENT `dig=0` anomaly (UNRESOLVED):** `local_nav_micro` returns a WALK for an adjacent STONE floor
   where it should DIG (measured via DIGNAV-DIAG, root not found by reading). The interim direct straight-
   down in `run_dig_nav` works BUT is unsafe (dug into unseen water → agent drowned). Proper fix = a
   see-ahead STAIRCASE + resolving the `dig=0`.
4. Harsh bootstrap spawn (snowy/desert, no trees) → needs to explore to a forest; can't shelter (no blocks).

**ARCHITECTURE discussed (not built):** a multi-Opus SUPERVISORY panel with disjoint/adversarial roles for
RIGOUR (not reactivity — Opus latency is fixed; parallelism buys coverage, not lower latency). Reactivity
lives in the fast layer (qwen internal + C++ brain). Spawn ON-DEMAND for hard diagnosis, not continuous (cost).

**RELAUNCH to resume live:**
- MC: operator launches the Prism instance `Fabulously Optimized(1)` + `/phyriager start`. Game is on HARD.
- Ollama: 1080 Ti `:11435` — `qwen3:latest` planner + `qwen2.5vl:3b` VLM. Env: `OLLAMA_HOST=127.0.0.1:11435`
  `OLLAMA_MODELS=G:\models` `CUDA_VISIBLE_DEVICES=1` `CUDA_DEVICE_ORDER=PCI_BUS_ID`; `ollama serve`. (MC on the 4090.)
- Brain: `G:/phyriad/build-voyager/phyriager_brain.exe` with `PHYRIAGER_OLLAMA_MODEL=qwen3:latest`
  `PHYRIAGER_OLLAMA_ENDPOINT=http://localhost:11435/api/chat` (no `PHYRIAGER_BUILD_STRUCTURE` = mode-A iron;
  set it `nether_portal` for the BUILD-B test). Rebuild: `cmake --build build-voyager`.
- Dashboard: `python -m http.server 8777 --directory G:/phyriad/apps/voyager_agent` →
  `http://localhost:8777/tools/mindview/phyriager_mind.html` (reads `tools/mindview/phyriager_mind.json`, ~2 Hz).
- Deployed jar `phyriager_mod/build/libs/phyriager-1.0.0.jar` (60668 B, NAV-C) is in the Prism mods folder.
- Supervisor's PERCEPTION = the dashboard JSON + the brain stderr (background task output). Throttled
  diagnostics in the brain: `DIGNAV-DIAG`, `ESCAPE-DIAG` (localmap dumps).

**DISCIPLINE NOTE:** today had too much live-thrashing (rebuild→relaunch ×8) against the measure-first rule.
Prefer: measure → diagnose → surface a 2-line plan → ONE change → verify (`ctest -L voyager`) → commit.
NEVER trust attributed "verified" — re-run first-hand.

---

## Session update — 2026-05-31 (Vista-2 real vision + production client) — READ THIS FIRST

A major arc since the 2026-05-30 checkpoint below. Detail lives in the FR docs; this is the
orientation. **The "Open frontier" list further down is partly SUPERSEDED — trust this + the FRs.**

- **Vista-2 (FR-PHYRIAGER-5) — real-pixel vision is LIVE end-to-end.** The agent SEES the real
  rendered game: in-engine capture (256×256 RGB) → `frame.v1` SHM (`ipc::ShmRegion`, REUSED — no new
  Phyriad primitive; the 4096 POD cap is ring-only) → the brain's `FrameTap` → a VLM. A live
  `qwen2.5-vl` reads a real Minecraft frame ACCURATELY at 256² ("desert, cacti, water left, blue sky").
  Slices: 5a transport (done; measured 0 seqlock retries → ShmRegion suffices), 5b GL capture (done —
  `Screenshot.takeScreenshot`, because MC 26.1.2 dropped legacy GL; `5b-perf`=a `GpuDevice` upgrade,
  deferred, FPS fine), 5c→**backend B** (in flight), 5e adaptive perception SCOUT/INSPECT (designed).
- **Backend B (analysis architecture — FORCED by a model limit).** A single VLM that SEES *and*
  tool-calls is impossible — `qwen2.5vl` in Ollama has NO tool support (tools-only AND tools+image →
  HTTP 400). So: the **VLM describes** (vision, no tools — works) → a text scene-digest injected into
  the **8b text planner's** observation → the planner (reliable tool-calls) reasons + acts. 5c is being
  reworked to this (VLM-describe worker → `vision:` digest; backend-A image-into-planner-request removed).
- **Production client — `runClient` ABANDONED.** The agent runs in a real **Prism Launcher** instance
  (MC 26.1.2 + Fabric): the built mod `F:/phyriager/build/libs/phyriager-1.0.0.jar` in the instance
  `mods/`; the dll loads from its default `F:/phyriager/native/build/libphyriager_bridge.dll`. Perf mods
  kept: **Sodium + Lithium + FerriteCore** (+ Fabric API **≥0.150.0** — required by the capture's
  `LevelRenderEvents`); all visual/shader mods + input/screenshot conflicts (controlify, fabrishot,
  dynamic-fps) DISABLED — the agent must see vanilla MC. **Frame capture coexists with Sodium (validated).**
- **Compute topology (measured, CRITICAL).** You CANNOT run an LLM on Minecraft's GPU — MC saturates it
  (100% util) and starves any co-resident model EVEN FPS-capped (the 14b and the 8b both timed out /
  ~1 tok·s⁻¹ on the MC-4090). So **MC → 4090 (FPS-cap 60); LLMs → the FREE 1080 Ti `:11435`**. Backend B
  fits both: `qwen2.5vl:3b` (~3 GB) + `qwen3:8b` (5.2 GB) = 8.2 GB / 11 GB. Two Ollama servers (4090
  `:11434`, 1080 Ti `:11435`), `OLLAMA_MODELS=G:\models`. The brain's planner model+endpoint is
  **env-configurable**: `PHYRIAGER_OLLAMA_MODEL`/`_ENDPOINT` (+ backend B adds `PHYRIAGER_VLM_MODEL`/`_ENDPOINT`).
- **FRs + canon authored this arc:** FR-3 (routine library + **catalog**-based agency — the brain selects
  routines at will, §6), FR-4 (Vista-1 cortex — BUILT, with an explore-only gather gap, §4 as-built),
  FR-5 (Vista-2, §5). CANON **principle 8 (agency + transparency)**; `PHYRIAGER_DOGMA_EXTENSION.md`
  (the 21 dogmas). Honesty landed: **#0** craft-visible multi-tick FSM, **#2** table-accounting,
  **transparency narration** (goal/verdict/cortex routing now post to chat).
- **Known blockers (facility/logic, NOT perception):** (a) **chop-precision** — gather aims at a
  *remembered* coord, misses the log trunk → VERIFIER-Fail loop, blocks GET WOOD; (b) **table-craft
  insufficient-planks** — the 2×2 table craft lacks `ensurePlanks(4)` → no-op loop, blocks MAKE TABLE.
  Both small mod fixes; both gate early progression (vision won't auto-fix the table one).
- **North star (`phyriad-autonomy-north-star` memory):** every base toward Phyriager + LLMs running
  **human-out-of-loop**. "Self-training" = the SUBSTRATE auto-expands to meet the LLMs' real-time needs
  (the recursive-FR loop), NOT weight training. Delicate piece to design = a SELF-ENFORCED honesty veto.

## ⏸ CONTINUATION — pick up exactly here (2026-05-31, context compacted mid-backend-B)

**IN FLIGHT:** a clean-context Sonnet is implementing the **backend B 5c rework** (brain-side:
`VoyagerPlannerLogic.{hpp,cpp}` / `FrameAnalysis.{hpp,cpp}` / `voyager_vision_test.cpp` / CMake /
INVENTORY / SESSION_LOG) — a **VLM-describe worker thread** → a `vision:` text digest injected into the
8b planner's observation; the backend-A image-into-planner-request injection REMOVED; config via
`PHYRIAGER_VLM_MODEL` / `PHYRIAGER_VLM_ENDPOINT`. **WHEN IT RETURNS → REVIEW** (thread-safety of the
digest buffer; the planner request is text-only now; the VLM POST sends `images` + NO `tools`; build +
`ctest -L voyager` green; `check_inventory` OK). Then launch the backend-B brain + validate the
see→describe→reason→act loop. Do NOT trust the Sonnet's report — verify mechanically.

**LAUNCH CONFIG (backend-B brain; both models on the 1080 Ti `:11435`):**
- Operator restarts the `:11435` server with `OLLAMA_MAX_LOADED_MODELS=2` (else 3b/8b reload-thrash).
  The restart errored "port in use" → **STOP the old `:11435` server FIRST** (still bound), then:
  `$env:OLLAMA_MODELS="G:\models"; $env:CUDA_DEVICE_ORDER="PCI_BUS_ID"; $env:CUDA_VISIBLE_DEVICES="1";`
  `$env:OLLAMA_HOST="127.0.0.1:11435"; $env:OLLAMA_MAX_LOADED_MODELS="2"; ollama serve`.
- Brain (I control it): kill `phyriager_brain.exe`; set `PHYRIAGER_OLLAMA_MODEL=qwen3:latest` +
  `PHYRIAGER_OLLAMA_ENDPOINT=http://localhost:11435/api/chat` + `PHYRIAGER_VLM_MODEL=qwen2.5vl:3b` +
  `PHYRIAGER_VLM_ENDPOINT=http://localhost:11435/api/chat`; run `G:/phyriad/build-voyager/phyriager_brain.exe`.
- MC = the **Prism client** (running, Sodium, FPS-cap 60), `/phyriager start` active (frame.v1 publishing).

**MEASURED FACTS (do NOT re-derive):** can't run an LLM on the MC GPU (starves even FPS-capped) → LLMs on
the free 1080 Ti, MC on the 4090. `qwen2.5vl` has NO Ollama tool support (→ backend B). 256² is enough
for the VLM to read the scene. The **3b is faster but LESS accurate** (called cacti "a log and a tree") —
validate the loop with it; if it misleads, upgrade to the **7b via "option B"** (move MC to the 1080 Ti
via Windows graphics settings → both 7b+8b = 14.9 GB on the free 4090). `ipc::ShmRegion` covers frame
transport (0 seqlock retries → NO Phyriad media-channel FR). Tooling: `frame_dump.exe`
(`G:/phyriad/build-voyager`) dumps live `frame.v1` → PNG (reuse to validate capture); direct VLM probe =
POST `images` (NO `tools`) to `:11435`.

**NEXT STEPS (priority):** (1) review the backend-B Sonnet → launch → validate the seeing loop. (2) The
two facility blockers — **chop-precision** (gather aims at a remembered coord, misses the trunk) +
**table-craft `ensurePlanks(4)`** (2×2 table craft no-ops on <4 planks) — small `F:/phyriager/.../Voyager.java`
fixes that unblock GET WOOD → MAKE TABLE → the rest. (3) Productization arc: definitive **sensorium** grifo
(complete senses, NOT speculative padding — D-12) + re-measure compute with the perf mods (maybe re-enable
option B / the 7b). (4) FR-3 routine layer (catalog-based agency). (5) 5e adaptive perception
(SCOUT/INSPECT driven by the active routine). All gated by the honesty contract + surfaced to the operator.

## What Phyriager is

An autonomous Minecraft agent (MC 26.1.2 Fabric, Mojmap) that replicates NVIDIA
**Voyager's RESULT** via a Phyriad-native paradigm: a local LLM (qwen3:14b on a 4090
via Ollama) + a C++23 brain coordinated by Phyriad, playing **HONESTLY** — only what a
real player perceives + real input, no cheats. "Surpass Voyager" is falsifiable design
intent, never an achievement claim. Honesty-first per the Phyriad dogmas.

## Architecture — the "grifo"

- **Minecraft** (Fabric mod, `F:/phyriager`) is a THIN data tap: each tick it writes
  honest perception (the FOV ray fan + inventory + HUD vitals + heard sounds) into SHM
  and applies the brain's command as REAL input (the game's own controller, full physics —
  no position hacks). It owns NO decision logic.
- **The brain** (`G:/phyriad/apps/voyager_agent`, built to `phyriager_brain.exe`) runs
  OUTSIDE Minecraft: reads perception, runs the holonic fleet + the LLM, writes commands.
  Hot-reloads in ~1s WITHOUT touching Minecraft — *unless the grifo contract changed*.
- **Transport:** two latest-value SHM regions (seqlock) — `perception.v1` (mod writes,
  brain reads) and `command.v1` (brain writes, mod reads). The contract is
  `include/voyager/ShmChannels.hpp` — the SINGLE SOURCE both sides mirror (block/item/caps
  categories, `RawPerception`, `RawCommand`).
- **The holonic fleet** (mediated by weighted arbitration in `AgentBlackboard` `namespace
  arb`): `Reflex (survival) < Routine / brain-owned gather (muscle memory) < Planner (LLM)`,
  plus a Verifier holon. The reflex overrides the planner ONLY when `threat_urgency >
  action_value` — so a worthwhile action endures a safe nuisance, but life always wins.

## Built + validated this session

- **Honest perception:** FOV ray fan (`vision[55]`, line-of-sight, no X-ray), visible-only
  entities (no health/aggro telemetry), HUD `RawVitals`, **HEARING** (a `SubtitleOverlay`
  mixin → `sounds[]` → `heard:[Cow-moos@F8, Creeper-hisses@B3!]` with F/R/L/B bearings),
  active vision (smooth gaze + scan).
- **Weighted arbitration** (operator's design): reflex urgency vs action value; time-escalating
  stuck urgency; drowning detection; reflex **dig-out** (mine a breakable wedge to get free).
- **FR-PHYRIAGER-1 (Verifier holon) — Ready.** Closes analysis→work→feedback: an `Expectation`
  (`InvCategoryDelta` / `CapGained` / …) verified vs honest inventory; each verdict
  CONSUMES + re-arms a watchdog; the goal ladder advances only on verified `Success`.
- **FR-PHYRIAGER-2 (Craft) — Ready + ORGANIC.** Real placement (`BlockItem.place`) + the real
  recipe system (`CraftingInput.of` + `RecipeManager.getRecipeFor` + `recipe.assemble`,
  ingredients via `ItemStack.split` — the game decides the result; nothing conjured).
  Composite (auto-produces planks/sticks from raw wood). The operator VETOED the
  phantom-table cheat → fixed (3×3 needs a real placed+adjacent table).
- **FR-PHYRIAGER-3 slice 1 — done.** Generalized brain-owned gather (no longer wood-only):
  `gather_for_progress` (D-16 table mirroring `goal_for_progress`) sets
  `ctx.gather_block_cat/item_cat`; `update_seen_resource(ctx, target_cat)` generalizes
  `update_seen_wood`; `block::STONE=10` added (C++ + Java `categoryOf` mirror) so the agent
  distinguishes stone from generic SOLID.
- **Result:** the agent autonomously progresses the early tech tree — GET WOOD → planks →
  crafting table → **wooden pickaxe → MINE stone** — with verified outcomes + organic crafting.
  Plus chat narration (`RawCommand.say`), drop-collection (walk onto `ent=ITEM`),
  LOG-over-LEAVES chop targeting.

## The honesty standard (non-negotiable; operator-enforced)

EVERYTHING organic — **no blocks from nothing, no items conjured into inventory.** Only real
input / real game mechanics / accepted facilities (perception-gather, input-actuation, the
programmatic-but-real recipe + placement). The operator (the "Phyriad holon") VETOES cheats;
surface every honesty decision for review rather than deciding unilaterally.

## Open frontier (priority order)

0. **Truly-organic crafting — DONE (built, pending live validation).** Resolved the
   half-organic state: the craft now flows through Minecraft's REAL crafting menu code (the
   `split`/`inv.add` mod-accounting is gone). 2×2 (planks/sticks/table) drives the player's
   always-open `InventoryMenu` 2×2 grid; **3×3 (pickaxe/furnace) OPENS the real `CraftingMenu`
   at the placed table** via `p.openMenu(state.getMenuProvider(lvl, pos))` (client-visible —
   the operator demanded the full interaction, no shortcut), drives it via
   `handlePlacement` (recipe-book fill — pulls real ingredients into the grid), takes the
   result via `quickMoveStack(p, 0)` (this CONSUMES the grid), and `p.closeContainer()` (real
   close + cleanup, no item loss). Probes are non-destructive (`peekOne`/`peekN` = stack
   copies). **LIVE BUG TO DEBUG (operator observed 2026-05-30):** the gradle build is green and
   the craft logic runs, but the crafting-table menu does NOT visibly OPEN on the client when
   the agent crafts a 3×3 item. Investigate: is `p.openMenu(provider)` actually firing /
   returning a container id? does the `ClientboundOpenScreenPacket` reach the client? is the
   craft happening within one server tick so the open+close flash is invisible? (Possibly the
   menu opens + handlePlacement + quickMoveStack + closeContainer all in the SAME tick → no
   perceptible open.) The *mechanics* are organic (real menu code, no `split`/`add`); the
   missing bit is the visible/functional open. Also the honesty refinement: the agent should
   APPROACH + right-click the table (use-input) to trigger the open — a routine for FR-3.
   **FIX APPLIED 2026-05-30 (PENDING LIVE VALIDATION).** Diagnosis confirmed from code — it was
   the single-tick flash (hypothesis #3): `END_SERVER_TICK → applyCommand → tryCraft →
   craftVia3x3Menu` ran `openMenu`+`handlePlacement`+`quickMoveStack`+`closeContainer` synchronously
   in ONE tick, so the open-screen and close packets flushed together and the client never rendered
   the menu. `openMenu` *was* firing (the craft succeeds, item appears) — only the open was
   imperceptible. Fix (`F:/phyriager/.../Voyager.java`, Java-only, no contract change): split the
   3×3 craft into a multi-tick FSM — `armCraft3x3` OPENs the real table `CraftingMenu` NOW (client
   sees the GUI pop), then `stepCraftFsm` (called every `onServerTick`) dwells → `handlePlacement`
   (grid fills) → `quickMoveStack` (take) → `closeContainer`, ~1.8 s total, pinning the player at the
   table (so the menu stays `stillValid`). Mechanics unchanged + organic. `gradlew compileJava
   compileClientJava` green. **Coordinated restart = operator relaunches runClient (no dll, no brain
   rebuild — pure mod change).** Validate live: the table GUI visibly opens for ~1.8 s on a 3×3 craft
   and the `craft …: OPENED table menu … visible craft armed` log appears; then flip this to DONE.
1. **§12 cost-field local pathfinding — the next strategic piece.** The agent works but
   THRASHES (~179 stuck-escape + dig-out events/min) because it has NO real navigation: the
   reflex dig-out un-sticks it but digs THROUGH obstacles instead of routing AROUND. Build a
   cost field over the perceived cells (avoid water/lava/obstacles), pick the lowest-cost
   direction toward the goal, route around; the dig-out becomes a last-resort FALLBACK.
2. **Table-accounting:** organic crafting PLACES the table (consumes the item) → `computeCaps`
   no longer sees a table item → the ladder makes redundant tables. Fix: count a nearby placed
   table BLOCK as "have table" (check the world in `computeCaps`).
3. **Ladder non-monotonicity:** `goal_for_progress` regresses when a consumable (planks/table)
   is consumed. A smarter ladder / the routine selector should smooth this.
4. **FR-3 remaining slices:** the motor primitives (`pillar_up`, `bridge`, `jump_block`), the
   n-gram **pattern miner** (emergent muscle memory: store unnamed repeated action sequences,
   promote to named routines at checkpoints), and routines `eat`/`flee`/`shelter` — the full
   `Reflex<Routine<Planner` layer formalized (see FR-PHYRIAGER-3 in `PHYRIAGER_FR.md`).
5. **Mining reachability:** stone is underground; the agent needs a `mine_resource` routine
   that DIGS DOWN to reach stone.

## Working discipline (how this session ran — keep it)

- **The FR gate applied RECURSIVELY to Phyriager's holon substrate.** A capability that passes
  `Q1` at Phyriager scope (N goals) but fails at Phyriad scope (1 consumer) is a *Phyriager-domain*
  FR — documented in `apps/voyager_agent/docs/PHYRIAGER_FR{,_IMPL}.md`, NOT Phyriad's
  `docs/canon/`. Keeps Phyriad (the substrate-of-substrates) lean.
- **The implementation loop that worked:** a clean-context **Sonnet** implements an FR from the
  self-contained (Q8) doc; the **Opus** session is the reviewing/planner holon — REVIEW the
  result (especially CROSS-SIDE CONTRACTS — the item/block category mirrors between
  `ShmChannels.hpp` and the Java `categoryOf`/`itemCategory` — and bugs the unit tests miss,
  like ladder/gather coherence mismatches), FIX, then coordinate. Two real bugs this session
  the review caught: `item_cat` mismatch (logs=1 not 3), and `gather_for_progress` not
  mirroring the goal ladder.
- **Honesty + verification reflex** (`AGENT_PROTOCOL.md`): don't claim without checking;
  `javap`-verify Mojmap APIs against the deobf jar; build green (ctest 8/8) before "done".
- **Coordinated-restart protocol** (who must relaunch what):
  - *grifo CONTRACT size change* (RawCommand/RawPerception grew) → operator relaunches runClient
    + rebuild the native dll (`F:/phyriager/native/build`, needs MC stopped) + rebuild brain.
  - *Java-only change, same contract size* (e.g. a new perception category value) → operator
    relaunches runClient + rebuild the brain (no dll).
  - *brain-only change* → just kill + rebuild + relaunch the brain (no MC touch).
  - The OPERATOR controls Minecraft (runClient) — ask them to relaunch; you control the brain.

## Build / run / validate

- **Brain:** `export PATH="/c/mingw64/bin:$PATH"; cmake --build G:/phyriad/build-voyager` then
  `cd /g/phyriad/build-voyager && ctest -L voyager` (must be 8/8). The exe can't re-link while
  running — `taskkill //F //IM phyriager_brain.exe` first.
- **Mod:** `export JAVA_HOME="/c/Program Files/Eclipse Adoptium/jdk-25.0.3.9-hotspot"; export
  PATH="$JAVA_HOME/bin:$PATH"; /f/phyriager/gradlew -p /f/phyriager compileJava compileClientJava`.
- **Native dll** (only on a contract change): `cmake --build F:/phyriager/native/build` (needs
  Minecraft stopped — it locks the dll).
- **Run the brain:** `cd /g/phyriad/build-voyager && ./phyriager_brain.exe` (run in background).
  Validate from the brain's stderr: `[brain] SEE:` digests (the observation incl. `heard:`,
  `ahead:N(cat)`, `see-…`), `[shm] … obs:` lines, the `command # … say= atk=` lines, and the
  `[brain] REFLEX …` / `VERIFIER …` lines. Watch caps (`have:[…]`) + `goal:` to track progress.
- **Requires:** Ollama serving `qwen3:14b` on localhost:11434; Minecraft subtitles ON (hearing);
  `qwen3` returns tool-call `arguments` as a native JSON object (the parser handles `{...}`).
- The `javap` deobf jar for Mojmap verification:
  `/c/Users/Swately/.gradle/caches/fabric-loom/26.1.2/minecraft-client.jar`.

## Key files

- Contract: `apps/voyager_agent/include/voyager/ShmChannels.hpp` (single source).
- Brain seam / analysis / actions: `src/ShmDataTap.cpp` (`emit_action`, `update_seen_resource`,
  `build_observation_from_raw`, the gather + drop-collect logic) + `include/.../ShmDataTap.hpp`.
- Brain main loop: `src/phyriager_brain.cpp` (`goal_for_progress`, `gather_for_progress`,
  the verifier/reflex wiring, the operator digest).
- Holons: `ReflexHolon.{hpp,cpp}` (stuck/water/drowning/dig-out), `VerifierHolon.{hpp,cpp}`,
  `AgentBlackboard.hpp` (the `arb` weights + threat/expectation/verdict channel).
- Tests: `tests/voyager_brain_test.cpp` (8 ctest checks incl. FR-1/2/3).
- Mod: `F:/phyriager/src/main/java/swately/dev/phyriager/Voyager.java` (perception gather,
  `categoryOf`, `itemCategory`, `computeCaps`, `applyCommand`, `tryCraft` organic crafting) +
  `client/PhyriagerClient.java` (input + active vision) + `client/mixin/SubtitleCaptureMixin.java`
  (hearing) + `PhyriagerSound.java` + `bridge/VoyagerBridge.java` + `native/src/phyriager_grifo.cpp`.
- FR docs: `apps/voyager_agent/docs/PHYRIAGER_FR.md` + `PHYRIAGER_FR_IMPL.md`.

## Constraints

- No `git commit`/push unless asked (a concurrent session may share `SESSION_LOG.md`/bus).
- NEVER modify the protected secret-word last lines (`UTLIMA LINEA PROHIBIDA DE MODIFICACION…`).
- `F:/` changes are registered in `G:/phyriad/SESSION_LOG.md`.
- The efficiency mandate (CLAUDE.md): hot-path zero-alloc, measured over assumed.
