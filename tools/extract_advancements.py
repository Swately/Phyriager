#!/usr/bin/env python3
# extract_advancements.py — distil Minecraft's OWN advancement tree (data/minecraft/
# advancement/*.json in the version jar) into Phyriager's GOAL layer. Each advancement →
# {parent, icon, criteria:{name:{trigger, ids[]}}, requirements}. The ids[] are the items/
# blocks/entities/biomes a criterion's conditions name — the link from a goal down into the
# knowledge graph that decomposes it to primitive actions. The advancement is COARSE for a
# human ("obtain iron armor"); Phyriager re-decomposes each id through the graph.
# Honest: the advancements screen shows all of this — public, version-exact game data.
# USAGE: python extract_advancements.py <jar> <out.json>
import json, sys, zipfile

def _strip(s): return (s or "").replace("minecraft:", "")

def ids_in(obj, acc):
    """Collect every `minecraft:<id>` leaf (item/block/entity/biome — NOT a slashed adv path)."""
    if isinstance(obj, dict):
        for v in obj.values(): ids_in(v, acc)
    elif isinstance(obj, list):
        for v in obj: ids_in(v, acc)
    elif isinstance(obj, str) and obj.startswith("minecraft:") and "/" not in obj:
        acc.add(_strip(obj))

def main():
    jar, out = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(jar)
    names = [n for n in z.namelist()
             if n.startswith("data/minecraft/advancement/") and n.endswith(".json")]
    table = {}
    for n in names:
        name = n[len("data/minecraft/advancement/"):-5]     # e.g. story/iron_tools
        try: a = json.loads(z.read(n))
        except Exception: continue
        crit = {}
        for cname, c in (a.get("criteria") or {}).items():
            acc = set(); ids_in(c.get("conditions", {}) or {}, acc)
            crit[cname] = {"trigger": _strip(c.get("trigger", "")), "ids": sorted(acc)}
        icon = (((a.get("display") or {}).get("icon")) or {})
        table[name] = {
            "parent": _strip(a.get("parent", "")) or None,    # the prerequisite advancement
            "icon": _strip(icon.get("id", "")) or None,        # the goal item hint
            "criteria": crit,
            "requirements": a.get("requirements", []),         # AND-of-OR over criterion names
        }
    json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(table), "advancements": table},
              open(out, "w", encoding="utf-8"), indent=0, sort_keys=True)
    print(f"advancements: {len(table)} -> {out}")
    for nm in ("story/mine_stone", "story/smelt_iron", "story/iron_tools",
               "story/obtain_armor", "story/mine_diamond", "nether/root"):
        if nm in table:
            t = table[nm]
            cs = "; ".join(f"{k}:{v['trigger']}[{'/'.join(v['ids'])}]" for k, v in t["criteria"].items())
            print(f"  {nm:20s} parent={t['parent']} icon={t['icon']}  crit: {cs}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
