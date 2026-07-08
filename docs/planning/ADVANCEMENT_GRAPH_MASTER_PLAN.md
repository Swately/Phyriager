# ADVANCEMENT_GRAPH_MASTER_PLAN — the complete goal DAG + producer set + cost selection

**Status:** **`shipping` (C++ side, 2026-07-08)** — P0–P8 built, supervisor-audited
first-hand, committed (`4f36d6d`…`dac32a7`); the LIVE-GAME smokes remain open (see
the game-gated list in each phase's agent report + the session close-out). Was
`designed` same-day. **Plan tier:** **Tier 1** (substantial,
multi-component; NO §1.1 qualifying risk: no GPU/new-concurrency/security paths, the
extractor and all read-backs are read-only, `plan()` stays single-thread on the brain
tick; the D-2 hot-path constraint is handled as a standard design constraint, §5).
**Companion:** [`ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES.md`](ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES.md).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).
**Provenance:** the vision research ([`../RESEARCH_SYNTHESIS.md`](../RESEARCH_SYNTHESIS.md),
run `wf_30940dd6-8d8`) + operator design decisions (2026-07-08 session): decompose every
goal to executable primitives in real time with a deterministic algorithm (not an LLM,
not a trained NN); ALL obtainment paths enumerated; best path selected by cost;
edit surface = data.

## §0 — Objective and why

The mission ([`../VISION.md`](../VISION.md)) is all **126 advancements** (Java 26.2,
[`../ADVANCEMENTS_DAG.md`](../ADVANCEMENTS_DAG.md)). The decomposition machine exists —
`WorldGraph::plan()` = `search::plan_backward` + counted demand resolver, zero-alloc,
deterministic, data-driven (`brain/include/voyager/WorldGraph.hpp`, verified first-hand)
— but today it covers:

- **Goals:** only item-goals, and `next_goal()` only walks the `story/*` line.
- **Producers:** only the vias in the current hand-curated data files; a thin cost
  layer (the MineBranch/MineDigDown risk pick) prices mining only.
- **Feedback:** the brain cannot observe advancement completion, and no persistent
  telemetry exists to learn measured costs from.

This plan closes those four gaps. It does NOT touch the perception ABI (zero mod
changes; the pending PERCEPTION_CONTRACT amendments are a separate, operator-gated
change).

## §1 — Design contract (the four subsystems)

1. **HARVEST — the game enumerates itself.** An offline extractor reads the version-
   exact game jar (the Prism instance) and emits data tables for: recipes of ALL
   types (crafting, smelting, blasting, smoking, campfire, stonecutting, smithing),
   loot tables of ALL classes (block drops + conditions, entity drops, structure
   chest loot, fishing, piglin bartering, cat gifts, archaeology), and item/block
   TAGS (`#logs` etc.). Loot-table weights/rolls/conditions are preserved — they are
   the exact base probabilities the cost layer consumes. Code-driven mechanics not
   present as jar data (villager trades, special interactions) enter via a wiki-
   harvested supplementary table, marked `source:"wiki"` per row. The long tail
   closes through the epistemological-compiler loop: an LLM proposes a missing via →
   the game oracle verifies it live → only then it enters the data (edit-cycle N2).
2. **GOAL VOCABULARY — beyond items.** The graph's goal nodes extend from item-goals
   to the advancement trigger classes: HaveItem(s), VisitBiome/Structure/Dimension,
   KillMob(species), StatusEffects(set), Ride, Breed(variant), Interact — with the
   literal member CHECKLISTS (54 biomes, ~41 hostile mobs, 11 cats, 9 wolves, ~40
   foods, ~26 breedables) as data files (to be harvested; the research did not
   collect them — declared gap).
3. **COST / ALTERNATIVE LAYER — all vias priced, best selected.** Every obtainment
   path is a producer edge. Base costs from harvested probabilities; **measured
   costs** from the telemetry log override/refine them per (primitive × context) —
   D-11: the system improves from verified data, not trained weights. The LLM
   tactical tier breaks ties only where costs cannot discriminate (the hook, not a
   dependency). A trained NN cost-estimator is explicitly OUT unless the measured
   table demonstrably fails (gate recorded here; D-11/D-12).
4. **READ-BACK + TELEMETRY — the loop closes.** Advancement completion read from
   `world/advancements/<uuid>.json` (vanilla ground truth, read-only; per-criterion
   schema must be verified first-hand BEFORE coding — flagged unverified by the
   research). Death ground truth from `world/stats/<uuid>.json` (`minecraft:killed_by`)
   — zero mod change. The append-only JSONL event log (the telemetry FR) records
   plans, primitives, outcomes, StuckSignal, LLM audit records — it feeds the
   measured-cost table and makes the three standing failure modes (night death, nav
   loop, descent stall) post-mortem diagnosable for the first time.
5. **ROUTE GRAPH — the spatial twin of the cost table (operator, 2026-07-08).**
   Repeated journeys stop re-exploring: a PERSISTENT waypoint-edge graph on top of
   the existing `LandmarkMemory` place-book. Successful traversals (from the
   telemetry) deposit/reinforce edges with measured cost (time, damage, deaths);
   macro-navigation runs the `search` pillar (Dijkstra/A*) over known routes and
   falls back to explore only when no route exists. Alternative routes coexist as
   edges — the measurement picks. Edges carry staleness/confidence (the world
   changes); a failed traversal demotes, never silently trusted forever.
6. **LESSONS — D-22 applied to the agent (operator, 2026-07-08).** A structured,
   context-keyed knowledge store distilled from the telemetry: what to do / not do
   per (routine × context), learned on death, on advancement, on stall-resolution.
   Write paths: (a) MEASURED lessons auto-derived from counters (no LLM — failure
   rate over threshold); (b) PROPOSED lessons written by the strategic tier's
   post-mortem over the telemetry timeline, always evidence-linked (event refs).
   Consumption: top-K relevant lessons injected into the tactical digest (bounded,
   key-retrieved — never a full dump). Compilation: measured lessons become cost
   data (S6) or routine parameters; structural ones become FR proposals (N2/N3).
   A lesson without linked evidence is a hypothesis, not knowledge — `proposed`
   until measurement promotes it.
7. **SUPERVISOR LOOP (T3) — the operator leaves the dispatch seat (operator,
   2026-07-08).** A daemon tails the telemetry and maintains (a) a rolling
   supervision digest (state, recent events, every lower-tier LLM decision with
   its input digest — the S5 `llm_call` records make the lower tiers fully
   observable by construction) and (b) an escalation INBOX with typed triggers
   (death streak, unresolved stall, milestone, budget events). T3 = the largest
   available LLM (a Claude session class), invoked scheduled or inbox-triggered,
   acting with full hands: lessons, data/cost edits, routine fixes, FRs, brain
   rebuild + hot-restart. Honest ceilings (VISION.md T3): invoked-not-resident
   (minutes-scale), budget-gated, and the operator retains the honesty veto +
   spend/commit authorization — those roles are NOT automated by this plan.

## §2 — Honest walls

- **Jar-data completeness is relative to the game's own data files** — code-driven
  mechanics need the wiki table; the wiki rows carry citation + `source` and are
  V2-level until oracle-verified in game.
- **26.x-era content** (post-knowledge-cutoff): mechanics verified only as wiki text;
  the oracle run is the real verification.
- **The `parent` DAG is display, not code locks** — chokepoints are practical.
  `next_goal()` therefore selects on cost/reachability, not on the display tree.
- **TIM-class advancements** (frame-precise: shield block, fireball deflect, mace
  smash…) need tier-0 reflex ROUTINES — out of this plan's scope (routine-catalog
  work, separate FRs). This plan only makes them *visible* as goals.
- **StatusEffects goals are unobservable until the potion-effects perception
  amendment ships** (PERCEPTION_CONTRACT §3.1, operator-gated). The goal nodes exist;
  the brain simply cannot *verify* them from perception until then (the advancements
  read-back partially compensates: the game says when the advancement fired).
- **Reading world saves while the game runs:** read-only, tolerate torn/partial JSON
  with retry-next-tick; never write.

## §3 — Frontier compliance

Rules ≠ perception ([`../PERCEPTION_CONTRACT.md`](../PERCEPTION_CONTRACT.md) §0):
recipes/loot/tags are PUBLIC game rules (wiki-equivalent knowledge; the existing
WorldGraph header draws this exact line). The advancements/stats JSON read-back is
the operator-visible progress screen's ground truth (TIER-A class). **This plan
requires ZERO mod recompilation** — no ABI bump, no amendment ceremony.

## §4 — Phases and gates

| Phase | Deliverable | Gate (verify first-hand) |
|---|---|---|
| **P0** | Harvest extractor (`tools/harvest/`) → versioned data tables from the jar | Counts printed vs jar file counts; spot-check ≥10 known items' vias vs wiki "Obtaining" sections; re-run idempotent |
| **P1** | Schema verification of `world/advancements/<uuid>.json` + `stats` on a real save | The parsed per-criterion structure documented from a REAL file of the running instance (closes the research gap) |
| **P2** | Goal vocabulary + checklists + all-126 goal table in WorldGraph | `voyager_worldmodel_test` extended: every advancement id resolves to a goal node; `next_goal()` returns a sane frontier on a fresh-spawn perception fixture |
| **P3** | Producer-edge expansion from P0 tables + base costs from probabilities | Plan oracle tests: N golden cases ("get wood in 5 vias", "iron pickaxe full chain") assert the enumerated via set + cost-ordering |
| **P4** | Telemetry JSONL (log + StuckSignal + LLM audit + per-routine counters) + path repoints (stale `G:/phyriad` defaults) | Log grows append-only during a mock run; a post-mortem script reconstructs a decision timeline; `mind.json` lands in the fork |
| **P5** | Measured-cost table fed from the log into `WeightFn` | A/B on MockWorld: after seeded failure history, `plan()` re-ranks vias accordingly (deterministic fixture) |
| **P6** | Route graph (persistent waypoint edges over LandmarkMemory + search-pillar macro-nav) | MockWorld fixture: the second trip to a known place replays the stored route (no re-explore); a seeded hazard raises the edge cost → the alternate route is chosen |
| **P7** | Lessons store (measured auto-derivation + post-mortem distillation + digest injection + compilation path) | Fixture death → a measured lesson appears → the next plan digest for that context contains it; a lesson without evidence refs is rejected by the loader |
| **P8** | Supervisor daemon + digest + escalation inbox (T3 consumption contract) | Daemon tails a live mock run and produces a correct digest; a seeded death-streak fires an inbox entry; a T3 session (manual first) reads inbox+timeline and round-trips one full act (lesson written / data edited / brain restarted) |

Order: P0 → P1 are independent (parallelizable); P2/P3 depend on P0; P5 depends on
P3+P4; P6 depends on P4 (+ LandmarkMemory, which ships); P7 depends on P4 (its
measured half needs no LLM; the post-mortem half needs the strategic-tier hookup);
P8 depends on P4 (the digest/inbox are derived views over the same log).

## §5 — Design constraints (not register-class risks)

- **D-2:** all harvest/load/parse work is COLD (build()/startup); `plan()` stays
  zero-alloc; the JSONL writer is buffered and flushes off the decision path (bounded
  ring → background flush or slow-cadence flush; never a blocking write inside the
  tick).
- **D-4:** new tables sized by explicit `kMax*` caps derived from harvested counts
  (with headroom), not growable containers.
- **D-13:** every producer edge carries provenance (`jar` / `wiki` / `llm-verified`);
  plan oracle tests assert vias against the game's own data, not memory.
- **D-16:** one harvest output set per game version, version-stamped; the brain
  refuses mixed-version tables (mirrors the ABI-guard philosophy).
