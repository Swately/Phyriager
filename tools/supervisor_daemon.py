#!/usr/bin/env python3
# tools/supervisor_daemon.py — P8 of ADVANCEMENT_GRAPH_MASTER_PLAN.md §1.7 / S9 (Phyriager,
# standalone fork; NOT phyriad). "The operator leaves the dispatch seat": a resident, READ-ONLY
# watcher over the brain's append-only telemetry (`brain/include/voyager/EventLog.hpp`, schema
# PINNED there — verified first-hand against that header AND a real sample log before writing a
# line of this file). It NEVER writes into brain/ or telemetry/ — its only outputs live under
# supervisor/: a rolling DIGEST.json (rewritten atomically) and an append-only INBOX.jsonl of
# typed escalations. This is the T3 CONSUMPTION CONTRACT's producer side (VISION.md T3 tier):
# a Claude session reads DIGEST + INBOX + the referenced timeline slices and acts with full
# hands. The daemon itself never launches anything — that ceiling is deliberate (see VISION.md).
#
# Envelope (one JSON object per line, PINNED — do not deviate; if the schema looks wrong, STOP
# and report instead of guessing):
#     {"t":<uint64 game_tick>,"w":<uint64 wall_ms>,"k":"<kind>","d":{...}}
#   "plan"   d={goal,prim,item,method,need,have,digest}
#   "prim_s" d={prim,target}
#   "prim_e" d={prim,ok,why}
#   "stuck"  d={level,reason,urg}
#   "llm"    d={tier,in,out,ms}
#   "death"  d={cause}
#   "adv"    d={id}
#   "pos"    d={x,y,z,dim}
# Tolerated: a torn last line (incomplete JSON — ignored, retried next poll in tail mode),
# unknown kinds (counted via counters.per_kind, never crash).
#
# INBOX triggers (pinned, exactly these four, nothing else — no auto-launch of paid sessions):
#   death_streak    >=2 deaths within 6000 game ticks (5 min); deduplicated — does not re-fire
#                   until a death occurs OUTSIDE the window (i.e. the streak breaks).
#   stall_unresolved a `stuck` with level>=2 whose (level,reason) persists >2400 ticks (2 min)
#                   without a `prim_e ok:1` landing after the streak started; fires once per
#                   streak (re-arms when the streak breaks or resolves).
#   milestone       every `adv` event, one entry each.
#   run_started     a NEW telemetry file appears while the daemon is already tailing one (a
#                   genuine file switch). Cold-starting the daemon against an already-existing
#                   file does NOT fire this — that would spam a duplicate entry on every daemon
#                   restart against an unchanged run; INBOX.jsonl is append-only forever, so
#                   only a real "a new run began" event is honest to burn a line on.
#
# USAGE:
#   python supervisor_daemon.py [--telemetry-dir DIR] [--out-dir DIR] [--poll-ms N] [--once]
#   python supervisor_daemon.py --report <events_*.jsonl>     # one-shot: print digest, exit
import argparse
import json
import os
import sys
import tempfile
import time
from collections import Counter, defaultdict, deque
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]           # tools/.. -> repo root
DEFAULT_TELEMETRY_DIR = Path(
    os.environ.get("PHYRIAGER_TELEMETRY_DIR", str(REPO_ROOT / "telemetry"))
)
DEFAULT_OUT_DIR = REPO_ROOT / "supervisor"

RECENT_EVENTS_MAX = 30
LLM_LAST_MAX = 5
LLM_TRUNC_CHARS = 120

DEATH_STREAK_WINDOW_TICKS = 6000     # 5 min at 20 ticks/s
DEATH_STREAK_MIN_COUNT = 2
STALL_LEVEL_THRESHOLD = 2
STALL_UNRESOLVED_TICKS = 2400        # 2 min at 20 ticks/s

DIGEST_WRITE_INTERVAL_S = 2.0


def clip(s, n):
    s = "" if s is None else str(s)
    return s if len(s) <= n else s[: n - 1] + "…"


# ---------------------------------------------------------------------------------------------
# SupervisorState — the pure event processor. Feed it envelope dicts in tick order; it maintains
# the digest incrementally and queues INBOX escalation dicts (drained by the caller) as triggers
# fire. Kept free of any file I/O so the trigger/digest logic is directly unit-testable.
# ---------------------------------------------------------------------------------------------
class SupervisorState:
    def __init__(self, run_name=None):
        self.run = run_name
        self.updated_wall_ms = 0
        self.last_tick = 0
        self.pos = None
        self.recent_events = deque(maxlen=RECENT_EVENTS_MAX)
        self.llm_count = 0
        self.llm_last = deque(maxlen=LLM_LAST_MAX)
        self.death_count = 0
        self.death_causes = Counter()
        self.advancements = []
        self._adv_seen = set()
        self.stuck_level = 0
        self.stuck_reason = None
        self.stuck_since_tick = None
        self.counters_per_kind = Counter()
        self.counters_per_prim = defaultdict(lambda: {"ok": 0, "fail": 0})

        # trigger bookkeeping (not surfaced in the digest itself)
        self._death_prev_tick = None
        self._death_streak_len = 0
        self._death_streak_fired = False
        self._death_streak_ticks = deque(maxlen=8)
        self._last_prim_e_ok_tick = None
        self._stall_escalated_since = None

        self.pending_escalations = []

    # -- escalation plumbing -------------------------------------------------------------------
    def _emit(self, trigger, detail, evidence):
        self.pending_escalations.append({
            "wall_ms": self.updated_wall_ms,
            "trigger": trigger,
            "detail": detail,
            "evidence": evidence,
        })

    def drain_escalations(self):
        out = self.pending_escalations
        self.pending_escalations = []
        return out

    def on_new_run(self, run_name, wall_ms=None):
        """Called by the tailer when a genuinely NEW telemetry file appears mid-operation."""
        if wall_ms is not None:
            self.updated_wall_ms = wall_ms
        self.run = run_name
        self._emit("run_started", f"new telemetry file: {run_name}", [])

    # -- event ingestion -------------------------------------------------------------------------
    def process_event(self, evt):
        if not isinstance(evt, dict):
            return
        t = evt.get("t")
        w = evt.get("w")
        k = evt.get("k")
        d = evt.get("d")
        if not isinstance(d, dict):
            d = {}

        if isinstance(t, (int, float)):
            self.last_tick = t
        if isinstance(w, (int, float)):
            self.updated_wall_ms = w

        self.counters_per_kind[str(k)] += 1
        self.recent_events.append(self._compact(t, k, d))

        if k == "pos":
            self.pos = {"x": d.get("x"), "y": d.get("y"), "z": d.get("z"), "dim": d.get("dim")}
        elif k == "prim_e":
            prim = d.get("prim")
            entry = self.counters_per_prim[prim]
            if d.get("ok"):
                entry["ok"] += 1
                if isinstance(t, (int, float)):
                    self._last_prim_e_ok_tick = t
            else:
                entry["fail"] += 1
        elif k == "stuck":
            level = d.get("level", 0)
            reason = d.get("reason")
            if (level, reason) != (self.stuck_level, self.stuck_reason):
                self.stuck_since_tick = t
                self._stall_escalated_since = None
            self.stuck_level = level
            self.stuck_reason = reason
        elif k == "llm":
            self.llm_count += 1
            self.llm_last.append({
                "tier": d.get("tier"),
                "ms": d.get("ms"),
                "out": clip(d.get("out"), LLM_TRUNC_CHARS),
            })
        elif k == "death":
            self.death_count += 1
            cause = d.get("cause")
            self.death_causes[cause] += 1
            self._on_death(t, cause)
        elif k == "adv":
            aid = d.get("id")
            if aid not in self._adv_seen:
                self._adv_seen.add(aid)
                self.advancements.append(aid)
            self._emit("milestone", f"advancement {aid}", [{"t": t, "k": "adv"}])
        # "plan"/"prim_s" and any unknown kind: counted above via counters_per_kind + kept in
        # recent_events; no further processing needed. Unknown kinds never raise.

        self._check_stall()

    def _compact(self, t, k, d):
        if k == "llm":
            d = {
                "tier": d.get("tier"),
                "ms": d.get("ms"),
                "in": clip(d.get("in"), LLM_TRUNC_CHARS),
                "out": clip(d.get("out"), LLM_TRUNC_CHARS),
            }
        return {"t": t, "k": k, "d": d}

    def _on_death(self, t, cause):
        if not isinstance(t, (int, float)):
            t = self.last_tick
        if (self._death_prev_tick is not None
                and (t - self._death_prev_tick) <= DEATH_STREAK_WINDOW_TICKS):
            self._death_streak_len += 1
        else:
            self._death_streak_len = 1
            self._death_streak_fired = False
            self._death_streak_ticks.clear()
        self._death_prev_tick = t
        self._death_streak_ticks.append(t)
        if self._death_streak_len >= DEATH_STREAK_MIN_COUNT and not self._death_streak_fired:
            evidence = [{"t": tt, "k": "death"} for tt in list(self._death_streak_ticks)]
            self._emit(
                "death_streak",
                f"{self._death_streak_len} deaths within {DEATH_STREAK_WINDOW_TICKS} ticks "
                f"(last cause={cause})",
                evidence,
            )
            self._death_streak_fired = True

    def _check_stall(self):
        if self.stuck_level is None or self.stuck_level < STALL_LEVEL_THRESHOLD:
            return
        if self.stuck_since_tick is None:
            return
        if (self._last_prim_e_ok_tick is not None
                and self._last_prim_e_ok_tick > self.stuck_since_tick):
            return  # a primitive has succeeded since the streak started -> resolved
        if self._stall_escalated_since == self.stuck_since_tick:
            return  # already fired for this streak
        if not isinstance(self.last_tick, (int, float)):
            return
        elapsed = self.last_tick - self.stuck_since_tick
        if elapsed > STALL_UNRESOLVED_TICKS:
            self._emit(
                "stall_unresolved",
                f"level {self.stuck_level} '{self.stuck_reason}' unresolved for {elapsed} ticks",
                [{"t": self.stuck_since_tick, "k": "stuck"}],
            )
            self._stall_escalated_since = self.stuck_since_tick

    # -- digest ------------------------------------------------------------------------------
    def digest(self):
        return {
            "run": self.run,
            "updated_wall_ms": self.updated_wall_ms,
            "last_tick": self.last_tick,
            "pos": self.pos,
            "recent_events": list(self.recent_events),
            "llm_calls": {"count": self.llm_count, "last": list(self.llm_last)},
            "deaths": {"count": self.death_count, "causes": dict(self.death_causes)},
            "advancements": list(self.advancements),
            "stuck": {
                "current_level": self.stuck_level,
                "current_reason": self.stuck_reason,
                "since_tick": self.stuck_since_tick,
            },
            "counters": {
                "per_kind": dict(self.counters_per_kind),
                "per_prim": {k: dict(v) for k, v in self.counters_per_prim.items()},
            },
        }


# ---------------------------------------------------------------------------------------------
# One-shot tolerant full-file parse — used by --report and by tests. Any line (including the
# last) that fails json.loads is skipped and counted; this is strictly "ignore a torn line",
# never a crash.
# ---------------------------------------------------------------------------------------------
def parse_jsonl_tolerant(path):
    events, malformed = [], 0
    with open(path, "rb") as f:
        raw = f.read()
    for raw_line in raw.split(b"\n"):
        line = raw_line.strip()
        if not line:
            continue
        try:
            events.append(json.loads(line.decode("utf-8", errors="replace")))
        except json.JSONDecodeError:
            malformed += 1
    return events, malformed


def build_state_from_file(path, run_name=None):
    path = Path(path)
    events, _malformed = parse_jsonl_tolerant(path)
    state = SupervisorState(run_name=run_name or path.stem)
    for evt in events:
        state.process_event(evt)
    return state


# ---------------------------------------------------------------------------------------------
# TelemetryTailer — live/incremental reader for the daemon poll loop. Tracks a byte offset into
# the currently-tracked file so a torn last line is left UNCONSUMED (retried next poll) instead
# of being permanently dropped, and detects a newer events_*.jsonl file appearing (a run switch).
# ---------------------------------------------------------------------------------------------
class TelemetryTailer:
    def __init__(self, telemetry_dir, on_new_run=None):
        self.telemetry_dir = Path(telemetry_dir)
        self.on_new_run = on_new_run
        self.current_path = None
        self.offset = 0

    def _newest_file(self):
        try:
            files = sorted(self.telemetry_dir.glob("events_*.jsonl"), key=lambda p: p.stat().st_mtime)
        except OSError:
            return None
        return files[-1] if files else None

    def poll(self):
        """Returns the list of newly-available, successfully-parsed event dicts."""
        newest = self._newest_file()
        if newest is None:
            return []
        if self.current_path is None:
            self.current_path = newest
            self.offset = 0
        elif newest != self.current_path:
            self.current_path = newest
            self.offset = 0
            if self.on_new_run:
                self.on_new_run(newest.stem)

        try:
            with open(self.current_path, "rb") as f:
                f.seek(self.offset)
                chunk = f.read()
        except OSError:
            return []
        if not chunk:
            return []

        last_nl = chunk.rfind(b"\n")
        if last_nl == -1:
            return []  # no complete line yet (torn tail) -> leave offset, retry next poll
        complete = chunk[: last_nl + 1]
        self.offset += len(complete)

        events = []
        for raw_line in complete.split(b"\n"):
            line = raw_line.strip()
            if not line:
                continue
            try:
                events.append(json.loads(line.decode("utf-8", errors="replace")))
            except json.JSONDecodeError:
                pass  # a complete-but-corrupt line; skip and move on, never crash
        return events


# ---------------------------------------------------------------------------------------------
# Atomic output writers — the daemon's only filesystem footprint, entirely under out_dir.
# ---------------------------------------------------------------------------------------------
def write_digest_atomic(out_dir, digest):
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    target = out_dir / "DIGEST.json"
    fd, tmp_path = tempfile.mkstemp(dir=str(out_dir), prefix=".DIGEST.", suffix=".tmp")
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(digest, f, indent=2)
            f.flush()
            os.fsync(f.fileno())
        os.replace(tmp_path, str(target))
    except Exception:
        try:
            os.remove(tmp_path)
        except OSError:
            pass
        raise


def append_inbox(out_dir, entries):
    if not entries:
        return
    out_dir = Path(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)
    path = out_dir / "INBOX.jsonl"
    with open(path, "a", encoding="utf-8") as f:
        for e in entries:
            f.write(json.dumps(e) + "\n")


# ---------------------------------------------------------------------------------------------
# Daemon loop
# ---------------------------------------------------------------------------------------------
def run_daemon(telemetry_dir, out_dir, poll_ms, once=False):
    state = SupervisorState()
    tailer = TelemetryTailer(telemetry_dir, on_new_run=state.on_new_run)
    last_write = 0.0
    dirty = False

    while True:
        events = tailer.poll()
        if tailer.current_path is not None and state.run is None:
            state.run = tailer.current_path.stem
        if events:
            dirty = True
            for evt in events:
                state.process_event(evt)

        escalations = state.drain_escalations()
        if escalations:
            append_inbox(out_dir, escalations)

        now = time.time()
        if once or (dirty and (now - last_write) >= DIGEST_WRITE_INTERVAL_S):
            write_digest_atomic(out_dir, state.digest())
            last_write = now
            dirty = False

        if once:
            break
        time.sleep(max(poll_ms, 1) / 1000.0)

    return state


# ---------------------------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------------------------
def build_arg_parser():
    p = argparse.ArgumentParser(
        description="Phyriager supervisor daemon (P8) - read-only telemetry watcher -> "
                     "supervisor/DIGEST.json + supervisor/INBOX.jsonl."
    )
    p.add_argument("--telemetry-dir", default=str(DEFAULT_TELEMETRY_DIR),
                    help=f"default: {DEFAULT_TELEMETRY_DIR}")
    p.add_argument("--out-dir", default=str(DEFAULT_OUT_DIR),
                    help=f"default: {DEFAULT_OUT_DIR}")
    p.add_argument("--poll-ms", type=int, default=500)
    p.add_argument("--once", action="store_true", help="single pass then exit (for tests)")
    p.add_argument("--report", metavar="FILE", default=None,
                    help="one-shot: read a given JSONL fully, print the digest, exit")
    return p


def main(argv=None):
    args = build_arg_parser().parse_args(argv)

    if args.report:
        state = build_state_from_file(args.report)
        print(json.dumps(state.digest(), indent=2))
        return 0

    try:
        run_daemon(args.telemetry_dir, args.out_dir, args.poll_ms, once=args.once)
    except KeyboardInterrupt:
        print("[supervisor_daemon] stopped", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
