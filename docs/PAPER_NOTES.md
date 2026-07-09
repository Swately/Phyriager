# PAPER_NOTES — the running lab notebook toward a Voyager-class paper

**Status:** discipline doc, started 2026-07-08 (operator request: document everything
needed so that, if the work progresses as expected, a paper in the spirit of
Voyager — arXiv:2305.16291, Wang et al. — can be written LATER; the operator
agrees the paper itself is still far off). **Authorship (standing rule):**
single-author (Eduardo Ramos Mendoza / Swately); nothing published to date.

## Honest positioning (from RESEARCH_SYNTHESIS, adversarially verified)

- **The scoping is genuinely unattacked:** no system (academic or hobbyist) targets
  the FULL vanilla advancement set — the field measures ObtainDiamond/tech-tree.
  This is a scoping fact, NOT an inflated novelty claim.
- The distinctive contributions IF the mission progresses: (1) the **honesty
  frontier as a mechanical contract** (fixed mod interface, ABI-gated; superhuman
  compute allowed; cf. MineDojo's "restricted in favor of fairness"); (2) the
  **offline FR growth cycle** (compiled routines under a verification gate, vs
  Voyager's runtime code-gen); (3) the epistemological-compiler framing (the game
  as oracle); (4) known-rotation motion sensing; (5) the tiered LLM router with
  measured local-model envelopes.

## What must be RECORDED from now (the paper's raw material)

Most already flows from the protocols — keep it flowing:
1. **Per-run record** (the telemetry does this): run stamp, config (models, router
   policy, brain commit hash), duration, advancements gained (ProgressReader),
   deaths + causes, per-primitive success rates, LLM calls per tier + cost, route
   graph growth, escalations. `tools/telemetry_report.py` + the daemon DIGEST are
   the extractors — archive one summary per significant run under `docs/runs/`.
2. **Design decisions with dates + rationale** — already in the plan docs, VISION,
   commits, SESSION_LOG. Keep the discipline.
3. **Failure→fix history** — the lessons store + the logbook + commit messages
   (e.g. the MotionSense pan-check failure and its empirical sign test = exactly
   the kind of honest negative result a good paper carries).
4. **Baselines table** — docs/research/detail_sota_agents.md (verified) is the
   seed; refresh before writing.
5. **The curriculum metric** — % of the 125-goal DAG over wall-clock/game-time per
   run; the single headline curve. Snapshot per run.

## Anti-inflation rules (binding, from AGENT_PROTOCOL §7.1)

No claim enters the paper draft without its verification level; benchmark numbers
only from BENCHMARK_FAIRNESS-style single sources; "novel" only where the SOTA
sweep verified absence; negative results reported (they are results).

## Central thesis (operator, 2026-07-08)

The paper's frame: verify and document a Phyriad SIBLING PROJECT functioning as an
**epistemological compiler** — or the honest attempt at one: a rule-space (dogmas,
contracts, verification gates) under which orchestrated LLMs turn goals into
verified artifacts, with the GAME as the objective oracle. Phyriager is the first
full non-code-domain instance; every claim carries its verification level, and
'the attempt at one' is the honest fallback title if the loop does not close.
