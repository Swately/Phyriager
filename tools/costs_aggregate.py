#!/usr/bin/env python3
# tools/costs_aggregate.py
# Measured-cost aggregator for the P5 cost table (ADVANCEMENT_GRAPH S6). Reads one or more append-only
# telemetry JSONL logs (the P4/S5 EventLog format) and distils, per (primitive x method x item), the
# real attempt/success/failure counts and the mean primitive duration in game ticks. Emits the
# version-1 measured-cost table `costs_measured.v1.json`, which WorldGraph::load_measured_costs()
# blends into the WeightFn (D-11: the system improves from VERIFIED data, not trained weights).
#
# Pinned telemetry envelope + kinds consumed (see brain/include/voyager/EventLog.hpp):
#   {"t":<tick>,"w":<wall_ms>,"k":"<kind>","d":{...}}
#   "plan"   d={goal,prim,item,method,need,have,digest}  -> ties (prim,method,item) together
#   "prim_s" d={prim,target}                             -> a primitive started (target = the item)
#   "prim_e" d={prim,ok,why}                             -> a primitive ended (ok = 0/1)
# The duration of one attempt = prim_e.t - prim_s.t, paired FIFO on the SAME prim within one run
# (one file = one run; pairing never crosses files). The method for an attempt is the method of the
# most-recent `plan` for the same (prim,item) in that run; "" when no plan established it (honest).
#
# Granularity: a FINE row per (prim,method,item) AND a COARSE fallback row per (prim,method) with
# item=0 (the sum over all items) — the C++ WeightFn prefers the fine row, falls back to the coarse.
#
# Determinism: rows are sorted by (prim,method,item); avg_ticks is rounded to 3 decimals; the JSON is
# emitted with sorted keys + a stable indent. Re-running on the same inputs is byte-identical. Stdlib.
#
# Usage:
#   python tools/costs_aggregate.py [events_a.jsonl events_b.jsonl ... | <dir>]
#                                   [--out <dir>] [--min-n <N>]
#   (no path) -> every events_*.jsonl under PHYRIAGER_TELEMETRY_DIR or G:/Phyriager/telemetry
#   --out  : output directory for costs_measured.v1.json (default: G:/Phyriager/state)
#   --min-n: drop rows with fewer than N attempts (default 1; the C++ side applies its own threshold)
import phyriager_paths
import json
import os
import sys
import glob
from collections import deque

DEFAULT_TELEMETRY_DIR = str(phyriager_paths.telemetry_dir())
DEFAULT_OUT_DIR = str(phyriager_paths.state_dir())
OUT_NAME = "costs_measured.v1.json"


def resolve_inputs(paths):
    """Expand the positional args into a concrete, ordered list of .jsonl files.

    A directory expands to its events_*.jsonl (sorted); a file is taken as-is; no args
    fall back to every events_*.jsonl under the default telemetry dir.
    """
    if not paths:
        return sorted(glob.glob(os.path.join(DEFAULT_TELEMETRY_DIR, "events_*.jsonl")))
    out = []
    for p in paths:
        if os.path.isdir(p):
            out.extend(sorted(glob.glob(os.path.join(p, "events_*.jsonl"))))
        else:
            out.append(p)
    return out


def load_events(path):
    """Read one JSONL file into an ordered list of event dicts, tolerating a torn tail line."""
    events = []
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            try:
                events.append(json.loads(line))
            except json.JSONDecodeError:
                pass  # a partial/torn tail line after a hard kill — tolerated (bounded loss)
    return events


def aggregate(files):
    """Fold every run's paired primitives into a {(prim,method,item): stats} map.

    stats = {"n","ok","ticks"} (ticks = summed durations; avg is derived at emit time).
    Pairing + the plan->method association reset per file (a run boundary).
    """
    agg = {}  # (prim, method, item) -> {"n","ok","ticks"}

    def bump(prim, method, item, ok, dur):
        key = (prim, method, item)
        s = agg.get(key)
        if s is None:
            s = {"n": 0, "ok": 0, "ticks": 0}
            agg[key] = s
        s["n"] += 1
        s["ok"] += 1 if ok else 0
        s["ticks"] += dur

    for path in files:
        events = load_events(path)
        last_method = {}          # (prim, item) -> method string from the latest plan
        open_prims = {}           # prim -> deque of (start_tick, item, method) awaiting a prim_e
        for e in events:
            k = e.get("k")
            d = e.get("d", {})
            if k == "plan":
                prim, item = d.get("prim"), d.get("item")
                if prim is not None and item is not None:
                    last_method[(prim, item)] = d.get("method", "") or ""
            elif k == "prim_s":
                prim = d.get("prim")
                item = d.get("target")
                if prim is None:
                    continue
                item = item if item is not None else 0
                method = last_method.get((prim, item), "")
                open_prims.setdefault(prim, deque()).append((e.get("t", 0), item, method))
            elif k == "prim_e":
                prim = d.get("prim")
                if prim is None:
                    continue
                q = open_prims.get(prim)
                if not q:
                    continue  # an end with no matching start (torn log) — skip, never invent an attempt
                start_tick, item, method = q.popleft()   # FIFO = sequential pairing
                dur = int(e.get("t", 0)) - int(start_tick)
                if dur < 0:
                    dur = 0
                bump(prim, method, item, bool(d.get("ok")), dur)
    return agg


def build_rows(agg, min_n):
    """Turn the (prim,method,item) map into FINE rows + COARSE (item=0) fallback rows.

    A row = {prim, method, item, n, ok, fail, avg_ticks}. The coarse row for (prim,method) sums
    every item's attempts. Both honour --min-n. Rows are returned sorted (prim, method, item).
    """
    fine = []
    coarse = {}  # (prim, method) -> {"n","ok","ticks"}
    for (prim, method, item), s in agg.items():
        n, ok, ticks = s["n"], s["ok"], s["ticks"]
        c = coarse.get((prim, method))
        if c is None:
            c = {"n": 0, "ok": 0, "ticks": 0}
            coarse[(prim, method)] = c
        c["n"] += n
        c["ok"] += ok
        c["ticks"] += ticks
        if n >= min_n:
            fine.append({
                "prim": prim, "method": method, "item": item,
                "n": n, "ok": ok, "fail": n - ok,
                "avg_ticks": round(ticks / n, 3) if n else 0.0,
            })

    rows = list(fine)
    for (prim, method), c in coarse.items():
        n, ok, ticks = c["n"], c["ok"], c["ticks"]
        if n >= min_n:
            rows.append({
                "prim": prim, "method": method, "item": 0,
                "n": n, "ok": ok, "fail": n - ok,
                "avg_ticks": round(ticks / n, 3) if n else 0.0,
            })
    rows.sort(key=lambda r: (str(r["prim"]), str(r["method"]), int(r["item"])))
    return rows


def main():
    args = sys.argv[1:]
    out_dir = DEFAULT_OUT_DIR
    min_n = 1
    paths = []
    i = 0
    while i < len(args):
        a = args[i]
        if a == "--out" and i + 1 < len(args):
            out_dir = args[i + 1]; i += 2; continue
        if a == "--min-n" and i + 1 < len(args):
            try:
                min_n = max(1, int(args[i + 1]))
            except ValueError:
                print(f"[costs_aggregate] bad --min-n '{args[i + 1]}' — using 1", file=sys.stderr)
            i += 2; continue
        paths.append(a); i += 1

    files = resolve_inputs(paths)
    files = [p for p in files if os.path.isfile(p)]
    if not files:
        print(f"[costs_aggregate] no telemetry files (looked in: {paths or DEFAULT_TELEMETRY_DIR})",
              file=sys.stderr)
        return 2

    agg = aggregate(files)
    rows = build_rows(agg, min_n)

    os.makedirs(out_dir, exist_ok=True)
    out_path = os.path.join(out_dir, OUT_NAME)
    doc = {"schema": "costs_measured.v1", "min_n": min_n,
           "source_files": [os.path.basename(p) for p in files], "rows": rows}
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(doc, f, sort_keys=True, indent=2)
        f.write("\n")

    # ── human summary (the standalone validation view) ────────────────────────────
    print(f"== costs_aggregate ==  {len(files)} file(s), min_n={min_n}  ->  {out_path}")
    print(f"rows: {len(rows)}")
    if rows:
        print(f"  {'prim':<8} {'method':<12} {'item':>6} {'n':>5} {'ok':>5} {'fail':>5} {'avg_ticks':>10}")
        for r in rows:
            print(f"  {str(r['prim']):<8} {str(r['method'] or '-'):<12} {r['item']:>6} "
                  f"{r['n']:>5} {r['ok']:>5} {r['fail']:>5} {r['avg_ticks']:>10.3f}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
