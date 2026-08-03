#!/usr/bin/env python3
# tools/phyriager_paths.py
# Project-root resolution for the Python tooling — the Python twin of
# brain/include/voyager/ProjectPaths.hpp, with the same contract and the same reason.
#
# WHY THIS EXISTS (2026-08-02): every tool defaulted to a hardcoded absolute path
# (`G:/Phyriager/...`, and in one case the author's personal Prism installation). When the
# project moved disks those defaults pointed at nothing, and in a public repository they are
# meaningless to everyone except the machine they were written on. Deriving the root from this
# file's own location removes the class rather than moving it to another drive letter.
#
# RESOLUTION ORDER (identical to the C++ side):
#   1. $PHYRIAGER_ROOT when set and non-empty — the explicit override always wins.
#   2. The repository this file lives in (tools/ -> parent).
#
# ENV CONTRACT PRESERVED: the per-directory helpers honour the SAME variables the C++ brain
# and the existing tools already documented, so a deployment that sets them keeps working
# unchanged. Only the fallback moved.
#
# Stdlib only, no side effects on import.
import os
from pathlib import Path

__all__ = [
    "root", "data_dir", "state_dir", "telemetry_dir", "supervisor_dir",
    "data_file", "DATA_VERSION",
]

# The version of the harvested data TABLES in data_dir(). This is NOT the game version:
# as of 2026-08-02 the game target is 26.2 but the tables on disk are still the 26.1.2
# harvest. Keep this in step with PHYRIAGER_DATA_VERSION in ProjectPaths.hpp — SERVERBOT
# phase P2 re-runs the extractors and flips both.
DATA_VERSION = "26.1.2"


def root() -> Path:
    """The project root: $PHYRIAGER_ROOT, else the repository containing this file."""
    env = os.environ.get("PHYRIAGER_ROOT", "").strip()
    if env:
        return Path(env).resolve()
    return Path(__file__).resolve().parent.parent


def _dir(env_name: str, *relative: str) -> Path:
    env = os.environ.get(env_name, "").strip()
    if env:
        return Path(env).resolve()
    return root().joinpath(*relative)


def data_dir() -> Path:
    """$PHYRIAGER_DATA_DIR, else <root>/brain/data."""
    return _dir("PHYRIAGER_DATA_DIR", "brain", "data")


def state_dir() -> Path:
    """$PHYRIAGER_STATE_DIR, else <root>/state."""
    return _dir("PHYRIAGER_STATE_DIR", "state")


def telemetry_dir() -> Path:
    """$PHYRIAGER_TELEMETRY_DIR, else <root>/telemetry."""
    return _dir("PHYRIAGER_TELEMETRY_DIR", "telemetry")


def supervisor_dir() -> Path:
    """$PHYRIAGER_SUPERVISOR_PATH, else <root>/supervisor."""
    return _dir("PHYRIAGER_SUPERVISOR_PATH", "supervisor")


def data_file(stem: str) -> Path:
    """<data_dir>/<stem>_<DATA_VERSION>.json"""
    return data_dir() / f"{stem}_{DATA_VERSION}.json"


if __name__ == "__main__":
    print(f"root       {root()}")
    print(f"data       {data_dir()}")
    print(f"state      {state_dir()}")
    print(f"telemetry  {telemetry_dir()}")
    print(f"supervisor {supervisor_dir()}")

# Made with my soul - Swately <3
