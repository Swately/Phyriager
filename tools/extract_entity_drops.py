#!/usr/bin/env python3
# extract_entity_drops.py — distil Minecraft's OWN mob loot tables (data/minecraft/
# loot_table/entities/*.json in the version jar) into a flat mob→drops table for Phyriager's
# MOB_DROP edges. REUSES extract_block_drops.eval_conditions (D-16: one source for the
# condition logic — killed_by_player / looting / random_chance) and adds per-drop count
# (set_count uniform min/max) which matters for mobs (zombie → 0..2 rotten_flesh).
# Honest: public game data, same class as block drops. USAGE: python extract_entity_drops.py <jar> <out.json>
import json, sys, zipfile, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from extract_block_drops import eval_conditions, _strip   # single source for condition parsing

def count_of(funcs):
    """min/max count from a set_count function (constant or uniform); default 1..1.
    The game may author min<0 (e.g. spider_eye min=-1) and clamp to 0 at runtime → clamp here."""
    cmin = cmax = 1
    for f in funcs or []:
        if _strip(f.get("function", "")) == "set_count":
            c = f.get("count", 1)
            if isinstance(c, dict):
                cmin = int(c.get("min", c.get("base", 1))); cmax = int(c.get("max", cmin))
            else:
                cmin = cmax = int(c)
    return max(0, cmin), max(0, cmax)

# conditions eval_conditions can't quantify — their presence makes the modeled chance an
# UPPER bound (a specific extra gate: mob on fire, killed by entity X, biome…). Flag, don't lie.
RESTRICTIVE = {"entity_properties", "damage_source_properties", "location_check",
               "weather_check", "time_check", "value_check", "enchantment_active_check"}

def walk(entry, ctx, out):
    et = _strip(entry.get("type", ""))
    conds = (entry.get("conditions", []) or []) + ctx
    if et == "item":
        chance, tool, _ = eval_conditions(conds)
        cmin, cmax = count_of(entry.get("functions", []))
        rec = {"item": _strip(entry.get("name", "?")), "chance": round(chance, 5),
               "min": cmin, "max": cmax}
        if any(_strip(c.get("condition", "")) in RESTRICTIVE for c in conds):
            rec["cond"] = True          # situational gate — chance is an upper bound, not 1.0 real
        out.append(rec)
    elif et in ("alternatives", "group", "sequence"):
        for ch in entry.get("children", []): walk(ch, conds, out)

def parse(tbl):
    drops = []
    for pool in tbl.get("pools", []):
        pc = pool.get("conditions", []) or []
        for e in pool.get("entries", []): walk(e, pc, drops)
    return drops

def main():
    jar, out = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(jar)
    names = [n for n in z.namelist()
             if n.startswith("data/minecraft/loot_table/entities/") and n.endswith(".json")]
    table = {}
    for n in names:
        mob = n.rsplit("/", 1)[-1][:-5]
        try: table[mob] = parse(json.loads(z.read(n)))
        except Exception as e: table[mob] = [{"item": "(parse-error)", "chance": 0.0, "min": 0, "max": 0}]
    json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(table), "drops": table},
              open(out, "w", encoding="utf-8"), indent=0, sort_keys=True)
    print(f"entity drops: {len(table)} -> {out}")
    for m in ("zombie", "skeleton", "cow", "sheep", "spider", "creeper", "chicken", "pig"):
        if m in table: print(f"  {m:10s} {table[m]}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
