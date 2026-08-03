#!/usr/bin/env python3
# tools/stable_ids.py — keep item/block ids STABLE across Minecraft versions.
#
# THE PROBLEM (logbook E-6 / G-12). The harvested tables number entries by ALPHABETICAL POSITION.
# 26.2 introduced the Sulfur Caves set (cinnabar_*, sulfur_*), and inserting those names
# alphabetically pushed everything after them down: 84 % of all ids moved. torch 1311 -> 1342,
# obsidian 905 -> 916. Every id written into the brain, the mod, the tests and the persisted state
# silently began meaning a different thing, with no error anywhere because each layer stayed
# internally consistent.
#
# THE FIX. The id is OURS, not the game's — nothing requires it to be the jar's enumeration order.
# This module keeps a durable name -> id registry: a name that already has an id KEEPS it forever,
# and names new to this version are APPENDED after the highest id in use. Upgrading a version then
# only ever ADDS ids; it never moves one. Every number already written stays correct.
#
# A retired name (present in an old version, gone in a new one) KEEPS its id reserved permanently.
# Reusing a retired id would silently rename an object, which is the failure this file exists to
# prevent — the reserved slot appears as "" in the `index` list and resolves to nothing.
#
# The registry is DATA, versioned with the project (brain/data/id_registry.v1.json). Deleting it and
# regenerating from a newer version would renumber everything, so it is a durable artifact: treat it
# the way you would a database migration history, not a cache.
#
# Stdlib only.
import json
import pathlib
import sys

import phyriager_paths

REGISTRY_PATH = phyriager_paths.data_dir() / "id_registry.v1.json"
SCHEMA = "id_registry.v1"
KINDS = ("items", "blocks")
RETIRED = ""          # placeholder occupying a reserved-but-unused id slot in `index`


def load_registry(path: pathlib.Path = REGISTRY_PATH) -> dict:
    """Load the durable registry, or an empty one if it does not exist yet."""
    if path.is_file():
        d = json.loads(path.read_text(encoding="utf-8"))
        if d.get("schema") != SCHEMA:
            raise SystemExit(f"[stable-ids] {path}: unexpected schema {d.get('schema')!r}")
        return d
    return {"schema": SCHEMA, "_note": "durable name->id map; ids are never reused",
            "items": {}, "blocks": {}}


def save_registry(reg: dict, path: pathlib.Path = REGISTRY_PATH) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(reg, indent=2, sort_keys=True, ensure_ascii=False) + "\n",
                    encoding="utf-8")


def assign(reg: dict, kind: str, names) -> dict:
    """
    Return {name: id} for `names`, minting ids for names the registry has not seen.
    Mutates `reg` in place. Existing ids are never changed, and never reused.
    """
    if kind not in KINDS:
        raise ValueError(f"kind must be one of {KINDS}, got {kind!r}")
    table = reg.setdefault(kind, {})
    next_id = (max(table.values()) + 1) if table else 0
    for name in sorted(names):                 # sorted only so minting order is deterministic
        if name not in table:
            table[name] = next_id
            next_id += 1
    return {n: table[n] for n in names}


def index_list(reg: dict, kind: str) -> list:
    """
    The `index` array for a table: position == id. Slots whose name is not in the CURRENT version
    (retired, or minted for another table) are RETIRED placeholders, so positions never shift.
    """
    table = reg.get(kind, {})
    if not table:
        return []
    out = [RETIRED] * (max(table.values()) + 1)
    for name, i in table.items():
        out[i] = name
    return out


def restamp(table_path: pathlib.Path, kind: str, reg: dict, entries_key: str) -> dict:
    """
    Rewrite one harvested table in place so its ids come from the registry rather than from
    alphabetical position. Returns a small report.
    """
    d = json.loads(table_path.read_text(encoding="utf-8"))
    entries = d[entries_key]                      # {name: {...,"i": id}}
    names = list(entries.keys())
    before = {n: entries[n].get("i") for n in names}
    ids = assign(reg, kind, names)

    for n in names:
        entries[n]["i"] = ids[n]
    # `index` must cover every reserved id, not just this version's names, or position != id.
    full = index_list(reg, kind)
    d["index"] = full
    d["_count"] = len(names)
    d["_id_scheme"] = "stable-registry (id_registry.v1.json); ids are permanent and never reused"
    # NOT sort_keys. The C++ readers are hand-rolled scanners and the extractors emit a specific
    # key order (i, mine, tier, drops); re-sorting silently broke BlockTable's tier parse once
    # already. json.load/dumps preserve the file's own order, which is what we want here.
    table_path.write_text(json.dumps(d, indent=2, ensure_ascii=False) + "\n",
                          encoding="utf-8")

    moved = sum(1 for n in names if before[n] is not None and before[n] != ids[n])
    return {"names": len(names), "index_len": len(full), "renumbered_vs_file": moved}


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if not argv:
        print(__doc__.strip().splitlines()[0])
        print("usage: python stable_ids.py <version>   e.g. 26.2")
        return 2
    ver = argv[0]
    d = phyriager_paths.data_dir()
    reg = load_registry()
    for kind, stem, key in (("items", "item_table", "items"), ("blocks", "block_table", "blocks")):
        p = d / f"{stem}_{ver}.json"
        if not p.is_file():
            print(f"  SKIP {p.name} (absent)")
            continue
        rep = restamp(p, kind, reg, key)
        print(f"  {p.name}: {rep['names']} names, index length {rep['index_len']}, "
              f"{rep['renumbered_vs_file']} ids changed vs the file's previous numbering")
    save_registry(reg)
    print(f"  registry -> {REGISTRY_PATH}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

# Made with my soul - Swately <3
