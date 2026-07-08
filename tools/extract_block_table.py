#!/usr/bin/env python3
# extract_block_table.py — build Phyriager's canonical block table (FR-PHYRIAGER-10):
# a STABLE index↔name list of every block + its mineable-tool / tool-tier / drops, all from
# the version client jar (blockstates = full block list; block tags = authoritative tool
# data; drops merged from block_drops_<ver>.json). This is the SINGLE SOURCE both the mod
# (BlockState→registry name→index) and the brain (index→properties) load — so a VisRay's
# fine block_id means the same thing on both sides. Re-run per MC version; zero hand-editing.
# Honest: public, version-authoritative game data (same class as recipes/drops, not X-ray).
# USAGE: python extract_block_table.py <client.jar> <block_drops.json> <out.json>
import json, sys, zipfile

def strip(s): return (s or "").replace("minecraft:", "")

def main():
    jar, drops_path, out = sys.argv[1], sys.argv[2], sys.argv[3]
    z = zipfile.ZipFile(jar)

    tagfiles = {n[len("data/minecraft/tags/block/"):-5]: n
                for n in z.namelist()
                if n.startswith("data/minecraft/tags/block/") and n.endswith(".json")}
    memo = {}
    def resolve(tag):
        if tag in memo:
            return memo[tag]
        memo[tag] = set()                       # cycle guard
        out_set = set()
        fn = tagfiles.get(tag)
        if fn:
            try:
                d = json.loads(z.read(fn))
            except Exception:
                d = {}
            for v in d.get("values", []):
                name = v.get("id") if isinstance(v, dict) else v
                if not name:
                    continue
                if name.startswith("#"):
                    out_set |= resolve(strip(name[1:]))
                else:
                    out_set.add(strip(name))
        memo[tag] = out_set
        return out_set

    mineable = {t: resolve("mineable/" + t) for t in ("pickaxe", "axe", "shovel", "hoe")}
    tier = {t: resolve("needs_" + t + "_tool") for t in ("stone", "iron", "diamond")}

    blocks = sorted(strip(n[len("assets/minecraft/blockstates/"):-5])
                    for n in z.namelist()
                    if n.startswith("assets/minecraft/blockstates/") and n.endswith(".json"))

    drops = json.load(open(drops_path, encoding="utf-8")).get("drops", {})

    table = {}
    for i, b in enumerate(blocks):
        table[b] = {
            "i": i,
            "mine": next((t for t, s in mineable.items() if b in s), None),
            "tier": next((t for t, s in tier.items() if b in s), None),
            "drops": drops.get(b),
        }
    json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(blocks),
               "index": blocks, "blocks": table},
              open(out, "w", encoding="utf-8"), indent=0, sort_keys=False)
    print(f"block table: {len(blocks)} blocks -> {out}")
    for b in ("diamond_ore", "oak_log", "stone", "obsidian", "oak_leaves", "iron_ore", "dirt", "sand"):
        if b in table:
            print(f"  {b:13s} {table[b]}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
