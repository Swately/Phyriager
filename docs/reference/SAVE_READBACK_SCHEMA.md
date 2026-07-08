# SAVE_READBACK_SCHEMA — verified save-file shapes for advancement/stat read-back (P1)

**Status:** shipped 2026-07-08. **Type (Diátaxis):** reference (data/contract).
**Tier:** — (research/verification deliverable inside Tier-1
[`ADVANCEMENT_GRAPH_MASTER_PLAN.md`](../planning/ADVANCEMENT_GRAPH_MASTER_PLAN.md), phase **P1**).
**Closes:** the declared research gap in `ADVANCEMENT_GRAPH_MASTER_PLAN.md` §1.4 point 4
("per-criterion schema must be verified first-hand BEFORE coding — flagged unverified
by the research") and `ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES.md` S2 ("P1 step 0
(mandatory, closes a research gap): dump + document the REAL per-criterion schema from
the running instance's save before writing the parser").

**Verified against:** the live world **Phyriager**, instance
`Fabulously Optimized(1)`, save root
`C:\Users\Swately\AppData\Roaming\PrismLauncher\instances\Fabulously Optimized(1)\.minecraft\saves\Phyriager\`.
Single player UUID found: `0b0c5cc9-f109-4755-8683-b505f6a54572`. Every fragment below
is quoted verbatim from the real files (no fields invented from memory of "how
Minecraft saves usually look"). Fixtures copied to
`brain/tests/fixtures/fixture_advancements_0b0c5cc9.json` (18,432 bytes) and
`brain/tests/fixtures/fixture_stats_0b0c5cc9.json` (2,956 bytes) — both byte-identical
in size to the live files and JSON-parse-valid (copy verified, no torn write).

---

## §0 — Instance / game version (the ProgressReader + harvester's build target)

From `Fabulously Optimized(1)\mmc-pack.json` (real fragment):

```json
{ "cachedName": "Minecraft", "cachedVersion": "26.1.2", "uid": "net.minecraft", "version": "26.1.2" }
{ "cachedName": "Fabric Loader", "cachedVersion": "0.19.2", "uid": "net.fabricmc.fabric-loader", "version": "0.19.2" }
{ "cachedName": "LWJGL 3", "cachedVersion": "3.4.1", "uid": "org.lwjgl3", "version": "3.4.1" }
```

- **Game version: Java Edition 26.1.2.** Loader: **Fabric 0.19.2**. LWJGL3 3.4.1.
- Cross-checked against `level.dat`'s `Data.Version` compound (parsed with `nbtlib`,
  gzip NBT):
  `{'Id': Int(4790), 'Name': String('26.1.2'), 'Series': String('main'), 'Snapshot': Byte(0)}`.
  `Data.DataVersion = Int(4790)` — and this **same** `DataVersion: 4790` appears in both
  the advancements JSON and the stats JSON (below). All three sources agree.
- **Divergence from the plan docs — flag for P0/S1:** `ADVANCEMENTS_DAG.md` and
  `RESEARCH_SYNTHESIS.md` reference game version **26.2** as "current stable." The
  actual running instance is **26.1.2**, one hotfix behind. The P0 harvester must
  harvest from the real Prism jar at whatever version is actually installed
  (26.1.2 at verification time) and version-stamp its output accordingly (D-16) — do
  not assume 26.2 parity for advancement ids/criteria without re-checking.

## §1 — Save layout (differs from the plan's placeholder path)

Full relevant structure under the save root (mtimes/sizes verified via
`Get-ChildItem -Force -Recurse`):

```
Phyriager/
  level.dat            460 B   2026-06-03 21:05:11
  level.dat_old         461 B   2026-06-03 21:04:08
  session.lock            3 B
  icon.png
  data/minecraft/        (custom_boss_events.dat, game_rules.dat, random_sequences.dat,
                           scheduled_events.dat, scoreboard.dat, stopwatches.dat,
                           wandering_trader.dat, weather.dat, world_clocks.dat,
                           world_gen_settings.dat — world-scoped NBT split into many
                           small per-category files, not one monolith)
  datapacks/              (empty)
  serverconfig/           readme.txt (vanilla default, 469 B)
  players/
    advancements/0b0c5cc9-f109-4755-8683-b505f6a54572.json   18,432 B
    stats/0b0c5cc9-f109-4755-8683-b505f6a54572.json            2,956 B
    data/0b0c5cc9-f109-4755-8683-b505f6a54572.dat (+.dat_old)  1,779 B  (player NBT: pos,
                                                                inventory, XP — not JSON,
                                                                out of scope here)
  dimensions/minecraft/{overworld,the_nether,the_end}/
    data/minecraft/{chunk_tickets,raids,world_border}.dat  (+ ender_dragon_fight.dat in the_end)
    region/*.mca, entities/*.mca, poi/*.mca   (overworld only; nether/end unexplored — no
                                                region/entities/poi subfolders written yet)
```

**Divergence from the plan's path assumption — flag for S2:** the master plan and
strategies text write the read-back path as `world/advancements/<uuid>.json` and
`world/stats/<uuid>.json` (treating `world/` as the save-root placeholder). On this
save, on this game version, the real on-disk path is
**`<save-root>/players/advancements/<uuid>.json`** and
**`<save-root>/players/stats/<uuid>.json`** — nested one level deeper, under a
`players/` folder that also holds the per-player NBT (`players/data/<uuid>.dat`), NOT
the older vanilla-historical flat layout (`<save-root>/advancements/`,
`<save-root>/stats/`, `<save-root>/playerdata/` directly off the save root). This is
consistent with the broader save-layout reorg visible elsewhere in this version
(world NBT split into many small `data/minecraft/*.dat` files instead of one
`level.dat`; the overworld's `region/` moved under `dimensions/minecraft/overworld/`
instead of sitting at the save root). **`ProgressReader`'s path construction must join
`players/advancements/<uuid>.json` and `players/stats/<uuid>.json`**, not the shorter
paths implied by the plan text — verify this join against the actual instance path at
build/config time (the plan already says "paths supplied via config/env — the world
dir is instance-specific; NEVER hardcode"; this note narrows the *sub*-path within
that world dir).

## §2 — UUID(s) found

Exactly **one** player UUID in the entire save (confirmed by full recursive listing of
`players/`, `dimensions/*/data/`, and `data/`): **`0b0c5cc9-f109-4755-8683-b505f6a54572`**.
No other uuid-named files anywhere. `advancements/<uuid>.json`, `stats/<uuid>.json`, and
`data/<uuid>.dat` all share the identical mtime **2026-06-03 21:05:11** (local) — the
last time this player's state was flushed to disk. No java/Minecraft/PrismLauncher
process was running at verification time (`tasklist` checked — clean, no live-write
race during the fixture copy).

## §3 — Advancements JSON schema (VERIFIED against the real file)

**Top-level shape:** a flat JSON object. Keys are either an advancement/recipe id
string, or the literal sibling key `"DataVersion"` (an int) — there is **no wrapper
object**; the id-keyed entries and `DataVersion` sit at the same level.

**Per-entry shape (verified across all 120 real entries, no exceptions):** exactly two
keys, `"criteria"` (object) and `"done"` (bool) — no `display`, no extra metadata (that
lives in the game's definition data, not the per-player save).

**`criteria` key format:** the trigger's own criterion name, defined per-advancement by
the game data — NOT a fixed vocabulary. Real examples seen: biome resource ids for a
multi-criterion advancement (`"minecraft:badlands"`, `"minecraft:desert"`, …), single
generic names for simple/recipe advancements (`"in_water"`, `"has_sand"`,
`"has_planks"`, `"has_stick"`, `"has_cobblestone"`, `"unlock_right_away"`,
`"get_stone"`, `"crafting_table"`, `"stone_pickaxe"`, `"killed_by_something"`,
`"slept_in_bed"`).

**`criteria` value format:** a string timestamp. Verified by regex across **all 129**
criteria entries in the real file — **100% match**, zero exceptions:
`^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2} [+-]\d{4}$` — i.e. **local wall-clock time with a
UTC offset**, space-separated, NOT ISO-8601 (`T` separator), NOT an epoch integer.
Real quote:

```json
"minecraft:badlands": "2026-06-01 00:04:24 -0600"
```

**`done` field:** boolean. `true` once the advancement's full trigger condition is
satisfied (which may require ALL listed criteria, per the advancement's own
`requirements` AND-groups defined in the game data — not visible in the save, only in
the jar's advancement definition); `false` while partially satisfied.

### Partial-progress example (real, quoted verbatim)

`minecraft:adventure/adventuring_time` — **`done: false`**, with 10 of the required
biome criteria present (the player has visited 10 biome categories but not yet
enough for completion):

```json
"minecraft:adventure/adventuring_time": {
  "criteria": {
    "minecraft:badlands": "2026-06-01 00:04:24 -0600",
    "minecraft:eroded_badlands": "2026-06-01 01:25:18 -0600",
    "minecraft:desert": "2026-05-31 21:17:01 -0600",
    "minecraft:forest": "2026-06-01 00:04:13 -0600",
    "minecraft:sparse_jungle": "2026-06-01 13:20:13 -0600",
    "minecraft:river": "2026-05-31 23:38:06 -0600",
    "minecraft:dripstone_caves": "2026-06-01 00:04:28 -0600",
    "minecraft:savanna": "2026-06-01 19:17:59 -0600",
    "minecraft:wooded_badlands": "2026-05-31 23:11:21 -0600",
    "minecraft:plains": "2026-06-01 11:45:44 -0600"
  },
  "done": false
}
```

This is the shape a `ProgressSnapshot`'s "per-criterion partials" field (S2) reads:
present-but-incomplete criteria map = the biomes-visited-so-far checklist state, live
from the save, no separate tracking needed on the brain side.

### `recipes/` entries mixed into the same file (VERIFIED, filter rule)

**114 of the 120 real entries (95%)** are `minecraft:recipes/<category>/<item>` ids —
vanilla's recipe-unlock records, written into the exact same file/namespace as the real
advancements, not a separate structure. **Filter rule:** `id.startswith("minecraft:recipes/")`
excludes them; equivalently, cross-reference against the 126-id set in
`ADVANCEMENTS_DAG.md` (the `recipes/` ids never appear there — they are not part of the
mission set).

Real recipe-entry example:

```json
"minecraft:recipes/transportation/cherry_boat": {
  "criteria": { "in_water": "2026-05-31 21:55:15 -0600" },
  "done": true
}
```

All 114 observed recipe entries have `"done": true` and typically one criterion —
consistent with vanilla's auto-unlock-on-first-ingredient-pickup mechanic. **This is
not evidence the player crafted the item** — only that they picked up a triggering
ingredient (e.g. `has_planks`, `has_sand`, `unlock_right_away`). Do not conflate
recipe-book unlocks with actual production telemetry.

### The 6 real (non-recipe) advancement entries present in this save

Exhaustive list — only one is partial:

| id | done | criteria present |
|---|---|---|
| `minecraft:story/root` | true | `crafting_table` |
| `minecraft:story/mine_stone` | true | `get_stone` |
| `minecraft:story/upgrade_tools` | true | `stone_pickaxe`* |
| `minecraft:adventure/root` | true | `killed_by_something` |
| `minecraft:adventure/sleep_in_bed` | true | `slept_in_bed` |
| `minecraft:adventure/adventuring_time` | **false** | 10 biome keys (§3 above) |

(*criterion key for `upgrade_tools` verified as `"stone_pickaxe"` in the real file.)

`minecraft:adventure/root`'s real criterion is `killed_by_something`, quoted verbatim:

```json
"minecraft:adventure/root": {
  "criteria": { "killed_by_something": "2026-06-03 19:28:04 -0600" },
  "done": true
}
```

### `DataVersion`

Sibling top-level key (int), **not nested** inside any wrapper:

```json
"DataVersion": 4790
```

Matches `stats/<uuid>.json`'s `DataVersion` (§4) and `level.dat`'s
`Data.DataVersion`/`Data.Version.Id` (both `4790`) — three independent sources agree.
A version-guard parser should read this per-file rather than assume a fixed constant
(mirrors D-16 — refuse mixed-version tables).

## §4 — Stats JSON schema (VERIFIED against the real file)

**Top-level shape:** exactly two keys — `"stats"` (object) and `"DataVersion"` (int).
No other top-level keys present.

**`stats` sub-keys present in this real file** (8 of the possible categories; note
which are ABSENT and why, below):
`minecraft:custom`, `minecraft:dropped`, `minecraft:crafted`, `minecraft:picked_up`,
`minecraft:mined`, `minecraft:killed_by`, `minecraft:used`, `minecraft:broken`.
**`minecraft:killed` is ABSENT** — the player has not killed any mob yet in this
world; categories appear to be present only once they have a non-zero entry (not
verified as a general rule — just observed here: no empty sub-object was seen
anywhere in the file).

### `minecraft:killed_by` (real example — full content, only one entry)

```json
"minecraft:killed_by": { "minecraft:husk": 1 }
```

**Important cross-check finding for the plan's §1.4 point 4 ("Death ground truth
... `minecraft:killed_by`"):** `minecraft:killed_by` is a **mob-attributed-death table
only**. This save's `minecraft:custom.minecraft:deaths = 8` (total lifetime deaths),
but `killed_by` records only **1** entry (`minecraft:husk: 1`). The other 7 deaths
were from non-mob causes (fall, drowning, lava, void, etc. — `killed_by` does not
capture these). **`ProgressReader`'s death ground truth should read
`minecraft:custom.minecraft:deaths` for the total-death counter, and treat
`minecraft:killed_by` as a partial cause-attribution breakdown, not an exhaustive
death log.**

### `minecraft:custom` keys useful for telemetry cross-checks (real, quoted)

```json
"minecraft:custom": {
  "minecraft:deaths": 8,
  "minecraft:play_time": 2031467,
  "minecraft:total_world_time": 2079395,
  "minecraft:time_since_death": 0,
  "minecraft:time_since_rest": 106842,
  "minecraft:damage_taken": 6425,
  "minecraft:leave_game": 27,
  "minecraft:sleep_in_bed": 1,
  "minecraft:jump": 12442,
  "minecraft:drop": 2,
  "minecraft:walk_one_cm": 787665,
  "minecraft:sprint_one_cm": 170856,
  "minecraft:fall_one_cm": 89458,
  "minecraft:swim_one_cm": 982,
  "minecraft:walk_under_water_one_cm": 1643,
  "minecraft:walk_on_water_one_cm": 53233,
  "minecraft:fly_one_cm": 32558,
  "minecraft:climb_one_cm": 42
}
```

Raw integer values as stored; **units are not independently re-derived here** (e.g.
whether `play_time`/`total_world_time`/`time_since_*` are game ticks — the
conventional Minecraft unit for time-custom-stats — is asserted by long-standing
convention but was **not independently verified against this instance** in this pass;
flag as a follow-up if exact wall-clock conversion is needed for telemetry). The
`_one_cm` stats are movement-distance counters in centimeters, by their own key names.

### `minecraft:crafted` / `minecraft:mined` / `minecraft:picked_up` / `minecraft:used` / `minecraft:dropped` / `minecraft:broken`

Present, keyed by `minecraft:<item_or_block>` → count. Real small excerpt
(`minecraft:crafted`):

```json
"minecraft:crafted": {
  "minecraft:torch": 32, "minecraft:furnace": 2, "minecraft:stick": 36,
  "minecraft:wooden_pickaxe": 3, "minecraft:stone_pickaxe": 3, "minecraft:crafting_table": 16
}
```

These are the item-level counters a telemetry cross-check would use to sanity-check
the plan's own "primitive outcome" bookkeeping (e.g. `minecraft:crafted` count for a
recipe vs. the brain's own crafted-count telemetry).

### `DataVersion`

```json
"DataVersion": 4790
```

Matches the advancements file and `level.dat` (§0, §3).

## §5 — File-writing behavior (inferred from mtimes; explicitly bounded confidence)

- `players/advancements/<uuid>.json`, `players/stats/<uuid>.json`,
  `players/data/<uuid>.dat`, `level.dat`, and the "dirty" region/entities/poi `.mca`
  files for chunks the player actually visited all share the **identical** mtime
  **2026-06-03 21:05:11** (local). Meanwhile the per-criterion timestamps *inside* the
  advancements JSON span **2026-05-31 21:17:00 through 2026-06-03 19:28:04** — multiple
  days earlier than the file's own on-disk mtime. This proves the file is **rewritten
  wholesale at world-save time** (not appended-to incrementally per-criterion); the
  exact completion instant is captured live in the JSON value at the moment of
  completion, independent of when that state gets flushed to disk.
- `level.dat_old` (the pre-save backup Minecraft's atomic-write dance produces) has
  mtime **2026-06-03 21:04:08** — about 63 seconds before the current `level.dat`.
  This is *consistent with* two saves happening in quick succession (e.g. a periodic
  autosave immediately followed by a "Save & Quit" save), but this is an
  **inference from a single before/after pair, not a confirmed autosave interval**.
- Not every world-data file shares the latest mtime — e.g.
  `dimensions/minecraft/overworld/data/minecraft/world_border.dat` = 2026-06-03
  19:16:04 (~2h older than the final save), and region files
  `dimensions/minecraft/overworld/region/r.-2.-1.mca` /
  `r.-2.0.mca` = 2026-05-31 23:26:04 (**2 days** older). This is consistent with saves
  only rewriting files/regions whose in-memory state actually changed since the last
  write — **not** an unconditional full rewrite of every file on every save.
- **Whether an advancement/stats write is ALSO triggered instantly on
  criterion-completion (independent of the periodic autosave/quit-save) is NOT
  DETERMINED** from this static, single-snapshot inspection — the game was not running
  during this recon pass (`tasklist` confirmed no `java`/`prismlauncher`/Minecraft
  process live), so no before/after write could be observed in real time. This
  matches S2's own stated validation gate ("live smoke = win one known advancement
  in-game and observe the bit flip") — that live test is still outstanding and is the
  correct way to close this specific sub-question, not static inspection.

## §6 — Fixtures produced

| File | Bytes (source / copy) | Source mtime |
|---|---|---|
| `brain/tests/fixtures/fixture_advancements_0b0c5cc9.json` | 18,432 / 18,432 | 2026-06-03 21:05:11 |
| `brain/tests/fixtures/fixture_stats_0b0c5cc9.json` | 2,956 / 2,956 | 2026-06-03 21:05:11 |

Both copies verified byte-size-identical to the live source and JSON-parse-valid
post-copy (no torn/mid-write read — the game was not running at copy time, so no
retry-on-sharing-violation was actually exercised, but the defensive retry-once logic
was in place).

## §7 — Divergences from the plan's assumptions (honesty-bar summary)

1. **Path:** real path is `players/advancements/<uuid>.json` /
   `players/stats/<uuid>.json` (nested under `players/`), not the flatter
   `advancements/<uuid>.json` / `stats/<uuid>.json` off the save root implied by the
   plan's `world/advancements/<uuid>.json` shorthand. §1.
2. **Game version:** running instance is **26.1.2**, not the **26.2** the
   DAG/vision/research docs cite as current — re-verify the advancement id set against
   the actual jar in P0, don't assume 26.2 parity. §0.
3. **`minecraft:killed_by` is partial, not exhaustive**, for death ground truth — total
   deaths must come from `minecraft:custom.minecraft:deaths`. §4.
4. **This fixture is not a "fresh-spawn" fixture.** The player already has 120
   advancement-file entries (114 recipes + 6 real, 1 partial) and 8 recorded deaths —
   real mid-progress data, useful for a partial-progress unit test, but **not** a
   substitute for the "golden fresh-spawn perception fixture" P2's validation gate
   calls for. A from-scratch player/world snapshot would need to be captured
   separately if that specific fixture is required.
5. **World-save layout reorg (contextual, not consumed by ProgressReader):** this
   version's world root splits `level.dat`'s former monolithic NBT into many small
   `data/minecraft/*.dat` files, and per-dimension `region/`/`entities/`/`poi/` live
   under `dimensions/minecraft/<dim>/` rather than at the save root for anything but
   the implicit overworld naming. Noted for completeness; irrelevant to advancement/
   stats read-back specifically.
