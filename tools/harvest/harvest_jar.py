#!/usr/bin/env python3
# harvest_jar.py — P0 of ADVANCEMENT_GRAPH_MASTER_PLAN.md §1.1 / S1 (Phyriager, standalone
# fork; NOT phyriad). "The game enumerates itself": an OFFLINE extractor that opens the exact
# Minecraft client jar the running Prism instance uses (read-only, stdlib zipfile — no
# decompiler, no game process) and distils EVERY recipe type, EVERY loot-table class, item/
# block TAGS, and the full advancement tree into normalized, version-stamped JSON tables under
# brain/data/. This supersedes the older narrower tools/extract_*.py scripts (which only cover
# shaped/shapeless/smelting-family recipes and blocks/entities loot) — this one is the
# COMPLETE superset the cost/producer layer (S4) will consume. Re-run per game version; zero
# hand-editing. Honest: recipes/loot/tags/advancements are PUBLIC game-rule data (the in-game
# recipe book + advancement screen show all of it) — same class the existing tools already
# treat as fair game, not a perception gate (PERCEPTION_CONTRACT §0 draws this exact line).
#
# Data-driven Minecraft moved most folder names from plural to singular between versions
# ("recipes"->"recipe", "loot_tables"->"loot_table", "advancements"->"advancement",
# "tags/items"->"tags/item", "tags/blocks"->"tags/block"). This tool GLOBS both spellings and
# prints which it found rather than assuming — verified empirically against the 26.1.2 jar
# during this session (singular layout).
#
# USAGE:
#   python harvest_jar.py                     # auto-locate the jar from the Prism instance
#   python harvest_jar.py --jar <path/to/client.jar>
#   python harvest_jar.py --out-dir <dir>      # default: <repo>/brain/data
import os
import argparse
import json
import sys
import zipfile
from pathlib import Path

# ---------------------------------------------------------------------------------------------
# Locating the jar (no guessing — read the instance's own manifest for the exact version)
# ---------------------------------------------------------------------------------------------

# Launcher locations are per-machine, so they are resolved for the CURRENT user rather than
# hardcoded. (They used to name this author's own Prism installation and instance, which is
# meaningless to anyone else and leaks a username into a public repository.)
#   $PHYRIAGER_MC_INSTANCE_DIR   the launcher instance to harvest from  — required, no sane default
#   $PHYRIAGER_MC_LIBRARIES_DIR  the launcher's shared libraries folder — defaults per platform
def _prism_data_dir() -> Path:
    """Prism Launcher's data directory for the current user, per platform."""
    if os.name == "nt":
        base = os.environ.get("APPDATA") or (Path.home() / "AppData" / "Roaming")
        return Path(base) / "PrismLauncher"
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / "PrismLauncher"
    return Path(os.environ.get("XDG_DATA_HOME", Path.home() / ".local" / "share")) / "PrismLauncher"


DEFAULT_INSTANCE_DIR = Path(os.environ.get("PHYRIAGER_MC_INSTANCE_DIR", "")) \
    if os.environ.get("PHYRIAGER_MC_INSTANCE_DIR") else None
DEFAULT_LIBRARIES_DIR = Path(os.environ["PHYRIAGER_MC_LIBRARIES_DIR"]) \
    if os.environ.get("PHYRIAGER_MC_LIBRARIES_DIR") else _prism_data_dir() / "libraries"
REPO_ROOT = Path(__file__).resolve().parents[2]          # tools/harvest/.. .. -> repo root
DEFAULT_OUT_DIR = REPO_ROOT / "brain" / "data"


def strip_ns(s):
    """Strip the 'minecraft:' namespace prefix (repo convention — see tools/extract_*.py's own
    `strip`/`_strip` helpers; every existing brain/data/*.json table uses bare ids)."""
    return (s or "").replace("minecraft:", "")


def locate_jar(instance_dir: Path, libraries_dir: Path) -> Path:
    pack_path = instance_dir / "mmc-pack.json"
    if not pack_path.is_file():
        raise SystemExit(f"[locate] mmc-pack.json not found at {pack_path}")
    pack = json.loads(pack_path.read_text(encoding="utf-8"))
    ver = None
    for comp in pack.get("components", []):
        if comp.get("uid") == "net.minecraft":
            ver = comp.get("version") or comp.get("cachedVersion")
            break
    if not ver:
        raise SystemExit(f"[locate] no net.minecraft component found in {pack_path}")
    print(f"[locate] instance '{instance_dir.name}' requires Minecraft version: {ver}")

    candidates = sorted((libraries_dir / "com" / "mojang" / "minecraft" / ver).glob("*client.jar"))
    if not candidates:
        raise SystemExit(
            f"[locate] no *client.jar found under "
            f"{libraries_dir / 'com' / 'mojang' / 'minecraft' / ver}"
        )
    jar = candidates[0]
    print(f"[locate] picked jar: {jar}")
    if len(candidates) > 1:
        print(f"[locate] WARNING: {len(candidates)} candidates matched, using the first: "
              f"{[c.name for c in candidates]}")
    return jar


def verify_jar(z: zipfile.ZipFile, jar_path: Path):
    names = z.namelist()
    if not any(n.startswith("data/minecraft/") for n in names):
        raise SystemExit(
            f"[verify] {jar_path} has NO data/minecraft/ entries — wrong jar, or the game's "
            f"data moved into a different archive this version. STOPPING (per task honesty bar) "
            f"rather than guessing further."
        )
    print(f"[verify] {jar_path.name}: {len(names)} zip entries, data/minecraft/ present — OK")


def read_version(z: zipfile.ZipFile) -> str:
    if "version.json" not in z.namelist():
        raise SystemExit("[verify] no version.json at jar root — cannot determine <ver> stamp")
    vj = json.loads(z.read("version.json").decode("utf-8"))
    ver = vj.get("id")
    if not ver:
        raise SystemExit(f"[verify] version.json has no 'id' field: {vj}")
    print(f"[verify] jar version.json id = {ver}")
    return ver


def find_data_dir(names, singular, plural):
    """Data-driven MC shifted several folder names across versions. Glob BOTH spellings under
    data/minecraft/ and print which is present — never assume one layout."""
    has_singular = any(n.startswith(f"data/minecraft/{singular}/") for n in names)
    has_plural = any(n.startswith(f"data/minecraft/{plural}/") for n in names)
    if has_singular and has_plural:
        print(f"[layout] both 'data/minecraft/{singular}/' and 'data/minecraft/{plural}/' "
              f"present — using BOTH")
        return [singular, plural]
    if has_singular:
        print(f"[layout] '{singular}/{plural if False else ''}': found data/minecraft/{singular}/")
        return [singular]
    if has_plural:
        print(f"[layout] found data/minecraft/{plural}/ (plural spelling)")
        return [plural]
    print(f"[layout] WARNING: neither data/minecraft/{singular}/ nor data/minecraft/{plural}/ "
          f"found — category will be empty")
    return []


def list_json(z: zipfile.ZipFile, prefixes):
    names = z.namelist()
    out = []
    for prefix in prefixes:
        full = f"data/minecraft/{prefix}/"
        out += [n for n in names if n.startswith(full) and n.endswith(".json")]
    return sorted(out)


# ---------------------------------------------------------------------------------------------
# Recipes — every type in the 26.1.2 jar (crafting shaped/shapeless/special/transmute/dye/
# decorated_pot/imbue, smelting/blasting/smoking/campfire_cooking, stonecutting,
# smithing_transform/smithing_trim). Normalized to {result, type, station, ingredients[], raw}.
# ---------------------------------------------------------------------------------------------

STATION_BY_TYPE = {
    "smelting": "furnace",
    "blasting": "blast_furnace",
    "smoking": "smoker",
    "campfire_cooking": "campfire",
    "stonecutting": "stonecutter",
    "smithing_transform": "smithing_table",
    "smithing_trim": "smithing_table",
}


def station_for(rtype: str) -> str:
    if rtype in STATION_BY_TYPE:
        return STATION_BY_TYPE[rtype]
    if rtype.startswith("crafting"):
        return "crafting_table"
    return "unknown"


def normalize_ref(v):
    """A recipe slot value: 'minecraft:x' (item), '#minecraft:x' (tag), or a list of either
    (an 'any of these N items' alternative set — observed e.g. dye_black_bed.json, whose
    'ingredients' entries can be a bare list of concrete item ids instead of a tag)."""
    if isinstance(v, str):
        if v.startswith("#"):
            return {"tag": strip_ns(v[1:])}
        return {"item": strip_ns(v)}
    if isinstance(v, list):
        return {"any_of": [normalize_ref(x) for x in v]}
    return {"raw_ref": v}


def make_ingredient(ref_value, count=1, slot=None):
    d = normalize_ref(ref_value)
    d["count"] = count
    if slot:
        d["slot"] = slot
    return d


def ingredient_sort_key(ing: dict):
    return (
        ing.get("slot", ""),
        ing.get("item", ing.get("tag", json.dumps(ing.get("any_of", ing.get("raw_ref", ""))))),
    )


# Fields that are never themselves an ingredient reference, across every recipe type observed.
_GENERIC_EXCLUDE = {
    "type", "category", "group", "result", "cookingtime", "experience",
    "pattern", "key", "ingredients", "ingredient", "requirements",
}


def extract_ingredients(rtype: str, d: dict):
    ingredients = []

    if rtype == "crafting_shaped":
        key = d.get("key", {}) or {}
        pattern = d.get("pattern", []) or []
        counts = {}
        for row in pattern:
            for ch in row:
                if ch != " ":
                    counts[ch] = counts.get(ch, 0) + 1
        for sym, n in counts.items():
            if sym not in key:
                continue
            ingredients.append(make_ingredient(key[sym], n))

    elif rtype == "crafting_shapeless":
        agg = {}   # hashable-key -> [ref, count]
        order = []
        for ref in d.get("ingredients", []) or []:
            hk = ref if isinstance(ref, str) else json.dumps(ref, sort_keys=True)
            if hk not in agg:
                agg[hk] = [ref, 0]
                order.append(hk)
            agg[hk][1] += 1
        for hk in order:
            ref, n = agg[hk]
            ingredients.append(make_ingredient(ref, n))

    elif rtype in ("smelting", "blasting", "smoking", "campfire_cooking", "stonecutting"):
        ing = d.get("ingredient")
        if ing is not None:
            ingredients.append(make_ingredient(ing, 1))

    elif rtype in ("smithing_transform", "smithing_trim"):
        for slot in ("template", "base", "addition"):
            if slot in d:
                ingredients.append(make_ingredient(d[slot], 1, slot))

    elif rtype == "crafting_transmute":
        for slot in ("input", "material"):
            if slot in d:
                ingredients.append(make_ingredient(d[slot], 1, slot))

    elif rtype == "crafting_dye":
        for slot in ("dye", "target"):
            if slot in d:
                ingredients.append(make_ingredient(d[slot], 1, slot))

    elif rtype == "crafting_decorated_pot":
        for slot in ("back", "front", "left", "right"):
            if slot in d:
                ingredients.append(make_ingredient(d[slot], 1, slot))

    elif rtype == "crafting_imbue":
        for slot in ("material", "source"):
            if slot in d:
                ingredients.append(make_ingredient(d[slot], 1, slot))

    else:
        # Generic fallback — mainly the crafting_special_* family (bannerduplicate,
        # bookcloning, firework_rocket/star/star_fade, mapextending, repairitem,
        # shielddecoration). Scan every remaining field: str -> one ingredient; list-of-str ->
        # one ingredient (any_of); dict-of-str (e.g. firework_star's "shapes") -> one
        # ingredient per sub-key, slot="field.subkey". repair_item.json has NO extra fields at
        # all (fully code-driven: repairs 2 items of the same type) — ingredients stays [],
        # which is honest, not a bug.
        for k, v in d.items():
            if k in _GENERIC_EXCLUDE:
                continue
            if isinstance(v, str):
                ingredients.append(make_ingredient(v, 1, k))
            elif isinstance(v, list) and v and all(isinstance(x, str) for x in v):
                ingredients.append(make_ingredient(v, 1, k))
            elif isinstance(v, dict) and v and all(isinstance(x, str) for x in v.values()):
                for subk, subv in v.items():
                    ingredients.append(make_ingredient(subv, 1, f"{k}.{subk}"))

    ingredients.sort(key=ingredient_sort_key)
    return ingredients


def normalize_result(r):
    if not isinstance(r, dict):
        return None
    rid = r.get("id")
    if rid is None:
        return None
    return {"id": strip_ns(rid), "count": int(r.get("count", 1))}


def harvest_recipes(z: zipfile.ZipFile, dirs):
    files = list_json(z, dirs)
    rows = []
    type_counts = {}
    for n in files:
        try:
            d = json.loads(z.read(n).decode("utf-8"))
        except Exception as e:
            print(f"[recipes] PARSE ERROR {n}: {e}")
            continue
        recipe_id = n.rsplit("/", 1)[-1][:-len(".json")]
        rtype = strip_ns(d.get("type", "?"))
        type_counts[rtype] = type_counts.get(rtype, 0) + 1
        row = {
            "recipe_id": recipe_id,
            "type": rtype,
            "station": station_for(rtype),
            "result": normalize_result(d.get("result")),
            "ingredients": extract_ingredients(rtype, d),
            "raw": d,
        }
        rows.append(row)
    rows.sort(key=lambda r: r["recipe_id"])
    return rows, type_counts


# ---------------------------------------------------------------------------------------------
# Loot tables — 4 output buckets (blocks/entities/chests/gameplay-and-everything-else), fully
# lossless per-table (we keep the original pools/rolls/weights/conditions verbatim under "raw";
# these are the exact probabilities the S4 cost layer will consume — not our job to collapse
# them here). Also record which raw jar subdir each table actually lives in, since several
# (archaeology, brush, carve, charged_creeper, dispensers, equipment, harvest, pots, shearing,
# spawners) are NOT under gameplay/ in the jar even though the task's `loot_gameplay` bucket
# groups them there.
# ---------------------------------------------------------------------------------------------

_PRIMARY_BUCKETS = {"blocks", "entities", "chests"}


def harvest_loot(z: zipfile.ZipFile, dirs):
    files = list_json(z, dirs)
    buckets = {"blocks": {}, "entities": {}, "chests": {}, "gameplay": {}}
    subdir_counts = {}
    for n in files:
        try:
            d = json.loads(z.read(n).decode("utf-8"))
        except Exception as e:
            print(f"[loot] PARSE ERROR {n}: {e}")
            continue
        # relpath under whichever data dir matched (loot_table/ or loot_tables/)
        for prefix in dirs:
            full = f"data/minecraft/{prefix}/"
            if n.startswith(full):
                relpath = n[len(full):-len(".json")]
                break
        else:
            relpath = n
        top = relpath.split("/", 1)[0]
        subdir_counts[top] = subdir_counts.get(top, 0) + 1
        bucket = top if top in _PRIMARY_BUCKETS else "gameplay"
        buckets[bucket][relpath] = {
            "source_subdir": top,
            "source_path": n,
            "raw": d,
        }
    return buckets, subdir_counts


# ---------------------------------------------------------------------------------------------
# Tags — tag id -> raw nested values (preserved) + fully resolved (flattened) member list.
# ---------------------------------------------------------------------------------------------

def harvest_tags(z: zipfile.ZipFile, namespace_dir):
    """namespace_dir: 'item' or 'block' (also globs the plural 'items'/'blocks' spelling)."""
    plural = namespace_dir + "s"
    dirs = find_data_dir(z.namelist(), f"tags/{namespace_dir}", f"tags/{plural}")
    files = list_json(z, dirs)
    raw = {}
    for n in files:
        try:
            d = json.loads(z.read(n).decode("utf-8"))
        except Exception as e:
            print(f"[tags] PARSE ERROR {n}: {e}")
            continue
        for prefix in dirs:
            full = f"data/minecraft/{prefix}/"
            if n.startswith(full):
                relpath = n[len(full):-len(".json")]
                break
        else:
            relpath = n
        raw[relpath] = d

    cache = {}

    def resolve(tag_id, stack=frozenset()):
        if tag_id in cache:
            return cache[tag_id]
        if tag_id in stack:
            print(f"[tags] WARNING: cyclic tag reference at '{tag_id}' — breaking cycle")
            return set()
        members = set()
        for v in raw.get(tag_id, {}).get("values", []) or []:
            # values entries are normally strings; MC also allows {"id":..,"required":bool}
            ref = v.get("id") if isinstance(v, dict) else v
            if not ref:
                continue
            if ref.startswith("#"):
                members |= resolve(strip_ns(ref[1:]), stack | {tag_id})
            else:
                members.add(strip_ns(ref))
        cache[tag_id] = members
        return members

    out = {}
    for tag_id, d in raw.items():
        out[tag_id] = {
            "raw_values": d.get("values", []),
            "resolved_members": sorted(resolve(tag_id)),
        }
    return out, dirs


# ---------------------------------------------------------------------------------------------
# Advancements
# ---------------------------------------------------------------------------------------------

def harvest_advancements(z: zipfile.ZipFile, dirs):
    files = list_json(z, dirs)
    rows = []
    tab_counts = {}
    for n in files:
        try:
            d = json.loads(z.read(n).decode("utf-8"))
        except Exception as e:
            print(f"[advancements] PARSE ERROR {n}: {e}")
            continue
        for prefix in dirs:
            full = f"data/minecraft/{prefix}/"
            if n.startswith(full):
                adv_id = n[len(full):-len(".json")]
                break
        else:
            adv_id = n
        tab = adv_id.split("/", 1)[0]
        tab_counts[tab] = tab_counts.get(tab, 0) + 1

        criteria = []
        for cname, c in sorted((d.get("criteria") or {}).items()):
            criteria.append({
                "name": cname,
                "trigger": strip_ns(c.get("trigger", "")),
                "conditions": c.get("conditions"),
            })

        rows.append({
            "id": adv_id,
            "tab": tab,
            "parent": strip_ns(d.get("parent")) if d.get("parent") else None,
            "criteria": criteria,
            "requirements": d.get("requirements", []),
            "display": d.get("display"),
            "rewards": d.get("rewards"),
            "raw": d,
        })
    rows.sort(key=lambda r: r["id"])
    return rows, tab_counts


# ---------------------------------------------------------------------------------------------
# Spot-check — obtainment vias for known items, printed (not written) so surprises are visible.
# ---------------------------------------------------------------------------------------------

def find_item_in_loot(item_id, loot_buckets):
    """Recursively walk every loot table's pools/entries (children/alternatives/group/sequence)
    for `minecraft:item` entries whose stripped name == item_id. Returns [(bucket, table_id), ..]"""
    hits = []

    def walk(entry, bucket, table_id):
        et = strip_ns(entry.get("type", ""))
        if et == "item" and strip_ns(entry.get("name", "")) == item_id:
            hits.append((bucket, table_id))
        elif et in ("alternatives", "group", "sequence"):
            for ch in entry.get("children", []) or []:
                walk(ch, bucket, table_id)

    for bucket, tables in loot_buckets.items():
        for table_id, rec in tables.items():
            for pool in rec["raw"].get("pools", []) or []:
                for entry in pool.get("entries", []) or []:
                    walk(entry, bucket, table_id)
    return hits


def print_spotcheck(recipe_rows, loot_buckets, out):
    targets = ["oak_planks", "stick", "crafting_table", "furnace", "iron_ingot",
               "iron_pickaxe", "torch", "bread", "bow", "obsidian"]
    print("\n=== SPOT-CHECK: obtainment vias for 10 known items ===")
    by_result = {}
    for row in recipe_rows:
        res = row["result"]
        if res:
            by_result.setdefault(res["id"], []).append(row["recipe_id"])
    for item in targets:
        recipe_vias = sorted(by_result.get(item, []))
        loot_vias = find_item_in_loot(item, loot_buckets)
        print(f"  {item}:")
        print(f"    recipes ({len(recipe_vias)}): {recipe_vias}")
        print(f"    loot ({len(loot_vias)}): {loot_vias}")
        out[item] = {"recipes": recipe_vias, "loot": loot_vias}


# ---------------------------------------------------------------------------------------------
# main
# ---------------------------------------------------------------------------------------------

def dump(path: Path, payload: dict):
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(payload, f, indent=2, sort_keys=True, ensure_ascii=False)
        f.write("\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--jar", type=str, default=None,
                     help="path to the Minecraft client jar (default: auto-locate from the "
                          "Prism instance's mmc-pack.json)")
    ap.add_argument("--instance-dir", type=str,
                     default=str(DEFAULT_INSTANCE_DIR) if DEFAULT_INSTANCE_DIR else None,
                     help="launcher instance dir, used only for auto-locate "
                          "(or set $PHYRIAGER_MC_INSTANCE_DIR); not needed when --jar is given")
    ap.add_argument("--libraries-dir", type=str, default=str(DEFAULT_LIBRARIES_DIR),
                     help="PrismLauncher libraries dir (used only for auto-locate)")
    ap.add_argument("--out-dir", type=str, default=str(DEFAULT_OUT_DIR),
                     help="output directory for the harvested tables")
    args = ap.parse_args()

    if args.jar:
        jar_path = Path(args.jar)
        print(f"[locate] using explicit --jar: {jar_path}")
    else:
        if not args.instance_dir:
            raise SystemExit(
                "[locate] no instance to auto-locate from. Either pass --jar <client.jar> "
                "directly, or point at your launcher instance with --instance-dir <dir> or "
                "$PHYRIAGER_MC_INSTANCE_DIR. There is deliberately no default: the instance "
                "path is specific to your machine and your launcher.")
        jar_path = locate_jar(Path(args.instance_dir), Path(args.libraries_dir))

    out_dir = Path(args.out_dir)

    z = zipfile.ZipFile(jar_path)
    verify_jar(z, jar_path)
    ver = read_version(z)
    names = z.namelist()

    recipe_dirs = find_data_dir(names, "recipe", "recipes")
    loot_dirs = find_data_dir(names, "loot_table", "loot_tables")
    adv_dirs = find_data_dir(names, "advancement", "advancements")

    print("\n=== HARVESTING ===")

    recipe_rows, recipe_type_counts = harvest_recipes(z, recipe_dirs)
    loot_buckets, loot_subdir_counts = harvest_loot(z, loot_dirs)
    item_tags, item_tag_dirs = harvest_tags(z, "item")
    block_tags, block_tag_dirs = harvest_tags(z, "block")
    adv_rows, adv_tab_counts = harvest_advancements(z, adv_dirs)

    dump(out_dir / f"recipes_all_{ver}.json", {
        "_source": jar_path.name,
        "_mc_version": ver,
        "_count": len(recipe_rows),
        "_count_by_type": recipe_type_counts,
        "recipes": recipe_rows,
    })
    for bucket_name in ("blocks", "entities", "chests", "gameplay"):
        dump(out_dir / f"loot_{bucket_name}_{ver}.json", {
            "_source": jar_path.name,
            "_mc_version": ver,
            "_count": len(loot_buckets[bucket_name]),
            "loot_tables": loot_buckets[bucket_name],
        })
    dump(out_dir / f"tags_items_{ver}.json", {
        "_source": jar_path.name,
        "_mc_version": ver,
        "_count": len(item_tags),
        "tags": item_tags,
    })
    dump(out_dir / f"tags_blocks_{ver}.json", {
        "_source": jar_path.name,
        "_mc_version": ver,
        "_count": len(block_tags),
        "tags": block_tags,
    })
    dump(out_dir / f"advancements_full_{ver}.json", {
        "_source": jar_path.name,
        "_mc_version": ver,
        "_count": len(adv_rows),
        "_count_by_tab": adv_tab_counts,
        "advancements": adv_rows,
    })

    print("\n=== SUMMARY (per-category counts) ===")
    print(f"  recipes_all_{ver}.json        : {len(recipe_rows)} rows")
    for t, c in sorted(recipe_type_counts.items()):
        print(f"      {t:32s} {c}")
    print(f"  loot tables (raw jar subdirs, {sum(loot_subdir_counts.values())} files total):")
    for sd, c in sorted(loot_subdir_counts.items()):
        bucket = sd if sd in _PRIMARY_BUCKETS else "gameplay"
        print(f"      {sd:18s} -> loot_{bucket:10s} {c}")
    for bucket_name in ("blocks", "entities", "chests", "gameplay"):
        print(f"  loot_{bucket_name}_{ver}.json{'':<{max(1, 12 - len(bucket_name))}}: "
              f"{len(loot_buckets[bucket_name])} tables")
    print(f"  tags_items_{ver}.json (dirs={item_tag_dirs})  : {len(item_tags)} tags")
    print(f"  tags_blocks_{ver}.json (dirs={block_tag_dirs}) : {len(block_tags)} tags")
    print(f"  advancements_full_{ver}.json  : {len(adv_rows)} rows")
    for t, c in sorted(adv_tab_counts.items()):
        print(f"      {t:16s} {c}")

    empty_categories = []
    if len(recipe_rows) == 0:
        empty_categories.append("recipes")
    for bucket_name in ("blocks", "entities", "chests", "gameplay"):
        if len(loot_buckets[bucket_name]) == 0:
            empty_categories.append(f"loot_{bucket_name}")
    if len(item_tags) == 0:
        empty_categories.append("tags_items")
    if len(block_tags) == 0:
        empty_categories.append("tags_blocks")
    if len(adv_rows) == 0:
        empty_categories.append("advancements")
    if empty_categories:
        print(f"\n  WARNING: these categories are EMPTY: {empty_categories}")
    else:
        print("\n  all categories non-empty — OK")

    spotcheck_out = {}
    print_spotcheck(recipe_rows, loot_buckets, spotcheck_out)

    print(f"\nOutputs written under: {out_dir}")


if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
