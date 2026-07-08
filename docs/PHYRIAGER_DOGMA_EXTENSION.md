# PHYRIAGER_DOGMA_EXTENSION.md — Phyriad's mandatory dogmas, extended into Phyriager

Phyriager is a **holon born of Phyriad** and therefore inherits **all** of Phyriad's
non-negotiable dogmas ([`docs/canon/DOGMA_SPECIFICATIONS.md`](../../../docs/canon/DOGMA_SPECIFICATIONS.md),
D-1…D-21). This file is the **individual extension**: for each mandatory dogma, how
it manifests and sharpens inside Phyriager's two-sided architecture (C++23 brain +
Java Fabric mod, joined by the grifo). It is the companion to
[`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md) (identity) the way `DOGMA_SPECIFICATIONS.md`
is the companion to Phyriad's `CANON.md`.

**Two-sided inheritance.** The **C++ brain** links Phyriad pillars and obeys the
dogmas *mechanically* (the lint/gates apply). The **Java mod** cannot link Phyriad
(different language/runtime), so it honors the **spirit** (no per-tick allocation,
fixed buffers, POD at the grifo). The dogmas that live at the *boundary* (D-8 POD,
D-16 single source) bind **both** sides — that is where the contract is.

**Overriding note.** Phyriager's **honesty contract** (perceive/act only as a real
player; nothing conjured; no omniscience) is the agent-scope **sharpening of D-13 +
D-14** and is the first law — it outranks every convenience below it. Each entry that
touches honesty says so.

Each entry: **Phyriad statement** (faithful 1-line) · **Phyriager extension**
(concrete: mechanism / side / pillar / file).

---

## I. Performance dogmas

**D-1 — Maximum performance is the point.**
*Phyriager:* the perceive→verify→cortex→plan→command loop has a tick budget; the
LLM is the ONE expensive step and is gated to low frequency (~1 Hz), never per-tick —
routines + the cortex run the 20 Hz motor cadence with no model call. "Surpass
Voyager" is the falsifiable design intent that justifies the effort, never an
achievement claim (ties D-14).

**D-2 — Zero allocation in the steady-state hot path.**
*Phyriager:* the brain tick allocates nothing — `RawPerception`/`RawCommand`,
`Expectation`/`Verdict`, the cortex `PheromoneChannel` are fixed PODs/arrays. The
mod's per-tick path (perception pack + `applyCommand` + craft FSM step) uses
pre-allocated direct `ByteBuffer`s, no per-tick `new`. The **LLM call is the labeled
cold path** (the one place latency is unbounded — and it is off the motor loop).

**D-3 — Lock-free hot path.**
*Phyriager:* the grifo is two **seqlock latest-value** SHM regions (lock-free read /
bounded-retry); the brain is single-threaded (no locks at all); `PheromoneChannel`
deposits/reads are lock-free relaxed atomics. No mutex anywhere on the loop.

**D-4 — Fixed-capacity, sized at start.**
*Phyriager:* every percept array is `kMax`-bounded — `vision[55]`, `inv[16]`,
`sounds[8]`, `entities[16]`; one active `Expectation`; the cortex grid is 64×64; the
routine/candidate tables (FR-3) are `std::array`. No growable container on either side.

**D-5 — HAL discipline.**
*Phyriager:* the C++ brain routes all atomics through `phyriad::hal::*` (the grifo
seam, `PheromoneChannel`'s `hal::stat_*`). Raw `memory_order` never appears in brain
code. The Java mod is outside HAL's language scope; the cross-process ordering it
relies on lives in the **native grifo** (`phyriager_grifo.cpp`) on top of `ipc`'s
HAL-correct seqlock — so the ordering is HAL-disciplined where it actually matters.

**D-6 — Cache awareness.**
*Phyriager:* `PheromoneChannel` is `alignas(hal::kDestructivePad)`. The brain is
single-threaded so most false-sharing is N/A, but any POD shared across the grifo
honors the boundary alignment.

**D-7 — `noexcept` boundary.**
*Phyriager:* `verify_tick`, `inventory_count`, the cortex APIs (`ingest`/`decay`/
`best_heading`), and `emit_action` are `noexcept`; failures use sentinels / `expected`
on cold paths (init/connect). The motor loop never throws.

**D-8 — POD-friendly boundaries.** *(boundary dogma — binds BOTH sides)*
*Phyriager:* **the grifo's load-bearing dogma.** `RawPerception` / `RawCommand` are
standard-layout, trivially-copyable, fixed-size; strings are `char[64]` (`say`), never
`std::string`; layout is recompile-versioned (clean break at `0.x`). The Java side
mirrors the exact byte layout (offsets in `applyCommand`). A POD-shape drift between
sides is the bug class D-16 guards.

---

## II. Scalability & coordination dogmas

**D-9 — Scalability across any topology.**
*Phyriager:* limited surface (one agent, one brain thread), but it hard-codes no core
counts; GPU/Ollama placement is config (`CUDA_VISIBLE_DEVICES`, the 4090). Honest
scope: this is a single-agent consumer, not a many-core scaling claim.

**D-10 — Stigmergic coordination, not central control.**
*Phyriager:* **central manifestation.** Phyriager IS a holarchy: Reflex / Routine /
Planner / Verifier coordinate through the shared `AgentBlackboard` by **weighted
arbitration** (`threat_urgency` vs `action_value`), never a central if-ladder. And
FR-PHYRIAGER-4's navigation is literally stigmergic — gradient-following over a
`PheromoneChannel` (deposit peril, sample the gradient), the canonical D-10 pattern,
not a central pathfinder.

**D-11 — Dynamic-first, static-minimal (measure, don't assume).**
*Phyriager:* the ~179 stuck/dig events-per-minute is a **measured** bottleneck that
motivates FR-4 — no nav optimization was added before the measurement justified it.
The honesty/efficiency mandate: if you can't measure the hot path, you can't claim
it's fast.

**D-12 — No speculative generality (YAGNI; check the substrate first).**
*Phyriager:* **canonical worked example = FR-PHYRIAGER-4.** Before inventing a
spatial-memory grid, we checked Phyriad and found `architecture::PheromoneChannel`
already ships it → reuse, no new primitive, no new FR at either scope. The
recursive-FR gate + the **bidirectional-scope rule** ([`PHYRIAGER_FR.md`](PHYRIAGER_FR.md)
intro) institutionalize this: check existing Phyriad primitives FIRST.

---

## III. Correctness & honesty dogmas

**D-13 — Correctness before speed.**
*Phyriager:* **sharpened into the honesty contract — Phyriager's FIRST LAW.**
Correctness-against-ground-truth means perception/action are honest (visible-only, no
X-ray, real input). The **Verifier holon (FR-1)** is the literal mechanism: it judges
each action's OUTCOME against honest perceived state (inventory/caps/vitals), never
against "I acted". A faster wrong (or dishonest) percept is worthless.

**D-14 — Honest benchmarks / no painted numbers.**
*Phyriager:* extended to **no painted SUCCESS.** Progress is measured against honest
caps via the Verifier, not asserted by the planner; the goal ladder advances only on
a *verified* `Success`. "Surpass Voyager" stays falsifiable design intent. A Sonnet
once hallucinated "the operator confirmed X" — attributed confirmations are never
trusted; the supervisor verifies. (Reporting follows `AGENT_PROTOCOL.md` §7:
*compiles* ≠ *validated*.)

**D-15 — Testing + sanitizers + perf-regression gate.**
*Phyriager:* the brain's `ctest -L voyager` (8/8) must pass before any FR is `Ready`;
the **live run with the operator is the agent's integration "sanitizer"** (the Java
facility is validated live, not by unit test). Honest gap stated per FR.

**D-16 — Single source of truth.** *(boundary dogma — binds BOTH sides)*
*Phyriager:* **`ShmChannels.hpp` is THE single source** for every cross-side fact —
block/item/caps categories, recipe ids, `RawPerception`/`RawCommand`. The Java
`categoryOf`/`itemCategory`/`applyCommand` mirror it; the goal↔expectation table lives
once beside `goal_for_progress`. The two real bugs this project caught (`item_cat`
mismatch, gather-ladder mismatch) were **D-16 violations** — a literal in one side
diverging from the other.

---

## IV. Consumption & portability dogmas

**D-17 — Comfort in consuming the artifacts (DX).**
*Phyriager:* the "consumer" is the **operator**. Low-friction entry =
`PHYRIAGER_HANDOFF.md` (one-screen state) → `PHYRIAGER_CANON.md` (identity) → FR docs;
the coordinated-restart protocol; honest, greppable brain digests (`SEE:` / `command #`
/ `VERIFIER` / the cortex `nav:` line). The right default with zero config: one
`/phyriager start`.

**D-18 — API duality: ergonomic *and* zero-alloc native.**
*Phyriager:* the planner's LLM **tool-call** interface is the ergonomic surface
(natural for the model); `emit_action → RawCommand` is the zero-alloc native path the
motor loop actually runs. Both exist; the hot path pays nothing for the ergonomic one.

**D-19 — Portability.**
*Phyriager:* the brain is C++23 cross-compiler (built with MinGW). **Honest limit:**
this consumer is Windows + Fabric-MC + a local-Ollama 4090 — it is NOT a
cross-platform portability claim, and is not framed as one. The grifo native dll is
the platform-specific seam.

---

## V. Resilience dogmas

**D-20 — Fault containment & graceful degradation.**
*Phyriager:* **headline manifestation = mod↔brain PROCESS ISOLATION.** A brain crash
does NOT crash Minecraft (separate processes joined only by SHM); the brain hot-reloads
without touching MC. The **Reflex holon** is in-loop survival fault-containment;
`/phyriager stop` is the graceful fallback (operator instantly regains control). The
§13 GPU **temporal-window gate** governs the one L3 risk (a future pixel/vision capture
on the same 4090) — measured + gated, never assumed.

---

## VI. Process dogmas

**D-21 — Documentation discipline.**
*Phyriager:* its docs follow the same lifecycle — `PHYRIAGER_CANON.md` (identity),
`PHYRIAGER_FR{,_IMPL}.md` (FR registry/impl), `PHYRIAGER_HANDOFF.md` (live checkpoint),
this file (dogma extension). Honesty framing preserved (status marked built / partial /
planned, never aspirational). `F:/phyriager` changes are logged in `SESSION_LOG.md`
(it is a separate repo, outside `G:/phyriad`'s INVENTORY + §9 signature scope — an open
question flagged to the operator).

---

## How to use this list

- **Building a Phyriager FR:** restate the applicable dogmas as the §0 checklist in
  `PHYRIAGER_FR_IMPL.md` and tick each (see FR-1 §0, FR-4 §4.0).
- **Reviewing a Phyriager change (Q4):** any dogma violation blocks it — and the
  **honesty contract** (the D-13/D-14 sharpening) is the one that gets the operator's
  veto first.
- **When a dogma seems not to apply** (e.g. D-9 topology on a single agent): say so
  explicitly and honestly, as the entries above do — do not pretend coverage.
