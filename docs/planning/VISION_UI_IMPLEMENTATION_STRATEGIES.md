# VISION_UI_IMPLEMENTATION_STRATEGIES — edit sites + the pinned SSE contract

**Status:** `designed` → building. Tier 1 pair of
[`VISION_UI_MASTER_PLAN.md`](VISION_UI_MASTER_PLAN.md).

## PIVOT DELTAS (ratified 2026-07-08 — apply over the sections below)

1. **DROP getDisplayMedia entirely** (S2): the primary canvas = `frame.v1`
   rendered sensor-true — poll `/frame.png` every 150 ms with an `ETag`/seq
   guard (the bridge exposes the frame seq; unchanged seq ⇒ 304/skip), display
   at native rate (~5 Hz), nearest-neighbor upscale, and show the measured
   frame-rate meter. Overlays project onto IT with the FIXED capture params
   (vertical FOV 110 = the mod's AGENT_FOV, aspect 16:9) — no calibration
   slider; a residual misalignment IS a finding, not a knob.
2. **NEW endpoint `GET /localmap.bin`** (S1): raw little-endian dump — header
   {origin xyz i32×3, active_r i32, game_tick u64, side u32=49} + cells[49³]
   u8 + light[49³] u8, seqlock-consistent, served at whatever rate it's asked
   (frontend polls ~2 Hz). Decode layout verified from ShmChannels.hpp
   (localmap magic 0x50484C4D, version 2).
3. **NEW v1 view: spatial slices** (S2): top-down 49×49 slice at player Y
   (±offset slider) + a lateral slice along the facing axis — cells colored by
   block::* cat, brightness by light[], unseen=dark hatch, walkable flag
   (bit 0x80) as tint; overlay rays (projected to the slice plane), entities,
   route waypoints + plan target. Canvas 2D, no libs.
4. **NEW v1: disagreement detector** (S2, client-side over the SSE data):
   (a) entity in entities[] whose projection falls OUTSIDE the frame bounds →
   flag "fan-sees / VLM-can't"; (b) localmap cell walkable but the coincident
   ray reports WATER/LAVA/air-below → flag; (c) `llm` digest text naming an
   entity class absent from entities[] (substring heuristic over the digest,
   marked heuristic) → flag "possible hallucination"; (d) current plan target
   (gather cat) with zero matching ray hits → flag "target unseen". Each flash
   = an on-screen badge + a row in a disagreements panel (with timestamps).
5. **NEW v1: derived-layer slot — client-side Sobel EDGES** over the frame
   canvas (toggle; pure JS convolution on 384×216 = trivial). Slots labeled
   for future flow/motion layers (disabled placeholders).
6. Rate meters per channel (frame Hz, perception Hz, localmap Hz, telemetry
   events/s) always visible.

## The PINNED bridge↔frontend contract (both agents build against this verbatim)

- `GET /` → serves `index.html`. `GET /frame.png` → latest frame.v1 as PNG
  (404 if the channel is absent; response carries `X-Frame-Seq`). `GET
  /localmap.bin` per delta #2. `GET /events` → SSE stream, messages:
  - `event: perception` (10 Hz) `data:` `{t, pos:{x,y,z}, yaw, pitch, eye_y,
    health, food, air, armor, xp, light, time_of_day, is_day, weather, biome,
    dim, held:{cat,dur}, caps,
    entities:[{x,y,z, cat, flags}...] (ABSOLUTE positions),
    rays:[{hx,hy,hz, dist, cat, block_id}...55] (ABSOLUTE hit points; dist==96 ⇒ open ray),
    interact:[{x,y,z, kind, state}...], sounds:[{dx,dz, text}...],
    inv:[{item_id,count}...], gear:[{item_id,dur_pct,slot}...]}`
  - `event: telemetry` (as they arrive) `data:` the raw pinned JSONL event objects.
  - `event: mind` (1 Hz) `data:` mind.json passthrough.
  - `event: digest` (1 Hz) `data:` supervisor DIGEST.json passthrough.
  - `event: status` (1 Hz) `data:` `{shm:bool, telemetry:bool, mind:bool, digest:bool, abi:int}` — per-source liveness for the dead-panel labels.

## S1 — bridge (`tools/vision_ui/bridge.py` + `tools/vision_ui/gen_offsets.cpp`)

- `gen_offsets.cpp`: one-shot dumper — includes ShmChannels.hpp, prints
  `offsetof`/`sizeof` for every RawPerception field + FrameHeader as a Python
  dict; its output is EMBEDDED in bridge.py as `OFFSETS_V3` (regenerate on ABI
  bump). Compile ad hoc with g++ (not wired into CMake).
- SHM attach: Windows named mapping — read `framework/ipc` ShmRegion.hpp
  FIRST-HAND for the exact name/prefix convention; `mmap.mmap(-1, size,
  tagname=...)` read pattern; gate `magic==0x50485250 && version==3` else
  refuse loudly. Seqlock read: seq even → copy buffer → seq unchanged, ≤3
  retries else keep last snapshot (mirrors ipc's own contract).
- Geometry reconstruction (mirrors the mod, verified from
  `mod/src/main/java/.../Voyager.java` — cite the lines in your report):
  the 55-ray fan directions (11 cols ±55°H × 5 rows ±35°V around yaw/pitch —
  copy the EXACT iteration order + angle formula from castVisionRay's caller),
  hit = eye + dir·dist; entity/interact absolute = player_ref + (dx,dy,dz)
  (verify whether the mod's deltas are eye- or feet-referenced).
- Telemetry tail (newest events_*.jsonl, torn-line tolerant), mind.json +
  DIGEST.json polling, /frame.png via a minimal stdlib PNG encoder (zlib) over
  frame.v1's RGB payload.
- CLI: `--port` (default 8877), `--telemetry-dir`, `--state-dir`, `--mind`,
  `--digest`. Ends with `# Made with my soul - Swately <3`.

## S2 — frontend (`tools/vision_ui/index.html`, single file, no external deps)

- "Capturar juego" button → `getDisplayMedia({video})` → `<video>`; overlay
  `<canvas>` sized to the video; projection: world → camera (yaw then pitch
  rotation) → perspective (vertical FOV slider default 70, Quake-Pro preset
  110; aspect from the video) → screen. Cull behind-camera.
- Overlays (operator's screenshot style): entity = box + leader line + label
  (`cat` name + flags, color by hostility); rays = dots colored by block cat,
  dimmer past the 24-block discern ring, open rays skipped; interactables =
  diamond markers; sounds = edge-of-screen bearing arrows (dx,dz); current
  plan target (from the latest `plan` telemetry event) = highlighted ring +
  the digest text.
- Panels (dark theme, right/bottom docks): decision tree (mind.json goal →
  latest plan digest chain → primitive → stuck banner), vitals strip
  (time_of_day==-1 rendered as "time: unknown" — show the honesty), live
  telemetry feed (last 50, kind-colored), LLM panel (last calls, latency,
  lessons block if present in the digest), progress (adv done/125 from
  digest/mind), frame.v1 inset labeled "VLM view (384×216)".
- Per-panel dead-state from `status` events. No build step, no CDN (CSP-clean,
  works from the bridge's own server).

## Validation

- Bridge: with the game+mod running (or a synthetic writer if not), paste 3
  consecutive consistent perception SSE payloads + a version-gate refusal test
  (corrupt the expected version constant in a copy). Frontend: open against
  the live bridge; panels populate from a `voyager_agent.exe --telemetry-smoke`
  run; overlay sanity = operator eye-check (declared gate).
- Both agents: report what was NOT validated (no game running ⇒ synthetic
  only — say so).
