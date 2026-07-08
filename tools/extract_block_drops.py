#!/usr/bin/env python3
# extract_block_drops.py — distil Minecraft's OWN block loot tables (data/minecraft/
# loot_table/blocks/*.json inside the version client jar) into a flat, version-exact
# block→drops table for Phyriager's outcome-aware verifier (FR-PHYRIAGER-9).
# WHY: the drop probabilities are public, version-authoritative game data — extracting them
# (vs hand-editing) means zero rot: change the MC version → re-run, no manual edits. Honest:
# same class of "known game rules" as the recipe table the agent already carries.
# USAGE: python extract_block_drops.py <client.jar> <out.json>
import json, sys, zipfile

def _strip(s): return (s or "").replace("minecraft:", "")

def _tool_of(pred):
    items = pred.get("items")
    if items:
        return _strip(items if isinstance(items, str) else items[0])
    if "silk_touch" in json.dumps(pred).lower():
        return "silk_touch"
    return None

def eval_conditions(conds):
    """Return (base_chance, tool_or_None, state_or_None) for normal hand/tool breaking.
    Probabilities are the NO-fortune base (chances[0] of a table_bonus); fortune only adds."""
    chance, tool, state = 1.0, None, None
    for c in conds or []:
        ct = _strip(c.get("condition", ""))
        if ct == "random_chance":
            chance *= float(c.get("chance", 1.0))
        elif ct == "random_chance_with_enchanted_bonus":
            chance *= float(c.get("unenchanted_chance", c.get("chance", 1.0)))
        elif ct == "table_bonus":                         # fortune chance table → base = chances[0]
            chance *= float((c.get("chances") or [1.0])[0])
        elif ct == "match_tool":
            tool = _tool_of(c.get("predicate", {})) or tool
        elif ct == "any_of":                              # e.g. shears OR silk_touch (leaf-itself)
            ts = []
            for x in c.get("terms", []):
                if _strip(x.get("condition", "")) == "match_tool":
                    t = _tool_of(x.get("predicate", {}))
                    if t:
                        ts.append(t)
            if ts:
                tool = "|".join(dict.fromkeys(ts))
        elif ct == "all_of":
            for t in c.get("terms", []):
                ch2, to2, st2 = eval_conditions([t])
                chance *= ch2; tool = to2 or tool; state = st2 or state
        elif ct == "inverted":
            pass                                          # NOT(shears/silk) = the normal-break branch
        elif ct == "block_state_property":                # e.g. wheat age=7 (only mature drops grain)
            props = c.get("properties", {})
            state = ",".join(f"{k}={v}" for k, v in props.items()) or state
        # survives_explosion / explosion / weather / location_check → ignore for hand-breaking
    return chance, tool, state

def parse_entry(entry, ctx_conds, out):
    et = _strip(entry.get("type", ""))
    conds = (entry.get("conditions", []) or []) + ctx_conds
    if et == "item":
        chance, tool, state = eval_conditions(conds)
        rec = {"item": _strip(entry.get("name", "?")), "chance": round(chance, 5), "tool": tool}
        if state:
            rec["state"] = state
        out.append(rec)
    elif et in ("alternatives", "group", "sequence"):
        for ch in entry.get("children", []):
            parse_entry(ch, conds, out)
    elif et == "dynamic":
        out.append({"item": "(self:" + _strip(entry.get("name", "?")) + ")", "chance": 1.0, "tool": None})
    elif et in ("loot_table", "tag"):
        out.append({"item": "(ref:" + _strip(str(entry.get("value") or entry.get("name"))) + ")",
                    "chance": 1.0, "tool": None})
    # "empty" → no drop

def parse_table(tbl):
    drops = []
    for pool in tbl.get("pools", []):
        pconds = pool.get("conditions", []) or []
        for entry in pool.get("entries", []):
            parse_entry(entry, pconds, drops)
    return drops

def main():
    jar, out = sys.argv[1], sys.argv[2]
    z = zipfile.ZipFile(jar)
    names = [n for n in z.namelist()
             if n.startswith("data/minecraft/loot_table/blocks/") and n.endswith(".json")]
    table = {}
    for n in names:
        block = n.rsplit("/", 1)[-1][:-5]
        try:
            table[block] = parse_table(json.loads(z.read(n)))
        except Exception as e:
            table[block] = [{"item": "(parse-error)", "chance": 0.0, "tool": str(e)[:40]}]
    with open(out, "w", encoding="utf-8") as f:
        json.dump({"_source": jar.rsplit("/", 1)[-1], "_count": len(table), "drops": table},
                  f, indent=0, sort_keys=True)
    # stats + validation samples
    print(f"extracted {len(table)} blocks -> {out}")
    for b in ("oak_log", "oak_leaves", "stone", "grass_block", "diamond_ore", "wheat", "gravel"):
        if b in table:
            print(f"  {b:14s} {table[b]}")

if __name__ == "__main__":
    main()
# Made with my soul - Swately <3
