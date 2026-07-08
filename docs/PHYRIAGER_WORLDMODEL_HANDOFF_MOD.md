# HANDOFF — WORLDMODEL Foundation B (mod side) + fuel dump

**You are a clean-context Opus.** You implement the **Minecraft-mod side** of Phyriager's
honest 3-D perception + tool-selection + the fuel dump. The C++ brain + the SHM contract
are already pinned by the supervisor — you mirror the contract, you do NOT change it.

## Read first (self-contained context)
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` — §0 honesty reframe
  (**parity, not handicap**: publish only what the agent can SEE), §2 Foundation B.
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_IMPLEMENTATION_STRATEGIES.md` — §B.1
  (region), §B.2 (LoS-culled lit fill — **the honesty engine**), §B.4 (hold_slot), §A.2 (fuels).
- **THE CONTRACT (already pinned, do not edit):**
  `apps/voyager_agent/include/voyager/ShmChannels.hpp` — the `localmap` namespace +
  `LocalMapHeader` / `LocalMapPayload` / `kLocalMapName/Magic/Version`, and the new
  `RawCommand.hold_slot` / `RawCommand.map_range` fields. Read those blocks verbatim.

## Repo / process constraints (NON-NEGOTIABLE)
- The mod lives in **`F:/phyriager`** — a **SEPARATE git repo**. Do **NOT** put the
  `// Made with my soul - Swately <3` §9 signature in any F:/phyriager file (that is a
  G:/phyriad-only rule).
- **Register every F:/phyriager file you touch in `G:/phyriad/SESSION_LOG.md`** (path +
  one line) at the start and end of your session — it is outside the main repo.
- **NEVER kill the operator's Minecraft (`javaw.exe`).** The dll cannot relink while MC
  holds it — when you need the dll rebuilt, STOP and tell the operator "stop MC, I relink";
  the operator restarts MC. Do not touch their process.
- Honesty is operator-vetoed: the fill publishes **only line-of-sight + lit** cells. Dumping
  the chunk grid (X-ray) is a contract violation, not a shortcut.

## Architecture you are extending
The mod is the **thin data tap**: Java (Fabric, Mojmap) computes world data and calls the
**native dll bridge** (C++, which `#include`s `ShmChannels.hpp`) to write the SHM regions.
Today it already writes `perception.v1` (mod→brain) and reads `command.v1` (brain→mod).
**Mirror the existing `perception.v1` write path** for the new region — same create-on-write,
same seqlock (`begin_write` / publish), same JNI shape. Find that path in F:/phyriager
(grep for `kPerceptionName` / the perception write JNI entry) and follow it as the template.

## Deliverables (3)

### 1. `localmap.v1` fill — honest 3-D visible surface (the core)
- **Bridge (C++):** add a `LocalMapRegion` (create-on-write, like the perception region) +
  a JNI write entry the Java side calls with the filled **payload** (metadata + `cell[]`).
  **CONTRACT NOTE (re-read ShmChannels — it was corrected):** `origin_*`, `eye_*`, `active_r`,
  `game_tick` now live in the **PAYLOAD**, not the header. `try_read_consistent` copies only the
  payload, so the origin MUST travel with the cells or it tears (map shifts by the agent's
  per-tick move). Write the metadata + all cells inside **one** `begin_write()`. The header is
  just magic/version/seq/agent_pid.
- **Java (each tick, or every N — see rate below):** read the brain's `RawCommand.map_range`
  (the **active radius R**, 0 = paused → write nothing). For each cell within R of the player:
  - Cast an **honest line-of-sight ray from the eye** (reuse the SAME `lvl.clip` ray the FOV
    sight-fan already uses) — write the cell **only if** the ray reaches it unobstructed
    **AND** its light level ≥ the luma threshold the sight-fan uses. Occluded / behind-wall /
    dark / outside-R cells stay `UNKNOWN` (0). This line IS the honesty boundary.
  - Cell byte = `block::*` category (the mod's existing block→category map) in the low 7 bits,
    `| localmap::kWalkable (0x80)` when the agent can **stand** there (solid floor below + 2
    blocks of head room — you have the collision shapes).
  - Index a cell at local offset `(lx,ly,lz)` (each in `[0,kSide)`, world = origin+offset) at
    `((ly*kSide + lz)*kSide + lx)`. Payload `origin_* = playerCell − kRMax`, so the agent sits
    at local `(kRMax,kRMax,kRMax)`. Also fill payload `eye_yaw/eye_pitch`, `active_r = R`, `game_tick`.
- **Dynamic rate (cheap):** the cost is the LoS test per active cell. When R is small
  (combat ≈ 6) fill **every tick** (fast reaction); when R is large (explore ≈ 20-24) fill
  **every N ticks** (a slightly stale wide map is fine while moving slowly). A simple
  `if (R <= 8) everyTick else every Nth` is enough — measure, don't over-engineer.

### 2. `hold_slot` — force-hold the right tool before mining (ends 0% bare-hand drops)
- Read `RawCommand.hold_slot`: if `(hold_slot & 0x80)` is set, select hotbar slot
  `(hold_slot & 0x0F)` (0..8) **before** applying attack/mine that tick. `0` = leave as-is.

### 3. Fuel dump — the game's COMPLETE fuel table (operator-chosen over a curated list)
- **One-shot at mod startup:** dump the game's runtime `FuelValues` to
  `G:/phyriad/apps/voyager_agent/data/fuels_26.1.2.json` as `{ "_source": "...",
  "fuels": { "<item>": <burn_ticks>, ... } }` (strip `minecraft:`). This is the most honest
  + version-exact fuel source (same class as the recipe table). The brain's graph (A1) loads it.

## Validation gates (honest — AGENT_PROTOCOL §7; measured, not asserted)
1. A probe reads `localmap.v1` and prints a slice → the operator confirms it **matches the
   visible scene**, and that **occluded / behind-wall / dark blocks are ABSENT** (the honesty
   proof). (The supervisor can supply a `localmap_probe.cpp` mirroring `perception_probe.cpp`.)
2. `map_range = 6` vs `24` visibly changes the filled cube size; `0` writes nothing.
3. With a pickaxe in slot N, the brain sets `hold_slot = 0x80|N` → the mod holds it →
   mining stone yields cobblestone (0% → 100% drop).
4. `data/fuels_26.1.2.json` exists after one launch; `coal`≈1600, `oak_planks`≈300,
   `lava_bucket`≈20000 ticks (sanity vs the wiki).

## Done bar
The dll relinks clean (operator stops MC), MC relaunches, the probe shows an honest
LoS-culled lit map that responds to `map_range`, `hold_slot` selects the tool, and the fuel
JSON is written. Report back exactly what you verified live vs. what you only built.
