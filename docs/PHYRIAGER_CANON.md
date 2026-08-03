# PHYRIAGER_CANON.md — Phyriager subsystem canons

Phyriager is an autonomous, HONEST Minecraft agent (**MC 26.2** Fabric, Mojmap)
built on Phyriad's dogmas and protocols. It earns its own identity layer — this
file — the analog of Phyriad's `CANON.md`, scoped to Phyriager.

> **Amendment 2026-08-02.** Two things in this opener were stale and are corrected
> above. (1) *"a holon born of Phyriad … its fleet is itself a holarchy"* — the
> holonic framing was RELEASED on 2026-07-08 (`VISION.md`): engineering retained,
> justification dropped. Code identifiers (`ReflexHolon`, `AgentBlackboard`, …) stay
> as-is; renaming flips no gate. (2) The version target moved **26.1.2 → 26.2**;
> version-pinned statements in the pillar canons below have NOT been re-verified
> against the 26.2 jar and MUST be treated as stale until they are.
>
> The governing document for the mission, the honesty frontier and the chat trust
> boundary is [`VISION.md`](VISION.md). Where this file and VISION disagree, VISION
> wins; where this file and the code disagree, the canon wins and the code is the bug.

It exists so a contributor (human, weak AI, strong AI) can answer two questions
without reading source:

1. _Which subsystem owns problem X?_ — pick the pillar whose canon covers it.
2. _Does this feature belong in pillar X, or is it consumer/glue code?_ — if it
   falls outside the canon, it does not enter the pillar.

A Phyriager pillar canon is a one-line problem statement + the contract for
**side** (mod / brain / both), **deps**, **consumers**, **non-goals**, the
**honesty contract**, and **status** (honest: built / partial / planned + key
files). When a canon and the code disagree, the canon wins and the code is the bug.

Companion docs (the rest of the contract):
- [`PHYRIAGER_HANDOFF.md`](PHYRIAGER_HANDOFF.md) — live checkpoint (what's built,
  the open frontier, restart protocol, build/run/validate).
- [`PHYRIAGER_FR.md`](PHYRIAGER_FR.md) + [`PHYRIAGER_FR_IMPL.md`](PHYRIAGER_FR_IMPL.md)
  — the FR registry (*what/why*) + impl (*how*). This file is the **identity**
  layer; the FR docs are the **change** layer.
- [`PHYRIAGER_DOGMA_EXTENSION.md`](PHYRIAGER_DOGMA_EXTENSION.md) — the **mandatory
  dogma** layer: each of Phyriad's 21 dogmas (D-1…D-21) individually extended into
  Phyriager (the companion to this file the way `DOGMA_SPECIFICATIONS.md` is to
  Phyriad's `CANON.md`).

Status: `0.1.0-experimental`. Canons evolve, never silently — a canon change
updates this file AND the affected code in the same change.

---

## The honesty contract (overriding; operator-enforced)

This is Phyriager's first law — it outranks every other principle below. It is the
Phyriager-scope expression of Phyriad's correctness-before-speed dogma (D-13).

**EVERYTHING organic. The agent perceives only what a real player perceives, and
acts only through real input / real game mechanics / accepted facilities.**

- **No conjuring.** No blocks from nothing, no items materialized into inventory.
  You must HAVE the inputs; the game decides the outputs.
- **No omniscience.** Perception is line-of-sight, FOV-limited, light-gated. No
  X-ray, no reading mob health/aggro, no full-world map. What is not perceived is
  *unknown* (fog of war) — the agent must move/look to learn it.
- **Real actuation.** Commands become the game's own controller input (full
  physics). No teleports, no position hacks.
- **Accepted facilities** (mod-side work done on the agent's behalf) are the ONLY
  exception, and each is explicitly enumerated + operator-vetoed: perception-gather,
  input-actuation, and the programmatic-but-real recipe + placement. A new facility
  is a Phyriad-level (CANON) honesty decision — surfaced for veto, never decided
  unilaterally by Phyriager.

Every honesty decision is surfaced to the operator (the "Phyriad holon") for review.

---

## Composition principles (Phyriager-scope)

The rules that make "pick the subsystem you need" work, inheriting Phyriad's
[composition principles](../../../CANON.md#composition-principles).

1. **Dependency direction is Phyriager → Phyriad, never the reverse.** A Phyriager
   pillar may *use* (never modify) Phyriad pillar APIs. Internally, deps are
   unidirectional: Substrate ← Perception ← Cognition ← Action ← Progression
   (an arrow means "may read/depend on"; cycles are forbidden).
2. **The mod owns NO decision logic; the brain owns NO world access beyond the
   grifo.** The Fabric mod is a thin honest data tap + actuator. The C++ brain
   decides. The ONLY channel between them is the grifo contract. Neither reaches
   around it.
3. **Single-source contract.** Every brain↔mod category, POD, or recipe id is
   declared ONCE in `ShmChannels.hpp` and mirrored by the Java side. A literal in
   one side and a different literal in the other is the bug that has bitten twice
   (item_cat, gather ladder). Never a magic number in a consumer.
4. **Visible-only perception, with honest memory.** Any spatial reasoning
   (affordances, cost-field, pathfinding) operates over **perceived** cells plus a
   **decaying egocentric memory** of recently-seen cells — never over the server's
   full block grid. That distinction is the line between honest navigation and the
   retired X-ray.
5. **Zero-alloc, fixed-capacity hot path.** The brain tick (perceive → verify →
   plan → command) and the mod's per-tick path allocate nothing in steady state;
   working state is fixed PODs / fixed arrays (Phyriad D-2/D-4/D-7). The LLM call
   is the one cold, expensive step — gated to low frequency, never per-tick.
6. **Holons coordinate through the blackboard, never by direct calls.** Reflex,
   Routine, Planner, Verifier publish/read the `AgentBlackboard`; arbitration is
   weighted, not hardcoded precedence (Phyriad stigmergy/architecture pattern).
7. **The FR gate applies recursively.** A capability generalizable across N
   Phyriager goals is a Phyriager FR (documented in `PHYRIAGER_FR{,_IMPL}.md`),
   NOT a Phyriad `docs/canon/` FR — it would fail Q1 at Phyriad scope (1 consumer)
   and bloat the substrate-of-substrates.
8. **Brain agency + transparency (the agency contract).** No behavior runs
   *un-analyzed* or *un-announced*.
   - **(a) Agency:** every deliberate capability — routine, tool, craft, gather,
     navigate — is one the BRAIN *selects from the `catalog` at will*, not a
     hardcoded heuristic that fires behind its back or silently pre-empts it. The
     Reflex (involuntary survival) is the only exception, and it *announces* its
     override. A capable LLM choosing among catalog-registered routines (the brain
     sets the active routine at low frequency; the routine runs fluidly) is how the
     brain gains motor reliability WITHOUT the per-tick LLM cost.
   - **(b) Transparency:** every action narrates WHAT it does and WHY
     (`RawCommand.say`) — including today's silent infrastructure (goal-ladder
     transitions, cortex routing decisions, verifier verdicts). A behavior the human
     cannot watch the brain *choose* + *narrate* is **agency dishonesty**: the human
     believes the LLM drives while C++ heuristics actually do. This is the agency
     facet of the honesty contract.
   Formalized by **FR-PHYRIAGER-3** (the Routine library + `catalog` registration);
   the narration pass is its first slice, achievable now; full brain-selectable
   routines mature once the brain can SEE (FR-PHYRIAGER-5, Vista-2).

---

## Dependency direction (allowed edges only)

```
Phyriad (ipc / architecture / schema / hal / catalog…)   ← used, never modified
  ▲
  │
grifo            (the SHM contract — the boundary)
  ▲
Perception       sight · hearing · proprioception        (mod writes honest input → brain interprets)
  ▲
Cognition        blackboard · reflex · routine · planner · verifier
  ▲
Action           actuation · facilities
  ▲
Progression      progression (goal ladder + gather drive)
```

An arrow means "the upper tier may depend on the lower". Edges not shown are
forbidden; if you need one, that is a canon discussion, not an `#include`.

---

## Tier 0 — Substrate

### `grifo`

**Canon.** The two latest-value SHM regions (seqlock) that are the ONLY channel
between mod and brain, plus the single-source contract that both sides mirror.
**Side.** both (mod writes perception / reads command; brain reads perception /
writes command).
**Deps.** Phyriad `ipc` (ShmRegion) / `architecture`. No Phyriager deps (it is the
floor).
**Consumed by.** every Phyriager pillar — perception publishes through it, action
commands through it.
**Non-goals.** any decision logic; any perception/actuation semantics (those are
the upper tiers); cross-process RPC beyond latest-value publish/observe.
**Honesty contract.** It is a transport, not a sense — it carries only what the
perception pillars honestly produce. It must never expose a field the agent could
not legitimately perceive (the place a future X-ray would sneak back in).
**Status.** **Built.** `perception.v1` + `command.v1`; contract
`apps/voyager_agent/include/voyager/ShmChannels.hpp` (block/item/caps categories,
`RawPerception`, `RawCommand`, recipe ids). Native adapter
`F:/phyriager/native/src/phyriager_grifo.cpp`; Java bridge
`F:/phyriager/.../bridge/VoyagerBridge.java`.

---

## Tier 1 — Perception (the senses)

The honest sensory intake. The mod produces only what a real player perceives; the
brain interprets it. Senses with no real Minecraft analog (**Gusto / Olfato**) are
out of scope by the honesty contract — there is nothing honest to sense.

### `sight` (Vista) — the 3-layer eye

**Canon.** Turn honest visual input into a *structured spatial model the agent can
decide over*. Vision is NOT one process; like a human it is three layers:

1. **Sensation** — the raw visual field. Today: a server-side FOV ray fan
   (depth + block category per direction). Later (deferred): real rendered pixels.
   *This layer is the least important — it is interchangeable.*
2. **Perception / "visual cortex"** — the missing piece, and the heart of this
   pillar. From the sensation it computes, **limited to what is visible plus a
   decaying egocentric memory of recently-seen cells**: per-cell affordances
   (walkable / step-up / drop-hazard / hazard: lava·water·fire·mob / reachable
   target) and a **local cost-field + pathfinding** (route AROUND obstacles toward
   the goal; dig-out is last resort). This is what a human's spatial cognition
   produces automatically and what the LLM cannot.
3. **Cognition** — NOT in this pillar. The planner (Tier 2) consumes the affordance
   model and *chooses* among surfaced options; it never path-finds from scratch.

**Side.** both — sensation in the mod (raycast / future capture); the cortex in the
brain.
**Deps.** `grifo`; (future Vista-2) Phyriad-adjacent capture. No dep on Cognition.
**Consumed by.** `planner` (affordances → decision), `reflex` (hazards → survival
override), `routine` (motor primitives consume the cost-field), `progression`
(reachable targets).
**Non-goals.** deciding *what* to do (that is cognition); pixel rendering itself;
any reasoning over non-visible cells.
**Honesty contract (the line that keeps it honest).** The cortex runs ONLY over
perceived cells + decaying memory of seen cells — **NEVER** A* over the server's
full grid. Out-of-view is unknown; learning it requires active vision (turn the
head) or movement. A naive "A* over the world" is the retired X-ray and is vetoed.
**Status.**
- **Built:** Sensation — the FOV fan (`castVision`/`castVisionRay` in
  `F:/phyriager/.../Voyager.java`, 55 rays, ±55°H/±35°V, 96-block range, ~5 Hz);
  visible-entity gating (FOV cone + line-of-sight + darkness); active vision (smooth
  gaze + scan in `client/PhyriagerClient.java`); the brain digest
  (`build_observation_from_raw`, `update_seen_resource` in `src/ShmDataTap.cpp`).
- **PLANNED (next FR — this is the reframed frontier #1):** the **perception
  cortex** — the decaying egocentric spatial memory + per-cell affordances + local
  cost-field pathfinding. Resolves the live thrashing (~179 stuck/dig-out events
  per minute) by giving the agent *real* navigation. Phases:
  - **Vista-1 — the cortex on the existing fan (FR-PHYRIAGER-4, built).** Egocentric
    decaying memory grid (only seen cells) + affordance classification + cost-field +
    lowest-cost direction; dig-out demoted to a `boxed_in` fallback. Cheap, honest, no
    GPU/VLM. *As-built gap (live-measured): the cortex heading is wired into explore only,
    not the gather/goto-resource branch — see FR-4 §4 as-built note.*
  - **Vista-2 — real-pixel vision (FR-PHYRIAGER-5, designed in depth).** Real frames
    (in-engine FBO/PBO readback ▸ a `frame.v1` `ipc::ShmRegion` ▸ a `FrameAnalysis` seam)
    as the slow visual "what" stream beside the fan/cortex "where" stream. Justified by
    live evidence that the fan is too coarse (chop-fail, water-walking). Transport reuses
    `ipc::ShmRegion` (no new Phyriad primitive — D-12); a bulk/media-channel Phyriad FR is
    a **measurement-gated** candidate (FR-5 §5.5). Compute placement gated by §13 (the 4090
    is MC-saturated — measured 2026-05-30; the planner already moved to the free 1080 Ti).

### `hearing` (Escucha)

**Canon.** Turn audible game events into directional sound percepts.
**Side.** both — a `SubtitleOverlay` mixin captures subtitles (the honest "what is
audible") in the mod; the brain renders them as bearings.
**Deps.** `grifo`. No dep on Cognition.
**Consumed by.** `reflex` (a Creeper hiss behind → survival), `planner` (ambient
context).
**Non-goals.** hearing what produces no subtitle (silent = unheard); locating a
source more precisely than the subtitle system honestly allows.
**Honesty contract.** Only subtitled sounds are "heard" — exactly the human's
audible set. Bearings (F/R/L/B) are derived from the subtitle position, not from
entity ground truth.
**Status.** **Built.** `client/mixin/SubtitleCaptureMixin.java` →
`PhyriagerSound.java` → `sounds[]` → `heard:[Cow-moos@F8, Creeper-hisses@B3!]`.

### `proprioception` (Tacto + body state)

**Canon.** The body senses: HUD vitals + contact/impact — what the player reads off
their own screen and feels. Folds in **Gusto** as the only honest taste analog
(food/saturation rising when eating); **Olfato** has no analog and is excluded.
**Side.** both — `packVitals` in the mod; `RawVitals` consumed by the brain.
**Deps.** `grifo`. No dep on Cognition.
**Consumed by.** `reflex` (low health / drowning / on-fire → survival), `verifier`
(food rose = ate; durability), `planner` (held item, on-ground, in-water).
**Non-goals.** any sense not on the player's own HUD/feedback; reading other
entities' vitals.
**Honesty contract.** Only the player's own HUD/proprioceptive state (health, food,
air, velocity, fall distance, on-fire, held-item durability, in-water/on-ground).
**Status.** **Built (vitals); PARTIAL (touch).** `packVitals` ships health, food,
air, armor, velocity, fall, on-fire, held-item category/durability. Discrete
*touch* events (took-damage, collided, broke-a-block-contact) are not yet
first-class percepts — a candidate refinement.

---

## Tier 2 — Cognition (the holonic fleet)

The fleet that decides, coordinated on a shared mind by weighted arbitration:
**Reflex (survival) < Routine (muscle memory) < Planner (deliberate LLM)**, with a
Verifier closing the feedback loop. Reflex overrides the planner ONLY when
`threat_urgency > action_value` — life always wins, but a worthwhile act endures a
safe nuisance.

### `blackboard`

**Canon.** The shared mind: the channels the holons publish/read (threat,
expectation, verdict, goal, active routine) + the weighted-arbitration weights
that resolve who drives the body each tick.
**Side.** brain.
**Deps.** `grifo` (reads perception); Phyriad `architecture` (blackboard pattern).
**Consumed by.** every cognition holon + `actuation` (reads the winning command).
**Non-goals.** holding any decision policy itself (it is the medium, not the mind);
direct holon-to-holon calls.
**Status.** **Built.** `include/voyager/AgentBlackboard.hpp` (`namespace arb`
weights + threat/expectation/verdict channel).

### `reflex`

**Canon.** Involuntary survival reactions: time-escalating stuck-escape, water /
drowning handling, the dig-out wedge. Lowest, fastest layer.
**Side.** brain. **Deps.** `blackboard`, `sight`, `proprioception`.
**Consumed by.** arbitration (overrides planner on urgency).
**Non-goals.** goal pursuit; deliberation; navigation policy (dig-out is a
last-resort escape, NOT the navigator — that is `sight`'s cost-field).
**Status.** **Built.** `ReflexHolon.{hpp,cpp}`. (When `sight`'s cost-field lands,
dig-out demotes to fallback.)

### `routine`

**Canon.** Muscle memory: parameterized deterministic in-brain behaviors (tiny
FSMs, no LLM per step) over shared motor primitives (`jump_block`, `pillar_up`,
`bridge`, `step_up_down`, `swim_up`) + task routines (`chop_tree`, `collect_drops`,
`craft_at_table`, `mine_resource`, `eat`, `flee`, `shelter`) + an n-gram pattern
miner that promotes repeated sequences to named routines.
**Side.** brain. **Deps.** `blackboard`, `sight` (motor primitives consume the
cost-field), `actuation`.
**Consumed by.** arbitration (mid layer between reflex and planner).
**Non-goals.** deciding the high-level goal (that is `planner`/`progression`);
per-step LLM deliberation (the whole point is to avoid it).
**Status.** **PLANNED (FR-PHYRIAGER-3).** Only slice 1 (generalized brain-owned
gather) exists, inline in `ShmDataTap.cpp`; the formal routine layer + primitives +
miner are the largest pending cognition FR.

### `planner`

**Canon.** Deliberate, low-frequency reasoning: the local LLM (qwen3:14b via
Ollama) consumes the honest observation + affordances + verdict and chooses the
goal/target/active routine. The slow, general, expensive layer.
**Side.** brain. **Deps.** `blackboard`, all of Perception, `verifier`.
**Consumed by.** arbitration (top layer); `routine`/`progression` (sets active
routine + target).
**Non-goals.** per-tick motor control (that is `routine`); path-finding from scratch
(that is `sight`'s cortex — the planner picks among surfaced affordances).
**Honesty contract.** The LLM is *cognition only* — it reasons over honest percepts;
it never receives ground-truth it could not perceive.
**Status.** **Built.** `VoyagerPlannerLogic.{hpp,cpp}` (tool-call loop; qwen3 native
JSON-object args parser).

### `verifier`

**Canon.** Close `analysis → work → feedback → analysis`: verify the OUTCOME of each
committed action against honest perceived state (inventory / caps / vitals), with a
watchdog. The goal ladder advances only on verified `Success`; a fruitless action
times out to `Fail` and triggers re-planning.
**Side.** brain. **Deps.** `blackboard`, Perception.
**Consumed by.** `progression` (advance only on Success), `planner` (re-plan on Fail).
**Non-goals.** deciding the next goal (it judges outcomes, it does not pick aims);
attributing authorship (inventory = what I achieved; ground items = where to walk).
**Status.** **Built (FR-PHYRIAGER-1).** `VerifierHolon.{hpp,cpp}`; each verdict
consumes (re-baseline + re-arm watchdog).

---

## Tier 3 — Action

### `actuation`

**Canon.** Translate the winning command into the game's own controller input —
the motor cortex. `emit_action` (brain) maps a chosen GameAction → `RawCommand`;
the mod applies it as REAL input (full physics).
**Side.** both — `emit_action` (brain) / `applyCommand` + the client input driver
(mod).
**Deps.** `grifo`, `blackboard`. **Consumed by.** the game (via real input).
**Non-goals.** deciding the action (Cognition); position hacks / teleports of any
kind.
**Honesty contract.** Only real input the game's controller accepts: movement keys,
look, attack, use. No `setPos`, no velocity injection beyond what input produces.
**Status.** **Built.** `emit_action` (`src/ShmDataTap.cpp`) → `RawCommand`;
`applyCommand` (`Voyager.java`) → shared input; `client/PhyriagerClient.java` drives
real keys (`KeyMapping.setDown`) + smooth gaze.

### `facilities`

**Canon.** Mod-side operations performed on the agent's behalf under the honesty
contract — the enumerated, operator-vetoed exceptions to "only raw input": the
organic recipe-execution facility (real `CraftingMenu` + recipe-book placement +
shift-take, nothing conjured), perception-gather, drop-collect.
**Side.** mod. **Deps.** `grifo`, `actuation`.
**Consumed by.** `progression` (crafting rungs), `routine` (`craft_at_table`).
**Non-goals.** any facility not explicitly accepted; conjuring items/blocks; hiding
a shortcut behind "facility" (each is surfaced for veto).
**Honesty contract.** A facility must consume real inputs and produce real game
outputs through real game code. The 3×3 craft drives the real table `CraftingMenu`
(now over multiple ticks so the open is client-VISIBLE — handoff #0). A new facility
is a Phyriad-level honesty decision.
**Status.** **Built (FR-PHYRIAGER-2), one fix pending live validation.** Organic
crafting `tryCraft` + the multi-tick visible craft FSM (`armCraft3x3`/`stepCraftFsm`
in `Voyager.java`); gather + drop-collect in `ShmDataTap.cpp`. Known open items:
table-accounting (placed table not counted) + ladder non-monotonicity (handoff
frontier #2/#3).

---

## Tier 4 — Progression

### `progression`

**Canon.** The drive: the early-tech-tree goal ladder + the gather selection that
decides *what to pursue next* from honest caps, and feeds the planner/routine
selector + the verifier's expectations.
**Side.** brain. **Deps.** `blackboard`, `verifier`, all lower tiers.
**Consumed by.** `planner` (the aim), `routine` (active routine + target), `verifier`
(the expectation per rung).
**Non-goals.** executing the steps (lower tiers); long-horizon strategy beyond the
early tree (v1 is GET WOOD → planks → table → wooden pickaxe → mine stone → stone
tools).
**Status.** **Built, with known non-monotonicity.** `goal_for_progress` +
`gather_for_progress` (`src/phyriager_brain.cpp`), single-source D-16 table. The
ladder regresses when a consumable (planks/table) is consumed (frontier #3) — a
smarter ladder / routine selector is pending.

---

## Cross-cutting rules

- **Dogma inheritance.** Phyriager obeys **all 21** of Phyriad's dogmas
  ([`DOGMA_SPECIFICATIONS.md`](../../../docs/canon/DOGMA_SPECIFICATIONS.md), D-1…D-21);
  the individual per-dogma extension into Phyriager lives in
  [`PHYRIAGER_DOGMA_EXTENSION.md`](PHYRIAGER_DOGMA_EXTENSION.md). The subset that bites
  most in agent code: D-2 zero-alloc tick, D-4 fixed-capacity, D-8/D-16 the grifo POD
  single-source, D-10 stigmergic (blackboard + cortex), D-12 reuse-don't-reinvent,
  D-13/D-14 sharpened into the honesty contract, D-20 the mod↔brain process isolation.
  The C++ brain links Phyriad pillars and obeys mechanically; the Java mod honors the
  *spirit* (no per-tick alloc, fixed buffers, POD at the grifo) though it links none.
- **Coordinated-restart protocol.** Contract size change → operator relaunches
  runClient + rebuild dll + brain. Java-only same-contract → relaunch runClient
  (+ brain re-attach). Brain-only → kill + rebuild + relaunch brain. Full detail in
  [`PHYRIAGER_HANDOFF.md`](PHYRIAGER_HANDOFF.md).
- **`F:/phyriager` is a separate repo.** It is NOT under `G:/phyriad`'s
  `INVENTORY.md` or the §9 authorship-signature scope (an open question flagged to
  the operator). Changes to `F:/` are registered in
  [`SESSION_LOG.md`](../../../SESSION_LOG.md).
- **Honesty review.** Every honesty decision (a new facility, a perception that
  edges toward ground truth) is surfaced to the operator before adoption — never
  decided unilaterally.

---

## Adding a new Phyriager pillar / capability

Before adding a subsystem, answer in writing (the recursive FR gate Q1–Q8 of
[`FEATURE_REQUEST_PROCEDURE.md`](../../../docs/canon/FEATURE_REQUEST_PROCEDURE.md)),
plus the two Phyriager-specific checks:

1. **Honesty.** Does it perceive/act only as a real player could? If it needs a new
   facility, that is an operator-vetoed honesty decision — surface it.
2. **Side + boundary.** Which side(s)? Does it keep the mod decision-free and the
   brain world-blind beyond the grifo? Does every cross-side value live once in
   `ShmChannels.hpp`?

A new pillar enters this file in the same change as its first code. No canon entry,
no pillar.
