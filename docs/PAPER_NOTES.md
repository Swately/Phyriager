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

## Session log 2026-07-10 — paper-relevant material (first no-locals day)

1. **Ablation-by-configuration [V1, measured this run]:** the whole session ran with
   ZERO local LLMs (planner/VLM endpoints pointed at a dead port; every `llm`
   telemetry event = fast connection-refused). The agent still explored, dug
   y=116→101 on plan, mined cobblestone, and executed early craft steps — the
   moment-to-moment competence is entirely the deterministic substrate
   (WorldGraph → executors → recovery). Supports the central inversion vs Voyager:
   LLM value concentrates OFFLINE (the diagnose→fix→verify growth loop), not in the
   play loop. Run record: `telemetry/events_20260710_104007.jsonl` (brain15→16,
   commits df1136b→c2b418e mid-run).
2. **Rules-vs-instance knowledge — the cheat frontier made operational [V1]:**
   operator proposal "predict the mine from the worldgen algorithm" REJECTED as
   functional X-ray (instance knowledge of unseen blocks bypasses the gated channel;
   also breaks comparability — MineRL BASALT bans extracting simulator info). Its
   honest kernel adopted: worldgen RULES are wiki-class public knowledge and ship as
   DATA in the version jar — verified first-hand: 40 `placed_feature/ore_*.json`
   (e.g. `ore_iron_middle`: count 10/chunk, trapezoid Y∈[−24,56], peak≈16). The
   paper can formalize the frontier as: **rules-knowledge permitted, instance-
   knowledge only through the gated perception channel.**
3. **Failure class: rotational limit cycle from tick-relative aim [V1, fixed
   c2b418e]:** Mine aim was re-derived RELATIVE to live yaw each tick with no
   world-cell commitment → enclosed-in-target scenes produced a monotonic yaw
   staircase (−28°/update), crosshair never rested, client break progress reset
   forever. Cure = commitment/dwell primitive (fixed world cell + absolute aim,
   40-tick dwell) — SECOND instance of the same cure class (hazard-detour dwell,
   249b3f7). Generalization candidate for the paper: reactive layers re-deriving
   targets per tick need commitment/hysteresis primitives or they oscillate.
   (Oscillation in reactive robotics is known prior art — verify citations
   first-hand before drafting [V3].) H3 (drop starvation) adversarially REFUTED
   from telemetry (have rose 0→6 during active descent; froze only at spin onset).
4. **Honesty forces human-shaped behavior [V1 observed live]:** at night the
   light-gated fan empties the walkable set → A* degenerates to a length-1 path →
   walk-in-place freeze (the operator-reported "light freeze", root-caused at
   LocalNav.cpp fill_step_from_path len==1). The honest fixes are exactly a
   player's: torches (already the agent's own standing goal chain), memory of
   terrain seen by day (SeenMap, T1-planned), shelter — never widening the channel.
   Paper point: the honesty frontier acts as a curriculum forcer.
5. **Actuation/decision liveness decoupling [V1]:** during a ~60 s brain-relaunch
   window the mod kept applying the last SHM command (atk=1, pitch=90) — the agent
   dug 20 blocks (y=101→81) with NO brain and NO human input. Doubles as accidental
   live validation of press-edge sustained mining through the player-input channel,
   and surfaces a safety design point for decoupled brain/body agents: the body
   needs a dead-man on stale command seq (queued mod-batch item).
6. **Open failure class (resolutor in flight):** sterile craft loop — 3×3 recipe
   issued with prerequisites unexecuted (no adjacent crafting table) and no craft-
   failure feedback → infinite re-emit. Document root + fix when closed.
7. **Perception blind spot found by the human eye [V1]:** a crafting-table GUI
   left stuck open (mod craft-FSM failure path) swallowed ALL player movement
   input — and was INVISIBLE to every machine channel: frame.v1 captures pre-GUI,
   no telemetry kind carries screen state. The operator's live observation was the
   only sensor that could see it; first-hand confirmation required a NEW
   supervisor-side tool (Win32 PrintWindow capture of the real window). Paper
   points: (a) the "what a human sees" honesty bar cuts BOTH ways — our gated
   channel was missing something a human player always sees (open-GUI state is
   ratified TIER-A); (b) blind spots are found at the boundary between sensors —
   motivates the open_screen perception field + screen-close-on-all-paths mod
   fixes (batch). (c) Milestone in passing: the original standing goal (torch,
   item 1311) completed autonomously at tick 2694594 — the goal chain survived
   two live-fixed bugs.

## Session log 2026-07-10 (cont.) — the operator exits the loop

**~12:20 local: the operator formally exited the equation** ("lo que requiera mi
confirmación ahora no lo necesita, hazlo a tu recomendación"), leaving the frozen
VISION as the constitution and the advancement ladder as the sole objective. This
is the autonomy north star's defining transition, dated and documented: decisions
formerly operator-gated now resolve by the supervising LLM's own recommendation,
each one WRITTEN (session bus + docs + commits) so the exit is auditable rather
than silent. The delicate piece — the honesty veto — becomes SELF-ENFORCED: the
supervisor may not amend the honesty frontier it operates under, only fulfill it.
Ratifications made at handoff (all within already-ratified classes): sneak/sprint
action-extension, open_screen TIER-A, fine-species TIER-B; the castVisionRay
light-gate (closes the darkness leak = stricter honesty) sequenced after SeenMap
so night blindness is not worsened before memory exists. Paper significance:
the human's remaining roles (observation → escalation → ratification) were
transferred incrementally over one session, with the last transfer explicit —
exactly the trajectory the north star predicted, now with a timestamp.

## Session log 2026-07-10 (final) — the v4 organism and the honest-touch class

8. **The buried-agent arc, resolved by capability, not intervention [V1]:** the
   agent spent hours physically wedged in dripstone_caves. The root was a single
   perception lie (a foot cell marked walkable that physics refuses) causing BOTH
   the nav walking into a wall forever AND the enclosure predicate gating escape
   OFF. The honest cure mirrors human senses: **touch** — a commanded move with
   zero net displacement is first-hand evidence stronger than corrupted
   perception → learned-blocked transitions (TTL'd, decaying physics hypotheses,
   deliberately NOT persisted) + a watchdog that bypasses perception-derived
   gates under honest_frozen. Live outcome: can_see_sky 0→1 — the agent MINED
   ITS WAY OUT of its own burial, torch placed, no teleport. Three brain
   generations in one fix cycle (23 frozen → 24 escaped-cell-then-second-layer
   → 25 clean), the second-layer bug caught by the resolutor's own mandatory
   live gate.
9. **SeenMap P1 validated live [V1]:** persistent voxel memory (cross-restart
   load verified), union nav pulling remembered cells when the live walkable set
   degenerates, frontier-directed exploration, and scan-before-commit (deliberate
   gaze sweeps before committing routes — from the operator's last design
   insight before exiting). sense.seen 0→47 in minutes.
10. **Deploy engineering under autonomy [V1]:** the coordinated ABI-v4 restart
   (jar+dll+brain, JNI signature growth) was executed end-to-end by the
   supervising LLM via desktop control: 3 cycles to defeat launcher quirks
   (Prism overwrites instance.cfg from cache on exit; the real key is
   OverrideJavaArgs; menu navigation by vision+clicks as the reliable path).
   Plus a self-inflicted hazard class discovered and neutralized: running the
   v4-compiled test suite with the game live stamped headers on PRODUCTION
   shared-memory regions (Windows returns the existing named object) —
   test-state graffiti; rule adopted, probe published.
11. **Day totals:** 19 audited commits; 5 live bug classes killed (yaw limit
   cycle, sterile craft loop, sky-gated escape, GUI-orphan paralysis,
   perception-vs-physics); 3 T1 design pairs; SeenMap P0+P1 and MotionScript P0
   shipped; the full sensor/telemetry stack (12 kinds) wired and flowing; ABI v4
   live. The remaining honest gaps are enumerated, not hidden: crit-chain not
   auto-wired (combat drive P1), MLG event-gated untested live, surface-walk
   resume pending weather, v5 sensor package design-gated on v4 behavior
   verification.

## Central thesis (operator, 2026-07-08) — SUPERSEDED 2026-08-02

> **Supersedence note (2026-08-02).** The operator released the epistemological-compiler
> framing as mis-scoped: making Phyriager function *as* a compiler of verified knowledge
> was a higher bar than the project needs, and it distorted the goal. Phyriager is now an
> openly-declared **bot assistant on a Minecraft server** — see `VISION.md` §1 and §9,
> which is the governing contract. **Engineering retained, justification dropped:** the FR
> gate, the catalog, the N1/N2/N3 growth cycle and the game-as-oracle discipline are
> unchanged and remain the paper's raw material. What is retired is the *label* and the
> claim built on it. The paragraph below is kept as the dated record of what was believed
> on 2026-07-08, not as a live thesis.
>
> The paper's frame, if one is written, now rests on what survived adversarial checking in
> `RESEARCH_SYNTHESIS.md`: the full-advancement-set scoping, the honesty frontier as a
> mechanical contract, the offline FR growth cycle, and the tiered router with measured
> envelopes. The new material this pivot adds — a network client where the *protocol*
> enforces the perception frontier, and a chat trust boundary — is stronger evidence for
> the honesty claim than the singleplayer arrangement it replaces.

The paper's frame: verify and document a Phyriad SIBLING PROJECT functioning as an
**epistemological compiler** — or the honest attempt at one: a rule-space (dogmas,
contracts, verification gates) under which orchestrated LLMs turn goals into
verified artifacts, with the GAME as the objective oracle. Phyriager is the first
full non-code-domain instance; every claim carries its verification level, and
'the attempt at one' is the honest fallback title if the loop does not close.
