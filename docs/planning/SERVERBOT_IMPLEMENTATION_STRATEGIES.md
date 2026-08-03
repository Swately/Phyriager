# SERVERBOT_IMPLEMENTATION_STRATEGIES — concrete edit sites for the 26.2 server-assistant change

**Companion to:** [`SERVERBOT_MASTER_PLAN.md`](SERVERBOT_MASTER_PLAN.md) (Tier 2) ·
[`SERVERBOT_RISK_REGISTER.md`](SERVERBOT_RISK_REGISTER.md).
**Status:** `designed`. No strategy below has been implemented, built, or measured.
**Measurement provenance:** every count in this document was produced by a command against
the working tree on 2026-08-02, not from memory. API deltas for 26.2 are **[V2]** and MUST be
re-verified with `javap` against the 26.2 jar before the edit that depends on them.
**Date:** 2026-08-02.

---

## S0 — Toolchain (phase P0)

| Component | Now (verified) | Target | Source |
|---|---|---|---|
| `minecraft_version` | 26.1.2 | **26.2** | operator decision |
| `loader_version` | 0.19.2 | **≥0.19.3** | Fabric 26.2 announcement [V2] |
| `loom_version` | 1.16-SNAPSHOT | **1.17** | idem |
| Gradle wrapper | 9.4.1 | **9.5.1** | idem |
| `fabric_api_version` | 0.150.0+26.1.2 | **0.156.0+26.2** | Modrinth, published 2026-07-28 |
| JDK | 21.0.12 installed | **25** | `fabric.mod.json` `"java": ">=25"`; mixins `compatibilityLevel: JAVA_25` |

Edit sites: `mod/gradle.properties` (5 keys), `mod/gradle/wrapper/gradle-wrapper.properties`
(`distributionUrl`), `mod/src/main/resources/fabric.mod.json` (`depends.minecraft`).

**Also required and absent from the machine:** CMake, Ninja, a C++23 compiler (MinGW-w64 g++
or MSVC Build Tools), and a real Python 3 (the present `python.exe` is the Microsoft Store
alias and is not an interpreter). Without these, the native bridge, the brain, the extractors
and the router cannot be built or run.

## S1 — Mod version port, architecture untouched (P1)

The mod is 12 Java files and 4 mixins. Port order = smallest blast radius first.

**S1a — Mixin survival.** `phyriager.mixins.json` (`ExampleMixin`) and
`phyriager.client.mixins.json` (`ExampleClientMixin`, `FocusIndependenceMixin`,
`SubtitleCaptureMixin`). The at-risk one is **`SubtitleCaptureMixin`**, which targets
`@Mixin(SubtitleOverlay.class)` injecting at `onPlaySound` HEAD — 26.2 reorganised GUI classes
toward dedicated `Gui`/`Hud` types [V2]. This mixin **is** the hearing sense; if it fails, the
agent goes deaf and the failure is silent unless tested. `defaultRequire: 1` means a missed
target is a hard load failure, which is the desired behaviour — do not relax it.

**S1b — Frame capture.** `FrameCapture` uses `LevelRenderEvents.END_MAIN` +
`Screenshot.takeScreenshot(mc.getMainRenderTarget(), Consumer<NativeImage>)`. 26.2 reworked the
GPU layer: `RenderTarget#blitToScreen` removed → `GpuSurface#blitFromTexture`; `TextureFormat`
→ `GpuFormat`; `GpuDevice#presentFrame` → `GpuSurface#present` [V2]. Re-verify the exact
`Screenshot` signature with `javap` before touching it. **Strategic note:** 26.2 adds a Vulkan
backend and announces OpenGL's eventual removal — this capture path has a shelf life, and any
rewrite here SHOULD prefer the Blaze3D-level API over anything OpenGL-shaped.

**S1c — Open-screen classification.** `PhyriagerClient.classifyScreen(mc)` feeds the
`open_screen` field (TIER-A, ratified). GUI relocation [V2] puts it at risk. Verify.

**S1d — Everything else.** `KeyMapping`, `RecipeManager`, `openMenu`/`quickMoveStack`, and
`Level` block queries showed **no** breaking changes in the 26.2 primer [V2]. Treat that as a
hypothesis to falsify with `javap`, not as a fact.

## S2 — Data re-harvest (P2)

`brain/data/` holds **19 files pinned `_26.1.2`**: `advancements`, `advancements_full`,
`block_drops`, `block_table`, `entity_drops`, `fuels`, `item_table`, `loot_blocks`,
`loot_chests`, `loot_entities`, `loot_gameplay`, `ore_priors`, `recipes`, `recipes_all`,
`resource_depth`, `tags_blocks`, `tags_items`, `weapon_cooldowns`, plus `landmarks.json`
(world-specific, not version-pinned).

Extractors: `tools/extract_advancements.py`, `extract_block_drops.py`, `extract_block_table.py`,
`extract_entity_drops.py`, `extract_item_table.py`, `extract_recipes.py`,
`extract_resource_depth.py`, `tools/harvest/harvest_jar.py`, `harvest_ore_priors.py`.

**The load-bearing hazard:** `block_id` / `item_id` in the ABI are **indices into these tables**
(logbook C-6: `oak_log→639`, `oak_leaves→638`; the torch is item 1311). Re-extraction moves
every index. Therefore:

- Regenerate as `*_26.2.json`; **keep the `_26.1.2` files** (W5).
- The extractors themselves may break: 26.2 splits registration into `BlockIds`,
  `BlockItemIds`, `ItemIds` [V2].
- **Produce a diff report**, not just new files: added/removed/renamed entries and index
  shifts. An unexplained delta is a defect, not a curiosity.
- `ADVANCEMENTS_DAG.md` is already written against 26.2 (126 advancements) and its version
  warning is now resolved — but the **harvest remains the single source of truth (D-16)**; the
  doc is the human-readable reference.

**State disposition** (verified 2026-08-02):
- `state/lessons.jsonl` — 18 entries, prose with file:line references, **no numeric IDs**.
  Carries over intact. Line references may have drifted; that is a doc-accuracy issue, not a
  correctness one.
- `state/seenmap_Phyriager.v1.bin` (2.4 MB) and `state/routes_Phyriager.v1.json` — world-specific.
  A new server world makes them meaningless. **Archive with a version+world suffix; do not migrate.**
- `costs_measured.v1.json` — keyed by `(prim, method, item)`; the item index moves. Either
  remap through the diff report or archive and re-accumulate. Re-accumulating is honest and cheap;
  remapping is faster but must be verified per row.

## S3 — Perception to the client (P3)

Measured surface in `Voyager.java` (2 465 lines): `ServerPlayer` ×33, `ServerLevel` ×31.
The counts overstate the work — the *calls* are almost all common-supertype API:

`lvl.*`: `getBlockState` ×14 · `getMaxLocalRawBrightness` ×3 · `getGameTime` ×3 · `clip` ×3 ·
`getBlockEntity` ×2 · `canSeeSky` ×2 · `isThundering` · `isRaining` · `getSkyDarken` ·
`getEntities` · `getBiome` · `fuelValues` — all on `Level`/`LevelReader`, present on `ClientLevel`.
Only `lvl.getServer()` ×3 is server-only (it feeds the fuels dump — see S3c).

`p.*`: `getInventory` ×22 · `blockPosition` ×11 · `getItemBySlot` ×5 · `getX/Y/Z` · `getYRot` ×3 ·
`getXRot` ×3 · `getEyePosition` ×3 · `getMainHandItem` ×2 · `getLookAngle` · `getHealth` ·
`getFoodData` · `getDeltaMovement` · `getBoundingBox` · `isInWater` · `onGround` · `isSprinting` ·
`isShiftKeyDown` · `isOnFire` — all on `Player`/`LivingEntity`/`Entity`, present on `LocalPlayer`.

**S3a — Widen the type declarations first.** Change `ServerLevel`→`Level` and
`ServerPlayer`→`Player` on every signature that only uses the common API. This is mechanical,
compiles under the *current* architecture, and is independently verifiable — do it as its own
step so a regression here is unambiguous.

**S3b — Move the tick hook.** `ServerTickEvents.END_SERVER_TICK` (registered at `Voyager.java:330`,
resolving the player via `server.getPlayerList().getPlayer(playerId)`) → `ClientTickEvents.END_CLIENT_TICK`
with `mc.player`. The 160 statics stop being a cross-JVM bridge and become ordinary local state;
this is a simplification, but every one MUST be re-checked for thread affinity — the render thread
also touches some (`FrameCapture`), and the old server/client thread split was doing work that is
now implicit.

**S3c — Fuels dump.** `dumpFuels(MinecraftServer)` writes `fuels_<ver>.json`. On a client there
is no server to read. Move it to the extractor pipeline (S2) where it belongs; it is build-time
data, not runtime perception.

**S3d — The render-distance bound (open unknown).** `ClientLevel.getBlockState` returns air-like
defaults outside loaded chunks. `fillAndPublishLocalMap(p, lvl, R)` must not silently read
unloaded space as "not solid" — that would be a **perception lie of exactly the class that caused
the buried-agent arc** (logbook, 2026-07-10 item 8). The localmap MUST distinguish *unknown* from
*air*. Measure the real bound against render distance; do not assume it.

## S4 — Actuation (P3)

`PhyriagerClient` needs **no architectural change**: it already presses real keys
(`KeyMapping.setDown`/`click` on `mc.options.keyUp/keyJump/keyAttack/keyUse/keySprint/keyShift`),
which is exactly the honest path on a network client. Two checks:

- The dead-man (`DEAD_MAN_TICKS`, releases all inputs on a stale command seq) becomes **more**
  important, not less: network latency adds a second staleness source. Keep it; re-tune only on
  measurement.
- Server-side movement validation now applies. Expect it to expose locomotion bugs that
  singleplayer masked. That is information, not regression.

## S5 — Crafting on a client (P4)

The real rewrite. Server-side sites: `RecipeManager` ×9 · `quickMoveStack` ×10 ·
`closeContainer` ×6 · `openMenu` ×2 · `p.drop` ×2, spread across `tryCraft`, `tryCraftByResult`,
`trySmeltByResult`, `stepSmeltFsm`, `craftVia2x2Menu`, `armCraft3x3`, `stepCraftFsm`,
`ensurePlanks`, `ensureSticks`, `placeTableNear`, `placeFurnaceNear`.

**The asset that makes this tractable:** the multi-tick craft FSM already exists. It was built
on 2026-05-30 to fix the single-tick menu flash — `armCraft3x3` opens the menu, `stepCraftFsm`
dwells then fills, takes, and closes across ~1.8 s. **A network round-trip needs precisely that
shape.** The FSM is kept; what changes is what each step calls (client menu interaction and
recipe-book placement instead of the server dispatcher), plus a real timeout on every state,
because a packet can be lost where a method call could not fail.

Recipe knowledge moves to the harvested `recipes_26.2.json` (S2) rather than a live
`RecipeManager` — the client does receive recipes, but the harvested table is already the
brain's source of truth and avoids a second one (D-16, one source per fact).

## S6 — Chat in (P5)

**Nothing exists.** Verified: no chat hook anywhere in the mod, and the brain-side pipe is
occupied — `ChatRingEvent` is defined (`GameStatePods.hpp:125`), `drain_chat` is declared
(`DataTap.hpp:50`), and the planner injects drained events into the observation
(`VoyagerPlannerLogic.cpp:958-966`), but `shm_drain_chat` (`ShmDataTap.cpp:176`) **fabricates a
synthetic `"ENV"` event carrying the observation digest**. The chat channel is being used as the
observation channel.

- **S6a — Disambiguate before extending.** Either give the observation its own carrier and free
  `ChatRingEvent` for real chat, or keep both and discriminate on `sender` (`"ENV"` reserved).
  Freeing it is cleaner; discriminating is cheaper. Decide explicitly, record in the logbook.
- **S6b — Capture in the mod.** A client-side chat receive hook, per-line: sender UUID, sender
  display name, message, tick. **The UUID is mandatory** — the authority ladder keys on it
  (VISION §5.1) and display names are spoofable.
- **S6c — ABI growth.** Chat lines are variable-length and bursty; a fixed field in
  `RawPerception` (1 496 B today) is the wrong shape. Use a stream ring, mirroring the existing
  `Publisher<ChatRingEvent,32>` design. Any layout change bumps the ABI version and forces the
  coordinated jar+dll+brain restart.
- **S6d — The tier gate lives at the boundary, not in the prompt.** A message from a player
  below the required tier MUST be dropped or downgraded to ambient **before** it is composed into
  an LLM request. Instructing the model to ignore untrusted text is not a control (RISK SR1).

## S7 — Chat out and need→ask (P6)

- **S7a — Speak for real.** Today `RawCommand.say[64]` is rendered with
  `p.sendSystemMessage(...)` — visible only to the agent itself. On a server the agent must send
  an actual chat message through the client's normal path, so other players see it.
- **S7b — 64 bytes is not a sentence.** `say[64]` at offset 32..95 within `sizeof(RawCommand)==112`
  is ~12 useful characters for narration. Conversation needs a wider carrier; this is an ABI
  change, so it batches with S6c.
- **S7c — The ask loop.** When a need cannot be met autonomously, emit a specific request naming
  the item and the quantity, then enter a bounded wait that (i) does not stall the agent — it
  continues the curriculum or survival meanwhile, (ii) detects satisfaction by inventory delta,
  not by a player saying "done", and (iii) expires and retries or abandons rather than blocking
  forever.

## S8 — Task intake (P5)

An authorized message becomes a **goal in the existing planner**, never a side-channel:

1. Tier check (S6d) — before anything else.
2. Intent parse → an objective the WorldGraph already understands (item + quantity, or a
   named primitive). An unparseable request is answered with a question in chat, not guessed at.
3. Injection as a standing goal with priority above the curriculum and **below the survival
   drives**, so preemption is automatic and inherits existing behaviour.
4. Narrate the transitions: accepted, paused (with the reason), resumed, done, refused.
5. Completion is verified by measured world/inventory delta — the same oracle discipline as an
   advancement.

## S9 — Brain and router (P7, independent)

- The brain needs **no change**: it already speaks the Ollama protocol to a configurable
  endpoint (`PHYRIAGER_OLLAMA_ENDPOINT`), and `llm_router.py` impersonates that endpoint.
- **Add prompt caching before the first paid run.** The router sends no `cache_control` (verified:
  zero occurrences). The system prompt is 2 335 chars (`VoyagerPlannerLogic.cpp:904-938`) plus the
  tool schema, identical across calls — measured 6 857 LLM calls across 31 telemetry runs, at
  5.4–18.8 calls/min. That repeated prefix is the dominant input cost and the cheapest lever.
- Set `ANTHROPIC_API_KEY` and an explicit `ROUTER_BUDGET_USD_HOUR` (default 0.50). Below budget
  the router falls back to local — which, with no local model, now means **no LLM at all**. The
  fallback path MUST be re-examined for that case; the measured 2026-07-10 ablation says the agent
  still functions, but degraded-mode behaviour should be deliberate, not accidental.
- Output cost is negligible and measured: mean 161 chars over 810 calls (max 163). Input is the cost.

## S10 — The view (P8 only)

`tools/vision_ui/bridge.py` attaches to SHM through `ctypes.wintypes` + `OpenFileMapping` —
Windows-only, same-machine. It stays as-is while the agent runs on Windows. Only the optional
server migration needs the POSIX `shm_open` path. Its ABI offset table is generated by
`gen_offsets.cpp` and **MUST be regenerated on any ABI bump** (S6c) — the file warns against
hand-editing offsets; heed it.

## S11 — Verification discipline

- Every Mojmap API claim is confirmed with `javap` against the 26.2 jar before the edit rests
  on it. [V2] is not good enough to build on.
- `ctest -L voyager` green is `tested`, never `validated`.
- A phase gate binds to the exact claim it tested; if the claim mutates, the gate is void.
- Running the test suite while the game is live stamps headers on production SHM regions
  (self-inflicted hazard found 2026-07-10). Do not.
