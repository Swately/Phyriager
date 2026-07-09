#!/usr/bin/env python3
# tools/strategic_digest.py — STRATEGIC TELEMETRY (T3, supervisor-side derived indicators).
#
# The supervisor_daemon (P8) produces DIGEST.json = the raw rolling state. This tool sits ONE
# layer above it: it reads the newest telemetry/events_*.jsonl AND supervisor/DIGEST.json and
# emits supervisor/STRATEGIC.json (atomic rewrite) with WINDOWED, decision-grade indicators
# (last 5 / 15 / 60 min of wall time) that answer the operator's global questions — chiefly
# "is the agent making progress or just circling?".
#
# It is READ-ONLY over telemetry/ and brain/; its ONLY write is supervisor/STRATEGIC.json
# (plus, in --watch mode, it re-reads its own prior output to carry biome-dwell forward). It
# launches nothing and edits no game/brain/mod code — the T3 ceiling in docs/VISION.md.
#
# Telemetry envelope consumed (schema PINNED in brain/include/voyager/EventLog.hpp and the
# daemon header — verified first-hand against a real sample log before writing this file):
#     {"t":<game_tick>,"w":<wall_ms>,"k":"<kind>","d":{...}}
#   used here: "pos" d={x,y,z,dim}  "adv" d={id}  "prim_e" d={prim,ok,why}  "stuck" d={level,reason,urg}
# Telemetry carries NO biome (verified: pos d has only x,y,z,dim). The current biome is read
# live from the perception bridge SSE (http://localhost:8877/events, event: perception ->
# data.biome). Biome DWELL (minutes-in-biome) is not in any log, so it is tracked by carrying
# `biome.since_wall_ms` forward across STRATEGIC.json writes; the first observation of a biome
# is flagged (`first_observation`) so a fresh 0-minute dwell is never misread as measured.
#
# Derived indicators (per window, unless noted):
#   circling_ratio     net horizontal displacement / gross horizontal path length over the
#                      window's pos events. ~0 = circling/stationary; ->1 = straight-line travel.
#                      Horizontal (x,z) only, so vertical bob (jumps) does not deflate it.
#   exploration_rate   count of NEW unique 16x16 chunks (floor(x/16),floor(z/16)) entered during
#                      the window that were never visited earlier in the run.
#   progress_staleness minutes since the last `adv` AND since the last `prim_e ok:1` (global, not
#                      windowed) + a single scalar `progress_staleness_min` = minutes since the
#                      more-recent of the two (or since run start if neither ever happened).
#   biome_dwell        current biome (bridge SSE) + minutes dwelt (carried-forward tracking).
#   stall_signature    dominant StallReason + its distribution over `stuck` events (level>=1).
#   verdict            one-paragraph, rules-composed human sentence for the supervisor.
#
# USAGE:
#   python tools/strategic_digest.py            # single pass (default) -> write STRATEGIC.json
#   python tools/strategic_digest.py --once     # explicit single pass
#   python tools/strategic_digest.py --watch 30 # regenerate every 30 s (Ctrl-C to stop)
#   python tools/strategic_digest.py --print    # also print the emitted JSON to stdout
# Stdlib only.
import argparse
import glob
import json
import math
import os
import sys
import tempfile
import time
import urllib.request
from collections import Counter
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_TELEMETRY_DIR = Path(os.environ.get("PHYRIAGER_TELEMETRY_DIR", str(REPO_ROOT / "telemetry")))
DEFAULT_OUT_DIR = Path(os.environ.get("PHYRIAGER_SUPERVISOR_PATH", str(REPO_ROOT / "supervisor")))
BRIDGE_URL = os.environ.get("PHYRIAGER_BRIDGE_EVENTS", "http://localhost:8877/events")

WINDOWS_MIN = (5, 15, 60)
STALL_MIN_LEVEL = 1          # ignore level-0 "None" resets in the stall distribution
CIRCLING_THRESHOLD = 0.15    # verdict / step-2.5 threshold: below this over 15 min = circling
STALENESS_STALL_MIN = 20     # verdict / step-2.5 threshold: minutes with no progress = stall


# ── inputs ──────────────────────────────────────────────────────────────────────────────────
def newest_telemetry(telemetry_dir):
    cands = glob.glob(os.path.join(str(telemetry_dir), "events_*.jsonl"))
    return max(cands, key=os.path.getmtime) if cands else None


def parse_jsonl_tolerant(path):
    """Read an append-only JSONL fully; skip any torn/corrupt line (never crash). -> list[dict]."""
    events = []
    try:
        with open(path, "rb") as f:
            raw = f.read()
    except OSError:
        return events
    for raw_line in raw.split(b"\n"):
        line = raw_line.strip()
        if not line:
            continue
        try:
            events.append(json.loads(line.decode("utf-8", errors="replace")))
        except json.JSONDecodeError:
            pass
    return events


def load_digest(out_dir):
    p = Path(out_dir) / "DIGEST.json"
    try:
        with open(p, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, json.JSONDecodeError):
        return {}


def load_prev_strategic(out_dir):
    p = Path(out_dir) / "STRATEGIC.json"
    try:
        with open(p, "r", encoding="utf-8") as f:
            return json.load(f)
    except (OSError, json.JSONDecodeError):
        return {}


def read_bridge_biome(url, timeout=5.0):
    """Read ONE perception frame from the SSE bridge and return (biome, note). biome=None on any
    failure (bridge down / no perception frame in the timeout window)."""
    try:
        req = urllib.request.Request(url, headers={"Accept": "text/event-stream"})
        ev = None
        with urllib.request.urlopen(req, timeout=timeout) as r:
            deadline = time.time() + timeout
            for raw in r:
                if time.time() > deadline:
                    break
                line = raw.decode("utf-8", errors="replace").rstrip("\r\n")
                if line.startswith("event:"):
                    ev = line.split(":", 1)[1].strip()
                elif line.startswith("data:") and ev == "perception":
                    try:
                        d = json.loads(line[5:].strip())
                    except json.JSONDecodeError:
                        continue
                    b = d.get("biome")
                    if b is not None:
                        return b, "bridge_sse"
        return None, "bridge_no_perception_frame"
    except Exception as e:  # noqa: BLE001 — bridge may be down; degrade honestly, never crash
        return None, f"bridge_unavailable:{type(e).__name__}"


# ── geometry helpers ────────────────────────────────────────────────────────────────────────
def _hdist(a, b):
    return math.hypot(a[0] - b[0], a[1] - b[1])


def _chunk(x, z):
    return (math.floor(x / 16.0), math.floor(z / 16.0))


# ── derived indicators ──────────────────────────────────────────────────────────────────────
def pos_track(events):
    """Ordered list of (w_ms, x, z) for well-formed pos events that carry a wall stamp."""
    out = []
    for e in events:
        if e.get("k") != "pos":
            continue
        w = e.get("w")
        d = e.get("d") or {}
        x, z = d.get("x"), d.get("z")
        if isinstance(w, (int, float)) and isinstance(x, (int, float)) and isinstance(z, (int, float)):
            out.append((w, x, z))
    out.sort(key=lambda r: r[0])
    return out


def window_metrics(track, now_ms, win_min):
    start = now_ms - win_min * 60_000
    in_win = [(w, x, z) for (w, x, z) in track if w >= start]
    before = [(w, x, z) for (w, x, z) in track if w < start]

    # circling_ratio (horizontal net / gross)
    circ = net = gross = None
    if len(in_win) >= 2:
        pts = [(x, z) for (_, x, z) in in_win]
        net = _hdist(pts[0], pts[-1])
        gross = sum(_hdist(pts[i], pts[i + 1]) for i in range(len(pts) - 1))
        circ = round(net / gross, 4) if gross > 1e-9 else None

    # exploration_rate: NEW chunks entered in-window vs everything seen before the window
    chunks_before = {_chunk(x, z) for (_, x, z) in before}
    chunks_in = {_chunk(x, z) for (_, x, z) in in_win}
    new_chunks = chunks_in - chunks_before

    return {
        "pos_samples": len(in_win),
        "circling_ratio": circ,
        "net_m": round(net, 2) if net is not None else None,
        "gross_m": round(gross, 2) if gross is not None else None,
        "exploration_rate_chunks": len(new_chunks),
        "unique_chunks_in_window": len(chunks_in),
    }


def stall_distribution(events, now_ms, win_min):
    start = now_ms - win_min * 60_000
    reasons = Counter()
    for e in events:
        if e.get("k") != "stuck":
            continue
        w = e.get("w")
        if not isinstance(w, (int, float)) or w < start:
            continue
        d = e.get("d") or {}
        lvl = d.get("level", 0)
        if isinstance(lvl, (int, float)) and lvl >= STALL_MIN_LEVEL:
            reasons[str(d.get("reason"))] += 1
    dom = reasons.most_common(1)[0][0] if reasons else None
    return dom, dict(reasons)


def progress_staleness(events, now_ms, run_start_ms):
    last_adv = None
    adv_count = 0
    last_prim_ok = None
    prim_ok_count = 0
    for e in events:
        w = e.get("w")
        k = e.get("k")
        d = e.get("d") or {}
        if k == "adv":
            adv_count += 1
            if isinstance(w, (int, float)):
                last_adv = w if last_adv is None else max(last_adv, w)
        elif k == "prim_e" and d.get("ok"):
            prim_ok_count += 1
            if isinstance(w, (int, float)):
                last_prim_ok = w if last_prim_ok is None else max(last_prim_ok, w)

    def mins_since(w):
        return round((now_ms - w) / 60_000.0, 1) if w is not None else None

    # single scalar for the step-2.5 rule: minutes since the more-recent progress signal;
    # if neither ever happened, minutes since the run started (honest "no progress the whole run").
    recent_progress = max([v for v in (last_adv, last_prim_ok) if v is not None], default=None)
    scalar = mins_since(recent_progress) if recent_progress is not None else \
        (round((now_ms - run_start_ms) / 60_000.0, 1) if run_start_ms is not None else None)

    return {
        "min_since_adv": mins_since(last_adv),
        "adv_count": adv_count,
        "min_since_prim_ok": mins_since(last_prim_ok),
        "prim_ok_count": prim_ok_count,
        "progress_staleness_min": scalar,
        "no_progress_whole_run": (recent_progress is None),
    }


def track_biome_dwell(prev_strategic, biome, now_ms):
    prev_biome_obj = (prev_strategic or {}).get("biome") or {}
    prev_name = prev_biome_obj.get("name")
    prev_since = prev_biome_obj.get("since_wall_ms")
    if biome is not None and biome == prev_name and isinstance(prev_since, (int, float)):
        since = prev_since
        first = False
    else:
        since = now_ms
        first = True
    dwell_min = round((now_ms - since) / 60_000.0, 1) if isinstance(since, (int, float)) else None
    return since, dwell_min, first


def compose_verdict(biome, dwell_min, first_obs, win15, stale, dom_stall):
    circ = win15.get("circling_ratio")
    explo = win15.get("exploration_rate_chunks")
    where = biome if biome else "an unknown biome"

    # movement clause
    if circ is None:
        move = f"stationary or no movement data in {where}"
    elif circ < CIRCLING_THRESHOLD:
        move = f"circling in {where} (net/gross={circ:.2f} over 15 min)"
    elif circ < 0.40:
        move = f"meandering in {where} (net/gross={circ:.2f} over 15 min)"
    else:
        move = f"traveling directionally in {where} (net/gross={circ:.2f} over 15 min)"

    # exploration clause
    explo_c = ("no new ground explored" if explo == 0
               else f"{explo} new chunk{'s' if explo != 1 else ''} in 15 min")

    # progress clause
    if stale.get("no_progress_whole_run"):
        prog = (f"NO advancement or successful primitive the whole run "
                f"({stale.get('progress_staleness_min')} min)")
    else:
        parts = []
        if stale.get("min_since_adv") is not None:
            parts.append(f"last advancement {stale['min_since_adv']:.0f} min ago")
        if stale.get("min_since_prim_ok") is not None:
            parts.append(f"last primitive success {stale['min_since_prim_ok']:.0f} min ago")
        prog = "; ".join(parts) if parts else "no advancement this run"

    stall_c = f"dominant stall {dom_stall}" if dom_stall else "no repeated stalls"
    dwell_c = (f"in {where} ~{dwell_min:.0f} min" +
               (" (first observation)" if first_obs else "")) if dwell_min is not None else ""

    circling = circ is not None and circ < CIRCLING_THRESHOLD
    stale_min = stale.get("progress_staleness_min")
    stalled = stale_min is not None and stale_min > STALENESS_STALL_MIN

    if circling and stalled:
        rec = ("-> STALL: needs directed long-range travel to a resource-bearing biome "
               "(forest/taiga for wood); local wandering will not break this")
    elif circling:
        rec = "-> circling but progress clock still young; watch"
    elif stalled:
        rec = "-> progress stalled though moving; goal/route may be unreachable from here"
    else:
        rec = "-> progressing"

    return f"{move}; {explo_c}; {prog}; {stall_c}. {dwell_c} {rec}".strip()


# ── assembly + output ───────────────────────────────────────────────────────────────────────
def build_strategic(events, digest, prev_strategic, biome, biome_note, now_ms):
    track = pos_track(events)
    run_start_ms = None
    for e in events:
        w = e.get("w")
        if isinstance(w, (int, float)):
            run_start_ms = w
            break

    windows = {}
    for wm in WINDOWS_MIN:
        m = window_metrics(track, now_ms, wm)
        dom, dist = stall_distribution(events, now_ms, wm)
        m["dominant_stall"] = dom
        m["stall_distribution"] = dist
        windows[str(wm)] = m

    stale = progress_staleness(events, now_ms, run_start_ms)
    since, dwell_min, first_obs = track_biome_dwell(prev_strategic, biome, now_ms)

    dom15, dist15 = stall_distribution(events, now_ms, 15)
    verdict = compose_verdict(biome, dwell_min, first_obs, windows["15"], stale, dom15)

    return {
        "generated_wall_ms": now_ms,
        "generated_iso": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(now_ms / 1000.0)),
        "run": digest.get("run"),
        "last_tick": digest.get("last_tick"),
        "pos": digest.get("pos"),
        "total_pos_samples": len(track),
        "biome": {
            "name": biome,
            "source": biome_note,
            "dwell_min": dwell_min,
            "since_wall_ms": since,
            "first_observation": first_obs,
        },
        "windows": windows,
        "progress_staleness": stale,
        "stall_signature": {"window_min": 15, "dominant": dom15, "distribution": dist15},
        "thresholds": {"circling_ratio": CIRCLING_THRESHOLD, "staleness_stall_min": STALENESS_STALL_MIN},
        "verdict": verdict,
    }


def write_strategic_atomic(out_dir, obj):
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / "STRATEGIC.json"
    fd, tmp = tempfile.mkstemp(dir=str(out_dir), prefix=".STRATEGIC.", suffix=".tmp")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(obj, f, indent=2)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp, str(target))
    except Exception:
        try:
            os.remove(tmp)
        except OSError:
            pass
        raise


def one_pass(telemetry_dir, out_dir, bridge_url, prev_strategic, do_print):
    log = newest_telemetry(telemetry_dir)
    if not log:
        print(f"[strategic_digest] no telemetry file under {telemetry_dir}", file=sys.stderr)
        return None
    events = parse_jsonl_tolerant(log)
    digest = load_digest(out_dir)
    biome, biome_note = read_bridge_biome(bridge_url)

    # "now" = the freshest wall stamp we can trust: last event, the daemon's digest, or clock.
    now_candidates = [time.time() * 1000.0]
    if events:
        ws = [e.get("w") for e in events if isinstance(e.get("w"), (int, float))]
        if ws:
            now_candidates.append(max(ws))
    if isinstance(digest.get("updated_wall_ms"), (int, float)):
        now_candidates.append(digest["updated_wall_ms"])
    now_ms = int(max(now_candidates))

    obj = build_strategic(events, digest, prev_strategic, biome, biome_note, now_ms)
    write_strategic_atomic(out_dir, obj)
    if do_print:
        print(json.dumps(obj, indent=2))
    return obj


def main(argv=None):
    ap = argparse.ArgumentParser(description="Phyriager strategic (windowed derived) telemetry.")
    ap.add_argument("--telemetry-dir", default=str(DEFAULT_TELEMETRY_DIR))
    ap.add_argument("--out-dir", default=str(DEFAULT_OUT_DIR))
    ap.add_argument("--bridge-url", default=BRIDGE_URL)
    ap.add_argument("--once", action="store_true", help="single pass then exit (the default)")
    ap.add_argument("--watch", type=float, metavar="SEC", default=None,
                    help="regenerate every SEC seconds until interrupted")
    ap.add_argument("--print", dest="do_print", action="store_true",
                    help="also print the emitted STRATEGIC.json to stdout")
    args = ap.parse_args(argv)

    prev = load_prev_strategic(args.out_dir)

    if args.watch:
        try:
            while True:
                obj = one_pass(args.telemetry_dir, args.out_dir, args.bridge_url, prev, args.do_print)
                if obj is not None:
                    prev = obj  # carry biome-dwell forward in-memory (more accurate than re-read)
                time.sleep(max(args.watch, 1.0))
        except KeyboardInterrupt:
            print("[strategic_digest] stopped", file=sys.stderr)
        return 0

    obj = one_pass(args.telemetry_dir, args.out_dir, args.bridge_url, prev, args.do_print)
    return 0 if obj is not None else 2


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
