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
#
# A parallel C++ resolver is landing NEW kinds under a separate claim (brain/include/voyager/
# EventLog.hpp, not yet PINNED there at time of writing): run/inv/act/env/sense/cmd/goal/combat/
# recov/nav/ent/sfx (plus "motion", already emitted, uncounted specially — see EventLog.hpp).
# This daemon is forward- AND backward-compatible with all of them: every kind is counted
# generically (counters.per_kind) regardless of whether it is specially handled below, and the
# digest sections that DO read a new kind's fields (last_env/last_sense/last_goal/inv/
# act_failures/combat) degrade to their zero-value/absent form when that kind has never
# appeared — a log with none of the new kinds (every log recorded before today) produces the
# exact same digest shape as before, just with a few extra always-present-but-empty/null keys.
#
# Tolerated: a torn last line (incomplete JSON — ignored, retried next poll in tail mode),
# unknown kinds (counted via counters.per_kind, never crash).
#
# INBOX triggers (pinned, exactly these four PRE-EXISTING, plus three NEW ones below — see
# their own docstrings at the trigger implementation for exact semantics):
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
#   act_fail_loop   (NEW) >=10 `act` events with ok=0 for the SAME item within 2400 ticks (2 min);
#                   re-arms on an `act ok=1` for that item, or once the failure window ages back
#                   below the threshold.
#   sense_starvation (NEW) `sense.walk` stays below a configurable threshold (default 4) for
#                   >=1200 ticks (60 s) continuously; re-arms once walk rises back to/above it.
#   night_onset     (NEW, informative — never blocks anything) `env.sky` stays <=4 for >=200
#                   ticks (10 s) continuously; re-arms once sky rises back above 4.
#
# Frame-snapshot side effect (best-effort, NOT an INBOX trigger): on death, a NEW advancement, or
# `stuck.level` >=4 sustained >=100 ticks (5 s), the daemon does a rate-limited (<=1 per 10 s) GET
# of the vision_ui bridge's /frame.png and saves it under supervisor/../telemetry/frames/. Silent-
# fail if the bridge is not up — this is a convenience, never a dependency of the daemon loop.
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
import urllib.error
import urllib.request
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
ACT_FAILURES_MAX = 40      # digest window: most recent `act` events with ok=0, any item
COMBAT_MAX = 40            # digest window: most recent `combat` events

DEATH_STREAK_WINDOW_TICKS = 6000     # 5 min at 20 ticks/s
DEATH_STREAK_MIN_COUNT = 2
STALL_LEVEL_THRESHOLD = 2
STALL_UNRESOLVED_TICKS = 2400        # 2 min at 20 ticks/s

# -- new-kind trigger thresholds (NEW) -----------------------------------------------------------
ACT_FAIL_WINDOW_TICKS = 2400         # 2 min at 20 ticks/s — same order as stall_unresolved
ACT_FAIL_MIN_COUNT = 10              # >=10 ok=0 for the SAME item inside the window -> escalate
SENSE_WALK_THRESHOLD_DEFAULT = 4     # configurable via --sense-walk-threshold / SupervisorState(...)
SENSE_STARVE_TICKS = 1200            # 60 s at 20 ticks/s, sustained continuously
NIGHT_ONSET_SKY_THRESHOLD = 4        # env.sky <= this counts as "dark"
NIGHT_ONSET_SUSTAIN_TICKS = 200      # 10 s at 20 ticks/s — informative only, short debounce

# -- frame-snapshot side effect thresholds (NEW) -------------------------------------------------
STUCK_SNAPSHOT_LEVEL = 4             # stuck.level >= this arms the snapshot (independent of the
                                      # stall_unresolved INBOX trigger, which fires at level>=2)
STUCK_SNAPSHOT_SUSTAIN_TICKS = 100   # 5 s sustained before capturing (the global rate limit below
                                      # is the real anti-spam backstop)
FRAME_SNAPSHOT_URL_DEFAULT = "http://localhost:8877/frame.png"
FRAME_SNAPSHOT_RATE_LIMIT_S = 10.0
FRAME_SNAPSHOT_TIMEOUT_S = 2.0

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
    def __init__(self, run_name=None, sense_walk_threshold=SENSE_WALK_THRESHOLD_DEFAULT):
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

        # -- NEW-kind state (all degrade to None/empty when the kind never appears) -------------
        self.last_env = None
        self.last_sense = None
        self.last_goal = None
        self.inv = {}                              # item_id(str) -> count, from inv snap+deltas
        self.act_failures = deque(maxlen=ACT_FAILURES_MAX)
        self.combat_events = deque(maxlen=COMBAT_MAX)
        self.sense_walk_threshold = sense_walk_threshold

        # trigger bookkeeping (not surfaced in the digest itself)
        self._death_prev_tick = None
        self._death_streak_len = 0
        self._death_streak_fired = False
        self._death_streak_ticks = deque(maxlen=8)
        self._last_prim_e_ok_tick = None
        self._stall_escalated_since = None
        self._act_fail_tracker = defaultdict(lambda: {"ticks": deque(), "fired": False})
        self._sense_low_since_tick = None
        self._sense_starve_fired = False
        self._night_low_since_tick = None
        self._night_onset_fired = False
        self._snapshot_stuck_fired_since = None

        self.pending_escalations = []
        self.pending_snapshots = []   # [{"motivo":..., "tick":...}, ...] — drained by the caller;
                                       # the actual HTTP GET + file write happens OUTSIDE this class
                                       # (run_daemon), keeping SupervisorState free of I/O.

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

    # -- frame-snapshot plumbing (queued here, executed by the caller — see class docstring) ----
    def _emit_snapshot(self, motivo, tick):
        self.pending_snapshots.append({"motivo": motivo, "tick": tick})

    def drain_snapshots(self):
        out = self.pending_snapshots
        self.pending_snapshots = []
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
                self._snapshot_stuck_fired_since = None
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
            self._emit_snapshot("death", t)
        elif k == "adv":
            aid = d.get("id")
            is_new = aid not in self._adv_seen
            if is_new:
                self._adv_seen.add(aid)
                self.advancements.append(aid)
                self._emit_snapshot("adv", t)
            self._emit("milestone", f"advancement {aid}", [{"t": t, "k": "adv"}])
        # -- NEW kinds -----------------------------------------------------------------------
        elif k == "env":
            self.last_env = dict(d)
            self._check_night_onset(t, d)
        elif k == "sense":
            self.last_sense = dict(d)
            self._check_sense_starvation(t, d)
        elif k == "goal":
            self.last_goal = dict(d)
        elif k == "inv":
            self._apply_inv(d)
        elif k == "act":
            self._apply_act(t, d)
        elif k == "combat":
            self.combat_events.append(self._compact(t, k, d))
        # "plan"/"prim_s"/"run"/"cmd"/"recov"/"nav"/"ent"/"sfx"/"motion" and any FUTURE unknown
        # kind: counted above via counters_per_kind + kept in recent_events; no further processing
        # needed. Unknown kinds never raise — this elif chain is purely additive.

        self._check_stall()
        self._check_stuck_snapshot()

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

    # -- NEW-kind ingestion + triggers --------------------------------------------------------
    def _apply_inv(self, d):
        """Maintain an accumulated item_id(str) -> count view from either payload shape:
        a full snapshot {snap:1, items:[[item,n],...]} (replaces the view wholesale), or a delta
        {item,d,n} (n, when present, is the authoritative resulting count; otherwise fall back to
        adding the delta `d` to whatever count we already have — 0 if this item was never seen).
        Tolerant of a malformed items pair or a missing item id (a no-op, never raises)."""
        if d.get("snap") == 1:
            items = d.get("items")
            if not isinstance(items, list):
                return
            new_inv = {}
            for pair in items:
                try:
                    item, n = pair[0], pair[1]
                except (TypeError, IndexError):
                    continue
                new_inv[str(item)] = n
            self.inv = new_inv
            return
        item = d.get("item")
        if item is None:
            return
        key = str(item)
        n = d.get("n")
        if n is not None:
            self.inv[key] = n
        else:
            self.inv[key] = self.inv.get(key, 0) + (d.get("d") or 0)

    def _apply_act(self, t, d):
        """Track `act` ok=0 events (both a rolling digest window and a per-item consecutive-
        failure tracker for the act_fail_loop trigger). An `act ok=1` for an item clears that
        item's fail streak — a genuine success breaks the loop, mirroring the stall trigger's
        re-arm-on-resolve pattern."""
        item = d.get("item")
        ok = d.get("ok")
        tick = t if isinstance(t, (int, float)) else self.last_tick
        if not ok:
            self.act_failures.append({
                "t": tick, "item": item, "act": d.get("act"),
                "why": d.get("why"), "tries": d.get("tries"),
            })
            tracker = self._act_fail_tracker[item]
            ticks = tracker["ticks"]
            ticks.append(tick)
            cutoff = tick - ACT_FAIL_WINDOW_TICKS
            while ticks and ticks[0] < cutoff:
                ticks.popleft()
            if len(ticks) >= ACT_FAIL_MIN_COUNT:
                if not tracker["fired"]:
                    self._emit(
                        "act_fail_loop",
                        f"{len(ticks)} ok=0 for item={item} within {ACT_FAIL_WINDOW_TICKS} ticks "
                        f"(latest why={d.get('why')})",
                        [{"t": tt, "k": "act"} for tt in list(ticks)],
                    )
                    tracker["fired"] = True
            else:
                tracker["fired"] = False
        else:
            tracker = self._act_fail_tracker.get(item)
            if tracker is not None:
                tracker["ticks"].clear()
                tracker["fired"] = False

    def _check_sense_starvation(self, t, d):
        """`sense.walk` sustained below self.sense_walk_threshold for >=SENSE_STARVE_TICKS fires
        once per streak; re-arms as soon as a `sense` reading comes back at/above the threshold.
        Only re-evaluated when a `sense` event actually arrives (walk has no value in between)."""
        walk = d.get("walk")
        if not isinstance(walk, (int, float)):
            return
        tick = t if isinstance(t, (int, float)) else self.last_tick
        if walk < self.sense_walk_threshold:
            if self._sense_low_since_tick is None:
                self._sense_low_since_tick = tick
                self._sense_starve_fired = False
            elapsed = tick - self._sense_low_since_tick
            if elapsed >= SENSE_STARVE_TICKS and not self._sense_starve_fired:
                self._emit(
                    "sense_starvation",
                    f"walk={walk} < {self.sense_walk_threshold} sustained {elapsed} ticks",
                    [{"t": self._sense_low_since_tick, "k": "sense"}],
                )
                self._sense_starve_fired = True
        else:
            self._sense_low_since_tick = None
            self._sense_starve_fired = False

    def _check_night_onset(self, t, d):
        """Informative-only: `env.sky` sustained <=NIGHT_ONSET_SKY_THRESHOLD for
        >=NIGHT_ONSET_SUSTAIN_TICKS. Never blocks/vetoes anything downstream; purely a heads-up
        line in INBOX.jsonl. Re-arms once sky rises back above the threshold."""
        sky = d.get("sky")
        if not isinstance(sky, (int, float)):
            return
        tick = t if isinstance(t, (int, float)) else self.last_tick
        if sky <= NIGHT_ONSET_SKY_THRESHOLD:
            if self._night_low_since_tick is None:
                self._night_low_since_tick = tick
                self._night_onset_fired = False
            elapsed = tick - self._night_low_since_tick
            if elapsed >= NIGHT_ONSET_SUSTAIN_TICKS and not self._night_onset_fired:
                self._emit(
                    "night_onset",
                    f"sky={sky} <= {NIGHT_ONSET_SKY_THRESHOLD} sustained {elapsed} ticks (informative)",
                    [{"t": self._night_low_since_tick, "k": "env"}],
                )
                self._night_onset_fired = True
        else:
            self._night_low_since_tick = None
            self._night_onset_fired = False

    def _check_stuck_snapshot(self):
        """Queue a frame-snapshot request (not an INBOX escalation) once stuck.level stays
        >=STUCK_SNAPSHOT_LEVEL for >=STUCK_SNAPSHOT_SUSTAIN_TICKS. Re-evaluated on EVERY event
        (like _check_stall) because elapsed ticks grow even between `stuck` events themselves.
        Fires once per (level,reason) streak — reset alongside _stall_escalated_since."""
        if self.stuck_level is None or self.stuck_level < STUCK_SNAPSHOT_LEVEL:
            return
        if self.stuck_since_tick is None:
            return
        if self._snapshot_stuck_fired_since == self.stuck_since_tick:
            return
        if not isinstance(self.last_tick, (int, float)):
            return
        elapsed = self.last_tick - self.stuck_since_tick
        if elapsed >= STUCK_SNAPSHOT_SUSTAIN_TICKS:
            self._emit_snapshot("stuck", self.stuck_since_tick)
            self._snapshot_stuck_fired_since = self.stuck_since_tick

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
            # -- NEW-kind sections: null/empty when that kind has never appeared in this run --
            "last_env": self.last_env,
            "last_sense": self.last_sense,
            "last_goal": self.last_goal,
            "inv": dict(self.inv),
            "act_failures": list(self.act_failures),
            "combat": list(self.combat_events),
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
# FrameSnapshotter (NEW) — best-effort GET of the vision_ui bridge's /frame.png on a key
# telemetry event (death, a sustained high stuck level, or a new advancement), saved under
# <telemetry_dir>/frames/<run>_<tick>_<motivo>.png. The bridge is a READ-ONLY convenience the
# daemon consumes, never a dependency: any failure (bridge down, timeout, bad status, disk error)
# is swallowed silently. Rate-limited to at most one attempt per `rate_limit_s`, counted from the
# attempt itself (not just successes) so a persistently-down bridge is not hammered every loop.
# ---------------------------------------------------------------------------------------------
class FrameSnapshotter:
    def __init__(self, frames_dir, url=FRAME_SNAPSHOT_URL_DEFAULT,
                 rate_limit_s=FRAME_SNAPSHOT_RATE_LIMIT_S, timeout_s=FRAME_SNAPSHOT_TIMEOUT_S):
        self.frames_dir = Path(frames_dir)
        self.url = url
        self.rate_limit_s = rate_limit_s
        self.timeout_s = timeout_s
        self._last_attempt_mono = None

    def maybe_capture(self, run_name, tick, motivo):
        now = time.monotonic()
        if self._last_attempt_mono is not None and (now - self._last_attempt_mono) < self.rate_limit_s:
            return False
        self._last_attempt_mono = now   # counts the attempt even if it fails below
        try:
            req = urllib.request.Request(self.url, headers={"User-Agent": "phyriager-supervisor-daemon"})
            with urllib.request.urlopen(req, timeout=self.timeout_s) as resp:
                if resp.status != 200:
                    return False
                data = resp.read()
        except (urllib.error.URLError, OSError, ValueError):
            return False   # bridge absent/unresponsive — honest silent degrade, never a crash
        try:
            self.frames_dir.mkdir(parents=True, exist_ok=True)
            safe_run = str(run_name or "unknown_run").replace("/", "_").replace("\\", "_")
            (self.frames_dir / f"{safe_run}_{tick}_{motivo}.png").write_bytes(data)
        except OSError:
            return False
        return True


# ---------------------------------------------------------------------------------------------
# Daemon loop
# ---------------------------------------------------------------------------------------------
def run_daemon(telemetry_dir, out_dir, poll_ms, once=False, sense_walk_threshold=SENSE_WALK_THRESHOLD_DEFAULT,
                frames_dir=None, frame_url=FRAME_SNAPSHOT_URL_DEFAULT,
                frame_rate_limit_s=FRAME_SNAPSHOT_RATE_LIMIT_S, enable_frame_snapshots=True):
    state = SupervisorState(sense_walk_threshold=sense_walk_threshold)
    tailer = TelemetryTailer(telemetry_dir, on_new_run=state.on_new_run)
    last_write = 0.0
    dirty = False

    snapper = None
    if enable_frame_snapshots:
        fdir = Path(frames_dir) if frames_dir else Path(telemetry_dir) / "frames"
        snapper = FrameSnapshotter(fdir, url=frame_url, rate_limit_s=frame_rate_limit_s)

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

        snapshots = state.drain_snapshots()
        if snapshots and snapper is not None:
            for snap in snapshots:
                snapper.maybe_capture(state.run, snap.get("tick"), snap.get("motivo"))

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
    p.add_argument("--sense-walk-threshold", type=float, default=SENSE_WALK_THRESHOLD_DEFAULT,
                    help=f"sense.walk below this, sustained, fires sense_starvation "
                         f"(default: {SENSE_WALK_THRESHOLD_DEFAULT})")
    p.add_argument("--frames-dir", default=None,
                    help="frame-snapshot output dir (default: <telemetry-dir>/frames)")
    p.add_argument("--frame-url", default=FRAME_SNAPSHOT_URL_DEFAULT,
                    help=f"vision_ui bridge /frame.png URL (default: {FRAME_SNAPSHOT_URL_DEFAULT})")
    p.add_argument("--frame-rate-limit-s", type=float, default=FRAME_SNAPSHOT_RATE_LIMIT_S,
                    help=f"min seconds between frame-snapshot attempts (default: "
                         f"{FRAME_SNAPSHOT_RATE_LIMIT_S})")
    p.add_argument("--disable-frame-snapshots", action="store_true",
                    help="never GET /frame.png on death/stuck/adv (digest + INBOX still run)")
    return p


def main(argv=None):
    args = build_arg_parser().parse_args(argv)

    if args.report:
        state = build_state_from_file(args.report)
        print(json.dumps(state.digest(), indent=2))
        return 0

    try:
        run_daemon(
            args.telemetry_dir, args.out_dir, args.poll_ms, once=args.once,
            sense_walk_threshold=args.sense_walk_threshold,
            frames_dir=args.frames_dir, frame_url=args.frame_url,
            frame_rate_limit_s=args.frame_rate_limit_s,
            enable_frame_snapshots=not args.disable_frame_snapshots,
        )
    except KeyboardInterrupt:
        print("[supervisor_daemon] stopped", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
