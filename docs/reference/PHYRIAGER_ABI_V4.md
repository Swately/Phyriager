# PHYRIAGER ABI v4 — the grifo channel contract (byte-by-byte)

**Status:** `designed` (staged, not yet deployed). **Type:** reference — the
authoritative byte layout of the two grifo SHM channels at ABI **v4**. **Audience:**
whoever mirrors this into the C++ header `ShmChannels.hpp` (**Ola 3**) and the brain
consumer. The Java mod producer side (`Voyager.java` / `PhyriagerClient.java` /
`VoyagerBridge.java`) and the native adapter (`mod/native/src/phyriager_grifo.cpp`)
already implement this layout (jar staged in `mod/build/libs/`, dll rebuilt-green in
scratch, NOT deployed).

**Verification discipline:** every offset below was derived first-hand from the v3
`ShmChannels.hpp` (`brain/include/voyager/ShmChannels.hpp`, identical to
`G:/phyriad/apps/voyager_agent/include/voyager/ShmChannels.hpp` — verified `diff`-clean
2026-07-10) and the mod source. The v3 `static_assert(sizeof(RawPerception)==1496)`
anchors the arithmetic; the v4 numbers are computed from it and re-checked against the
compiler-visible field order.

---

## §0 — What v4 changes (summary)

| # | Change | Channel | ABI impact |
|---|--------|---------|-----------|
| 1 | `open_screen` perception field | perception | **in-place**: reuses `_pad0` @35 (u8). No size change. |
| 2 | FOV fan v2: `vision[]` 55 → 231 rays | perception | **grows** `sizeof(RawPerception)` 1496 → **2904** (+1408). Every field AFTER `vision[]` shifts +1408. |
| 3 | `jump` @9 now honored by the mod | command | **none** (field contracted since v1; the mod just started applying it). |
| 4 | `sneak` @29, `sprint` @30 (2-bit) | command | **in-place**: reuses `_pad[3]`. `sizeof(RawCommand)` stays **112**, every prior offset intact. |
| 5 | `FrameHeader.stamp_ns` now populated | frame / framehi | **none** (field always existed; the mod just started writing epoch-ns instead of leaving 0). |

**Version gate:** the SHM version gate is C++-side. **Ola 3 bumps
`shm::kChannelVersion` 3 → 4**; the native `create()`/`open()` calls already pass
`shm::kChannelVersion`, so a v3 brain then fails `open()` (`SchemaMismatch`) against
the v4 grifo — **correct and expected**. The Java mirror of this is
`Voyager.CHANNEL_VERSION_ABI = 4` (documentary; the effective gate is the header).

**Coordinated relaunch is mandatory.** The jar, the dll, and the brain MUST be rebuilt
and launched together:
- The jar calls `publishPerception` with a **new trailing `int openScreen` param** (JNI
  signature grew — precedent: WAVE 1b added the gear/interact/container params). Deploying
  the v4 jar against a dll WITHOUT that param = `UnsatisfiedLinkError` → the mod cannot
  publish perception at all. **Rebuild the dll with the jar.**
- The jar fills a **231-ray (1848 B)** vision buffer. Until the C++ header grows
  `kVisRays` to 231 and the dll is rebuilt, the native `memcpy(p.vision, …, sizeof(p.vision))`
  copies only the first 55 rays (safe truncation, no overrun) — so fan v2 is inert until
  Ola 3. Do NOT run the v4 jar against a v3 brain (garbage vision + the version gate is
  still 3). Stage → Ola 3 → coordinated restart.

---

## §1 — RawPerception (mod → brain), ABI v4

Struct is `alignas(8)`. Fields unchanged from v3 EXCEPT `_pad0`→`open_screen` and the
`vision[]` capacity. Offsets ≤ 527 are **identical to v3**; offsets ≥ 528 (everything
from `vision[]` onward) are v3 + 0 for `vision` start and **v3 + 1408** after it.

| Field | Type | v4 offset | Notes |
|-------|------|-----------|-------|
| `game_tick` | `u64` | 0 | |
| `px, py, pz` | `f32×3` | 8 | |
| `yaw, pitch` | `f32×2` | 20 | |
| `health` | `f32` | 28 | |
| `food` | `u8` | 32 | |
| `on_ground` | `u8` | 33 | |
| `in_water` | `u8` | 34 | |
| **`open_screen`** | `u8` | **35** | **v4: was `_pad0`.** 0 none · 1 crafting · 2 furnace · 3 inventory · 4 chest/container · 5 other. |
| `biome[24]` | `char×24` | 36 | |
| `vitals` | `RawVitals` (76 B) | 60 | unchanged |
| `entity_count` | `u8` | 136 | + `_pad1[3]` @137 |
| `entities[16]` | `Ent` (16 B) | 140 | |
| `inv_count` | `u8` | 396 | + `_pad2[3]` @397 |
| `inv[16]` | `Inv` (8 B) | 400 | ends @527 |
| **`vision[231]`** | `VisRay` (8 B) | **528** | **v4: 231 rays (21×11), was 55.** 231×8 = 1848 B → ends @2375. |
| `snd_count` | `u8` | **2376** | v3 was 968 (+1408). + `_pad3[3]` |
| `sounds[8]` | `Snd` (32 B) | **2380** | |
| `gear[5]` | `GearSlot` (4 B) | **2636** | |
| `interact_count` | `u8` | **2656** | + `_pad4[3]` |
| `interactables[8]` | `Interact` (16 B) | **2660** | |
| `is_container_open` | `u8` | **2788** | + `_pad5[3]` |
| `container[27]` | `ContainerSlot` (4 B) | **2792** | ends @2899 |
| *(tail pad to alignof 8)* | | 2900 | 4 bytes |
| **`sizeof(RawPerception)`** | | **2904** | v3 1496 + 1408 |

Nested struct sizes are **unchanged** (`GearSlot`==4, `Interact`==16, `ContainerSlot`==4,
`Ent`==16, `Inv`==8, `VisRay`==8, `Snd`==32, `RawVitals`==76) — only the `vision[]`
element COUNT changed.

### `VisRay` fan v2 layout (unchanged element, more of them)

```
struct VisRay { float dist; uint16_t cat; uint16_t block_id; };  // 8 B, unchanged
VisRay vision[kVisRays];   // kVisRays = kVisCols*kVisRows = 21*11 = 231
```

- **kVisCols = 21, kVisRows = 11, kVisRays = 231.** **kVisHalfH = 55.0f (unchanged),
  kVisHalfV = 55.0f (v4: was 35.0f).** kRayMax = 96.0f, kVisDiscernDist = 24.0f — unchanged.
- **Order (unchanged from v1): row-major, `idx = r*kVisCols + c`.** Row 0 = top, last row =
  bottom; col 0 = left, last col = right; centre cell (`r=5, c=10`, idx 115) = straight ahead.
  Angles: `pitch_r = pitch + kVisHalfV*(2r/(kVisRows-1) - 1)`, `yaw_c = yaw + kVisHalfH*(2c/(kVisCols-1) - 1)`.
  So col spacing = 110°/20 = 5.5°, row spacing = 110°/10 = 11°.
- `dist` = blocks to the first surface (== kRayMax when open). `cat` = `block::*` coarse
  category, ALWAYS set (**still NO light/distance gate** — the §4 leak; deliberately not
  hardened this batch, sequenced post-SeenMap). `block_id` = fine table index, only ≤
  kVisDiscernDist, else 0.

### `open_screen` (offset 35, the v3 `_pad0`)

**Ola 3 change:** in `ShmChannels.hpp`, rename `std::uint8_t _pad0;` →
`std::uint8_t open_screen;` (same offset 35, no size change) AND update
`mod/native/src/phyriager_grifo.cpp` line `p._pad0 = …` → `p.open_screen = …` in the
same coordinated rebuild (the native currently writes `_pad0` so it compiles against the
v3 header; once the field is renamed, that one native reference must follow). Add a
`namespace screen { NONE=0, CRAFTING=1, FURNACE=2, INVENTORY=3, CHEST=4, OTHER=5 }` if the
brain wants named constants. Source = the client's live `mc.screen` (honest: what the
human monitor shows, incl. orphaned screens the server thinks are closed).

---

## §2 — RawCommand (brain → mod), ABI v4 — `sizeof` UNCHANGED (112)

Every offset is **identical to v3**. v4 only gives meaning to three bytes that were
already `_pad`, and starts honoring one field the mod previously ignored. `sizeof` and
the existing `static_assert(sizeof(RawCommand)==112)` are intact.

| Field | Type | offset | v4 status |
|-------|------|--------|-----------|
| `seq` | `u64` | 0 | |
| `walk` | `u8` | 8 | |
| `jump` | `u8` | 9 | **v4: now HONORED** (held jump key; was decoded-but-ignored). Field contracted since v1 — no ABI change. |
| `attack` | `u8` | 10 | |
| `use` | `u8` | 11 | |
| `yaw, pitch` | `f32×2` | 12 | |
| `move_x, move_z` | `f32×2` | 20 | |
| `has_move` | `u8` | 28 | |
| **`sneak`** | `u8` | **29** | **v4: was `_pad[0]`.** bit0 = hold sneak (shift). |
| **`sprint`** | `u8` | **30** | **v4: was `_pad[1]`.** 2-bit: `00` client heuristic (default) · `01` force ON · `10` veto OFF. |
| *(reserved)* | `u8` | **31** | **v4: was `_pad[2]`.** RESERVED for jump-pulse-by-seq (MOVEMENT_CATALOG S4e / P2). Not decoded yet. Keep 0. |
| `say[64]` | `char×64` | 32 | |
| `craft` | `u16` | 96 | |
| `inspect` | `u8` | 98 | |
| `_pad_c0` | `u8` | 99 | |
| `craft_item` | `u16` | 100 | |
| `hold_slot` | `u8` | 102 | |
| `map_range` | `u8` | 103 | |
| `smelt_item` | `u16` | 104 | |
| `curate_item` | `u16` | 106 | |
| `drop_item` | `u16` | 108 | |
| `hold_item` | `u16` | 110 | |
| **`sizeof(RawCommand)`** | | **112** | unchanged |

**Ola 3 change (cosmetic, optional):** in `ShmChannels.hpp`, rename `_pad[3]` →
`sneak; sprint; _pad_jump;` (or keep `_pad[3]` and document the byte meanings) — the mod
READS these bytes by raw offset, so no header change is *required* for correctness; the
rename is documentation. **The brain must WRITE `sneak`@29 / `sprint`@30** for them to
take effect (brain-side wiring, not part of this mod batch). Until it does, both read 0 →
sneak off, sprint = client heuristic (v3 behavior preserved).

---

## §3 — Frame channels — `stamp_ns` now populated (no ABI change)

`FrameHeader.stamp_ns` (offset 40, `u64`) has always existed but the mod left it 0
(`"0 when synthetic"`). v4: `endFrame` / `endFrameHi` now write
`std::chrono::system_clock::now()` epoch-nanoseconds at capture. No struct change; a
reader that ignored `stamp_ns` is unaffected, one that trusted it now gets real capture
time (bridge-side frame-age tracking can switch from wall-clock-since-seq-change to this).

---

## §4 — Ola 3 checklist (the C++ header + native line, coordinated with the brain)

1. `ShmChannels.hpp`: `kChannelVersion` **3 → 4**.
2. `ShmChannels.hpp`: `RawPerception::_pad0` (offset 35) → `open_screen` (u8).
3. `mod/native/src/phyriager_grifo.cpp`: `p._pad0 = …` → `p.open_screen = …` (2 references
   are actually 1; see the marked line) — do this in the same rebuild as step 2.
4. `ShmChannels.hpp`: `kVisCols` 11 → **21**, `kVisRows` 5 → **11** (⇒ `kVisRays` 231),
   `kVisHalfV` 35.0f → **55.0f**.
5. `ShmChannels.hpp`: update `static_assert(sizeof(RawPerception) == 1496)` → **2904**.
6. `ShmChannels.hpp` (optional): name the RawCommand pad bytes `sneak`@29 / `sprint`@30 /
   reserved@31; add `namespace screen`.
7. Rebuild the dll (against the v4 header) AND the brain; relaunch together with the staged
   v4 jar. Verify: a v3 brain REFUSES `open()` (version gate observed, not assumed).

---

*Made with my soul - Swately <3*
