#!/usr/bin/env python3
# extract_recipes.py — distil Minecraft's OWN crafting recipes (data/minecraft/recipe/*.json
# in the version client jar) into a flat, tag-RESOLVED recipe table for Phyriager. The point:
# recipes use ITEM TAGS for variety (#minecraft:planks = any of ~11 plank kinds; #oak_logs =
# oak log family) — a hardcoded recipe enum can't handle birch/spruce/etc. Extracting + resolving
# the tags gives the COMPLETE mapping, version-exact, zero hand-editing (re-run per version).
# Honest: public game data (the in-game recipe book shows them all), same class as drops/blocks.
# USAGE: python extract_recipes.py <client.jar> <out.json>
import json, sys, zipfile

def strip(s): return (s or "").replace("minecraft:", "")

def main():
    jar, out = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(jar)

    # resolve #item tags (recursive) — for ingredient variety
    itag = {n[len("data/minecraft/tags/item/"):-5]: n
            for n in z.namelist()
            if n.startswith("data/minecraft/tags/item/") and n.endswith(".json")}
    memo = {}
    def resolve(tag):
        if tag in memo: return memo[tag]
        memo[tag] = []                                  # cycle guard
        out_l = []
        fn = itag.get(tag)
        if fn:
            try: d = json.loads(z.read(fn))
            except Exception: d = {}
            for v in d.get("values", []):
                name = v.get("id") if isinstance(v, dict) else v
                if not name: continue
                if name.startswith("#"): out_l += resolve(strip(name[1:]))
                else: out_l.append(strip(name))
        memo[tag] = sorted(set(out_l))
        return memo[tag]

    def norm_ing(ing):
        """One ingredient → {'choices': [items], 'tag': name?}. Handles str / #tag / list / dict."""
        if isinstance(ing, list):
            ch = []
            for x in ing: ch += norm_ing(x)["choices"]
            return {"choices": sorted(set(ch))}
        if isinstance(ing, dict):
            ing = ing.get("item") or ("#" + strip(ing["tag"])) if ing.get("tag") else ing.get("item")
        if isinstance(ing, str):
            if ing.startswith("#"):
                t = strip(ing[1:]); return {"tag": t, "choices": resolve(t)}
            return {"choices": [strip(ing)]}
        return {"choices": []}

    recs = [n for n in z.namelist()
            if n.startswith("data/minecraft/recipe/") and n.endswith(".json")]
    table = {}
    by_result = {}
    for n in recs:
        try: r = json.loads(z.read(n))
        except Exception: continue
        rtype = strip(r.get("type", ""))
        name = n.rsplit("/", 1)[-1][:-5]
        res = r.get("result", {})
        result = strip(res.get("id", res.get("item", "?"))) if isinstance(res, dict) else strip(res)
        rcount = res.get("count", 1) if isinstance(res, dict) else 1
        ings = []
        shape = None
        if rtype == "crafting_shapeless":
            for ing in r.get("ingredients", []):
                ings.append({"count": 1, **norm_ing(ing)})
        elif rtype == "crafting_shaped":
            # BUG 2 fix: emit the grid WIDTH/HEIGHT so needs_table can key off the grid, not the
            # item count — a 3-wide recipe with ≤4 items (e.g. iron_boots = "X X"/"X X") still needs
            # a 3x3 table. width = longest pattern-row length, height = number of rows. Sorted-key
            # safe + additive: emitted as one field "shape":[w,h] (sorts after "ingredients").
            pattern = r.get("pattern", [])
            shape = [max((len(row) for row in pattern), default=0), len(pattern)]
            key = {k: norm_ing(v) for k, v in r.get("key", {}).items()}
            counts = {}
            for row in r.get("pattern", []):
                for ch in row:
                    if ch != " ": counts[ch] = counts.get(ch, 0) + 1
            for sym, c in counts.items():
                if sym in key: ings.append({"count": c, **key[sym]})
        elif rtype in ("smelting", "blasting", "smoking", "campfire_cooking"):
            ing = r.get("ingredient")
            if ing is not None: ings.append({"count": 1, **norm_ing(ing)})
        else:
            continue  # stonecutting/smithing/special — skip for v1 (flagged by absence)
        entry = {"type": rtype, "result": result, "result_count": rcount, "ingredients": ings}
        if shape is not None: entry["shape"] = shape   # [width, height] — shaped recipes only (bug 2)
        table[name] = entry
        by_result.setdefault(result, []).append(name)

    json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(table),
               "recipes": table, "by_result": by_result},
              open(out, "w", encoding="utf-8"), indent=0, sort_keys=True)
    print(f"recipes: {len(table)} -> {out}")
    for nm in ("crafting_table", "oak_planks", "birch_planks", "stick", "wooden_pickaxe", "furnace"):
        if nm in table:
            t = table[nm]
            ing = "; ".join(f"{i['count']}x " + (f"#{i['tag']}({len(i['choices'])})" if i.get('tag')
                            else "/".join(i['choices'])) for i in t["ingredients"])
            sh = t.get("shape")
            print(f"  {nm:15s} -> {t['result_count']}x {t['result']:14s}  "
                  f"{('grid %dx%d  ' % (sh[0], sh[1])) if sh else ''}needs: {ing}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
