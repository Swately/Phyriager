#!/usr/bin/env python3
# tools/tests/test_supervisor_daemon.py — validation gate for P8 (ADVANCEMENT_GRAPH §1.7 / S9)
# tools/supervisor_daemon.py. Plain-assert test functions, no pytest dependency (stdlib only,
# mirrors the rest of tools/ — see tools/telemetry_report.py / tools/harvest/harvest_jar.py for
# the repo's script style). Synthesizes fixture JSONL files on disk (real files, real reads) so
# the torn-last-line / unknown-kind / atomic-rewrite paths are exercised for real, not mocked.
#
# USAGE: python tools/tests/test_supervisor_daemon.py
import json
import os
import sys
import tempfile
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))   # tools/tests/.. -> tools/
import supervisor_daemon as sd  # noqa: E402


def _write_jsonl(dir_path, name, lines):
    """lines: list of dict (JSON-encoded + newline-joined) OR raw str (written verbatim, no
    trailing newline forced) for the torn-line case."""
    path = Path(dir_path) / name
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        for ln in lines:
            if isinstance(ln, str):
                f.write(ln)  # verbatim (used for a deliberately torn/no-newline tail)
            else:
                f.write(json.dumps(ln) + "\n")
    return path


# ---------------------------------------------------------------------------------------------
# 1) digest fields correct + torn last line + unknown kind, all from one synthesized fixture
# ---------------------------------------------------------------------------------------------
def test_digest_fields_and_tolerance():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 1000, "k": "pos", "d": {"x": 0, "y": 64, "z": 0, "dim": 0}},
            {"t": 0, "w": 1000, "k": "plan", "d": {
                "goal": 1, "prim": "Mine", "item": 10, "method": "branch_mine",
                "need": 5, "have": 0, "digest": "test digest"}},
            {"t": 0, "w": 1000, "k": "prim_s", "d": {"prim": "Mine", "target": 10}},
            {"t": 50, "w": 1050, "k": "prim_e", "d": {"prim": "Mine", "ok": 1, "why": "progress"}},
            {"t": 50, "w": 1050, "k": "llm", "d": {
                "tier": "t1a", "in": "system prompt text", "out": "tool call output text",
                "ms": 1200}},
            {"t": 100, "w": 1100, "k": "adv", "d": {"id": 42}},
            {"t": 100, "w": 1100, "k": "stuck", "d": {"level": 1, "reason": "NoMove", "urg": 10.0}},
            {"t": 9000, "w": 10000, "k": "death", "d": {"cause": "fall"}},
            {"t": 9000, "w": 10000, "k": "blorp", "d": {"foo": "bar"}},   # unknown kind
        ]
        path = _write_jsonl(tmp, "events_fixture.jsonl", lines)
        # append a torn (invalid, no trailing newline) last line directly
        with open(path, "a", encoding="utf-8") as f:
            f.write('{"t":9500,"w":11000,"k":"pos","d":{"x":5,"y":6')  # deliberately incomplete

        events, malformed = sd.parse_jsonl_tolerant(path)
        assert len(events) == 9, f"expected 9 clean events, got {len(events)}"
        assert malformed == 1, f"expected exactly 1 torn/malformed line, got {malformed}"

        state = sd.build_state_from_file(path)
        d = state.digest()

        assert d["last_tick"] == 9000, f"last_tick={d['last_tick']}"
        assert d["pos"] == {"x": 0, "y": 64, "z": 0, "dim": 0}, f"pos={d['pos']}"
        assert d["advancements"] == [42], f"advancements={d['advancements']}"
        assert d["deaths"] == {"count": 1, "causes": {"fall": 1}}, f"deaths={d['deaths']}"
        assert d["llm_calls"]["count"] == 1
        assert d["llm_calls"]["last"][0]["tier"] == "t1a"
        assert d["llm_calls"]["last"][0]["ms"] == 1200
        assert d["stuck"] == {"current_level": 1, "current_reason": "NoMove", "since_tick": 100}, \
            f"stuck={d['stuck']}"
        pk = d["counters"]["per_kind"]
        for k in ("pos", "plan", "prim_s", "prim_e", "llm", "adv", "stuck", "death", "blorp"):
            assert pk.get(k) == 1, f"per_kind[{k}]={pk.get(k)}"
        assert d["counters"]["per_prim"]["Mine"] == {"ok": 1, "fail": 0}
        assert len(d["recent_events"]) == 9, "torn line must not appear in recent_events"
        # unknown kind must not crash and must be visible (skipped-but-counted, not dropped silently)
        assert any(e["k"] == "blorp" for e in d["recent_events"])


# ---------------------------------------------------------------------------------------------
# 2) death_streak: exactly one fire for 2 deaths within the 6000-tick window
# ---------------------------------------------------------------------------------------------
def test_death_streak_fires_once_in_window():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 0, "k": "death", "d": {"cause": "fall"}},
            {"t": 3000, "w": 0, "k": "death", "d": {"cause": "lava"}},   # within 6000 -> streak=2
            {"t": 5000, "w": 0, "k": "death", "d": {"cause": "mob"}},    # still within window of #2
        ]
        path = _write_jsonl(tmp, "events_streak.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "death_streak"]
        assert len(fires) == 1, f"expected exactly 1 death_streak escalation, got {len(fires)}"
        assert len(fires[0]["evidence"]) >= 2


# ---------------------------------------------------------------------------------------------
# 3) death_streak: spread-out deaths (gap > 6000 ticks each time) never fire
# ---------------------------------------------------------------------------------------------
def test_death_streak_spread_out_no_fire():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 0, "k": "death", "d": {"cause": "fall"}},
            {"t": 7000, "w": 0, "k": "death", "d": {"cause": "lava"}},     # gap 7000 > 6000
            {"t": 20000, "w": 0, "k": "death", "d": {"cause": "mob"}},    # gap 13000 > 6000
        ]
        path = _write_jsonl(tmp, "events_spread.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "death_streak"]
        assert len(fires) == 0, f"expected 0 death_streak escalations, got {len(fires)}"


# ---------------------------------------------------------------------------------------------
# 4) death_streak: re-arms after a death OUTSIDE the window breaks the streak
# ---------------------------------------------------------------------------------------------
def test_death_streak_rearms_after_break():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 0, "k": "death", "d": {"cause": "fall"}},
            {"t": 1000, "w": 0, "k": "death", "d": {"cause": "lava"}},    # streak #1 fires here
            {"t": 30000, "w": 0, "k": "death", "d": {"cause": "mob"}},    # breaks streak (gap>6000)
            {"t": 31000, "w": 0, "k": "death", "d": {"cause": "fall"}},   # new streak #2 fires here
        ]
        path = _write_jsonl(tmp, "events_rearm.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "death_streak"]
        assert len(fires) == 2, f"expected 2 death_streak escalations (one per streak), got {len(fires)}"


# ---------------------------------------------------------------------------------------------
# 5) milestone fires exactly once per adv event
# ---------------------------------------------------------------------------------------------
def test_milestone_fires_per_adv():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 10, "w": 0, "k": "adv", "d": {"id": 1}},
            {"t": 20, "w": 0, "k": "adv", "d": {"id": 2}},
            {"t": 30, "w": 0, "k": "adv", "d": {"id": 3}},
        ]
        path = _write_jsonl(tmp, "events_milestones.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "milestone"]
        assert len(fires) == 3, f"expected 3 milestone escalations, got {len(fires)}"
        assert state.digest()["advancements"] == [1, 2, 3]


# ---------------------------------------------------------------------------------------------
# 6) stall_unresolved: fires once when level>=2 persists >2400 ticks with no prim_e ok:1 after
# ---------------------------------------------------------------------------------------------
def test_stall_unresolved_fires_once():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 0, "k": "stuck", "d": {"level": 2, "reason": "NoDepth", "urg": 50.0}},
            {"t": 1000, "w": 0, "k": "pos", "d": {"x": 1, "y": 1, "z": 1, "dim": 0}},  # elapsed=1000, no fire
            {"t": 2500, "w": 0, "k": "pos", "d": {"x": 1, "y": 1, "z": 1, "dim": 0}},  # elapsed=2500>2400 -> fire
            {"t": 4000, "w": 0, "k": "pos", "d": {"x": 1, "y": 1, "z": 1, "dim": 0}},  # still stalled, no re-fire
        ]
        path = _write_jsonl(tmp, "events_stall.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "stall_unresolved"]
        assert len(fires) == 1, f"expected exactly 1 stall_unresolved escalation, got {len(fires)}"


# ---------------------------------------------------------------------------------------------
# 7) stall_unresolved: a prim_e ok:1 after the stall started suppresses the trigger
# ---------------------------------------------------------------------------------------------
def test_stall_resolved_by_prim_success_suppresses_trigger():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 0, "k": "stuck", "d": {"level": 2, "reason": "NoDepth", "urg": 50.0}},
            {"t": 500, "w": 0, "k": "prim_e", "d": {"prim": "Mine", "ok": 1, "why": "progress"}},
            {"t": 5000, "w": 0, "k": "pos", "d": {"x": 1, "y": 1, "z": 1, "dim": 0}},  # would exceed 2400 if unresolved
        ]
        path = _write_jsonl(tmp, "events_stall_resolved.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "stall_unresolved"]
        assert len(fires) == 0, f"expected 0 stall_unresolved escalations (resolved), got {len(fires)}"


# ---------------------------------------------------------------------------------------------
# 8) stall_unresolved: level 1 (below threshold) never fires regardless of duration
# ---------------------------------------------------------------------------------------------
def test_stall_below_threshold_never_fires():
    with tempfile.TemporaryDirectory() as tmp:
        lines = [
            {"t": 0, "w": 0, "k": "stuck", "d": {"level": 1, "reason": "NoMove", "urg": 10.0}},
            {"t": 10000, "w": 0, "k": "pos", "d": {"x": 1, "y": 1, "z": 1, "dim": 0}},
        ]
        path = _write_jsonl(tmp, "events_stall_low.jsonl", lines)
        state = sd.build_state_from_file(path)
        fires = [e for e in state.pending_escalations if e["trigger"] == "stall_unresolved"]
        assert len(fires) == 0


# ---------------------------------------------------------------------------------------------
# 9) atomic DIGEST.json rewrite always leaves valid, complete JSON on disk (no .tmp litter)
# ---------------------------------------------------------------------------------------------
def test_atomic_digest_rewrite_valid_json():
    with tempfile.TemporaryDirectory() as tmp:
        out_dir = Path(tmp) / "supervisor"
        sd.write_digest_atomic(out_dir, {"run": "a", "last_tick": 1})
        target = out_dir / "DIGEST.json"
        assert target.is_file()
        with open(target, "r", encoding="utf-8") as f:
            got = json.load(f)
        assert got == {"run": "a", "last_tick": 1}

        # rewrite with different content -> still valid JSON, still the SAME target path, and no
        # leftover temp files after the atomic rename.
        sd.write_digest_atomic(out_dir, {"run": "b", "last_tick": 2, "extra": [1, 2, 3]})
        with open(target, "r", encoding="utf-8") as f:
            got2 = json.load(f)
        assert got2 == {"run": "b", "last_tick": 2, "extra": [1, 2, 3]}

        leftover_tmp = list(out_dir.glob(".DIGEST.*.tmp"))
        assert leftover_tmp == [], f"leftover temp files: {leftover_tmp}"


# ---------------------------------------------------------------------------------------------
# 10) append_inbox is append-only and produces one valid JSON object per line
# ---------------------------------------------------------------------------------------------
def test_append_inbox_grows_and_stays_parseable():
    with tempfile.TemporaryDirectory() as tmp:
        out_dir = Path(tmp) / "supervisor"
        sd.append_inbox(out_dir, [{"wall_ms": 1, "trigger": "milestone", "detail": "x", "evidence": []}])
        sd.append_inbox(out_dir, [{"wall_ms": 2, "trigger": "milestone", "detail": "y", "evidence": []}])
        path = out_dir / "INBOX.jsonl"
        rows = [json.loads(ln) for ln in path.read_text(encoding="utf-8").splitlines() if ln.strip()]
        assert len(rows) == 2
        assert rows[0]["detail"] == "x" and rows[1]["detail"] == "y"


# ---------------------------------------------------------------------------------------------
# 11) run_started: fires on a genuine file switch, NOT on the initial cold-start pick
# ---------------------------------------------------------------------------------------------
def test_run_started_on_file_switch_only():
    with tempfile.TemporaryDirectory() as tmp:
        tel_dir = Path(tmp)
        f1 = _write_jsonl(tel_dir, "events_20260101_000000.jsonl",
                           [{"t": 0, "w": 0, "k": "pos", "d": {"x": 0, "y": 0, "z": 0, "dim": 0}}])

        state = sd.SupervisorState()
        tailer = sd.TelemetryTailer(tel_dir, on_new_run=state.on_new_run)

        evs = tailer.poll()
        for e in evs:
            state.process_event(e)
        assert len([e for e in state.pending_escalations if e["trigger"] == "run_started"]) == 0, \
            "cold-start pick of an already-existing file must not fire run_started"

        # polling again with no new file must not fire either.
        tailer.poll()
        assert len([e for e in state.pending_escalations if e["trigger"] == "run_started"]) == 0

        # now a genuinely newer file appears -> exactly one run_started.
        time.sleep(0.05)
        f2 = _write_jsonl(tel_dir, "events_20260101_000100.jsonl",
                           [{"t": 0, "w": 0, "k": "pos", "d": {"x": 1, "y": 0, "z": 0, "dim": 0}}])
        os.utime(f2, (time.time() + 10, time.time() + 10))  # force strictly newer mtime
        evs2 = tailer.poll()
        for e in evs2:
            state.process_event(e)
        fires = [e for e in state.pending_escalations if e["trigger"] == "run_started"]
        assert len(fires) == 1, f"expected exactly 1 run_started on file switch, got {len(fires)}"
        assert tailer.current_path == f2

        # polling again on the same (now current) file must not re-fire.
        tailer.poll()
        fires2 = [e for e in state.pending_escalations if e["trigger"] == "run_started"]
        assert len(fires2) == 1


# ---------------------------------------------------------------------------------------------
# 12) end-to-end --once daemon pass: real telemetry dir -> real supervisor/ outputs
# ---------------------------------------------------------------------------------------------
def test_run_daemon_once_writes_digest_and_inbox():
    with tempfile.TemporaryDirectory() as tmp:
        tel_dir = Path(tmp) / "telemetry"
        out_dir = Path(tmp) / "supervisor"
        tel_dir.mkdir()
        _write_jsonl(tel_dir, "events_run.jsonl", [
            {"t": 0, "w": 0, "k": "pos", "d": {"x": 0, "y": 0, "z": 0, "dim": 0}},
            {"t": 10, "w": 0, "k": "adv", "d": {"id": 7}},
        ])
        state = sd.run_daemon(tel_dir, out_dir, poll_ms=10, once=True)
        assert state.digest()["advancements"] == [7]

        digest_path = out_dir / "DIGEST.json"
        inbox_path = out_dir / "INBOX.jsonl"
        assert digest_path.is_file()
        with open(digest_path, "r", encoding="utf-8") as f:
            d = json.load(f)
        assert d["last_tick"] == 10

        assert inbox_path.is_file()
        rows = [json.loads(ln) for ln in inbox_path.read_text(encoding="utf-8").splitlines() if ln.strip()]
        assert any(r["trigger"] == "milestone" for r in rows)


# ---------------------------------------------------------------------------------------------
# runner
# ---------------------------------------------------------------------------------------------
def main():
    tests = [
        test_digest_fields_and_tolerance,
        test_death_streak_fires_once_in_window,
        test_death_streak_spread_out_no_fire,
        test_death_streak_rearms_after_break,
        test_milestone_fires_per_adv,
        test_stall_unresolved_fires_once,
        test_stall_resolved_by_prim_success_suppresses_trigger,
        test_stall_below_threshold_never_fires,
        test_atomic_digest_rewrite_valid_json,
        test_append_inbox_grows_and_stays_parseable,
        test_run_started_on_file_switch_only,
        test_run_daemon_once_writes_digest_and_inbox,
    ]
    passed, failed = 0, 0
    for t in tests:
        name = t.__name__
        try:
            t()
        except AssertionError as e:
            failed += 1
            print(f"FAIL  {name}: {e}")
        except Exception as e:  # noqa: BLE001 - a test crashing is still a reportable failure
            failed += 1
            print(f"ERROR {name}: {type(e).__name__}: {e}")
        else:
            passed += 1
            print(f"PASS  {name}")
    print(f"\n{passed} passed, {failed} failed, {passed + failed} total")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
# Made with my soul - Swately <3
