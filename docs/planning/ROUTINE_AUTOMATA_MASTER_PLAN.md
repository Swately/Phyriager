# ROUTINE_AUTOMATA_MASTER_PLAN — declarative routines as verifiable automata

**Plan tier:** **Tier 1** (substantial, architecture-touching). It becomes Tier 2 the moment a
routine can be authored at runtime by an LLM rather than reviewed offline by a human — that is an
untrusted-input path into the actuation layer (PLAN_TIER §1.1.3), and §7 records the trigger.
**Status:** `designed` — nothing built, nothing measured. **Deliberately NOT started:** the agent
has never run in the post-26.2 network-client architecture, and designing a routine layer on top of
a stack that has not been seen working would be building scaffolding for an unverified building.
**Origin:** [`../origins/automata_generator/`](../origins/automata_generator/) — the operator's
Teoría Computacional practice, and the honest account of what did and did not carry forward.
**Date:** 2026-08-05.

---

## §1 — The gap this closes

`VISION.md` §7 describes a three-level growth cycle:

- **N1 — composition (runtime):** the LLM combines existing catalog routines. No new code.
- **N2 — parametric generalization:** two same-shaped routines surface an FR → `mine(resource)`.
- **N3 — new routine:** a problem with no routine → FR → **offline implementation by an LLM
  session** → oracle verification → enters the catalog.

Between "combine what already exists" and "write C++ and rebuild the brain" there is nothing. A
routine that is *almost* expressible by composition but not quite has no cheap path: it waits for a
full N3 cycle. **A declarative routine format — emitted at runtime, validated mechanically,
executed without recompiling — is the missing middle.**

## §2 — Why an automaton, and why that reason is not the obvious one

The motivating intuition was ergonomic: a state machine is a shape an LLM can emit reliably. True,
but weak — an LLM can also emit code, which is what Voyager did.

**The load-bearing argument is verifiability.** `VISION.md`'s routine-admission gate requires that a
routine "consumes only the perception contract + emits only player actions + passes oracle
verification". Against generated code that is close to undecidable. Against a declarative automaton
it is a graph walk: enumerate the transitions, check every predicate reads only contract fields,
check every action is in the permitted primitive set. **Verifiable by construction**, statically,
before the routine ever runs.

That property is what makes this worth building. It should survive into whatever design wins §5.

## §3 — Why the DFA shape from the origin is wrong

Recorded so the origin is not mistaken for a blueprint:

| The practice | What a routine needs |
|---|---|
| Recognises — accepts or rejects a string | **Acts** — emits commands. A Mealy/Moore machine, output on transitions |
| Input is a linear tape of characters | Input is a **perception snapshot per tick** (231 rays, inventory, vitals, entities). Transitions are **predicates**, not character equality |
| Deterministic, total | Actions **fail**. Needs failure edges, per-state timeouts, honest abort |
| Runs to completion | Must be **preemptible** by the survival drives, or it fights the arbiter it lives under |

## §4 — The half that already exists

This is a generalisation, not an invention. `MotionScript` (MOVEMENT_CATALOG P0) already is this
pattern at movement scale, in its own words: *"ONE sequencer, N scripts-as-data"* — each script a
bounded sequence of POD steps; each step carrying **a mandatory timeout**, the `RawCommand` fields
it owns via a field mask, and **enter / success / honest-abort gates that are predicates over
honest perception**. A failed gate ends the script `Aborted`, releases the fields it drove, and
reports the outcome to telemetry.

Timeout-per-step, predicate gates, honest abort, field ownership, telemetry — the hard parts of the
contract are already designed and shipping. **The work is widening that from movement techniques to
general routines**, not starting a layer.

Corollary constraint: the routine layer MUST NOT duplicate `WorldGraph` or the `search` pillar.
Planning *what* to obtain is theirs; a routine expresses *how* to carry out a bounded behaviour.

## §5 — What must be decided before building (the design search)

This is a long-lived architectural choice and it MUST go through
`ARCHITECTURE_ANALYSIS_PROTOCOL`, not a preference. The candidates and their honest tension:

- **Hierarchical state machine** — closest to MotionScript, easiest to verify statically. Flat FSMs
  are known to explode combinatorially in transitions; hierarchy is the standard mitigation.
- **Behaviour tree** — the game-AI default precisely because of that explosion; composable and
  preemption-friendly. Harder to verify exhaustively, and a second control paradigm alongside the
  existing drives/arbiter.
- **GOAP** — overlaps heavily with `WorldGraph` + `search`, which already do goal decomposition.
  Presumptively redundant; the analysis should say so or say why not.

Prior art is real here and MUST be surveyed first-hand rather than recalled: Voyager's runtime
code-generation, behaviour trees in game AI, and the failure literature on flat FSMs.

## §6 — Phases (indicative; the §5 search may reshape them)

- **P0 — the format.** A POD routine schema + the static validator. The validator is the point:
  it is the admission gate, and it lands before any executor.
- **P1 — the executor.** Generalise the MotionScript sequencer to routine scale, preemptible by
  the drives, honest abort preserved.
- **P2 — the catalog.** Load, register, select; wire to FR-3's catalog-based agency.
- **P3 — authoring.** A routine authored offline by an LLM session, validated, run, oracle-verified.
- **P4 — runtime authoring.** The LLM emits a routine mid-session. **This is the Tier-2 line.**

## §7 — Tier-2 elevation trigger

The moment a routine can be authored **at runtime from a source that is not a reviewed human**, it
becomes a security change: chat, or an LLM acting on chat, would reach the actuation layer through
a new path. At that point this plan grows a RISK_REGISTER and inherits the trust boundary of
`VISION.md` §5. Do not cross P4 without it.

## §8 — What this plan does not claim

It does not claim the design is settled — §5 is a search that has not been run. It does not claim
the gap is urgent: N1 and N3 both work today, and the cost of the missing middle has never been
measured. It does not claim MotionScript generalises cleanly; that is a hypothesis its own author
would have to test. And it is explicitly sequenced **after** the agent has been seen running in the
26.2 network-client architecture, because a routine layer over an unverified stack is scaffolding
for a building nobody has watched stand up.
