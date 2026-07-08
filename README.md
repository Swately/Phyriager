# Phyriager

**Status:** `0.1.0-experimental` · **Type:** standalone project (fork of Phyriad artifacts)

Phyriager is a Minecraft-embodied, Voyager-class autonomous agent: a C++ "brain"
that perceives a live Minecraft world, plans with a local LLM, and acts through a
game bridge. This repository is a **standalone fork** — it vendors the Phyriad
substrate pieces it uses and modifies them for the project, leaving the canonical
Phyriad tree (`G:\phyriad\apps\voyager_agent` + `framework/`) **intact**.

It follows the same fork lineage as `G:\PhyriadFG`: an independent project root
outside `G:\phyriad`, so it can be tuned freely for its own needs without
cross-consumer blast radius on the canonical pillars.

## Components

| Component     | What it is                                                        | Forked from |
|---------------|-------------------------------------------------------------------|-------------|
| `brain/`      | The C++ agent (perception → plan → act), the LLM planner, tools   | `apps/voyager_agent/` |
| `framework/`  | Vendored Phyriad pillars the brain links                          | `framework/` (selective) |
| `mod/`        | Minecraft Fabric mod (Java/Gradle) — DataTap capture + action sink | external (TBD) |
| `native/`     | JNI bridge (`libphyriager_bridge.dll`)                            | external (TBD) |
| `tools/`      | mindview dashboard + Python helpers                               | `apps/voyager_agent/tools/` |
| `docs/`       | Project canon, handoff, FR registry                              | `apps/voyager_agent/docs/` |

## Current state

The location is scaffolded; **no artifacts vendored yet** (that is the next,
selective step — see [`docs/FORK_MAP.md`](docs/FORK_MAP.md)). The agent itself has
open behavioural work carried over from Phyriad's `apps/voyager_agent`
(night-survival, nav topology, descent) — see the handoff once it migrates.

## Honest scope

A personal tool, LLM-assisted, `0.1.0-experimental`. Not a public framework, not a
finished agent. Claims about what it does are held to Phyriad's honesty discipline
(measured over assumed).
