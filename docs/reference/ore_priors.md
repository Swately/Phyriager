# Ore priors — Minecraft 26.1.2

Harvested from the client jar's OWN worldgen rules (`minecraft-26.1.2-client.jar`) by `tools/harvest/harvest_ore_priors.py`. Source: `data/minecraft/worldgen/placed_feature/ore_*.json` joined to `data/minecraft/worldgen/configured_feature/ore_*.json` by feature name, cross-referenced against all 65 `data/minecraft/worldgen/biome/*.json` files for the biome gate. This is public game-rule data (the wiki / F3 debug screen show the same distributions) — not a perception gate; a SPECIFIC vein's location is still unknown to the agent.

Regenerate: `python tools/harvest/harvest_ore_priors.py` (writes both this file and `brain/data/ore_priors_<ver>.json`).

## Menas (ore resources)

`is_resource` = target block is a member of one of the game's own `*_ores` block tags (`brain/data/tags_blocks_<ver>.json`), or is `ancient_debris`/`nether_quartz_ore` (no formal tag in this jar, but both are unambiguous minerals — documented in the script).

`y_peak_global` is the single Y with the highest aggregated mass across ALL of a mena's placements (the mixture's mode, not an average-of-peaks — several ores, e.g. iron, are genuinely bimodal, so an average would land in the trough between the two real peaks and mislead).

| mena | dimension | placements | y range (union) | y_peak_global | vein size(s) | air-exposure discard | deepslate variant | blocks |
|---|---|---|---|---|---|---|---|---|
| ancient_debris | nether | 2 | 8..248 | 16 | [2, 3] | [1.0] | no | ancient_debris |
| coal | overworld | 2 | 0..319 | 136 | [17] | [0.0, 0.5] | yes | coal_ore, deepslate_coal_ore |
| copper | overworld | 2 | -16..112 | 48 | [10, 20] | [0.0] | yes | copper_ore, deepslate_copper_ore |
| diamond | overworld | 4 | -64..16 | -64 | [4, 8, 12] | [0.5, 0.7, 1.0] | yes | deepslate_diamond_ore, diamond_ore |
| emerald | overworld | 1 | -16..319 | 232 | [3] | [0.0] | yes | deepslate_emerald_ore, emerald_ore |
| gold | nether/overworld | 5 | -64..256 | 32 | [9, 10] | [0.0, 0.5] | yes | deepslate_gold_ore, gold_ore, nether_gold_ore |
| iron | overworld | 3 | -64..319 | 232 | [4, 9] | [0.0] | yes | deepslate_iron_ore, iron_ore |
| lapis | overworld | 2 | -64..64 | 0 | [7] | [0.0, 1.0] | yes | deepslate_lapis_ore, lapis_ore |
| quartz | nether | 2 | 10..246 | 10 | [14] | [0.0] | no | nether_quartz_ore |
| redstone | overworld | 2 | -64..15 | -64 | [8] | [0.0] | yes | deepslate_redstone_ore, redstone_ore |

### Per-mena placement detail

**ancient_debris**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_ancient_debris_large | 1.0 | - | trapezoid | 8 | 24 | 16 | 3 | 1.0 |
| ore_debris_small | 1.0 | - | uniform | 8 | 248 | 128 | 2 | 1.0 |

bands (16-wide, relative mass): [0,15]=1.3789, [16,31]=1.8203, [32,47]=0.1328, [48,63]=0.1328, [64,79]=0.1328, [80,95]=0.1328, [96,111]=0.1328, [112,127]=0.1328, [128,143]=0.1328, [144,159]=0.1328, [160,175]=0.1328, [176,191]=0.1328, [192,207]=0.1328, [208,223]=0.1328, [224,239]=0.1328, [240,255]=0.0747

**coal**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_coal_lower | 20.0 | - | trapezoid | 0 | 192 | 96 | 17 | 0.5 |
| ore_coal_upper | 30.0 | - | uniform | 136 | 320 | 228 | 17 | 0.0 |

bands (16-wide, relative mass): [0,15]=4.4271, [16,31]=13.8715, [32,47]=23.316, [48,63]=32.7604, [64,79]=42.2049, [80,95]=51.6493, [96,111]=52.2396, [112,127]=42.7951, [128,143]=55.4047, [144,159]=68.0144, [160,175]=58.5699, [176,191]=49.1255, [192,207]=44.1081, [208,223]=44.1081, [224,239]=44.1081, [240,255]=44.1081, [256,271]=44.1081, [272,287]=44.1081, [288,303]=44.1081, [304,319]=44.1081

**copper**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_copper | 16.0 | - | trapezoid | -16 | 112 | 48 | 10 | 0.0 |
| ore_copper_large | 16.0 | - | trapezoid | -16 | 112 | 48 | 20 | 0.0 |

bands (16-wide, relative mass): [-16,-1]=14.0625, [0,15]=44.0625, [16,31]=74.0625, [32,47]=104.0625, [48,63]=105.9375, [64,79]=75.9375, [80,95]=45.9375, [96,111]=15.9375

**diamond**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_diamond | 7.0 | - | trapezoid | -144 | 16 | -64 | 4 | 0.5 |
| ore_diamond_buried | 4.0 | - | trapezoid | -144 | 16 | -64 | 8 | 1.0 |
| ore_diamond_large | 0.111 | 1/9 | trapezoid | -144 | 16 | -64 | 12 | 0.7 |
| ore_diamond_medium | 2.0 | - | uniform | -64 | -4 | -34 | 8 | 0.5 |

bands (16-wide, relative mass): [-64,-49]=15.3134, [-48,-33]=12.8601, [-32,-17]=10.4067, [-16,-1]=7.1665, [0,15]=1.3033

**emerald**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_emerald | 100.0 | - | trapezoid | -16 | 480 | 232 | 3 | 0.0 |

bands (16-wide, relative mass): [-16,-1]=0.5853, [0,15]=1.834, [16,31]=3.0827, [32,47]=4.3314, [48,63]=5.5801, [64,79]=6.8288, [80,95]=8.0775, [96,111]=9.3262, [112,127]=10.5749, [128,143]=11.8236, [144,159]=13.0723, [160,175]=14.321, [176,191]=15.5697, [192,207]=16.8184, [208,223]=18.0671, [224,239]=19.0427, [240,255]=18.1452, [256,271]=16.8965, [272,287]=15.6478, [288,303]=14.3991, [304,319]=13.1504

**gold**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_gold | 4.0 | - | trapezoid | -64 | 32 | -16 | 9 | 0.5 |
| ore_gold_deltas | 20.0 | - | uniform | 10 | 246 | 128 | 10 | 0.0 |
| ore_gold_extra | 50.0 | - | uniform | 32 | 256 | 144 | 9 | 0.0 |
| ore_gold_lower | 0.5 | - | uniform | -64 | -48 | -56 | 9 | 0.5 |
| ore_gold_nether | 10.0 | - | uniform | 10 | 246 | 128 | 10 | 0.0 |

bands (16-wide, relative mass): [-64,-49]=6.1103, [-48,-33]=6.1397, [-32,-17]=9.875, [-16,-1]=10.125, [0,15]=13.7199, [16,31]=22.3782, [32,47]=52.2532, [48,63]=52.2532, [64,79]=52.2532, [80,95]=52.2532, [96,111]=52.2532, [112,127]=52.2532, [128,143]=52.2532, [144,159]=52.2532, [160,175]=52.2532, [176,191]=52.2532, [192,207]=52.2532, [208,223]=52.2532, [224,239]=52.2532, [240,255]=40.8608, [256,271]=2.0

**iron**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_iron_middle | 10.0 | - | trapezoid | -24 | 56 | 16 | 9 | 0.0 |
| ore_iron_small | 10.0 | - | uniform | -64 | 72 | 4 | 4 | 0.0 |
| ore_iron_upper | 90.0 | - | trapezoid | 80 | 384 | 232 | 9 | 0.0 |

bands (16-wide, relative mass): [-64,-49]=4.6715, [-48,-33]=4.6715, [-32,-17]=6.2465, [-16,-1]=18.6215, [0,15]=33.0215, [16,31]=33.9215, [32,47]=19.5215, [48,63]=6.6965, [64,79]=2.6277, [80,95]=4.2071, [96,111]=13.1821, [112,127]=22.1572, [128,143]=31.1323, [144,159]=40.1073, [160,175]=49.0824, [176,191]=58.0575, [192,207]=67.0325, [208,223]=76.0076, [224,239]=83.0194, [240,255]=76.5686, [256,271]=67.5935, [272,287]=58.6184, [288,303]=49.6434, [304,319]=40.6683

**lapis**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_lapis | 2.0 | - | trapezoid | -32 | 32 | 0 | 7 | 0.0 |
| ore_lapis_buried | 4.0 | - | uniform | -64 | 64 | 0 | 7 | 1.0 |

bands (16-wide, relative mass): [-64,-49]=3.4729, [-48,-33]=3.4729, [-32,-17]=5.1135, [-16,-1]=8.6135, [0,15]=8.8322, [16,31]=5.3322, [32,47]=3.4729, [48,63]=3.4729, [64,79]=0.2171

**quartz**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_quartz_deltas | 32.0 | - | uniform | 10 | 246 | 128 | 14 | 0.0 |
| ore_quartz_nether | 16.0 | - | uniform | 10 | 246 | 128 | 14 | 0.0 |

bands (16-wide, relative mass): [0,15]=17.0127, [16,31]=45.3671, [32,47]=45.3671, [48,63]=45.3671, [64,79]=45.3671, [80,95]=45.3671, [96,111]=45.3671, [112,127]=45.3671, [128,143]=45.3671, [144,159]=45.3671, [160,175]=45.3671, [176,191]=45.3671, [192,207]=45.3671, [208,223]=45.3671, [224,239]=45.3671, [240,255]=19.8481

**redstone**

| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |
|---|---|---|---|---|---|---|---|---|
| ore_redstone | 4.0 | - | uniform | -64 | 15 | -25 | 8 | 0.0 |
| ore_redstone_lower | 8.0 | - | trapezoid | -96 | -32 | -64 | 8 | 0.0 |

bands (16-wide, relative mass): [-64,-49]=30.9, [-48,-33]=14.9, [-32,-17]=6.4, [-16,-1]=6.4, [0,15]=6.4

## Excluded (not a mena)

Generated via the same ore-scatter placement mechanic (`placed_feature`/`configured_feature` of `type: ore`) but the target block is not a member of any `*_ores` tag and drops itself with no ore->ingot processing chain.

| block | reason | placed features |
|---|---|---|
| andesite | stone-variant block placed via the ore-scatter mechanic; drops itself, no ore->ingot processing chain, not a member of any *_ores tag | ore_andesite_lower, ore_andesite_upper |
| blackstone | nether stone-variant block; drops itself, not a member of any *_ores tag | ore_blackstone |
| clay | drops clay_ball directly (no smelting), not an *_ores tag member — a raw material, not an ore | ore_clay |
| diorite | stone-variant block; drops itself, not a member of any *_ores tag | ore_diorite_lower, ore_diorite_upper |
| dirt | terrain-fill block; drops itself, not a member of any *_ores tag | ore_dirt |
| granite | stone-variant block; drops itself, not a member of any *_ores tag | ore_granite_lower, ore_granite_upper |
| gravel | terrain-fill block (2 configured-feature variants: overworld + nether); drops itself/flint, not a member of any *_ores tag | ore_gravel, ore_gravel_nether |
| infested | infested_stone/infested_deepslate — a silverfish TRAP block, not mined for a resource; not a member of any *_ores tag | ore_infested |
| magma | hazard block (damages on contact); drops itself, not a member of any *_ores tag | ore_magma |
| soul_sand | terrain block; drops itself, not a member of any *_ores tag | ore_soul_sand |
| tuff | stone-variant block; drops itself, not a member of any *_ores tag | ore_tuff |

_Procedence: `minecraft-26.1.2-client.jar`, mc version `26.1.2`. Regenerated by the harvester above._
