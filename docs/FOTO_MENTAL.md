# FOTO MENTAL — live session thread (write at every compaction boundary)

**Stamped:** 2026-08-06, mid-session, ~99% context. This file is the live thread carrier
(MENTAL_SNAPSHOT_PROTOCOL); supersedes nothing, expires when superseded by the next snapshot.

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
  fix landed: `screen::DEATH=6` (no ABI bump — new enum value in existing uint8_t) + DeathScreen
  classified in PhyriagerClient + **4 new MotionScript gates: ScreenIs/ScreenNot/ScreenAny/
  ScreenNone** (kind rides GateSpec.item). Brain builds clean. **Mod jar NOT yet rebuilt/deployed
  with OS_DEATH** — deploy pending.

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
