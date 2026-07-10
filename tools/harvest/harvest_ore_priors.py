#!/usr/bin/env python3
# harvest_ore_priors.py — sibling to harvest_jar.py (same tools/harvest/ family, same jar-
# locate pattern, imported not duplicated). Distils the client jar's OWN ore-placement RULES
# (data/minecraft/worldgen/placed_feature/ore_*.json + configured_feature/ore_*.json + a biome
# cross-reference) into a POD-able per-mena depth-prior table for the brain.
#
# WHY A SIBLING SCRIPT, NOT AN EXTENSION OF harvest_jar.py: harvest_jar.py's own docstring
# scopes it to "EVERY recipe type, EVERY loot-table class, item/block TAGS, and the full
# advancement tree" — normalized *:* -> raw JSON with no domain modelling. Ore-placement is a
# different shape of problem (join placed_feature -> configured_feature by name, resolve height
# anchors against PER-DIMENSION min_y/height, cross-reference which biomes gate each placement,
# classify resource-vs-not) that needs its own domain logic, mirroring how
# tools/extract_resource_depth.py already lives as a narrower sibling next to the older
# tools/extract_*.py family for the exact same reason (single-purpose extractor, not folded
# into the superset harvester). This supersedes extract_resource_depth.py's OUTPUT (richer:
# vein size, air-exposure discard, rarity_filter, in_square, biome gating, numeric block ids,
# aggregated bands+global peak) while reusing its verified height-anchor math and its jar
# join-by-feature-name pattern; extract_resource_depth.py is left untouched (still consumed
# directly by brain/src/WorldGraph.cpp — not this claim's scope to touch).
#
# HONESTY BOUNDARY (per AGENT_PROTOCOL / PERCEPTION_CONTRACT): ore placement RULES (which Y
# band, how big a vein, how many attempts per chunk) are PUBLIC game-rule data — the same class
# tools/extract_*.py and tools/harvest/harvest_jar.py already treat as fair game (recipes, loot
# tables, advancement trees). This is NOT a perception gate: a SPECIFIC vein's location is still
# unknown to the agent and must be searched for; only the distribution RULE is harvested here.
#
# METHOD (each step verified first-hand against the 26.1.2 jar during this session):
#   1. placed_feature/ore_*.json (40 files) -> count | count(uniform_int) | rarity_filter,
#      in_square (bare marker), height_range (uniform|trapezoid; NO file in this jar sets an
#      explicit "plateau" -> trapezoid peak = exact midpoint, matching vanilla's plateau=0
#      default), "feature" = the configured_feature id to join on.
#   2. configured_feature/ore_*.json (32 files, type=ore|scattered_ore) -> config.size (vein
#      size), config.discard_chance_on_air_exposure, config.targets[].state.Name (the concrete
#      block(s) placed — overworld-stone variant first, deepslate variant second, when present).
#   3. Height anchors ({"absolute":N}|{"above_bottom":N}|{"below_top":N}) resolve against the
#      PLACEMENT'S OWN DIMENSION's min_y/height (data/minecraft/dimension_type/{overworld,
#      the_nether}.json) — NOT a hardcoded -64/320 pair, because this jar's the_nether.json
#      declares height=256 (not the legacy 128), which changes below_top/above_bottom results
#      for nether ores. Dimension classification: data/minecraft/tags/worldgen/biome/
#      is_nether.json (5 biomes) vs everything else = overworld; a placed feature's dimension =
#      nether iff EVERY biome that lists it is in that tag (verified: exactly matches the
#      nether-only ore_* rows found in the biome cross-reference below).
#   4. Biome cross-reference: every biome/*.json's "features" (list-of-lists by decoration
#      step) is flattened and searched for each ore_*.json's OWN id (the placed_feature
#      filename, e.g. "minecraft:ore_gold_extra") — this is the actual "biome filter": the
#      placed_feature file itself carries only a bare {"type":"minecraft:biome"} marker with NO
#      inline list; the restriction lives entirely at the biome side. Confirms real vanilla
#      special-cases first-hand (e.g. ore_gold_extra only in the 3 badlands biomes,
#      ore_copper_large only in dripstone_caves, ore_clay only in lush_caves).
#   5. is_resource split: a target block is a mena iff it is a member of one of the game's own
#      "*_ores" block tags (coal/copper/diamond/emerald/gold/iron/lapis/redstone_ores, read from
#      brain/data/tags_blocks_<ver>.json — note gold_ores already includes nether_gold_ore) OR
#      is one of {ancient_debris, nether_quartz_ore} (no formal *_ores tag exists for these two
#      in this jar, but both are unambiguous minerals — netherite scrap / raw quartz — kept
#      resource=True and documented here rather than silently folded in). Excluded (non-mena)
#      targets are stone-variant/terrain-fill/trap blocks generated via the SAME ore-scatter
#      placement mechanic but that just drop themselves with no ore->ingot processing chain:
#      andesite, blackstone, clay, diorite, dirt, granite, gravel(x2 dimension variants),
#      infested_stone/infested_deepslate, magma_block, soul_sand, tuff — 11 excluded families,
#      15 of the 40 placed features; every one is listed in the output with its reason (gate 3).
#   6. block_ids cross-referenced from brain/data/block_table_<ver>.json (the numeric "i" id the
#      brain's BlockTable already uses at runtime — see brain/src/BlockTable.cpp) — read, not
#      re-derived, to guarantee id agreement with what the brain loads.
#
# USAGE:
#   python harvest_ore_priors.py                       # auto-locate the jar (same as harvest_jar.py)
#   python harvest_ore_priors.py --jar <path/to/client.jar>
#   python harvest_ore_priors.py --out-dir <brain/data dir> --docs-dir <docs/reference dir>
import argparse
import json
import sys
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from harvest_jar import (   # noqa: E402  (same-directory sibling import, not duplicated)
    strip_ns, locate_jar, verify_jar, read_version,
    DEFAULT_INSTANCE_DIR, DEFAULT_LIBRARIES_DIR, REPO_ROOT, DEFAULT_OUT_DIR, dump,
)

DEFAULT_DOCS_DIR = REPO_ROOT / "docs" / "reference"
BIN_WIDTH = 16   # band width in blocks for the aggregated per-mena Y histogram

# ---------------------------------------------------------------------------------------------
# Height-anchor resolution — per-dimension, read from the jar's own dimension_type files
# ---------------------------------------------------------------------------------------------

def read_dim_bounds(z: zipfile.ZipFile):
    """{'overworld': (min_y, height), 'nether': (min_y, height)} — read, not assumed."""
    ow = json.loads(z.read("data/minecraft/dimension_type/overworld.json"))
    ne = json.loads(z.read("data/minecraft/dimension_type/the_nether.json"))
    return {
        "overworld": (int(ow["min_y"]), int(ow["height"])),
        "nether": (int(ne["min_y"]), int(ne["height"])),
    }


def read_nether_biomes(z: zipfile.ZipFile):
    """The game's OWN is_nether biome tag — data-driven dimension classification, not a
    hardcoded id list."""
    d = json.loads(z.read("data/minecraft/tags/worldgen/biome/is_nether.json"))
    return frozenset(strip_ns(v) for v in d.get("values", []))


def y_anchor(b: dict, min_y: int, top_y: int):
    if "absolute" in b:
        return int(b["absolute"])
    if "above_bottom" in b:
        return min_y + int(b["above_bottom"])
    if "below_top" in b:
        return top_y - int(b["below_top"])
    raise ValueError(f"[height] unrecognized vertical anchor shape: {b}")


# ---------------------------------------------------------------------------------------------
# Biome cross-reference — flatten every biome's features[] (list-of-lists by decoration step)
# ---------------------------------------------------------------------------------------------

def biome_membership(z: zipfile.ZipFile, ore_ids):
    """ore_ids: set of 'minecraft:ore_x' placed_feature ids. Returns {ore_id: sorted[biome_id]}."""
    biome_files = sorted(
        n for n in z.namelist()
        if n.startswith("data/minecraft/worldgen/biome/") and n.endswith(".json")
    )
    membership = {f: [] for f in ore_ids}
    for bn in biome_files:
        d = json.loads(z.read(bn))
        biome_id = bn.rsplit("/", 1)[-1][:-len(".json")]
        flat = set()
        for step in d.get("features", []) or []:
            for f in step:
                flat.add(f)
        for feat in ore_ids:
            if feat in flat:
                membership[feat].append(biome_id)
    return membership, len(biome_files)


# ---------------------------------------------------------------------------------------------
# configured_feature/ore_*.json — vein size, air-exposure discard, targets
# ---------------------------------------------------------------------------------------------

def harvest_configured_features(z: zipfile.ZipFile):
    names = z.namelist()
    files = sorted(
        n for n in names
        if n.startswith("data/minecraft/worldgen/configured_feature/ore_") and n.endswith(".json")
    )
    cfg = {}
    for n in files:
        d = json.loads(z.read(n))
        cid = n.rsplit("/", 1)[-1][:-len(".json")]
        conf = d.get("config", {}) or {}
        targets = []
        for t in conf.get("targets", []) or []:
            nm = (t.get("state", {}) or {}).get("Name")
            if nm:
                targets.append(strip_ns(nm))
        cfg[cid] = {
            "type": strip_ns(d.get("type", "")),
            "size": conf.get("size"),
            "discard_air": conf.get("discard_chance_on_air_exposure"),
            "targets": targets,   # order preserved: overworld-stone variant first, deepslate 2nd
        }
    return cfg


# ---------------------------------------------------------------------------------------------
# placed_feature/ore_*.json — count/rarity, in_square, height_range; joined to configured_feature
# ---------------------------------------------------------------------------------------------

def parse_count(placement):
    """Returns (count_kind, count_min, count_max, count_avg, rarity_chance)."""
    for p in placement:
        if p.get("type") == "minecraft:rarity_filter":
            chance = p.get("chance")
            return "rarity_filter", None, None, (1.0 / chance if chance else None), chance
    for p in placement:
        if p.get("type") == "minecraft:count":
            c = p.get("count")
            if isinstance(c, int):
                return "constant", c, c, float(c), None
            if isinstance(c, dict):
                lo = c.get("min_inclusive")
                hi = c.get("max_inclusive")
                avg = (lo + hi) / 2.0 if lo is not None and hi is not None else None
                return strip_ns(c.get("type", "int_provider")), lo, hi, avg, None
    # Neither a count nor a rarity_filter modifier present -> exactly ONE attempt/chunk
    # (verified: ore_ancient_debris_large.json / ore_debris_small.json have no such step at
    # all — the placement stream stays at its single starting position for that chunk).
    return "implicit_one", 1, 1, 1.0, None


def harvest_placed_features(z: zipfile.ZipFile, cfg, dim_bounds, nether_biomes, biome_memb):
    names = z.namelist()
    files = sorted(
        n for n in names
        if n.startswith("data/minecraft/worldgen/placed_feature/ore_") and n.endswith(".json")
    )
    rows = []
    for n in files:
        d = json.loads(z.read(n))
        fid = n.rsplit("/", 1)[-1][:-len(".json")]
        feature = strip_ns(d.get("feature", ""))
        placement = d.get("placement", []) or []

        biomes = sorted(biome_memb.get(f"minecraft:{fid}", []))
        if biomes and set(biomes).issubset(nether_biomes):
            dimension = "nether"
        elif biomes:
            dimension = "overworld"
        else:
            dimension = "unknown"   # honest: no biome references this feature at all
        min_y, height = dim_bounds.get(dimension, dim_bounds["overworld"])
        top_y = min_y + height  # exclusive top; max valid Y = top_y - 1

        in_square = any(p.get("type") == "minecraft:in_square" for p in placement)
        count_kind, count_min, count_max, count_avg, rarity = parse_count(placement)

        h = None
        for p in placement:
            if p.get("type") == "minecraft:height_range":
                h = p["height"]
                break
        if h is None:
            print(f"[WARN] {fid}: no height_range placement step — skipping")
            continue
        dist = strip_ns(h.get("type", ""))
        y_min = y_anchor(h.get("min_inclusive", {}), min_y, top_y)
        y_max = y_anchor(h.get("max_inclusive", {}), min_y, top_y)
        y_max_clamped = min(y_max, top_y - 1)
        y_min_clamped = max(y_min, min_y)
        y_peak = (y_min + y_max) // 2   # midpoint; exact mode for trapezoid (plateau=0, verified
                                         # no jar file sets "plateau"); for uniform this is just
                                         # the flat-distribution centre, not a true mode.

        cfg_row = cfg.get(feature)
        if cfg_row is None:
            print(f"[WARN] {fid}: feature '{feature}' has no configured_feature match — skipping")
            continue

        rows.append({
            "placed_feature": fid,
            "configured_feature": feature,
            "dimension": dimension,
            "biomes": biomes,
            "biome_count": len(biomes),
            "in_square": in_square,
            "count_kind": count_kind,
            "count_min": count_min,
            "count_max": count_max,
            "count": count_avg,
            "rarity_chance": rarity,
            "dist": dist,
            "y_min": y_min,
            "y_max": y_max,
            "y_min_clamped": y_min_clamped,
            "y_max_clamped": y_max_clamped,
            "y_peak": y_peak,
            "vein_size": cfg_row["size"],
            "discard_air": cfg_row["discard_air"],
            "targets": cfg_row["targets"],
            "mass": (count_avg or 0.0) * (cfg_row["size"] or 0),  # expected block-attempts/chunk
        })
    return rows


# ---------------------------------------------------------------------------------------------
# Resource classification — the game's own *_ores block tags + 2 documented extras
# ---------------------------------------------------------------------------------------------

RESOURCE_EXTRA = {
    "ancient_debris": "ancient_debris",   # no *_ores tag in this jar; smelts to netherite_scrap
    "nether_quartz_ore": "quartz",        # no *_ores tag in this jar; crafted directly (redstone
                                           # comparators/observers/blocks) — unambiguous mineral
}

EXCLUDED_REASON = {
    "andesite": "stone-variant block placed via the ore-scatter mechanic; drops itself, no "
                "ore->ingot processing chain, not a member of any *_ores tag",
    "blackstone": "nether stone-variant block; drops itself, not a member of any *_ores tag",
    "clay": "drops clay_ball directly (no smelting), not an *_ores tag member — a raw material, "
            "not an ore",
    "diorite": "stone-variant block; drops itself, not a member of any *_ores tag",
    "dirt": "terrain-fill block; drops itself, not a member of any *_ores tag",
    "granite": "stone-variant block; drops itself, not a member of any *_ores tag",
    "gravel": "terrain-fill block (2 configured-feature variants: overworld + nether); drops "
              "itself/flint, not a member of any *_ores tag",
    "infested": "infested_stone/infested_deepslate — a silverfish TRAP block, not mined for a "
                "resource; not a member of any *_ores tag",
    "magma": "hazard block (damages on contact); drops itself, not a member of any *_ores tag",
    "soul_sand": "terrain block; drops itself, not a member of any *_ores tag",
    "tuff": "stone-variant block; drops itself, not a member of any *_ores tag",
}

EXCLUDED_MENA_BY_FEATURE_ID = {
    "ore_andesite_lower": "andesite", "ore_andesite_upper": "andesite",
    "ore_blackstone": "blackstone",
    "ore_clay": "clay",
    "ore_diorite_lower": "diorite", "ore_diorite_upper": "diorite",
    "ore_dirt": "dirt",
    "ore_granite_lower": "granite", "ore_granite_upper": "granite",
    "ore_gravel": "gravel", "ore_gravel_nether": "gravel",
    "ore_infested": "infested",
    "ore_magma": "magma",
    "ore_soul_sand": "soul_sand",
    "ore_tuff": "tuff",
}


def build_block_to_mena(ore_tags: dict):
    """ore_tags: {'coal_ores': {'resolved_members':[...]}, ...} -> {block_name: mena_name}."""
    out = {}
    for tag_name, rec in ore_tags.items():
        if not tag_name.endswith("_ores"):
            continue
        mena = tag_name[: -len("_ores")]
        for m in rec["resolved_members"]:
            out[m] = mena
    out.update(RESOURCE_EXTRA)
    return out


def classify(row, block_to_mena):
    primary = row["targets"][0] if row["targets"] else None
    if primary in block_to_mena:
        return True, block_to_mena[primary]
    mena = EXCLUDED_MENA_BY_FEATURE_ID.get(row["placed_feature"])
    if mena is None:
        raise SystemExit(
            f"[classify] {row['placed_feature']} (target={primary}) matched NEITHER the "
            f"resource tag set NOR the excluded map — stopping rather than guessing (honesty "
            f"bar). Add it to one of the two above after checking the jar."
        )
    return False, mena


# ---------------------------------------------------------------------------------------------
# Per-mena aggregation: per-Y mass, global peak (argmax, not average-of-peaks — avoids the
# bimodal trap: e.g. iron has two real peaks, y=16 and y=232; an average would land in the
# trough between them and mislead a "dig here" consumer), and 16-wide non-zero bands.
# ---------------------------------------------------------------------------------------------

def mass_by_y(y_min, y_max, dist, total_mass):
    """Discrete per-integer-Y mass over the FULL declared [y_min,y_max], summing to total_mass.
    uniform -> flat; trapezoid (plateau=0, verified) -> symmetric triangular peaking at the
    midpoint. Caller clips to the real dimension ceiling when accumulating (declared bounds can
    exceed it, e.g. ore_emerald's max_inclusive:480 in a 384-tall overworld — vanilla's own
    generous-ceiling idiom; attempts above the real top simply never place a block)."""
    n = y_max - y_min + 1
    if n <= 0:
        return {}
    if dist != "trapezoid" or n == 1:
        w = total_mass / n
        return {y: w for y in range(y_min, y_max + 1)}
    c = (y_min + y_max) / 2.0
    half = (y_max - y_min) / 2.0
    raw = {y: max(0.0, 1.0 - abs(y - c) / half) for y in range(y_min, y_max + 1)}
    s = sum(raw.values())
    if s <= 0:
        w = total_mass / n
        return {y: w for y in range(y_min, y_max + 1)}
    return {y: total_mass * d / s for y, d in raw.items()}


def aggregate_mena(rows, dim_bounds):
    per_y = {}
    any_dimension = rows[0]["dimension"] if rows else "overworld"
    min_y, height = dim_bounds.get(any_dimension, dim_bounds["overworld"])
    ceiling = min_y + height - 1
    floor = min_y
    for r in rows:
        m = mass_by_y(r["y_min"], r["y_max"], r["dist"], r["mass"])
        for y, w in m.items():
            if y < floor or y > ceiling:
                continue   # beyond the real dimension bounds — never actually generates
            per_y[y] = per_y.get(y, 0.0) + w

    if not per_y:
        return {"y_peak_global": None, "bands": [], "total_mass": 0.0}

    y_peak_global = max(per_y.items(), key=lambda kv: kv[1])[0]

    bin_of = lambda y: (y // BIN_WIDTH) * BIN_WIDTH
    bins = {}
    for y, w in per_y.items():
        b0 = bin_of(y)
        bins[b0] = bins.get(b0, 0.0) + w
    bands = [
        {"y0": b0, "y1": b0 + BIN_WIDTH - 1, "weight": round(w, 4)}
        for b0, w in sorted(bins.items())
        if w > 1e-9
    ]
    return {
        "y_peak_global": y_peak_global,
        "bands": bands,
        "total_mass": round(sum(per_y.values()), 4),
    }


# ---------------------------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------------------------

def make_placement_entry(r, block_table):
    block_ids = []
    for name in r["targets"]:
        bi = (block_table.get(name) or {}).get("i")
        if bi is None:
            print(f"[WARN] block_table has no entry for target block '{name}'")
        block_ids.append(bi)
    return {
        "feature": r["placed_feature"],
        "configured_feature": r["configured_feature"],
        "dimension": r["dimension"],
        "count_kind": r["count_kind"],
        "count": r["count"],
        "count_min": r["count_min"],
        "count_max": r["count_max"],
        "rarity_chance": r["rarity_chance"],
        "in_square": r["in_square"],
        "dist": r["dist"],
        "y_min": r["y_min"],
        "y_max": r["y_max"],
        "y_min_clamped": r["y_min_clamped"],
        "y_max_clamped": r["y_max_clamped"],
        "y_peak": r["y_peak"],
        "vein_size": r["vein_size"],
        "discard_air": r["discard_air"],
        "blocks": r["targets"],
        "block_ids": block_ids,
        "biome_count": r["biome_count"],
        "biomes": r["biomes"] if r["biome_count"] <= 12 else None,   # keep it compact: list only
                                                                       # when it's a real
                                                                       # RESTRICTION worth naming
    }


def build_doc_md(ver, jar_name, ores, excluded, biome_total):
    lines = []
    lines.append(f"# Ore priors — Minecraft {ver}")
    lines.append("")
    lines.append(
        f"Harvested from the client jar's OWN worldgen rules (`{jar_name}`) by "
        f"`tools/harvest/harvest_ore_priors.py`. Source: "
        f"`data/minecraft/worldgen/placed_feature/ore_*.json` joined to "
        f"`data/minecraft/worldgen/configured_feature/ore_*.json` by feature name, cross-"
        f"referenced against all {biome_total} `data/minecraft/worldgen/biome/*.json` files for "
        f"the biome gate. This is public game-rule data (the wiki / F3 debug screen show the "
        f"same distributions) — not a perception gate; a SPECIFIC vein's location is still "
        f"unknown to the agent."
    )
    lines.append("")
    lines.append(
        "Regenerate: `python tools/harvest/harvest_ore_priors.py` (writes both this file and "
        "`brain/data/ore_priors_<ver>.json`)."
    )
    lines.append("")
    lines.append("## Menas (ore resources)")
    lines.append("")
    lines.append(
        "`is_resource` = target block is a member of one of the game's own `*_ores` block tags "
        "(`brain/data/tags_blocks_<ver>.json`), or is `ancient_debris`/`nether_quartz_ore` (no "
        "formal tag in this jar, but both are unambiguous minerals — documented in the script)."
    )
    lines.append("")
    lines.append(
        "`y_peak_global` is the single Y with the highest aggregated mass across ALL of a "
        "mena's placements (the mixture's mode, not an average-of-peaks — several ores, e.g. "
        "iron, are genuinely bimodal, so an average would land in the trough between the two "
        "real peaks and mislead)."
    )
    lines.append("")
    lines.append(
        "| mena | dimension | placements | y range (union) | y_peak_global | vein size(s) | "
        "air-exposure discard | deepslate variant | blocks |"
    )
    lines.append("|---|---|---|---|---|---|---|---|---|")
    for mena in sorted(ores):
        rec = ores[mena]
        pls = rec["placements"]
        y_all_min = min(p["y_min_clamped"] for p in pls)
        y_all_max = max(p["y_max_clamped"] for p in pls)
        sizes = sorted(set(p["vein_size"] for p in pls))
        discards = sorted(set(p["discard_air"] for p in pls))
        blocks = sorted(set(b for p in pls for b in p["blocks"]))
        dims = sorted(set(p["dimension"] for p in pls))
        lines.append(
            f"| {mena} | {'/'.join(dims)} | {len(pls)} | {y_all_min}..{y_all_max} | "
            f"{rec['y_peak_global']} | {sizes} | {discards} | "
            f"{'yes' if rec['deepslate_variant'] else 'no'} | {', '.join(blocks)} |"
        )
    lines.append("")
    lines.append("### Per-mena placement detail")
    lines.append("")
    for mena in sorted(ores):
        rec = ores[mena]
        lines.append(f"**{mena}**")
        lines.append("")
        lines.append("| feature | count | rarity | dist | y_min | y_max | y_peak | vein_size | discard_air |")
        lines.append("|---|---|---|---|---|---|---|---|---|")
        for p in rec["placements"]:
            cnt = "-" if p["count"] is None else round(p["count"], 3)
            rar = "-" if p["rarity_chance"] is None else f"1/{p['rarity_chance']}"
            lines.append(
                f"| {p['feature']} | {cnt} | {rar} | {p['dist']} | {p['y_min']} | {p['y_max']} | "
                f"{p['y_peak']} | {p['vein_size']} | {p['discard_air']} |"
            )
        lines.append("")
        band_str = ", ".join(f"[{b['y0']},{b['y1']}]={b['weight']}" for b in rec["bands"])
        lines.append(f"bands (16-wide, relative mass): {band_str}")
        lines.append("")

    lines.append("## Excluded (not a mena)")
    lines.append("")
    lines.append(
        "Generated via the same ore-scatter placement mechanic (`placed_feature`/"
        "`configured_feature` of `type: ore`) but the target block is not a member of any "
        "`*_ores` tag and drops itself with no ore->ingot processing chain."
    )
    lines.append("")
    lines.append("| block | reason | placed features |")
    lines.append("|---|---|---|")
    for mena in sorted(excluded):
        rec = excluded[mena]
        feats = ", ".join(sorted(p["feature"] for p in rec["placements"]))
        lines.append(f"| {mena} | {EXCLUDED_REASON.get(mena, '(reason not recorded)')} | {feats} |")
    lines.append("")
    lines.append(f"_Procedence: `{jar_name}`, mc version `{ver}`. Regenerated by the harvester above._")
    lines.append("")
    return "\n".join(lines)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--jar", type=str, default=None)
    ap.add_argument("--instance-dir", type=str, default=str(DEFAULT_INSTANCE_DIR))
    ap.add_argument("--libraries-dir", type=str, default=str(DEFAULT_LIBRARIES_DIR))
    ap.add_argument("--out-dir", type=str, default=str(DEFAULT_OUT_DIR))
    ap.add_argument("--docs-dir", type=str, default=str(DEFAULT_DOCS_DIR))
    args = ap.parse_args()

    if args.jar:
        jar_path = Path(args.jar)
        print(f"[locate] using explicit --jar: {jar_path}")
    else:
        jar_path = locate_jar(Path(args.instance_dir), Path(args.libraries_dir))

    out_dir = Path(args.out_dir)
    docs_dir = Path(args.docs_dir)

    z = zipfile.ZipFile(jar_path)
    verify_jar(z, jar_path)
    ver = read_version(z)

    bt_path = out_dir / f"block_table_{ver}.json"
    tags_path = out_dir / f"tags_blocks_{ver}.json"
    if not bt_path.is_file():
        raise SystemExit(f"[deps] {bt_path} not found — run tools/extract_block_table.py first")
    if not tags_path.is_file():
        raise SystemExit(f"[deps] {tags_path} not found — run tools/harvest/harvest_jar.py first")
    block_table = json.loads(bt_path.read_text(encoding="utf-8"))["blocks"]
    ore_tags_raw = json.loads(tags_path.read_text(encoding="utf-8"))["tags"]
    block_to_mena = build_block_to_mena(ore_tags_raw)

    print("\n=== HARVESTING ore priors ===")
    dim_bounds = read_dim_bounds(z)
    print(f"[dims] overworld: min_y={dim_bounds['overworld'][0]} height={dim_bounds['overworld'][1]}")
    print(f"[dims] nether:    min_y={dim_bounds['nether'][0]} height={dim_bounds['nether'][1]}")
    nether_biomes = read_nether_biomes(z)
    print(f"[dims] nether biomes (is_nether.json): {sorted(nether_biomes)}")

    cfg = harvest_configured_features(z)
    print(f"[cfg] {len(cfg)} configured_feature/ore_*.json")

    names = z.namelist()
    ore_placed_ids = set(
        f"minecraft:{n.rsplit('/',1)[-1][:-5]}" for n in names
        if n.startswith("data/minecraft/worldgen/placed_feature/ore_") and n.endswith(".json")
    )
    biome_memb, biome_total = biome_membership(z, ore_placed_ids)
    print(f"[biome] cross-referenced {biome_total} biome files")

    rows = harvest_placed_features(z, cfg, dim_bounds, nether_biomes, biome_memb)
    print(f"[placed] {len(rows)} placed_feature/ore_*.json rows parsed")

    ores = {}
    excluded = {}
    for r in rows:
        is_res, mena = classify(r, block_to_mena)
        entry = make_placement_entry(r, block_table)
        bucket = ores if is_res else excluded
        bucket.setdefault(mena, {"placements": []})
        bucket[mena]["placements"].append(entry)

    for mena, rec in ores.items():
        agg = aggregate_mena(
            [r for r in rows if classify(r, block_to_mena) == (True, mena)],
            dim_bounds,
        )
        rec["y_peak_global"] = agg["y_peak_global"]
        rec["bands"] = agg["bands"]
        rec["total_mass"] = agg["total_mass"]
        rec["deepslate_variant"] = any(
            any("deepslate" in b for b in p["blocks"]) for p in rec["placements"]
        )
        rec["air_exposure_discard_any"] = any(
            (p["discard_air"] or 0) > 0 for p in rec["placements"]
        )

    for mena, rec in excluded.items():
        rec["reason"] = EXCLUDED_REASON.get(mena, "(reason not recorded)")

    payload = {
        "version": 1,
        "source_jar": ver,
        "source_jar_file": jar_path.name,
        "block_table_source": bt_path.name,
        "tags_source": tags_path.name,
        "bin_width": BIN_WIDTH,
        "ore_count": len(ores),
        "excluded_count": len(excluded),
        "placed_feature_count": len(rows),
        "ores": ores,
        "excluded": excluded,
    }
    out_path = out_dir / f"ore_priors_{ver}.json"
    dump(out_path, payload)
    size_kb = out_path.stat().st_size / 1024.0

    doc_path = docs_dir / "ore_priors.md"
    doc_path.parent.mkdir(parents=True, exist_ok=True)
    doc_path.write_text(build_doc_md(ver, jar_path.name, ores, excluded, biome_total),
                         encoding="utf-8", newline="\n")

    print("\n=== SUMMARY ===")
    print(f"  menas (is_resource=True):  {len(ores)}  -> {sorted(ores.keys())}")
    print(f"  excluded (non-mena):       {len(excluded)}  -> {sorted(excluded.keys())}")
    total_placements = sum(len(r['placements']) for r in ores.values()) + \
        sum(len(r['placements']) for r in excluded.values())
    print(f"  total placed_feature rows: {total_placements} (expect 40)")
    for mena in sorted(ores):
        rec = ores[mena]
        print(f"    {mena:16s} placements={len(rec['placements']):2d}  "
              f"y_peak_global={rec['y_peak_global']}  bands={len(rec['bands'])}  "
              f"deepslate={rec['deepslate_variant']}")
    print(f"\n  {out_path}  ({size_kb:.1f} KB)")
    print(f"  {doc_path}")
    if size_kb >= 200:
        print(f"  WARNING: output exceeds 200KB budget ({size_kb:.1f} KB)")


if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
