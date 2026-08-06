# MENU_PRIMITIVE_MASTER_PLAN — the atomic GUI-actuation surface + the MotionScript routine layer

**Plan tier:** **Tier 1** (PLAN_TIER §1.1.2 — a coordinated ABI-contract change + a new mod
actuation surface, spanning three artifacts that must relaunch in lockstep; not a security
surface, so not Tier 2 — that is `SOCIAL_GUARD_MASTER_PLAN.md`). **Status:** `designed +
P1 implemented (C++ compile-unverified on .33)`. **Governing contracts:** `../../role/PHYRIAGER_ROLE.md`
(the body sequences, the mod owns no decision logic), `PHYRIAGER_CANON §2`, `../VISION.md §7`
(the server is the only restart invariant — brain/client/jar relaunch freely). **Date:** 2026-08-06.

Grounded in a first-hand code map of the four touched subsystems (workflow
`phyriager-menu-primitive-understand`, 3/4 agents; landmark/worldgraph agent failed its schema
and is re-read directly at P2) and `javap` against the on-disk 26.2 named jars
(`mod/.gradle/loom-cache/minecraftMaven/net/minecraft/minecraft-{clientOnly,common}-043a8b3edf/26.2`).

---

## §1 — What this adds, and why now

The body cannot operate a **menu**. It can walk, look, mine, place, hold, and *read* an open
chest — but it has no verb that clicks a slot, closes a container, or dismisses the death screen.
Three consequences, one acute:

- **Acute — it cannot respawn.** The first live 26.2 session logged **2 deaths and 64 of 95
  stuck events as NoMove** (`ShmChannels.hpp:111-116`): a dead agent's screen swallows all
  movement input, so the whole decision cascade emits commands into a void and the watchdog
  misreads the corpse as "not moving". A bot that dies and stays dead is neither a player nor a
  presence. **This is P1.**
- **Craft/smelt are disabled-loud** (`Voyager.java:refuseCraft@1531`) — the 26.x client recipe
  redesign made the old server-side FSM un-portable. The rewrite is a menu routine, not a call swap.
- **Chests are read-only.** `packContainer` (`Voyager.java:1462`) fills `container[27]` from a live
  `ChestMenu`, but nothing can deposit or withdraw. "I left 30 dirt at x,y,z" is unreachable.

All three are the **same missing capability**: atomic menu actuation. Build it once, mod-side, as
the body's charter demands; sequence it brain-side in MotionScript, where decision logic belongs.
This is the concrete first step of the operator's stated destination — **LLMs operating routines
by complexity** — with the routine layer (MotionScript) as the vehicle.

## §2 — The three findings that shape the design (first-hand)

1. **No menu-click code exists anywhere in the mod.** The only container interaction is READ-only.
   Every existing actuation is *keyboard* (`KeyMapping.setDown/click`) + `setYRot/setXRot` +
   `Inventory.setSelectedSlot`; the mod **never calls `mc.gameMode`**. A real slot click is
   `mc.gameMode.handleContainerInput(containerId, slot, button, ContainerInput, player)` —
   confirmed present in the 26.2 jar — which introduces `mc.gameMode` as a **new dependency**.
2. **MotionScript `apply_fields` emits movement/look/hold/attack/use only** (`MotionScript.cpp:141`).
   It cannot touch `craft_item`/`smelt_item`, and `phyriager_brain.cpp:2237` *zeroes* those whenever
   a script drives. A menu verb needs a **new emission channel** — `FieldBit` bit `1<<9` is free.
3. **`RawCommand` is size-locked at 112 bytes, tail fully packed** (`ShmChannels.hpp:369`). A real
   menu channel is an **ABI v5 bump** to 120 bytes — a coordinated jar+dll+brain relaunch. Cheap now:
   the *server* survives, the client relog is a non-event (VISION §7).

**The enabling fact:** `open_screen` (ABI v4) and the four screen gates
`ScreenIs/ScreenNot/ScreenAny/ScreenNone` (`MotionScript.hpp:98`) **already exist and are read
nowhere in the brain loop.** The *gate/perception* half of respawn/craft/chest is done. Only the
*emit* half and the *wiring* are missing.

## §3 — The design: three coordinated pieces

### §3.1 — ABI v5 (`ShmChannels.hpp`)

`RawCommand` grows 112 → 120 (next `alignas(8)` boundary). One new 8-byte menu channel appended
after `hold_item@110`; all existing offsets unchanged:

| off | field | type | meaning |
|---|---|---|---|
| 112 | `menu_op`     | u8  | `menu_op::*` — 0 none / 1 respawn / 2 click / 3 close |
| 113 | `menu_slot`   | u8  | CLICK: target slot index in the OPEN menu (0..53) |
| 114 | `menu_button` | u8  | CLICK: mouse button (0 left / 1 right) |
| 115 | `menu_click`  | u8  | CLICK: `ContainerInput` ordinal (0 PICKUP .. 6 PICKUP_ALL) |
| 116 | `menu_arg`    | u16 | CLICK/SWAP: secondary arg (SWAP hotbar source; else 0) |
| 118 | `_pad_menu[2]`| u8×2| → `sizeof(RawCommand) == 120`, `alignas(8)` preserved |

`kChannelVersion 4 → 5`. Three lockstep sites: the `static_assert(sizeof==120)`, the mod's
`cmdBuf = ByteBuffer.allocateDirect(112→120)` (`Voyager.java:192`), and the native `memcpy` (already
`sizeof`-based → auto-follows). **A v4/v5 mismatch fails `open()` by design** — a half-deployed v5
refuses to attach a v4 peer rather than corrupting silently. `RawPerception` is untouched
(`open_screen` shipped in v4). OPEN is deliberately NOT a `menu_op`: right-clicking a chest to open
it is an ordinary `F_USE` pulse against the crosshair block, gated by `ScreenIs(CHEST)` for success.

### §3.2 — Mod actuation surface (`Voyager.java`)

One new `applyMenuVerb`, de-duped by its own `lastMenuSeq` (NOT piggybacking `use@11` — that byte
carries the PLACE de-dupe and would collide, per the code map). It runs against the *live* menu, so
the brain never needs the container id — it names a slot; the mod resolves `player.containerMenu.containerId`:

- **RESPAWN** → `mc.player.respawn()` — exactly what the `DeathScreen` "Respawn" button calls
  (`javap`-confirmed `LocalPlayer.respawn()` public). Honest player parity, no fragile widget lookup.
- **CLICK** → `mc.gameMode.handleContainerInput(player.containerMenu.containerId, menu_slot,
  menu_button, ContainerInput.values()[menu_click], player)`. `ContainerInput` = the 26.2 rename of
  `ClickType` {PICKUP, QUICK_MOVE, SWAP, CLONE, THROW, QUICK_CRAFT, PICKUP_ALL}. Chest deposit/withdraw
  = `QUICK_MOVE` on a slot (one shift-click moves the whole stack).
- **CLOSE** → `mc.player.closeContainer()`.

Menu clicks go through `mc.gameMode`, NOT keybinds, so they sidestep the `keyUse` PLACE collision and
the DEAD-MAN guard's key-release entirely (a fired click is a one-shot call, not a sustained key).

### §3.3 — Brain: emit + wire (`MotionScript.*`, `phyriager_brain.cpp`)

- **`F_MENU = 1u<<9`** (new `FieldBit`); `MotionStep` gains `menu_op/menu_slot/menu_button/menu_click`
  (+`menu_arg`). `apply_fields` F_MENU case writes them **only on the pulse edge** (menu_op = 0 on
  non-pulse ticks), reusing the proven PLACE-pulse machinery: one seq-bump per click, spaced ≥2 brain
  ticks so the ~20 Hz latest-value SHM never drops it. `menu_op` is also cleared in the per-tick reset.
- **`kRespawn` (script id 4)** — one step: enter `ScreenIs(DEATH)`, `field_mask=F_MENU` pulse
  `menu_op=RESPAWN`, success `ScreenNone` (respawned → screen dismissed), abort `TimeoutOnly` at 40
  ticks (~2 s → re-requested while still dead: self-healing retry). Fits in `kMaxScriptSteps=8`.
- **SEAM 1 (`phyriager_brain.cpp`)** — `const bool dead = have_perception && open_screen == screen::DEATH`
  right after the per-tick reset. Then: (a) survival stands down when dead — `reflex_overriding`,
  Vitals+Combat, Shelter, homeostat each gain `&& !dead` (a corpse has no survival move, and
  otherwise a health≤0 flee would *abort* kRespawn at the drive gate `2220`); (b) a respawn
  auto-requester in the MotionScript block (mirroring the MLG requester) posts `kRespawn` at urgency
  **100** — above every `URG_*` (max acute 95) and above every action value (max `VAL_CHOP=55`), so it
  always takes the wheel. The cascade below writes movement into the void; kRespawn's step runs LAST
  (`2219`) and overwrites it, and the ODC fold (`2249`) already folds `script_driving` so INSPECT/halt
  will not fight it.

## §4 — Sequencing

- **P1 — respawn (implemented this session).** ABI v5 + the full mod actuation surface (RESPAWN +
  CLICK + CLOSE, so P2/P3 need no further mod/ABI change) + `F_MENU` + `kRespawn` + SEAM 1. This also
  subsumes the pending "redeploy the jar with OS_DEATH" — the jar is rebuilt here anyway. **Verify:**
  build-time `static_assert`; live = force a death, watch respawn within ~2 s at `:8877`; telemetry
  death-count vs a new respawn event.
- **P2 — chest deposit/withdraw.** Pure brain-side MotionScript now: approach (F_MOVE) → open (F_USE
  pulse, success `ScreenIs(CHEST)`) → per-stack `menu_op=CLICK menu_click=QUICK_MOVE` → close. Wires
  `LandmarkMemory` as a WorldGraph **producer** (a known chest with N of item X = a cheap producer
  edge — "worth walking 50 blocks for diamonds, not for dirt"). **Blocked on** the landmark/worldgraph
  map (the workflow agent that failed — re-read `LandmarkMemory.*` + the WorldGraph producer/WeightFn
  before designing this).
- **P3 — craft/smelt as MotionScript menu routines.** Retire `refuseCraft`; rebuild the 2×2/3×3/furnace
  flows as menu-click routines (or the recipe-book `handlePlaceRecipe(int, RecipeDisplayId, boolean)`
  path). The removed FSM bodies are the reference — recover from the mod's own git (see §6).

## §5 — Rejected alternatives

- **SEAM 2 (a below-survival auto-requester only, no cascade/survival gating).** The MotionScript
  drive gate aborts on `reflex_overriding||survival_overriding`, and a dead agent's health≤0 fires the
  Vitals drive — which would abort kRespawn every tick. SEAM 2 *still* needs survival gated on death,
  so it buys nothing over SEAM 1 and hides the coupling. **Rejected.**
- **Route the menu verb through the existing `craft_item`.** Zeroed at `phyriager_brain.cpp:2237`
  whenever a script drives. Would require narrowing that guard and still can't express a slot click.
  **Rejected.**
- **Ship respawn as a 1-byte op reusing `_pad_jump@31` (no ABI bump).** Avoids v5 now, but `@31` is
  reserved for jump-pulse-by-seq (P2 movement), and a 1-byte op can't carry a slot click — so chest/craft
  would force a *second* ABI touch later. One clean v5 that does the whole channel is better; the operator's
  standing rule is "do it right, restructuring is fine, the server survives." **Rejected.**
- **Respawn by clicking the `DeathScreen` "Respawn" widget.** Fragile (button layout/index dependent).
  `mc.player.respawn()` is what the button itself calls — same effect, no GUI coupling. **Rejected.**

## §6 — Honest caveats (must survive into the build/deploy)

- **The C++ (brain + native dll) is compile-UNVERIFIED.** The `.33` build machine lost its C++
  toolchain in the Windows reinstall (CMake 4.4.1 present; no MSVC/clang/g++/ninja — DURABLE_CORE
  warned exactly this). The ABI `static_assert`s gate size/layout; they do NOT gate typos/logic. **The
  mod jar (Java) WAS built here** and gates the highest-risk new API (`mc.gameMode`, `respawn()`). The
  brain+dll must be built where a compiler exists before deploy.
- **Coordinated relaunch, all three or none.** brain.exe + `libphyriager_bridge.dll` + the mod jar must
  ship together (all v5) or the version gate refuses to attach — by design, but it means a partial
  deploy leaves the system down (loud, not silent). Do NOT deploy the v5 jar against the live v4 brain.
- **`PosWithin` gate is buggy** (`MotionScript.cpp:116` computes a constant, never real arrival) — a
  menu-approach step's success must key on a *screen/inventory* predicate, never on position.
- **`container[27]` reads `ChestMenu` only** — furnace/crafting menus set `open_screen` but leave
  `container[]` zeroed. The P3 craft routine needs the recipe-book path or a different perception, not
  `container[]`.
- **The removed craft-FSM bodies** (`craftVia2x2Menu/armCraft3x3/stepCraft/stepSmeltFsm`) are said to be
  in the mod's own git history. `F:\Phyriad` has no git, but the mod carries an independent repo —
  confirm recoverable before P3, else rebuild from the `recipe::` enum spec in `ShmChannels.hpp`.

## §7 — Risk register (open at design)

Menu actuation is not a security surface (chat is — that is Tier 2). The rows here are correctness/safety:
respawn-loop-if-server-refuses-respawn (mitigated: 40-tick abort → re-request, honest telemetry each
cycle); a stale `menu_op` firing a spurious click (mitigated: pulse-edge-only emit + `lastMenuSeq`
de-dupe + per-tick reset — triple-guarded); DEAD-MAN key release mid-routine (irrelevant to menu clicks,
which are one-shot `mc.gameMode` calls, not held keys); a menu routine that opens a screen while the
locomotion cascade still commands movement (mitigated for P1 by the `dead` gate; for P2/P3 the
`script_driving` last-writer + the `2237` wipe already suppress it).

<!-- Made with my soul - Swately <3 -->
