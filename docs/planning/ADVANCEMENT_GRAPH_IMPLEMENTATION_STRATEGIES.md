# ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES — per-strategy edit sites + validation

**Status:** `designed`. **Tier:** 1 (see the
[`MASTER_PLAN`](ADVANCEMENT_GRAPH_MASTER_PLAN.md) header for the classification).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).

**Anchoring discipline (FDP verifiable-reference mandate):** sites below are anchored
to SYMBOLS and files verified first-hand this session (`WorldGraph.hpp` read;
`ShmChannels.hpp` + mod audited by front 7 with file:line; telemetry audited by
front 8). Line numbers inside `.cpp` bodies NOT yet read are deliberately not cited —
the implementer greps the symbol. No fabricated references.

---

## S1 — Harvest extractor (`tools/harvest/`) — P0

New offline tool (Python, mirrors the existing `tools/` style): `harvest_jar.py`.

- **Input:** the Prism instance's version jar (path passed explicitly; no guessing).
  Jars are zip files; the data lives under `data/minecraft/` (`recipe/` or `recipes/`,
  `loot_table/` or `loot_tables/`, `tags/` — the exact folder names SHIFTED across
  versions; the tool must GLOB both spellings and print which it found — do not
  assume the 26.x layout, verify on the real jar first).
- **Output (versioned, into `brain/data/`):** `recipes_all_<ver>.json` (every recipe
  type, normalized to {result, count, type, ingredients[] (tag-or-item), station}),
  `loot_<class>_<ver>.json` per class (blocks/entities/chests/fishing/bartering/
  gifts/archaeology — preserving weights, rolls, conditions incl. silk-touch/tool),
  `tags_items_<ver>.json` + `tags_blocks_<ver>.json` (tag → members),
  `advancements_full_<ver>.json` (id, tab, parent, criteria triggers — the jar also
  ships `advancement/` data; harvest it rather than hand-copying the wiki table).
- **Supplementary:** `mechanics_wiki_<ver>.json` — hand/LLM-curated code-mechanics
  rows (villager trades, water+lava→obsidian, wither-rose…), each with `source:"wiki"`
  + citation URL; schema identical to producer rows so the loader is uniform.
- **Validation gate:** print per-category counts; assert non-zero for every expected
  class; spot-check ≥10 items' via-sets against wiki "Obtaining" sections; idempotent
  re-run produces byte-identical output (deterministic ordering).

## S2 — Save read-back (`brain/src/ProgressReader.cpp` NEW) — P1

**P1 recon DONE 2026-07-08 (supervisor-audited):** the real schema is documented
first-hand in [`../reference/SAVE_READBACK_SCHEMA.md`](../reference/SAVE_READBACK_SCHEMA.md)
with fixtures under `brain/tests/fixtures/`. CORRECTIONS the recon forced:

- **Real paths (26.1.2 save, verified):** `saves/<world>/players/advancements/<uuid>.json`
  + `players/stats/<uuid>.json` — nested under `players/`, NOT the `world/advancements/`
  shorthand this plan first assumed. Paths still supplied via config/env (instance-
  specific); the fork's live target: world `Phyriager`, single UUID `0b0c5cc9-…`.
- **Filter rule:** ~114/120 entries are `minecraft:recipes/*` unlock records
  (all done:true) — NOT mission advancements; filter by prefix.
- **Death ground truth is COMPOSITE:** `minecraft:custom.minecraft:deaths` = the
  total (verified 8); `minecraft:killed_by` = partial mob attribution only
  (verified: 1 entry for 8 deaths). Read both; never treat killed_by as the total.
- Parse per-criterion partials (verified format: criteria map → `"YYYY-MM-DD
  HH:MM:SS ±ZZZZ"` timestamps + `done` bool; real partial example in the doc).
- Read-only; tolerate torn/partial JSON (retry next poll; keep last good snapshot).
  Poll cadence: slow (1–5 s). Write timing: wholesale rewrite at save time
  (verified); instant-write-on-criterion NOT determined — the live smoke resolves it.
- Surface: `ProgressSnapshot { done_advancements(bitset over the version-exact goal
  set), per-criterion partials, deaths_total + killed_by tally }`.
- **Validation:** unit test against the captured fixtures (a REAL partial-progress
  save); a separate fresh-spawn fixture is still needed for P2's gate; live smoke =
  win one known advancement in-game and observe the bit flip.

## S3 — Goal vocabulary + checklists (WorldGraph extension) — P2

- `WorldGraph.hpp`: extend the goal surface — today `plan(p, goal_item_id, want)` and
  the `story/*`-only `next_goal()`. Add a `GoalSpec { kind, payload }` with kinds:
  `HaveItem, VisitBiome, VisitStructure, EnterDimension, KillMob, StatusEffects,
  Ride, Breed, Interact` (the capability classes of `../ADVANCEMENTS_DAG.md` map
  onto these). Item-goals keep the existing counted resolver; non-item goals resolve
  to their enabling item/nav prerequisites (e.g. KillMob→weapon chain + Hunt
  primitive; VisitBiome→travel primitive for nav/ExploreDrive).
- Checklist tables (from S1 harvest + wiki where the jar lacks them): biomes for
  Adventuring Time, hostile-mob roster, cat/wolf variants, foods, breedables — as
  data files consumed into fixed `kMax*` arrays (D-4).
- `next_goal()` generalizes: unsatisfied set = 126-bitset from S2 snapshot; frontier
  = cheapest reachable unsatisfied goal by `plan_backward_cost`.
- **Validation:** `voyager_worldmodel_test` extended — every advancement id → goal
  node; golden fresh-spawn fixture yields the early-tech ladder (the first-10 from
  the DAG doc) in cost order.

## S4 — Producer-edge expansion + base costs — P3

- WorldGraph's builder ingests the S1 tables: one producer edge per obtainment via,
  tag-nodes expanded (a recipe consuming `#logs` links the tag node; the tag node
  links every member — the "any wood" generalization is native).
- Edge provenance byte: `jar | wiki | llm_verified` (D-13).
- Base edge cost = f(expected attempts from loot weights/rolls, station/tool
  prerequisites, distance class) — the exact f is a design detail of the
  implementation session, but MUST be a pure function of table data (deterministic,
  testable).
- **Validation:** golden via-set tests ("wood: chop(tag #logs) + chest-loot +
  shipwreck…" — assert the enumerated set matches the harvested truth); cost-order
  sanity cases.

## S5 — Telemetry JSONL + path repoints — P4 (the telemetry FR)

- `brain/src/EventLog.cpp` (NEW): append-only JSONL, one event per line:
  `{tick, kind, payload}` — kinds: plan_emitted, primitive_started/finished(outcome),
  stuck(StuckSignal fields — level, StallReason, escalated_urg — TODAY COMPUTED AND
  DISCARDED per the front-8 audit), llm_call(tier, digest_in, decision_out),
  death(cause from S2), advancement_won(id).
- **D-2 discipline:** bounded in-memory ring buffer on the tick path; flush on a slow
  cadence / at size threshold via buffered write — never a blocking write inside the
  decision tick.
- Per-routine attempt/success counters derived from the log offline (a small
  `tools/telemetry_report.py`), not maintained as parallel truth (D-16).
- **Path repoints (Tier-0 bundled):** the stale `G:/phyriad/apps/voyager_agent/data`
  default in `WorldGraph::build()` (`WorldGraph.hpp` doc comment, verified) and the
  `mind.json` writer path (front-8 audit) → fork paths, both via one config point.
- **Validation:** mock-run produces a growing log; `telemetry_report.py` reconstructs
  a timeline; kill-the-brain mid-run loses at most the unflushed tail (declared,
  bounded).

## S6 — Measured-cost table → WeightFn — P5

- Offline aggregation (same report tool) emits `costs_measured_<ver>.json`:
  per (primitive × context-key) mean cost + failure rate + sample count.
- WorldGraph loads it (cold) and the `WeightFn` blends base cost with measured cost
  when sample count ≥ threshold (explicit, printed at build).
- The LLM tie-break hook: when top-2 via costs are within ε, `plan()` surfaces both
  in the digest for the tactical tier — a HOOK, no LLM dependency inside WorldGraph.
- **Validation:** deterministic A/B on MockWorld with a seeded failure history —
  `plan()` re-ranks vias; with an empty history, byte-identical to base-cost
  behavior (the no-data path stays inert).

## S7 — Route graph (`brain/src/RouteGraph.cpp` NEW) — P6

- Persistent waypoint-edge store keyed by `LandmarkMemory` place ids (C1 ships; the
  route graph adds EDGES). Edge payload: measured traversal cost (ticks), damage
  taken, deaths, use count, last-verified tick, confidence/staleness.
- Deposit/reinforce: on each completed macro-traversal, from the S5 telemetry events
  (primitive_started/finished with positions). Demote on failed traversal.
- Macro-nav: `search` pillar Dijkstra/A* over the route graph (D-12 — the pillar
  consumed again, no hand-rolled router); no route → fall through to the existing
  explore path. LocalNav keeps owning the per-tick step.
- Persistence: versioned file under the fork data dir, world-keyed (a route graph is
  per-world); fixed `kMax` nodes/edges (D-4); loaded cold.
- **Validation:** MockWorld fixture — trip A→B explores; second trip replays the
  stored route (assert no explore branch taken); seeded hazard on the route raises
  its cost → `plan` picks the alternate; staleness demotion on a failed edge.

## S8 — Lessons store (`brain/src/Lessons.cpp` NEW + data file) — P7

- Schema (JSONL rows): `{context_key (routine × dimension/biome/situation-class),
  verdict (do|dont|param-hint), text (short), evidence[] (telemetry event refs —
  MANDATORY), author (measured|tier2), status (proposed|measured), created_tick}`.
- Write path (a): measured auto-derivation — a small aggregator over the S5 log
  (failure-rate/death-cause thresholds) emits `measured` lessons deterministically.
- Write path (b): the strategic tier's post-mortem (on death / advancement / stall
  resolution) reads the reconstructed timeline and emits `proposed` lessons; the
  loader REJECTS rows without evidence refs (the honesty gate, testable).
- Read path: `top_k(context_key)` injected into the planner digest (bounded K,
  fixed-size buffers; never the full store).
- Compilation path: `measured` lessons feed S6 cost entries or routine parameters;
  structural lessons surface as FR candidates in the logbook (N2/N3) — a lesson is
  a waypoint toward data/code, not a terminal artifact.
- **Validation:** fixture death → measured lesson emitted → next digest for that
  context contains it; an evidence-less row is rejected by the loader; K-bound
  respected with an overfull store.

## S9 — Supervisor daemon + escalation inbox (`tools/supervisor_daemon.py` NEW) — P8

- A real resident process (Python; the brain stays untouched — the daemon is a
  READER of the S5 log, one-way): tails the JSONL, maintains:
  - `supervisor/DIGEST.json` (rolling): position/vitals/goal-stack snapshot, last-N
    events, per-tier LLM decisions (from the `llm_call` records — the lower tiers
    are observable by construction), advancement bitset, budget counters.
  - `supervisor/INBOX.jsonl` (append-only escalations): typed triggers —
    `death_streak(n, window)`, `stall_unresolved(StallReason, duration)`,
    `milestone(advancement_id)`, `budget_event`. Each entry carries the event refs
    needed to reconstruct the timeline without re-reading the whole log.
- **T3 consumption contract (the session side):** a Claude session (scheduled cron
  or operator-launched at first; inbox-triggered later) reads DIGEST + INBOX +
  the referenced timeline slices, then acts under the standing protocols: write a
  lesson (S8), edit data/costs (S6), fix a routine (FR cycle), rebuild + restart
  the brain (the game never restarts). Every T3 act lands in the log too (audit
  symmetry — the supervisor is as observable as the tiers below).
- **Ceilings coded honestly:** the daemon never launches paid sessions itself in
  P8 (trigger wiring to auto-launch is a follow-up gated by the operator's budget
  cap decision); minutes-scale reactivity declared; the operator's honesty veto +
  spend/commit authorization are OUT of the daemon's reach by design.
- **Validation:** mock run → digest correctness asserted against the log; seeded
  death-streak fires exactly one deduplicated inbox entry; a manual T3 session
  completes one full round-trip (read → diagnose → act → the act visible in the
  next digest).

## S10 — MotionSense (FG-adapted motion/contour perception; operator-ordered pre-launch, 2026-07-08)

**Adaptation, not transplant** (operator rule, [feedback-adapt-not-transplant]): the
FG's Sobel edge field + GME object/background separation re-derived for Phyriager's
regime — 384×216 @ ~5 Hz, CPU-only (no Vulkan), **known** camera rotation from
perception (yaw/pitch deltas at matching ticks) instead of GME estimation.

- `brain/{include/voyager/MotionSense.hpp, src/MotionSense.cpp}` + `voyager_motion_test`:
  per new frame.v1 seq — grayscale → Sobel edge field → rotation-compensated diff vs
  prev frame → threshold → connected-component clustering (fixed grid, D-4 caps) →
  regions {cx,cy (frame px), size, magnitude, mean dir}. Fixed buffers, zero-alloc
  steady state, noexcept, budget <2 ms/frame CPU.
- **Confidence gating (honest wall):** rotation is compensated exactly; TRANSLATION
  parallax is not — confidence scales down with self-motion speed (best when
  stationary; synergy with OBSERVE-DECIDE-COMMIT's stop-to-look). Emitted per region.
- **Telemetry:** new pinned kind `"motion"` d={n, regions:[{cx,cy,size,mag,dir,conf}]}
  (additive; daemon/report skip unknown kinds by design — extend both to display it).
- **Consumers:** telemetry (the operator's stated goal), the vision UI's "flow" slot
  + disagreement check (e): motion-region without a matching entity projection, and
  vice versa when stationary.
- **Gates:** synthetic frame-pair tests — pure-rotation pair ⇒ ZERO regions (the
  compensation gate); translated-blob pair ⇒ one region with correct centroid/dir;
  static pair ⇒ zero; budget measured and printed.

---

## Explicitly out of scope (tracked elsewhere)

- Perception amendments (potion effects, species, dimension…) — PERCEPTION_CONTRACT
  §3, operator-gated, ABI bump.
- TIM-class reflex routines (shield block, deflect…) — routine-catalog FRs.
- The LLM stack decision (A/B/C) and the frontier-tier budget — operator decisions
  pending (RESEARCH_SYNTHESIS §5).
