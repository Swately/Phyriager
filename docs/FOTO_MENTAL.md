# FOTO MENTAL — live session thread (write at every compaction boundary)

**Stamped:** 2026-08-06, post-compaction resume (operator AFK, no system access). This file is the
live thread carrier (MENTAL_SNAPSHOT_PROTOCOL); supersedes nothing, expires when the next snapshot does.

## THIS SESSION (resume): MENU PRIMITIVE P1 (respawn) — IMPLEMENTED, mod verified, C++ + deploy pending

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
