#!/usr/bin/env python3
# tools/telemetry_report.py
# Post-mortem reader for the P4 telemetry event log (ADVANCEMENT_GRAPH S5). Reads an append-only
# JSONL events file, reconstructs a human-readable decision timeline, and aggregates per-primitive
# attempt/success counts, an LLM round-trip summary, stall escalations, and a death summary.
#
# The measured-cost table (P5), the route graph (P6) and the lessons store (P7) will consume the
# SAME log programmatically; this tool is the human view + the P4 validation gate. Stdlib only.
#
# Usage:
#   python tools/telemetry_report.py [events_<stamp>.jsonl]
#   python tools/telemetry_report.py --summary          # skip the per-event timeline
#   (no path) -> the newest events_*.jsonl under PHYRIAGER_TELEMETRY_DIR or G:/Phyriager/telemetry
import json
import os
import sys
import glob
from collections import defaultdict, Counter

DEFAULT_DIR = os.environ.get("PHYRIAGER_TELEMETRY_DIR", "G:/Phyriager/telemetry")


def newest_log():
    cands = glob.glob(os.path.join(DEFAULT_DIR, "events_*.jsonl"))
    return max(cands, key=os.path.getmtime) if cands else None


def fmt_ms(w):
    # epoch ms -> HH:MM:SS.mmm (local); tolerant of a missing/bad value.
    try:
        import datetime
        return datetime.datetime.fromtimestamp(w / 1000.0).strftime("%H:%M:%S.") + f"{int(w) % 1000:03d}"
    except Exception:
        return str(w)


def clip(s, n=60):
    s = str(s).replace("\n", " ")
    return s if len(s) <= n else s[: n - 1] + "…"


def summarize(kind, d):
    if kind == "plan":
        return (f"goal={d.get('goal')} prim={d.get('prim')} item={d.get('item')} "
                f"method={d.get('method')} need={d.get('need')} have={d.get('have')} :: "
                f"{clip(d.get('digest', ''), 70)}")
    if kind == "prim_s":
        return f"{d.get('prim')} start target={d.get('target')}"
    if kind == "prim_e":
        return f"{d.get('prim')} end ok={d.get('ok')} ({d.get('why')})"
    if kind == "stuck":
        return f"L{d.get('level')} {d.get('reason')} urg={d.get('urg')}"
    if kind == "llm":
        return (f"{d.get('tier')} {d.get('ms')}ms in='{clip(d.get('in', ''), 40)}' "
                f"out='{clip(d.get('out', ''), 40)}'")
    if kind == "death":
        return f"cause={d.get('cause')}"
    if kind == "adv":
        return f"id={d.get('id')}"
    if kind == "pos":
        return f"({d.get('x')},{d.get('y')},{d.get('z')}) dim={d.get('dim')}"
    return json.dumps(d)


def main():
    args = [a for a in sys.argv[1:]]
    summary_only = "--summary" in args
    args = [a for a in args if a != "--summary"]
    path = args[0] if args else newest_log()

    if not path or not os.path.isfile(path):
        print(f"[telemetry_report] no log file (looked for: {path or DEFAULT_DIR})", file=sys.stderr)
        return 2

    events, bad_lines, total_lines = [], 0, 0
    with open(path, "r", encoding="utf-8", errors="replace") as f:
        for line in f:
            line = line.strip()
            if not line:
                continue
            total_lines += 1
            try:
                events.append(json.loads(line))
            except json.JSONDecodeError:
                bad_lines += 1  # a torn/partial tail line (expected after a hard kill)

    print(f"== telemetry report ==  {path}")
    print(f"lines parsed: {len(events)}/{total_lines}"
          + (f"  ({bad_lines} malformed/partial — tolerated tail loss)" if bad_lines else ""))
    if not events:
        return 0

    kinds = Counter(e.get("k") for e in events)
    t0, t1 = events[0].get("t"), events[-1].get("t")
    print(f"tick span: {t0} .. {t1}   kinds: " + ", ".join(f"{k}={v}" for k, v in sorted(kinds.items())))
    print()

    if not summary_only:
        print("-- timeline --")
        print(f"{'tick':>10}  {'wall':>12}  {'kind':<7}  summary")
        for e in events:
            print(f"{str(e.get('t')):>10}  {fmt_ms(e.get('w', 0)):>12}  "
                  f"{str(e.get('k')):<7}  {summarize(e.get('k'), e.get('d', {}))}")
        print()

    # ── Per-primitive attempt/success counts ──────────────────────────────────
    starts = Counter()
    ends_ok = defaultdict(int)
    ends_fail = defaultdict(int)
    for e in events:
        d = e.get("d", {})
        if e.get("k") == "prim_s":
            starts[d.get("prim")] += 1
        elif e.get("k") == "prim_e":
            (ends_ok if d.get("ok") else ends_fail)[d.get("prim")] += 1

    print("-- per-primitive attempt/success --")
    prims = sorted(set(list(starts) + list(ends_ok) + list(ends_fail)), key=lambda x: str(x))
    if prims:
        print(f"  {'primitive':<12} {'started':>8} {'ok':>6} {'fail':>6} {'success%':>9}")
        for p in prims:
            s, ok, fl = starts.get(p, 0), ends_ok.get(p, 0), ends_fail.get(p, 0)
            done = ok + fl
            rate = f"{(100.0 * ok / done):.0f}%" if done else "-"
            print(f"  {str(p):<12} {s:>8} {ok:>6} {fl:>6} {rate:>9}")
    else:
        print("  (no primitive transitions logged)")
    print()

    # ── LLM round-trip summary ────────────────────────────────────────────────
    llm = [e.get("d", {}) for e in events if e.get("k") == "llm"]
    if llm:
        by_tier = defaultdict(list)
        for d in llm:
            try:
                by_tier[d.get("tier")].append(int(d.get("ms", 0)))
            except (TypeError, ValueError):
                pass
        print("-- llm round-trips --")
        for tier, msl in sorted(by_tier.items(), key=lambda kv: str(kv[0])):
            if msl:
                print(f"  tier {tier}: {len(msl)} calls  ms min/avg/max = "
                      f"{min(msl)}/{sum(msl)//len(msl)}/{max(msl)}")
        print()

    # ── Stall escalations + advancements ──────────────────────────────────────
    stucks = [e.get("d", {}) for e in events if e.get("k") == "stuck"]
    if stucks:
        maxlvl = max((s.get("level", 0) for s in stucks), default=0)
        reasons = Counter(s.get("reason") for s in stucks if s.get("level"))
        print(f"-- stalls -- {len(stucks)} transitions, max level {maxlvl}, "
              f"reasons: {dict(reasons)}")
    advs = [e.get("d", {}).get("id") for e in events if e.get("k") == "adv"]
    if advs:
        print(f"-- advancements -- {len(advs)} fired: {advs}")

    # ── Death summary ─────────────────────────────────────────────────────────
    deaths = Counter(e.get("d", {}).get("cause") for e in events if e.get("k") == "death")
    print(f"-- deaths -- {sum(deaths.values())} total" + (f": {dict(deaths)}" if deaths else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
