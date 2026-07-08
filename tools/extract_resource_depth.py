#!/usr/bin/env python3
# extract_resource_depth.py — distil Minecraft's OWN ore placement into per-ore depth
# DISTRIBUTIONS for Phyriager. Two jar sources, joined by feature name:
#   worldgen/configured_feature/*  (type=ore) → which BLOCK(s) the feature places
#   worldgen/placed_feature/*                 → the HEIGHT range it places them at
# Output: block → [{feature, count, dist, y_min, y_max, peak?}]. This is the honest "dig to
# y<X / between A..B" guidance: the depth DISTRIBUTION is public knowledge (the wiki / F3
# everyone has); a SPECIFIC vein is NOT — the agent must SEARCH for it (honesty boundary).
# USAGE: python extract_resource_depth.py <jar> <out.json>
import json, sys, zipfile

def _strip(s): return (s or "").replace("minecraft:", "")
MIN_Y, MAX_Y = -64, 320     # overworld build limits (the floor/ceiling anchors)

def y_of(b):
    """A height bound: {absolute:N} | {above_bottom:N} | {below_top:N} → absolute Y."""
    if not isinstance(b, dict): return None
    if "absolute" in b: return int(b["absolute"])
    if "above_bottom" in b: return MIN_Y + int(b["above_bottom"])
    if "below_top" in b: return MAX_Y - int(b["below_top"])
    return None

def height_of(placement):
    for p in placement or []:
        if _strip(p.get("type", "")) == "height_range":
            h = p.get("height", {}); ht = _strip(h.get("type", ""))
            lo = y_of(h.get("min_inclusive", {})); hi = y_of(h.get("max_inclusive", {}))
            rec = {"dist": ht, "y_min": lo, "y_max": hi}
            if ht == "trapezoid" and lo is not None and hi is not None:
                rec["peak"] = (lo + hi) // 2     # trapezoid peaks at the midpoint (most common depth)
            return rec
    return None

def count_in(placement):
    for p in placement or []:
        if _strip(p.get("type", "")) == "count":
            c = p.get("count", None)
            return c if isinstance(c, int) else (c or {}).get("value")
    return None

def main():
    jar, out = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(jar)
    # 1) configured ore features: feature name -> [blocks it places]
    cfg = {}
    for n in z.namelist():
        if not (n.startswith("data/minecraft/worldgen/configured_feature/") and n.endswith(".json")): continue
        try: d = json.loads(z.read(n))
        except Exception: continue
        if _strip(d.get("type", "")) != "ore": continue
        blocks = []
        for t in (d.get("config", {}) or {}).get("targets", []):
            nm = (t.get("state", {}) or {}).get("Name")
            if nm: blocks.append(_strip(nm))
        cfg[n.rsplit("/", 1)[-1][:-5]] = sorted(set(blocks))
    # 2) placed features: join the height range to each block of its configured feature
    per_ore = {}
    for n in z.namelist():
        if not (n.startswith("data/minecraft/worldgen/placed_feature/") and n.endswith(".json")): continue
        try: d = json.loads(z.read(n))
        except Exception: continue
        feat = _strip(d.get("feature", ""))
        if feat not in cfg: continue
        h = height_of(d.get("placement", []))
        if not h: continue
        cnt = count_in(d.get("placement", []))
        for blk in cfg[feat]:
            per_ore.setdefault(blk, []).append({"feature": feat, "count": cnt, **h})
    json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(per_ore), "depth": per_ore},
              open(out, "w", encoding="utf-8"), indent=0, sort_keys=True)
    print(f"resource depth: {len(per_ore)} ore blocks -> {out}")
    for o in ("diamond_ore", "deepslate_diamond_ore", "iron_ore", "deepslate_iron_ore",
              "coal_ore", "gold_ore", "redstone_ore", "copper_ore", "lapis_ore", "emerald_ore"):
        if o in per_ore: print(f"  {o:22s} {per_ore[o]}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
