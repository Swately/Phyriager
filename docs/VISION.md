# PHYRIAGER_VISION — the frozen objective + honesty contract

**Status:** frozen 2026-07-08 (operator decisions, this file records them; changes
go through explicit discussion, never silent edits). **Type:** identity/contract
layer — Phyriager's `CANON.md` equivalent for the mission.

## The objective

**Obtain ALL advancements of Minecraft Java Edition, in survival PVE,
autonomously.** The advancements DAG is the curriculum: a progression graph
designed by the game itself, with a perfect verification oracle (the game emits
the advancement — no subjective judge). Progress is measurable as % of the DAG.

Honest calibration: the DAG tail (netherite, boss fights, "How Did We Get
Here?") is years-of-arcs away. The north is good *because* it is graduated —
not because it is near.

## The honesty frontier (what "no cheats" means here)

**Cheat = widening the information channel. Nothing else.**

- **Perception:** the mod is a FIXED bridge delivering gated perception (FOV
  raycast, light gate for entities, vanilla subtitles as hearing). The mod's
  interface is the project's constitution.
- **Computation:** from that interface outward, the brain may compute anything,
  at any speed. Superhuman reaction is legitimate (this is singleplayer PVE —
  there is no one to deceive). A kill-aura that only targets what the agent
  SEES is a legitimate reflex; querying the game's entity list is cheating even
  if the brain code were identical.
- **Actuation:** actions enter ONLY through the normal player-input channel
  (the mod executes RawCommand as player actions — never setblock / teleport /
  give). The game itself gates actuation (attack cooldown, block hardness).

Both gates are **mechanical**, not judgment calls: the SHM channels carry
magic + ABI version and refuse to attach on drift (verified:
`brain/include/voyager/ShmChannels.hpp`).

### Mod recompilation policy

- **Maintenance** (legitimate, no ceremony): fixing action EXECUTION without
  adding information — e.g. the known chop-precision and table-craft-planks
  bugs.
- **Amendment** (FR + operator decision + ABI version bump, never silent):
  adding a field or relaxing a gate. The pending PERCEPTION_CONTRACT doc will
  enumerate the exact delivered fields; the vision-research bridge audit is its
  empirical base.
- The **fairness line** (which trivially-human-visible data we allow ourselves
  to take structured, to avoid titanic vision work — own HUD, inventory screen)
  is being fixed by the vision research; its TIER-A/B/C recommendation lands in
  PERCEPTION_CONTRACT.

## The architecture of intelligence (tiers)

- **Tier 0 — modes (C++ reflexes, no LLM, real-time):** compiled behaviors the
  LLM activates at will — attack mode, mining mode, gathering mode. The LLM's
  latency is spent on the DECISION ("hunt that cow"), never the motor loop.
  Already half-built: Combat / Mining / HuntCook / Shelter / ExploreDrive +
  arbiter + the `catalog` pillar as the dispatch registry (FR-3).
- **Tier 1 — tactical (local LLM on the 1080 Ti):** selects/parameterizes
  modes from the honest perception digest. Latency budget ~1-3 s.
- **Tier 2 — strategic (frontier API, budget-capped):** invoked on stall
  (ProgressWatchdog) or milestone checkpoints, thinks ASYNCHRONOUSLY while
  tier 0/1 keep executing the standing plan.
- **Tier 3 — SUPERVISOR (operator-replacement tier; added 2026-07-08):** the
  largest available LLM (today: a Claude Code session class) wired into the loop
  so the human stops being the dispatcher. A daemon tails the telemetry (which
  already records every lower-tier LLM call: tier, input digest, decision) and
  maintains a rolling supervision digest + an escalation inbox; T3 sessions wake
  (scheduled or inbox-triggered), read the timeline, and act with full hands —
  lessons, data/cost edits, routine fixes, FRs, brain rebuild + hot-restart (the
  N2/N3 growth cycle made autonomous). Honest ceilings: T3 is INVOKED, not
  resident (turn-based; minutes-scale reactivity — that is why T0–T2 exist);
  every invocation is budget-gated like T2; and the roles that remain the
  operator's for now are the HONESTY VETO and spend/commit authorization —
  automating the veto is the north star's delicate piece, designed separately,
  never smuggled into a daemon.

## The growth cycle (where Phyriad's protocols live)

All change happens OUTSIDE Minecraft, brain-side; the game never restarts
(the SHM grifo survives brain restarts — verified, by design).

- **N1 — composition (runtime):** the LLM combines existing catalog routines.
  No new code.
- **N2 — parametric generalization:** two same-shaped routines (mine_coal /
  mine_iron) surface an FR → `mine(resource)`. The classic Phyriad FR gate,
  already ported recursively in [PHYRIAGER_FR.md](PHYRIAGER_FR.md).
- **N3 — new routine:** a problem with no routine → FR → offline
  implementation by an LLM session under the protocols (plan-tier,
  verify-before-claim, honest reporting) → game-oracle verification → enters
  the catalog. Candidate for no-restart deploy: the `plugin` pillar (C-ABI).

**Routine admission gate:** consumes only the perception contract + emits only
player actions + passes oracle verification + the PHYRIAGER_FR Q-gate.

This makes Phyriager the first full instance of the epistemological compiler
in a non-code domain: the advancements DAG generates the problems, the game is
the oracle, the catalog routines are the verified artifacts.

## Hardware budget (updated 2026-07-08 — operator unlocked the 4090 for LLMs)

- RTX 4090 (24 GB): Minecraft (consumption DELIMITED by the operator — FPS-capped)
  **+ the heavy intermittent tier T1b**: hi-fidelity VLM (INSPECT reads) + an 8B
  planner for hard tactical calls. Precedent: the 8B planner already ran here with
  MC capped (measured 2026-05-31, ~11% util headroom). GATE (D-11): one measured
  co-residency test (game hitches + model latency under sustained inference)
  before committing the wiring.
- GTX 1080 Ti (11 GB, Pascal): **T1a — the always-hot tactical pair** (stack
  Option A, operator-ratified 2026-07-08: MiniCPM-V-4.6 ~1.2B + Qwen3 4B + GBNF
  grammar; Ollama/llama.cpp only — vLLM/exllamav2 refuse compute 6.1).
- AMD iGPU: available (PhyriadFG precedent: convert/analysis offload; not yet
  identified — pending).
- PhyriadFG artifacts (DDA/WGC capture, optical-flow pipeline) are fork
  candidates for the vision layer — flow as the cheap always-on motion cortex
  below the VLM.

## Identity note — the holonic framing is RELEASED (operator, 2026-07-08)

Phyriager was born under the holonic idea; the operator judges it now binds more
than it serves, and releases it — mirroring Phyriad's own identity pivot
(2026-07-02, the `architecture` pillar): **engineering retained, justification
dropped**. From now on: no design decision is justified "because holonic". The
blackboard is a shared-state channel; the "holons" are decision modules; the
"fleet" is the module set. Code identifiers (`ReflexHolon`, `AgentBlackboard`, …)
stay as-is — renaming flips no gate and is pure churn; a mechanical rename sweep
is available on operator order. Docs that lean on the holonic *justification*
carry a supersedence note (starting with `PHYRIAGER_FR.md`); their mechanics
(the FR gate itself) never depended on the ontology and are unchanged.

## Provenance

Operator decisions, conversation of 2026-07-08 (alignment session). Research
record: workflow `phyriager-vision-research` (8 fronts); its synthesis lands
next to this file.
