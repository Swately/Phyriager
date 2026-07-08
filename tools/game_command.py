#!/usr/bin/env python3
"""game_command.py — inject a Minecraft server command into the RUNNING game via the
Phyriager SUPERVISOR COMMAND CHANNEL (build-phase tooling, operator-authorized 2026-07-08).

This is the operator/supervisor-side counterpart of the in-mod `SupervisorCommands`
poller. It appends a `{"id":N,"cmd":...}` line to `COMMANDS.jsonl`, then tails
`COMMAND_RESULTS.jsonl` for the matching id (default 10 s timeout) and prints the result.

    python game_command.py "tp @p ~ ~20 ~"
    python game_command.py "time query daytime"
    python game_command.py --timeout 15 "locate structure minecraft:village"

Stdlib only. The base dir is `$PHYRIAGER_SUPERVISOR_PATH` or `--dir`, defaulting to
`G:/Phyriager/supervisor/` (must match the mod's `-Dphyriager_supervisor.path`).

FIREWALL / honesty: this channel is SEPARATE from the agent's perception/actuation grifo
and is a no-op unless `SUPERVISOR_MODE.enabled` exists in the base dir. A real (honest)
run deletes that marker, which kills the channel. See docs/PERCEPTION_CONTRACT.md.

Made with my soul - Swately <3
"""
import argparse
import json
import os
import sys
import time
from pathlib import Path

DEFAULT_DIR = os.environ.get("PHYRIAGER_SUPERVISOR_PATH", "G:/Phyriager/supervisor/")


def _max_id(path: Path) -> int:
    """Highest 'id' across the JSONL lines of `path` (-1 if none / missing)."""
    hi = -1
    if not path.exists():
        return hi
    try:
        with path.open("r", encoding="utf-8") as fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    obj = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if isinstance(obj, dict) and "id" in obj:
                    try:
                        hi = max(hi, int(obj["id"]))
                    except (TypeError, ValueError):
                        pass
    except OSError:
        pass
    return hi


def _find_result(path: Path, want_id: int):
    """Return the parsed result dict for `want_id` from COMMAND_RESULTS.jsonl, or None."""
    if not path.exists():
        return None
    try:
        with path.open("r", encoding="utf-8") as fh:
            for line in fh:
                line = line.strip()
                if not line:
                    continue
                try:
                    obj = json.loads(line)
                except json.JSONDecodeError:
                    continue
                if isinstance(obj, dict) and obj.get("id") == want_id:
                    return obj
    except OSError:
        return None
    return None


def main() -> int:
    ap = argparse.ArgumentParser(description="Inject a Minecraft server command via the Phyriager supervisor channel.")
    ap.add_argument("cmd", help='the command WITHOUT a leading slash, e.g. "tp @p ~ ~20 ~"')
    ap.add_argument("--dir", default=DEFAULT_DIR, help="supervisor channel base dir (default: %(default)s)")
    ap.add_argument("--timeout", type=float, default=10.0, help="seconds to wait for the result (default: 10)")
    args = ap.parse_args()

    base = Path(args.dir)
    commands = base / "COMMANDS.jsonl"
    results = base / "COMMAND_RESULTS.jsonl"
    enable = base / "SUPERVISOR_MODE.enabled"

    try:
        base.mkdir(parents=True, exist_ok=True)
    except OSError as e:
        print(f"error: cannot create/access base dir {base}: {e}", file=sys.stderr)
        return 2

    if not enable.exists():
        print(f"warning: gate file missing ({enable}); the mod poller is DISABLED, so this "
              f"command will NOT execute until the marker is created and the game is running.",
              file=sys.stderr)

    # Next id: strictly greater than any id seen in EITHER file (so it always beats the
    # mod's restart-seeded lastId, which is the max id in COMMAND_RESULTS.jsonl).
    next_id = max(_max_id(commands), _max_id(results)) + 1

    line = json.dumps({"id": next_id, "cmd": args.cmd}, ensure_ascii=False) + "\n"
    try:
        with commands.open("a", encoding="utf-8") as fh:
            fh.write(line)
    except OSError as e:
        print(f"error: cannot append to {commands}: {e}", file=sys.stderr)
        return 2
    print(f"-> queued id={next_id}: {args.cmd}")

    deadline = time.time() + args.timeout
    while time.time() < deadline:
        res = _find_result(results, next_id)
        if res is not None:
            ok = res.get("ok")
            print(f"<- id={next_id} ok={ok} result: {res.get('result', '')}")
            return 0 if ok else 1
        time.sleep(0.2)

    print(f"timeout: no result for id={next_id} within {args.timeout:g}s. "
          f"Is the game running WITH the new jar and the {enable.name} marker present?",
          file=sys.stderr)
    return 3


if __name__ == "__main__":
    sys.exit(main())

# Made with my soul - Swately <3
