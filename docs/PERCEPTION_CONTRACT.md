# PERCEPTION_CONTRACT — the constitution of Phyriager's senses

**Status:** DRAFT v1 (2026-07-08) — the CURRENT-STATE sections describe shipping
behavior (first-hand audited); the AMENDMENT and LEAK-FIX sections are proposals
**pending operator ratification** (marked `[DECISIÓN]`). **Type:** contract — the
fork's CANON-equivalent for perception. When this document and the mod disagree,
this document wins and the mod is the bug.

**Enforcement is mechanical + normative:** each SHM channel carries `magic` + ABI
`version`; `ShmRegion::open()` fails loudly (`SchemaMismatch`) on drift — nobody
widens the channel silently. This document is the normative half: it says what the
channel is ALLOWED to carry.

## §0 — Principle (from [VISION.md](VISION.md))

**Cheat = widening the information channel. Nothing else.** The mod delivers gated
perception; the brain computes anything, at any speed, over that limited
information. Actions enter only through the player-input channel; the game itself
gates actuation.

> **Amendment 2026-08-02.** The parenthetical that used to stand here — *"singleplayer
> PVE — superhuman reaction is legitimate"* — is **void**: Phyriager now plays on a
> shared server. The permission it granted survives on a new basis (Phyriager is openly
> a bot and never presents itself as human; PVE-only means its speed confers no
> advantage over a person), and the governing statement is `VISION.md` §4. Two further
> amendments land there and not here: **chat is perception** (§4), and a connected
> network client makes the protocol *enforce* the perception frontier this document
> previously had to specify by hand — every field below stays valid, but its
> availability is now additionally bounded by what the server actually sends the client,
> which is a tightening, never a widening.

Fairness framing (researched): the applicable bar is the academic human-equivalence
norm (MineRL no-privileged-peeking; MineDojo explicitly restricts its long-range
voxel/lidar observations "in favor of fairness" — the same A/C split this contract
draws). The multiplayer "bot = cheating" debate is structurally inapplicable here.

## §1 — The three tiers

- **TIER-A — freely takeable, structured, no gate.** Information the player sees
  constantly or on demand on their own screen (HUD, own inventory screen, F3, open
  GUI). Taking it structured avoids titanic OCR work for data a human reads
  trivially.
- **TIER-B — takeable only under a gate.** Information visible only under a
  condition; the mod encodes the condition explicitly (FOV cone, line-of-sight,
  light, proximity, "the menu is open", "the boss bar is showing").
- **TIER-C — forbidden.** Never visible to a vanilla player under any condition:
  X-ray (block identity behind unbroken geometry), entity roster through walls
  (ESP), exact numeric HP of non-boss mobs, unopened container contents,
  seed-derived structure locations, hidden floats (saturation/exhaustion, raw XP
  total).

## §2 — CURRENT delivered state (shipping; audited first-hand 2026-07-08)

Summary — the full field-by-field audit with `file:line` is **Appendix A**.

**TIER-A delivered today:** health, food (integer only — saturation correctly NOT
exposed), armor, xp_level (integer), air, on_fire, sprint/sneak, fall_distance,
velocity, held item + durability, hotbar slot, `caps` bitmask, position/yaw/pitch,
biome, light-at-feet, can_see_sky, weather, own inventory/hotbar (slot-indexed) +
gear[5] + open-container[27] ("the open menu IS the gate"), time_of_day/is_day
**honesty-gated to -1 when the player can't see sky and holds no clock**.
*(ABI v4, ratified 2026-07-10 — staged, see §2.1: adds `open_screen`.)*

**TIER-B delivered today (gates in code):** entities — FOV cone (cos 0.40,
~±66°) + LoS raycast + 48-block range + darkness gate at night (brightness < 4
→ invisible); vision fan 55 rays × 96 blocks — fine `block_id` only ≤ 24 blocks
(`kVisDiscernDist`) *(ABI v4, staged: fan v2 = 231 rays, ±55° both axes — §2.1)*;
interactables — 4.6-block reach + seen(); localmap 49³ —
per-cell LoS boundary (deliberately light-free per FR-HONESTVISION: "a human maxes
gamma"; numeric light disclosed per-cell); hearing — vanilla subtitle hook,
observe-only; frames — the REAL post-world render (Screenshot path), FOV capped at
human-settable Quake Pro 110.

**TIER-C respected today:** no X-ray, no through-wall entities, no mob HP, no
unopened containers, no saturation/raw-XP.

## §2.1 — RATIFIED AMENDMENTS (2026-07-10, operator-handoff mod batch — ABI v4)

The operator left the loop 2026-07-10; decisions formerly operator-gated are now
the auditora's **documented recommendation** (SESSION_BUS `ratificaciones_por_recomendacion`).
These two perception changes shipped in the ABI-v4 mod batch and are **ratified
2026-07-10 by handoff**. The honesty frontier (VISION.md) is unchanged — neither
widens information beyond a tier already ratified.

1. **`open_screen`** (new perception field, RawPerception offset 35 = the v3 `_pad0`)
   → **TIER-A**. `u8`: `0` none · `1` crafting · `2` furnace · `3` inventory · `4`
   chest/container · `5` other. **Rationale:** a human ALWAYS sees their own open
   screen; on 2026-07-10 an orphaned crafting GUI swallowed all client input and was
   **invisible to every existing channel** (the agent could not even know a screen
   was up). This is the same "the open menu IS the gate / own HUD" class already
   ratified for `is_container_open` + `container[]` (§2). **Source:** the CLIENT's
   live `mc.screen` (what the human's monitor actually shows — it catches even an
   orphaned screen the server believes closed), classified in
   `PhyriagerClient.classifyScreen`, published server-side into perception.
   **Honest gap:** the survival-inventory `E` screen (value 3) is emitted from the
   client hook, so it IS captured; there is no server-only blind spot here.

2. **FOV sight fan v2** — `vision[]` grows **55 → 231 rays** (21 cols × 11 rows) and
   the vertical half-angle widens **±35° → ±55°** (horizontal stays ±55°). → **TIER-B**,
   the SAME FOV-cone + line-of-sight gate, only *sampled denser* and with a slightly
   taller cone. **Rationale:** v1's 11×5 grid left 3–5 block gaps between rays at
   distance — ores fell between rays and were invisible; v2 closes the gaps. Denser
   sampling adds **no** information a human in that cone could not see; it removes
   under-sampling artefacts. The vertical-envelope widening is a gate-parameter change
   (a human glances ±55° vertically), still FOV+LoS gated, still no X-ray → within TIER-B.
   **HONEST DISCLOSURE (unchanged this batch):** the §4-#1/#2 leak — `vision[].cat`
   has **no light/distance gate** — is deliberately **NOT** hardened here (the strict
   `castVisionRay` light-gate is ratified in principle but SEQUENCED **post-SeenMap**,
   so night blindness is not worsened before the memory layer exists). Because v2 casts
   more rays, that existing leak is momentarily *denser* (more coarse `cat` reads in the
   dark / at range) until the light-gate lands post-SeenMap. Tracked in §4.

The full byte-by-byte v4 layout (both channels) is
[`reference/PHYRIAGER_ABI_V4.md`](reference/PHYRIAGER_ABI_V4.md) — the C++ header
mirror (`ShmChannels.hpp`) is Ola 3's coordinated change.

## §3 — AMENDMENT LIST v1 (proposed; each = ABI bump + this doc's update) `[DECISIÓN]`

Fields a human sees on screen that the bridge does NOT yet deliver, in priority
order (derived from the advancements DAG — see RESEARCH_SYNTHESIS §1):

1. **Status/potion effects + remaining time** (HUD icons) → TIER-A. **Blocking**
   for *How Did We Get Here?* (34 simultaneous effects) and *A Furious Cocktail*
   (17) — today literally unobservable by the brain. Perception priority #1.
2. **Fine entity species** (today 7 coarse buckets) → TIER-B, **inside the existing
   FOV+LoS+light gate**. A sub-restriction, not a leak: a human identifies
   cow/villager/zombie by silhouette. Needed for Monster Hunter(s), Two by Two,
   cat/wolf variant catalogues.
3. **Dimension id** (Overworld/Nether/End) → TIER-A. Visually obvious (red fog,
   void); today only `biome`.
4. **XP bar fraction** (0..1 toward next level) → TIER-A.
5. **Own item enchantments** (glint/level on inv/gear) → TIER-A. Needed for
   Channeling/mace/elytra advancements.
6. **Boss bars (Wither / Ender Dragon HP)** → **TIER-B**, gated by the exact
   vanilla show-condition (proximity/dimension). NOT TIER-A: it is
   proximity-gated HUD. (Show-condition numbers pending re-verification against
   minecraft.wiki/w/Bossbar — flagged low-confidence.)
7. **Incoming chat / action-bar text** → TIER-A read channel (a human reads them);
   advancement COMPLETION truth read from `world/advancements/<uuid>.json`
   (vanilla ground truth on disk; per-criterion schema not yet verified — gap).
8. **Sleep/respawn/bed-spawn state** → TIER-A.

## §4 — LEAK-FIX LIST (bridge honesty gaps found by the audit) `[DECISIÓN]`

1. **`vision[].cat` has NO distance limit and NO light gate** — at 96 blocks or in
   pitch darkness the brain still reads ORE vs STONE vs LOG. The strongest real
   leak found. Fix: darkness gate + distance coarsening, aligning with the
   `block_id` 24-block precedent.
2. **Darkness asymmetry** — entities need light ≥ 4 to be seen at night; the block
   fan never reads light. Either fix (recommended, consistency with
   FR-HONESTVISION) or declare deliberate here — not leave implicit.
3. **Hearing has no explicit distance cap** — honesty currently rests on the
   vanilla sound engine's implicit culling. Add an explicit cap in
   `PhyriagerSound.record` (mirror of the FOV/interact gate pattern).
4. **F3-parity declaration** — exact float `px,py,pz`/`yaw,pitch` are visible only
   via F3 (a standard vanilla toggle, not a mod). RULING (proposed): F3 = legal,
   declared here as the "debug-parity" assumption. `game_tick` = engineering/sync
   metadata, not perception (declared).

## §5 — Change policy

- **Maintenance** (no ceremony): fixes to action EXECUTION or delivery reliability
  that add no information — e.g. the chop-precision and `ensurePlanks(4)` bugs.
- **Amendment** (FR + operator decision + ABI version bump + this doc updated in
  the same change): any new field, any relaxed gate. Never silent.
- **Sub-restriction** (tightening) follows maintenance ceremony but is recorded in
  §2.

---

## Appendix A — first-hand bridge audit (2026-07-08, all file:line verified)

## Local Code Audit — Phyriager Minecraft↔Brain Grifo

Source root: `G:\Phyriager` (mod side) + `G:\phyriad\framework\ipc` (transport). All line numbers verified first-hand against the files on disk, 2026-07-08.

Two live SHM channels form the core grifo (`ShmChannels.hpp:14-15`):
- `phyriager.perception.v1` — mod writes `RawPerception`, brain reads.
- `phyriager.command.v1` — brain writes `RawCommand`, mod reads.
Plus three auxiliary channels: `phyriager.frame.v1` (SCOUT), `phyriager.framehi.v1` (INSPECT), `phyriager.localmap.v1` (3-D map).

---

### (a) Every field mod → brain (`RawPerception` + siblings)

**`ChannelHeader`** (`ShmChannels.hpp:102-107`) — shared by perception + command:
| field | type | semantics |
|---|---|---|
| `magic` | u32 | ABI identity tag, written LAST by `create()` (release fence) |
| `version` | u32 | ABI version, checked by `open()` |
| `seq` | `atomic<u32>` | seqlock: even=consistent, odd=write-in-progress |
| `agent_pid` | `atomic<u32>` | writer PID (liveness) |

**`RawVitals`** (`ShmChannels.hpp:113-131`, embedded in `RawPerception.vitals`; filled by `packVitals`, `Voyager.java:1094-1126`) — "only what a player KNOWS":
| field | type | units/range | semantics |
|---|---|---|---|
| `vx,vy,vz` | float | m/tick | velocity ("felt motion" — moved w/o input ⇒ vel≠command) |
| `fall_distance` | float | blocks | accumulated fall |
| `air` | i32 | 0..300 | breath ticks (drowning); 300=full |
| `armor` | i32 | 0..20 | armour points (HUD) |
| `xp_level` | i32 | — | XP level (HUD) — **not** the fractional XP-bar progress |
| `on_fire` | i32 | 0/1 | you see flames |
| `sprinting` | i32 | 0/1 | |
| `sneaking` | i32 | 0/1 | |
| `held_cat` | i32 | item::* enum | coarse category of item in hand |
| `held_durability` | i32 | remaining uses, -1=N/A | |
| `hotbar_slot` | i32 | 0..8 | selected slot |
| `time_of_day` | i32 | 0..23999 or **-1** | sun position; **-1 = honestly unknown** (gated, see §b) |
| `is_day` | i32 | 1/0/**-1** | **-1 = honestly unknown** (gated, see §b) |
| `light_level` | i32 | 0..15 | at player's feet |
| `can_see_sky` | i32 | 0/1 | exposed vs cave/roof |
| `weather` | i32 | 0 clear/1 rain/2 thunder | visible |
| `caps` | i32 | bitmask (`caps::*`, `ShmChannels.hpp:134-145`) | PICKAXE/AXE/SWORD/SHOVEL/FOOD/LOGS/PLANKS/CRAFTING_TABLE/FURNACE/BED — coarse "what can I do" for the planner (`computeCaps`, `Voyager.java:1129-1158`) |

**`RawPerception`** top level (`ShmChannels.hpp:148-263`, filled `Voyager.java:467-590`):
| field | type | semantics |
|---|---|---|
| `game_tick` | u64 | MC tick at snapshot |
| `px,py,pz` | float | exact world position — **flagged in (f)** |
| `yaw,pitch` | float | exact look angles — **flagged in (f)** |
| `health` | float [0..20] | HUD hearts |
| `food` | u8 [0..20] | HUD hunger |
| `on_ground` | u8 0/1 | |
| `in_water` | u8 0/1 | |
| `biome` | char[24] | namespace-stripped biome id, e.g. `"desert"` (`Voyager.java:569-571`) |
| `vitals` | `RawVitals` | see above |
| `entity_count` + `entities[16]` | `Ent{dx,dy,dz f32; cat u8; flags u8; pad u16}` | **VISIBLE-only** (FOV+LoS+lit gated, §b). `dx,dy,dz` = relative position; `cat` = `ent::*` (7 buckets, `ShmChannels.hpp:44-52`); `flags` = `entflag::*` bitmask (APPROACHING/BABY/BREEDABLE, `ShmChannels.hpp:56-60`, packed by `entFlags`, `Voyager.java:1226-1232`) |
| `inv_count` + `inv[16]` | `Inv{item_cat u16; count u16; item_id u16; pad u16}` | own inventory, **no discern gate** (it's on the HUD). Slots 0-8 = hotbar, **slot-indexed** (empty slots kept as zero entries so the brain can map an item→real hotbar slot); slots 9+ = compacted main pack (`Voyager.java:535-567`). `item_id` = fine index into the canonical `item_table_<ver>.json` (FR-PHYRIAGER-11) |
| `vision[55]` | `VisRay{dist f32; cat u16; block_id u16}` | FOV sight fan, 11 cols × 5 rows, ±55°H × ±35°V around look (yaw,pitch). `dist`=blocks to first surface (=`kRayMax`=96 if open). `cat`=`block::*` coarse category, **ALWAYS set, no distance gate** — flagged in (f). `block_id`=fine block-table index, **only within `kVisDiscernDist`=24 blocks**, else 0 (§b) |
| `snd_count` + `sounds[8]` | `Snd{dx,dz f32; text[24] char}` | heard/subtitled sounds, world-XZ delta from player, newest-first ring (`PhyriagerSound.java`) |
| `gear[5]` | `GearSlot{item_id u16; durability_pct u8; slot_kind u8}` | own held tool + worn armour, **always present, no discern gate**. `durability_pct`: 0..100, 255=non-damageable N/A (`durabilityPct`, `Voyager.java:1259-1266`). Index = `gear::*` (MAINHAND=0,HELMET=1,CHEST=2,LEGS=3,BOOTS=4) |
| `interact_count` + `interactables[8]` | `Interact{dx,dy,dz f32; kind u8; state u8; pad u16}` | nearest **SEEN-in-reach** targets (§b). `kind`=`interact::*` (9 kinds: NONE/TILLABLE_SOIL/CROP/CHEST/FURNACE/TABLE/ANVIL/ENCHANT_TABLE/BED, `ShmChannels.hpp:89-99`). `state`=kind-specific: CROP→age 0..7, FURNACE→bit0 lit, others 0 |
| `is_container_open` + `container[27]` | `ContainerSlot{item_id u16; count u16}` | **zeroed unless a chest/barrel menu is currently open** (`packContainer`, `Voyager.java:1371-1387`) — the open menu IS the honesty gate |

Auxiliary enum namespaces (all `ShmChannels.hpp`): `block::*` (10 categories, lines 29-41), `ent::*` (7, lines 44-52), `entflag::*` (3 bits, lines 56-60), `item::*` (4, lines 67-72: WOOD/STONE/TOOL/OTHER — **must mirror** `Voyager.java`'s `itemCategory()`, lines 1215-1222, single-source per D-16), `gear::*` (5, lines 78-84), `interact::*` (9, lines 89-99), `caps::*` (10 bits, lines 134-145).

---

### (b) Every honesty gate applied mod-side (exact code)

1. **FOV cone gate (entities):** `Voyager.java:515` — `if (look.dot(dir) < FOV_COS) continue;` with `FOV_COS = 0.40` (~±66° incl. peripheral, `Voyager.java:130`) and `SIGHT_RANGE = 48.0` (`Voyager.java:129`, applied at `508,513`).
2. **LoS raycast gate (entities):** `Voyager.java:516-519` — `lvl.clip(new ClipContext(eye, epos, ClipContext.Block.COLLIDER, ClipContext.Fluid.NONE, p))`; if the clip hits terrain closer than the entity, it's culled ("blocked by terrain").
3. **Darkness gate (entities, night only):** `Voyager.java:520` — `if (!isDay && lvl.getMaxLocalRawBrightness(e.blockPosition()) < 4) continue;` — **not applied to the FOV block-vision fan** (asymmetry, see key finding).
4. **Fine block-identity distance gate (vision fan):** `Voyager.java:972-975` — `if (dist <= (float) VIS_DISCERN_DIST) { ... blockId = blockTable.getOrDefault(path, 0); }` with `VIS_DISCERN_DIST = 24.0` (`Voyager.java:128`; mirrored constant `kVisDiscernDist=24.0f`, `ShmChannels.hpp:163-166`) — "beyond it you see a coloured mass you can't read → block_id = 0". Coarse `cat` has **no such gate** (always written).
5. **Interaction reach + LoS gate:** `Voyager.java:1295` (`if (d2 > reach2) continue;`, `INTERACT_REACH=4.6` blocks, `Voyager.java:120`) and `Voyager.java:1297` (`if (!seen(lvl, p, eye, passable, mp)) continue;`).
6. **Local-map LoS honesty boundary (`seen()`):** `Voyager.java:1075-1091` — unobstructed-ray-to-cell test; solid cells require the FIRST collider hit to be that exact cell; passable cells require nothing nearer. Applied at `Voyager.java:1043`. Explicitly has **no light gate** since FR-HONESTVISION (`Voyager.java:1039-1041,1063-1067`) — "a human maxes gamma and navigates dim caves ... LoS-regardless-of-light is parity, not cheating"; true numeric light is disclosed separately per-cell in `light[]` (`Voyager.java:1047-1049`).
7. **Time-of-day honesty gate:** `Voyager.java:1098-1102` — `knowsTime = lvl.canSeeSky(feet) || hasClock(p);` then `is_day`/`time_of_day` are forced to **-1** when `!knowsTime` — "a player only knows the time when they can SEE THE SKY or hold a CLOCK. Underground without a clock → time is UNKNOWN."
8. **Subtitle/audition capture:** `SubtitleCaptureMixin.java:20-29` — `@Inject(method="onPlaySound", at=@At("HEAD"))` on `SubtitleOverlay.class`, "the exact hook the vanilla subtitle HUD listens on," observe-only (no cancel); filters out `sound.isRelative()` (UI/music, positionless) at line 26. No explicit distance cap (relies on the game only invoking this for sounds it decided to actually play to the client).
9. **Own-inventory / own-gear / own-container exemptions (explicit "no discern gate"):** `ShmChannels.hpp:198-199` (inv), `ShmChannels.hpp:77` + `Voyager.java:1235` (gear) — justified as "the agent's own inventory is fully known to a player (the HUD)."
10. **Frame capture is the actual render, not a privileged buffer:** `FrameCapture.java:22-26` — "captures what the player ACTUALLY sees — the main render target's colour texture, post-world, pre-HUD" via `LevelRenderEvents.END_MAIN` + `Screenshot.takeScreenshot`; FOV raised to `AGENT_FOV=110` (`FrameCapture.java:67-73`), explicitly capped at "the MAX a human can set in MC ('Quake Pro')"; gamma-correction (`FrameCapture.java:76-103`) framed as parity with a human maxing the brightness slider, "no X-ray — it only lifts the intensity of what the camera already rendered."

---

### (c) Every field brain → mod (`RawCommand`, `ShmChannels.hpp:295-340`, decoded `Voyager.java:592-719`)

`sizeof(RawCommand) == 112` (`ShmChannels.hpp:341-343`).

| offset | field | type | action |
|---|---|---|---|
| 0 | `seq` | u64 | decision counter (de-dupe / logging) |
| 8 | `walk` | u8 | 1 = hold "forward" |
| 9 | `jump` | u8 | 1 = hold "jump" |
| 10 | `attack` | u8 | 1 = hold "attack" (mine/fight) |
| 11 | `use` | u8 | 1 = hold "use" (place/interact — also how eating/bed-use/chest-open happen, via the game's own crosshair targeting, no explicit target-entity-id field) |
| 12,16 | `yaw,pitch` | f32,f32 | desired camera orientation (used when `has_move==0`) |
| 20,24 | `move_x,move_z` | f32,f32 | walk-toward world (x,z) target when `has_move!=0` |
| 28 | `has_move` | u8 | 1 = walk toward (move_x,move_z), auto-yaw; mining-on-the-move keeps the brain's `pitch` (`Voyager.java:611-617`) |
| 32..95 | `say[64]` | char | narration shown in MC chat, de-duped (`Voyager.java:625-633`) |
| 96 | `craft` | u16 | `recipe::*` enum (legacy path): NONE=0, PLANKS=1, STICKS=2, CRAFTING_TABLE=3, WOODEN_PICKAXE=4, STONE_PICKAXE=5, FURNACE=6 (`ShmChannels.hpp:282-290`) |
| 98 | `inspect` | u8 | 1 = capture one INSPECT hi-res frame this tick |
| 100 | `craft_item` | u16 | craft-by-RESULT: item-table id; supersedes `craft` when non-zero, resolved via the real `RecipeManager` |
| 102 | `hold_slot` | u8 | bit flags: `0x40`=best-pickaxe-in-hand, `0x10`=hold `hold_item` by id, `0x80\|slot`=select hotbar slot (slot=low nibble), `0x20`=curate-hotbar pulse (with `curate_item`) |
| 103 | `map_range` | u8 | requested `localmap.v1` ACTIVE radius (0=paused, clamped to `kRMax`=24) |
| 104 | `smelt_item` | u16 | smelt-by-RESULT: item-table id of ingot/result; runs a REAL furnace cook (no instant smelt) |
| 106 | `curate_item` | u16 | item id to move into hotbar when `hold_slot` bit `0x20` set |
| 108 | `drop_item` | u16 | item id to drop one stack of (load management) |
| 110 | `hold_item` | u16 | item id to hold in hand when `hold_slot` bit `0x10` set (build-block/flint&steel selection) |

---

### (d) ABI version + magic mechanism (contract-drift detection)

Each channel has its own `(magic, version)` pair (`ShmChannels.hpp:350-365,418-420,450-452,518-520`):
- Perception: `kPerceptionMagic=0x50485250` ("PHRP"), version 3.
- Command: `kCommandMagic=0x50484344` ("PHCD"), version 3 (shares `kChannelVersion`).
- SCOUT frame: `kFrameMagic=0x50484652` ("PHFR"), version 1.
- INSPECT frame: `kFrameHiMagic=0x50484648` ("PHFH"), version 1.
- Local map: `kLocalMapMagic=0x50484C4D` ("PHLM"), version 2.

Mechanism (`ShmRegion.hpp:24-26,239-310,373-384`): `create()` writes `version` and `agent_pid` first, then writes `magic` LAST behind a release fence — "consumers waiting for magic != 0 see a fully initialised header" (no torn/partial read). `open()` reads the header, then checks `hdr->magic != magic` and `hdr->version != expected_version`; **either mismatch unmaps the region and returns `std::unexpected(Error{ErrorCode::SchemaMismatch})`** — a loud, typed failure, not silent corruption. Changelog is hand-maintained in comments (`ShmChannels.hpp:354-365`): v1 initial, v2 = `RawCommand` +smelt_item (104→112B, the one planned command-ABI break), v3 = WAVE 1b additive perception bump (1232→1496B). The doc explicitly notes: "the supervisor rebuilds + relaunches BOTH together (a v1/v2 mismatch makes ShmRegion::open() fail — the intended ABI guard)."

---

### (e) Frame channels

| channel | resolution | format | update policy |
|---|---|---|---|
| `phyriager.frame.v1` (SCOUT) | 384×216 (16:9) | RGB, 3ch, 248832 B (~243 KB) | continuous; mod captures every 12 render frames (`CAPTURE_INTERVAL`, `FrameCapture.java:57-58`), ~5 Hz @ assumed 60 fps |
| `phyriager.framehi.v1` (INSPECT) | 768×432 (16:9, 4× SCOUT detail) | RGB, 3ch, 995328 B (~972 KB) | **on-demand only**: mod captures ONE frame when `RawCommand.inspect==1` that tick (`FrameCapture.java:204-236`); "D-2/D-12: hi-res buffer is paid for only when used" |
| `phyriager.localmap.v1` | 49³ = 117649 cells (`kRMax=24`, `kSide=49`) per axis, ~115 KB/cube × 2 (cell + light) | 1 byte/cell: low 7 bits = `block::*` category, high bit `0x80`=walkable (stand-here); parallel `light[]` cube = numeric 0..15 game light | dynamic ACTIVE sub-cube per `RawCommand.map_range` (0=paused); refill cadence: R≤8 fills **every tick**, larger R fills every 8th tick (`LOCALMAP_SLOW_EVERY=8`, `Voyager.java:200,488-493`) |

All three publish under ONE seqlock write window per snapshot (`begin_write`/RAII guard), so metadata (origin/eye/active_r/game_tick) and the cube(s) never tear relative to each other (`ShmChannels.hpp:483-487,497-501`; `phyriager_grifo.cpp:120-162,394-408`).

---

### (f) Fields that leak MORE than a human could see (candid flags)

1. **Exact world position (`px,py,pz`) and exact look angles (`yaw,pitch`)** — full float precision, no rounding, no F3-gate. In vanilla play this precision is only visible via the optional F3 debug overlay, not the default HUD. Arguable but real: F3 is a standard vanilla toggle (not a mod/X-ray), so this is a "debug-parity" choice, not a cheat — but it should be an explicit, stated assumption in the formal contract rather than implicit.
2. **`vision[].cat` (coarse block category) has NO distance limit and NO light gate** — at 96 blocks (`kRayMax`) or in pitch darkness, the brain still learns e.g. ORE vs STONE vs LOG at full fidelity, which a real player could not discern from that far / in the dark. This is the strongest genuine "vision" honesty gap found (contrast: `block_id`, the FINE identity, IS correctly gated at 24 blocks).
3. **Asymmetric darkness handling** — entities require light≥4 at night to be seen (`Voyager.java:520`), but the block-vision fan (`castVisionRay`) has no light check at all, ever. A pitch-black cave still yields a full geometric read of the walls via `vision[]`, while a mob standing in that same cave is invisible. Internally inconsistent honesty model.
4. **`game_tick`** — not visible to a player in any standard UI (F3 shows "Day N", not the raw tick counter); minor, likely accepted as engineering/sync metadata rather than perceptual leakage.
5. **Audition has no coded distance cap** (see key finding #6) — relies entirely on the implicit behavior of Minecraft's own sound engine, not a mod-side check; worth making explicit.

### (g) Fields a human WOULD see that the bridge does NOT deliver (gaps)

- **Status/potion effects** (buff/debuff icons) — no field anywhere in `RawVitals`/`RawPerception`.
- **Entity species/name** — only 7 coarse buckets (`ent::*`); a human distinguishes cow/sheep/pig/villager (all → PASSIVE) and zombie/skeleton/spider/enderman (all → HOSTILE); no name-tag text.
- **XP progress bar** (fractional 0..1 toward next level) — only `xp_level` (integer) is delivered.
- **Dimension** (Overworld/Nether/End) — `biome` string is delivered but not the dimension id; visually obvious to a human (red fog, void, etc.) but absent from the wire format.
- **Boss bars** (e.g. Ender Dragon/Wither health bar at top of screen) — not delivered.
- **Chat messages from others / system messages** — the brain WRITES narration to chat (`RawCommand.say`) but there is no read-back channel for incoming chat a human would read.
- **Advancement/title/subtitle toast text** — only sound *subtitles* are captured (`PhyriagerSound`), not achievement toasts or title-card text.
- **Enchantments on held/worn items** — `gear[]`/`inv[]` carry item id + durability, not enchantment glint/level.
- **Action-bar hint messages** (e.g. "Can't sleep now", "Not enough blocks") — not delivered.
- **Sleep/respawn/bed-spawn state** — no field.



---

## SUPERVISOR CHANNEL (build-phase)

**Status: build-phase tooling, operator-authorized 2026-07-08. This section documents a
channel that is DELIBERATELY OUTSIDE the perception/actuation contract above.**

> **Amendment 2026-08-02 — OPEN DECISION, do not assume it carries over.** This channel
> was designed for a *singleplayer* game and is implemented against the integrated
> server's own dispatcher (`createCommandSourceStack()` → `performPrefixedCommand`, permission
> level 4). Under the network-client architecture (`VISION.md` §8) the agent's mod runs in a
> **client** JVM, which has no such dispatcher — so **the channel breaks by construction**,
> and with it the only path that bypassed the honesty model. That is a tightening and should
> be treated as a feature.
>
> It can only come back by installing a mod component on the dedicated server, which would
> make a permission-level-4 bypass reachable inside a world other people play in. Whether to
> do that — and if so, gated how — is an **operator decision that has not been made**. Until
> it is, the build-phase supervisor channel MUST be considered **unavailable** in the
> server deployment, and any plan that relies on `/tp`-style unsticking MUST name a
> replacement that stays inside the player-input channel. Tracked as a security risk in the
> 26.2 migration RISK_REGISTER.

The **supervisor command channel** lets an *external supervisor* (a human operator or a
supervising LLM) inject vanilla Minecraft **server commands** — `/tp`, `/kill`,
`/advancement revoke`, `/difficulty`, `/locate`, `/time query`, … — into the *running*
singleplayer game, for build-phase setup, teardown, and reproduction of world states. It
exists so a scenario can be arranged (or an agent unstuck) without hand-editing the world.

It is implemented by `mod/.../SupervisorCommands.java` (registered from `Phyriager.java`)
and driven from outside by `tools/game_command.py`.

### It is NOT part of the agent's perception or actuation contract

Everything the rest of this document specifies concerns what the **agent (brain)** may
perceive and how it may act. The supervisor channel is a **separate authority**:

- It is **not a perception field** — it delivers nothing to the brain's grifo, and the
  brain cannot read `COMMANDS.jsonl` / `COMMAND_RESULTS.jsonl`.
- It is **not an agent actuation** — commands run as the **server console** (permission
  level 4) via the integrated server's own command dispatcher
  (`createCommandSourceStack()` → `performPrefixedCommand`), **not** through the agent's
  input path (no synthetic key/mouse, no `RawCommand`). It bypasses the honesty model on
  purpose: it is the *operator's* lever, not the *agent's* capability. Nothing done over
  this channel counts as, or informs, agent behavior.

### The FIREWALL

The channel and the agent's grifo share **no state**: `SupervisorCommands` never touches
the bridge DLL, the SHM regions, `Voyager`'s command decode, or any brain field; the brain
never reads the supervisor files. There is **no code path** from the brain / `RawCommand`
into this channel or back. A supervisor can move the world; the agent cannot reach the
lever that moves it.

### The enable-file gate (the kill switch)

The poller activates **only if the marker file exists**:

    <base>/SUPERVISOR_MODE.enabled

`<base>` defaults to `G:/Phyriager/supervisor/` and is overridable by the
`-Dphyriager_supervisor.path=…` JVM system property or the `PHYRIAGER_SUPERVISOR_PATH`
environment variable. With the marker **absent**, the server-tick poll returns immediately
— it reads no commands and executes nothing. **A real run DELETES the marker**, which makes
the channel provably dead; this document then describes the *only* interface to the game —
the honest perception/actuation contract above.

### Wire protocol (JSON Lines)

| File | Direction | Line shape |
|------|-----------|------------|
| `<base>/COMMANDS.jsonl` | supervisor → mod | `{"id":N,"cmd":"tp @p 100 80 100"}` |
| `<base>/COMMAND_RESULTS.jsonl` | mod → supervisor | `{"id":N,"cmd":"…","ok":true,"result":"<truncated feedback>"}` |
| `<base>/SUPERVISOR_MODE.enabled` | gate | presence = armed; absence = dead |

The mod polls `COMMANDS.jsonl` on the **server thread** at ~1 Hz (a 20-tick modulus on
`END_SERVER_TICK`), executes each line whose `id` exceeds the last executed id, and appends
a result line. The last executed id is **re-seeded at startup from the highest id in
`COMMAND_RESULTS.jsonl`**, so a game restart never re-runs an already-executed command.
`tools/game_command.py "tp @p ~ ~20 ~"` appends the next-id line and tails the results file
for the matching id (default 10 s timeout), printing `ok` + feedback.
