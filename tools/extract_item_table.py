#!/usr/bin/env python3
# extract_item_table.py — build Phyriager's canonical ITEM table (FR-PHYRIAGER-11): a STABLE
# index↔name list of every item, from the version client jar (assets/minecraft/items/*.json =
# the full item list). This is the inventory-side twin of block_table: the mod fills
# RawPerception.inv[].item_id with an item's index here, and the brain reads index→name to
# COUNT specific items (planks vs logs vs sticks — which the coarse item:: category can't).
# Single source both sides load. Re-run per MC version; zero hand-editing. Honest: the agent's
# own inventory is fully known to a player (the HUD) — no discern gate, unlike block sight.
# USAGE: python extract_item_table.py <client.jar> <out.json>
import json, sys, zipfile

def strip(s): return (s or "").replace("minecraft:", "")

# coarse category hint — MIRRORS the mod's itemCategory (WOOD=1/STONE=2/TOOL=3/OTHER=9).
# The mod's itemCategory stays authoritative for inv.item_cat; this is a convenience hint.
def cat_hint(name):
    if name.endswith(("_log", "_planks", "_wood", "_stem", "_hyphae")) or name == "stick":
        return 1  # WOOD
    if name in ("stone", "cobblestone", "cobbled_deepslate", "blackstone"):
        return 2  # STONE
    if name.endswith(("_pickaxe", "_axe", "_sword", "_shovel", "_hoe")):
        return 3  # TOOL
    return 9      # OTHER

def main():
    jar, out = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(jar)
    items = sorted(strip(n[len("assets/minecraft/items/"):-5])
                   for n in z.namelist()
                   if n.startswith("assets/minecraft/items/") and n.endswith(".json"))
    table = {it: {"i": i, "cat": cat_hint(it)} for i, it in enumerate(items)}
    json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(items),
               "index": items, "items": table},
              open(out, "w", encoding="utf-8"), indent=0, sort_keys=False)
    print(f"item table: {len(items)} items -> {out}")
    for it in ("oak_planks", "birch_planks", "oak_log", "stick", "crafting_table",
               "wooden_pickaxe", "diamond", "raw_iron"):
        if it in table:
            print(f"  {it:15s} idx={table[it]['i']:<5} cat={table[it]['cat']}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
