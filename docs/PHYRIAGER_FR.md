# Phyriager Feature Requests — holon-substrate registry

Status: `0.1.0-experimental`. This is **Phyriager's own** FR registry (the *what
and why*), separate from Phyriad's pillar FRs in `docs/canon/`. Companion impl
doc: [`PHYRIAGER_FR_IMPL.md`](PHYRIAGER_FR_IMPL.md) (the *how*).

> **[Identity note 2026-07-08 — the holonic justification is RELEASED.]** The
> operator dropped the holonic framing (see [`VISION.md`](VISION.md) identity
> note; mirror of Phyriad's 2026-07-02 pivot). The "holon-substrate / the fleet
> is a holarchy" language below is retained as the historical framing; the FR
> GATE MECHANICS (the two-scope Q1 rule, the recursive procedure) never depended
> on the ontology and remain fully in force. Read "holon" below as "decision
> module"; no design decision is justified "because holonic" from this date.

## Why Phyriager owns these (and Phyriad must not)

Phyriager is a **consumer** of Phyriad built entirely on its dogmas + protocols,
and its fleet (Reflex / Planner / Verifier … holons coordinating one body through
an `AgentBlackboard`) is itself a **holarchy**. So growing that fleet follows the
**same** [`FEATURE_REQUEST_PROCEDURE.md`](../../../docs/canon/FEATURE_REQUEST_PROCEDURE.md)
gate — the procedure is explicitly *contributor- and scope-agnostic* — applied
**recursively** to Phyriager's holon substrate.

The scope at which `Q1` (generalizable) is judged is what decides the home:

- **At Phyriad's scope** a capability like outcome-verification has **one**
  consumer (Phyriager) → it **fails Q1** and would only bloat Phyriad, the
  *substrate of substrates*, which must stay lean. **Not a Phyriad FR.**
- **At Phyriager's scope** the same capability serves **N** of its goals →
  it **passes Q1**. **It is a Phyriager FR**, lifted into Phyriager's holon
  substrate, documented here.

This keeps every project's holon-substrate FRs with the project (file comfort +
no "holon collision" as more Phyriad consumers appear), and Phyriad's `docs/canon/`
reserved for genuine substrate primitives.

> Dependency direction is always Phyriager → Phyriad, never the reverse. A
> Phyriager FR may only *use* (never modify) Phyriad pillar APIs.

### Scope is bidirectional — a Phyriager FR may also BE a Phyriad need

The filter above is the **downward** case (Phyriad-scope Q1 fails → keep it in
Phyriager). The reverse must also be checked, because a capability surfaced by a
Phyriager goal can be general enough to serve Phyriad at large:

1. **Always evaluate Q1 at BOTH scopes.** For every Phyriager FR, ask not only
   "does this serve ≥2 Phyriager goals?" but also "does the *general core* serve
   ≥2 Phyriad consumers, present or imminent?"
   - **Fails Phyriad-Q1, passes Phyriager-Q1** → Phyriager-local FR (the common case).
   - **Passes Phyriad-Q1 too** → the general core **graduates**: it lifts into a
     Phyriad pillar/primitive that Phyriager *consumes*, and only the agent-specific,
     honesty-gated shell stays a Phyriager FR. That lift is canon evolution — an
     operator decision (CANON change), never unilateral.
2. **Check Phyriad's existing primitives FIRST (dogma D-12).** Before declaring a
   Phyriager FR needs a *new* Phyriad primitive, verify Phyriad does not ALREADY ship
   it. Reusing one is the best outcome — no new FR at either scope, just a dependency.
   *Worked example:* FR-PHYRIAGER-4's decaying spatial field is already
   `architecture::PheromoneChannel` — so it is consumed, not invented or graduated.
   See its Q2/Q6.

So a capability's home is decided by **where its general core earns its keep**:
Phyriad if ≥2 Phyriad consumers (or already shipped there), Phyriager if the
generality is agent-specific. The perception-specific, honesty-gated parts are
always Phyriager's.

---

## FR-PHYRIAGER-1 — Outcome-Verification Holon

- **Priority:** High
- **Status:** **Ready** — implemented (clean-context session), Q7 tests pass (8/8 ctest),
  reviewed + integrated by the Phyriager planner holon. See "Reviewer corrections" below.
- **Surfaced by:** the live "GET WOOD" loop (`phyriager_brain.exe`), trigger
  *post-testing fix* — the agent chopped a block and then stood still *believing*
  it had succeeded, with **no check that the action produced its intended effect**
  (operator session 2026-05-30; brain log showed `atk=1` "Chopping" but the goal
  never advanced and no resource was confirmed obtained).

### Problem

The agent closes only `analysis → work`. There is no `→ feedback → analysis`: it
verifies *"did I perform the action"*, never *"did the action achieve its
outcome"*. Consequences observed live:

- Chopping a **non-wood** block (dirt) or empty air reads as "working".
- After a block breaks, the dropped item is never confirmed **in inventory**, so
  "GET WOOD" cannot truthfully complete and the goal ladder cannot advance.

**Current workaround (insufficient):** the goal ladder reads `vitals.caps` from
the honest inventory, but nothing *attributes a state change to the action* nor
*times out* a fruitless one — so the agent can attack indefinitely with no
progress, and the planner never learns the action failed.

### Generalization (Q1) — ≥2 distinct consumers

The mechanism is **not** wood-specific. Every achievement phase needs the same
"verify the outcome against honest state" step:

1. **GET WOOD** — expect the *logs* inventory count / `caps::LOGS` to rise.
2. **CRAFT a stone pickaxe** — a *chain* of expectations (planks → sticks →
   crafting table → wooden pickaxe → mine stone → stone pickaxe), each a distinct
   verifiable outcome.
3. **Eat to survive** — expect *food/saturation* to rise (`VitalRestored`).

One generic `Expectation` + one `Verifier` holon serves all of them.

### The creeper nuance (why **inventory**, not ground items)

Verification measures against state the player **genuinely knows** — primarily the
**inventory** (it is on the player's own HUD; honest perception). It is also
*unambiguous*: a log lying on the ground (e.g. from a creeper that broke a tree)
is **not** a success signal — it is a *navigation target*. A log **in my
inventory** is success, regardless of who broke the tree, because *possession* is
what the goal requires. So: **ground items = where to walk; inventory = what I
achieved.** This dissolves the attribution ambiguity without guessing authorship.

### Proposed capability (high-level; detail in the impl doc)

- A POD **`Expectation`** = a predicate over honest perceived state
  (`InvCategoryDelta` / `CapGained` / `BlockCleared` / `Reached` / `VitalRestored`)
  with a **watchdog deadline**.
- A **`Verifier` holon** (`verify_tick`, sibling of `reflex_tick`) that grounds the
  baseline when a new `Expectation` arrives and each tick emits a **`Verdict`**
  (`Pending` / `Success` / `Fail`) + a short `last_outcome` string onto the
  `AgentBlackboard`.
- The Planner **commits an `Expectation`** with each action and reads the
  **verdict**: it advances the goal ladder **only on verified `Success`**, and
  **re-plans on `Fail`** (e.g. clears `seen_wood`, re-scans).

### Criteria check (Q1–Q8)

| # | Verdict |
|---|---|
| **Q1** generalizable | ✅ ≥3 consumers above; the stone-pickaxe chain is the decisive second consumer. |
| **Q2** placement | ✅ Phyriager holon substrate (`VerifierHolon.{hpp,cpp}` + `AgentBlackboard`); *uses* the blackboard pattern; dep Phyriager→Phyriad only. |
| **Q3** structural benefit | ✅ a first-class holon + an `Expectation`/`Verdict` type woven into planner↔blackboard — not an `if` in `emit_action`; benefit = autonomous, truthful goal progression (the §13 learning loop). |
| **Q4** dogma-aligned | ✅ D-2 zero-alloc (fixed PODs), D-4 fixed-capacity (single active expectation), D-7 `noexcept`, D-13 correctness-vs-ground-truth, D-16 single source. Full checklist in the impl doc §0. |
| **Q5** sound base | ✅ perception / chop / nav / weighted-arbitration are correct; this is a **missing capability**, not a patch for a defect. |
| **Q6** non-duplication | ✅ verified by grep over `apps/voyager_agent/{src,include}` (2026-05-30): no `verif*/expectation/outcome/verdict/inv-delta` exists; the blackboard holds threats + goal, never an outcome verdict. |
| **Q7** measurable | ✅ acceptance tests: (a) chop with no inventory Δ before the watchdog → `Fail` + `seen_wood` cleared; (b) logs count rises → `Success` + ladder advances; (c) ground item present but inventory unchanged → **not** `Success`. |
| **Q8** self-contained | ✅ the impl doc carries exact paths, current→proposed signatures, call-sites, the dogma checklist, and the tests — implementable cold (the clean-context unit a Sonnet builds from). |

---

### Reviewer corrections (integration pass, post clean-context build)

Two issues the clean-context build could not catch (no live-contract / multi-episode
coverage), fixed by the reviewing holon before `Ready`:

1. **Item-category contract (D-16).** The impl prototype keyed the chop expectation on
   `item_cat = 3`, a test-only convention. The live Java mod maps logs to category **1**
   (`itemCategory`: wood-family = 1, stone = 2, tools = **3**, other = 9) — so `cat = 3`
   is *tools*, and the chop verification would have always failed live. Fixed by adding a
   single-source `namespace item` to `ShmChannels.hpp` (mirrors the Java mapping) and
   keying the chop on `shm::item::WOOD (= 1)`.
2. **Verdict consume / watchdog.** `verify_tick` re-baselined only when the expectation
   *value* changed, so a repeated identical `InvCategoryDelta(WOOD,1)` inherited a stale,
   already-satisfied baseline → instant false `Success`. A first attempt (commit generation)
   was rejected after live testing: the LLM re-emits the same action every ~1–2 s, which
   reset the watchdog faster than its 5 s window, so `Fail` never fired. The shipped fix is
   simpler and live-correct — **each verdict CONSUMES**: on `Success`/`Fail` the verifier
   re-baselines to the current value and re-arms the watchdog. So the watchdog measures real
   elapsed time, a repeated action measures its own delta, and a failed attempt gets a fresh
   window. Covered by test Q7-5.

## FR-PHYRIAGER-2 — Craft action (recipe-execution facility)

- **Priority:** High
- **Status:** **Built — pending live validation.** Implemented (clean-context Sonnet),
  reviewed by the Phyriager holon (honest facility: ingredient-checked, no conjuring),
  ctest 8/8 + `gradlew compileJava compileClientJava` green. `Ready` once the coordinated
  restart confirms the ladder advances MAKE PLANKS → crafting table after a craft.
  **Sticks/quantity gap — RESOLVED (composite facility).** Binary caps can't express
  quantities (the brain only knows it has *some* planks, not how many), so the pickaxe craft
  initially no-opped for lack of sticks. Fixed by making `tryCraft(WOODEN_PICKAXE|STONE_PICKAXE)`
  **composite**: `ensureSticks`/`ensurePlanks` auto-produce the intermediates from raw
  inventory (logs→planks→sticks) up to the recipe's needs, then craft. The facility owns the
  recipe sub-tree (it sees real quantities); the brain just asks for the target. Java-only — no
  grifo contract change. (Live validation of the pickaxe pending the runClient reload.)
- **Surfaced by:** the live ladder reaching **MAKE PLANKS** with no way forward
  (`emit_action`'s `kActionCraft` returns `false` → no command). The agent gathers logs,
  the goal advances, then dead-ends — it cannot turn logs → planks → table → pickaxe.

### Problem

The progression ladder (`goal_for_progress`) lists MAKE PLANKS → crafting table → wooden
pickaxe → stone tools, but **no action performs a craft**. The brain emits a `craft`
tool_call; `emit_action` has no mapping for it, so the command is dropped. Without crafting,
every rung past GET WOOD is unreachable and FR-PHYRIAGER-1's verifier can only ever report
`Fail` on those goals.

**Current workaround:** none. (`MockWorld`'s `kRecipeTable` exists only for the in-process
mock agent path used in tests — it never runs on the live grifo/brain path.)

### Generalization (Q1) — one recipe-parameterized action serves the whole tech tree

Every crafting rung uses the SAME mechanism, differing only by recipe id: PLANKS, STICKS,
CRAFTING_TABLE, WOODEN_PICKAXE, STONE_PICKAXE, FURNACE, … ≥2 distinct consumers trivially
(planks now; the wooden-pickaxe chain next; stone/iron tiers after).

### Proposed capability

- `RawCommand += std::uint16_t craft` (recipe id; `0` = none) — grifo contract change.
- `namespace recipe` in `ShmChannels.hpp` (single source, mirrored by the Java mod):
  `NONE, PLANKS, STICKS, CRAFTING_TABLE, WOODEN_PICKAXE, STONE_PICKAXE, FURNACE`.
- `emit_action(kActionCraft)` maps the LLM's craft target → a recipe id, sets `command.craft`
  + the `Expectation` (`CapGained(PLANKS)` etc.) so FR-PHYRIAGER-1 confirms the result.
- The **Java mod executes the recipe as a FACILITY**: verify the player's inventory holds the
  ingredients, consume them, add the result (3×3 recipes require a `CRAFTING_TABLE` cap).

### Honesty decision (FACILITY — flagged for the Phyriad holon's review)

Crafting splits into **cognition** — the brain *knows* the recipe (medium-player common
sense, legitimate) — and **execution** — arranging the crafting grid. v1 makes execution a
**facility** the mod performs, exactly like the already-accepted *perception-gather* and
*input-actuation* facilities: it **consumes the real ingredients and produces the real recipe
output — no item conjuring** (you must HAVE the inputs). The "purer" alternative (driving the
inventory UI via real slot clicks) is recorded as a future refinement. Because the honesty
stance is a Phyriad-level (CANON) concern, this decision is surfaced here for veto, not
decided unilaterally by the Phyriager holon.

> **VETOED + RESOLVED (operator, Phyriad holon).** The first cut let 3×3 recipes craft while
> only *holding* a table item — a phantom table, a cheat. Fixed: 3×3 recipes now require a
> **real, placed, nearby `crafting_table` BLOCK** — `tryCraft` calls `findTableNear` (scan the
> world ±4) and, if none, `placeTableNear` (`setBlockAndUpdate` a real block from the held
> item, consuming it) before crafting at it. The table is a genuine world block the agent
> places and stands by; only the 3×3 grid *arrangement* stays a facility (input-actuation tier).
> 2×2 recipes (planks/sticks/table) legitimately use the player's own inventory grid — no table.

> **Follow-up (operator-flagged 2026-05-30) — still only HALF organic.** A later pass moved
> the craft to the real recipe system (`RecipeManager.getRecipeFor` + `recipe.assemble`,
> ingredients via `ItemStack.split`) — the game now decides the result from real ingredients,
> nothing conjured. BUT the mod still removes ingredients + `inv.add`s the result; the agent
> never drives the real crafting MENU. The operator's bar is the real INTERACTION: drive the
> `InventoryMenu`/`CraftingMenu` via `AbstractContainerMenu.clicked(...)` so items flow through
> the real UI and the result is taken by a real click. Tracked as the HONESTY-CRITICAL pending
> fix #0 in `PHYRIAGER_HANDOFF.md`. NOT yet done.

### Criteria check (Q1–Q8)

| # | Verdict |
|---|---|
| **Q1** generalizable | ✅ one recipe-parameterized action → the whole crafting tree (≥2 consumers immediately). |
| **Q2** placement | ✅ Phyriager substrate: grifo field + brain `emit_action` + Java mod facility; dep Phyriager→Phyriad only. |
| **Q3** structural benefit | ✅ a new grifo field + a recipe table + the mod facility; unblocks ALL post-wood progression — considerable. |
| **Q4** dogma-aligned | ✅ D-8 POD contract (`craft` is `u16`, magic/version unchanged, layout versioned by recompile); D-2/D-7 trivially. Honesty: facility, documented (see above). |
| **Q5** sound base | ✅ gather/verify/ladder are correct; crafting is a genuinely **missing capability**, not a patch. |
| **Q6** non-duplication | ✅ grep (2026-05-30): no live craft path exists; `MockWorld::kRecipeTable` is mock-only. |
| **Q7** measurable | ✅ test: `emit_action(craft planks)` sets `command.craft == recipe::PLANKS` + `Expectation CapGained(PLANKS)`; live: ladder advances MAKE PLANKS → crafting table after a craft. |
| **Q8** self-contained | ✅ impl doc carries the recipe table, the grifo field offset, the Java facility, tests, migration, and the restart coordination. |

> **Contract change → coordinated restart:** growing `RawCommand` requires rebuilding the
> native dll + runClient (not just the brain). Batch it like the audition/narration change.

## FR-PHYRIAGER-3 — Routine library (muscle memory) + pattern miner

- **Priority:** High
- **Status:** Pending — **designed** (impl `PHYRIAGER_FR_IMPL.md` §6). It is the **agency facet of
  `PHYRIAGER_CANON.md` composition principle 8**: today's competent behaviors are hardcoded +
  AUTONOMOUS (they pre-empt/override the LLM); this FR consolidates them into named **Routines the
  brain selects from Phyriad's `catalog` at will** (verified: routines register as
  `catalog::ToolDescriptor` under `GAME_ACTION` — no Phyriad change, D-12), each narrating what it
  does. **Slice 1 (the narration pass) is shippable now** (parallel brain-side Sonnet); the full
  routine layer matures once the brain can SEE (FR-5, Vista-2). No Phyriad FR surfaces (§6.7).
- **Surfaced by:** the live gather loop — the LLM picks low-level actions (`break_block`/
  `move_to`) incoherently and parks the agent; the competent behaviors that DO work
  (gather pre-empt, dig-out, drop-collect, composite craft) are scattered ad-hoc across
  `emit_action` + the reflex with no reuse or coherence. Operator framing 2026-05-30:
  *"muscle memory"* — humans run repeated MC patterns (jump-a-block, pillar-up, bridge,
  chop-a-tree) as practiced routines, not per-step deliberation.

### Problem

Locomotion + interaction is incoherent and LLM-bound: the planner deliberates every tick
(slow, costly, and it chooses badly at the motor level), while the brain's working behaviors
are buried as `if` branches. There is no reusable **Routine** abstraction, no shared **motor
primitives**, and no path for a *repeated* pattern to become a *named, reused* skill.

### Proposed capability — a 3-layer holonic locomotion/skill stack

`Reflex (involuntary survival) < Routine (muscle memory) < Planner (deliberate, LLM)`,
mediated by the existing weighted arbitration (`AgentBlackboard::arb`).

- A **Routine** = a parameterized, deterministic in-brain behaviour (a tiny FSM) that emits
  the next command toward a sub-task each tick — **no LLM per step**. Fixed-capacity,
  `noexcept`, zero-alloc (D-2/D-4/D-7).
- **Motor primitives** (the foundation, reused everywhere): `jump_block`, `pillar_up`,
  `bridge`, `step_up_down`, `swim_up`.
- **Task routines** (compose primitives + interaction): `chop_tree`, `collect_drops`,
  `craft_at_table` (the honest place→approach→craft), `mine_resource`, `flee`, `eat`,
  `shelter`.
- A **routine selector**: the planner/goal sets the active routine + target at LOW frequency;
  the routine runs fluidly between LLM decisions — consolidating the scattered tactical logic
  into named, reusable routines and fixing both the incoherence and the per-tick LLM cost.

### Pattern miner — emergent muscle memory (§13-b)

- A fixed-size **action-history ring** records a compact *motif* per tick
  (`approach/chop/collect/jump/place_under/up…`).
- A lightweight **n-gram repetition detector** finds sub-sequences that recur above a
  threshold over a window.
- A recurring sequence with **no name/label** is stored as an **unnamed candidate routine**
  (motif sequence + usage count) in a fixed candidate table (D-4).
- At **checkpoints** (sleep/safe-spot), candidates over the threshold are surfaced for naming
  + promotion to first-class routines — muscle memory *forming from repetition*.

### Criteria check (Q1–Q8)

| # | Verdict |
|---|---|
| **Q1** generalizable | ✅ every goal decomposes into routines; the motor primitives are reused by all of them (chop/mine/build/flee all need jump/pillar/bridge); the miner generalizes over any repeated behaviour. |
| **Q2** placement | ✅ Phyriager holon substrate (a `Routine`/`RoutineSelector` + `PatternMiner` beside Reflex/Verifier); uses the blackboard + arbitration; dep Phyriager→Phyriad only. |
| **Q3** structural benefit | ✅ a first-class routine layer + miner — replaces scattered `emit_action` branches; the benefit (coherent, LLM-light, self-extending locomotion) is large. |
| **Q4** dogma-aligned | ✅ D-2 zero-alloc FSMs, D-4 fixed routine/candidate tables, D-7 `noexcept`, D-13 (routines verified by FR-PHYRIAGER-1). Honesty: routines drive only real input/facilities already accepted. |
| **Q5** sound base | ✅ perception/arbitration/verify/craft are correct; this consolidates + generalizes them — not a patch for a defect. |
| **Q6** non-duplication | ✅ no routine/skill abstraction exists today (the behaviors are inline `if`s); to be re-confirmed by grep at authoring. |
| **Q7** measurable | ✅ acceptance: the gather loop runs with ≤1 LLM decision / several seconds (vs per-tick); a planted repeated sequence is mined into a named candidate; pillar-up reaches a +3 ledge. |
| **Q8** self-contained | ✅ the impl doc will carry the `Routine` interface, the primitive FSMs, the miner, the selector wiring, tests, migration. |

> Scope note: start by consolidating the WORKING behaviors (chop/collect/craft-at-table/
> explore/dig-out) into the formal layer, add the motor primitives (jump/pillar/bridge), then
> the miner; `eat`/`flee`/`shelter` follow. Build in slices, each green + reviewed.

## FR-PHYRIAGER-4 — Perception cortex (Vista layer 2: honest local navigation)

- **Priority:** High — the next strategic piece; resolves the live thrashing.
- **Status:** Pending — designed (this entry + impl `PHYRIAGER_FR_IMPL.md` §4),
  authored from the 3-layer vision model in [`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md)
  (pillar `sight`).
- **Surfaced by:** the live loop **THRASHING** — ~179 stuck-escape + dig-out events
  per minute (operator session 2026-05-30). The agent has NO real navigation: the
  reflex dig-out un-sticks it but digs THROUGH obstacles instead of routing AROUND.
  **Reframe:** this is not a missing "navigator module" — it is the **missing
  perception layer**. A human doesn't see pixels and then bolt on a pathfinder; the
  visual cortex hands cognition an already-spatial model (where I can walk, what's
  dangerous, the route). The LLM is the cognition layer and has no cortex — so we
  build it.

### Problem

`sight` today produces only RAW sensation — the depth+category fan (`vision[55]`).
There is no perception layer turning it into a usable spatial model, so the planner
(an LLM — slow + spatially weak) is asked to navigate at the motor level, badly, and
the only "navigation" that works is the reflex dig-out, which tunnels straight
through water/obstacles instead of going around. There is no notion of "walkable
here / cliff there / route around the rock toward the goal".

### Generalization (Q1) — both scopes

- **Phyriager scope:** ✅ every locomotor goal needs it — gather, mine, flee,
  approach-the-table, explore. One cortex serves all.
- **Phyriad scope:** the GENERAL core (a decaying 2D spatial field + gradient
  navigation) is **already a shipped Phyriad primitive** — `architecture::
  PheromoneChannel<T, GridSide>` (in-process, header-only: `deposit` / `read_gradient`
  / `decay_tick`). So nothing graduates and nothing is invented (D-12): the cortex
  **consumes** it. The Phyriager-specific part — classifying *honest perception* into
  affordance deposits, the visible-only honesty gate, mapping the gradient to real
  movement — is what stays a Phyriager FR. This is the bidirectional-scope rule
  resolving to "reuse", the cleanest possible outcome.

### Proposed capability — the cortex (Vista layer 2)

Built ON `architecture::PheromoneChannel` (reuse, not reinvent):

- An **egocentric, decaying spatial memory**: `PheromoneChannel<float,64>` fields —
  `peril` (hazards: lava/water/drop/visible-hostile, deposited where PERCEIVED) and
  `seen` (a recency marker deposited at every perceived cell). `decay_tick()` each
  perception sweep IS the honest forgetting — a cell not re-perceived fades to unknown.
- **Affordance classification** from the fan: each ray hit → world cell → classify
  (walkable / step-up / drop / hazard / target) → deposit into the fields.
- **Cost-field navigation**: per candidate direction, cost = −progress toward the
  goal + w·`peril.read_gradient(dir)` + unknown-penalty; pick lowest cost = route
  AROUND hazards toward the goal. Output: a heading + per-direction cost onto the
  blackboard/ctx, consumed by `emit_action` (move) and surfaced to the planner.
- **Dig-out demotion**: the reflex dig-out fires ONLY when the cortex reports "boxed
  in" (no low-cost direction for K ticks) — last resort, not the navigator.

### Honesty decision (FLAGGED for the Phyriad holon)

The cortex deposits ONLY from perceived cells (the fan's hits + visible entities) and
relies on `decay_tick` for forgetting — **never iterates the world grid**. Out-of-view
is unknown; learning it needs active vision / movement. A cortex that pathfinds over
the server's full block grid is the retired X-ray and is VETOED. Because the
visible-only boundary is a CANON-level honesty concern, it is surfaced here, not
decided unilaterally.

### Criteria check (Q1–Q8)

| # | Verdict |
|---|---|
| **Q1** generalizable | ✅ ≥3 Phyriager consumers (gather/mine/flee/approach); general core is already a Phyriad primitive → consumed, not duplicated. |
| **Q2** placement | ✅ Phyriager `sight` pillar (brain), CONSUMING `architecture::PheromoneChannel` (Phyriad). Dep Phyriager→Phyriad only. |
| **Q3** structural benefit | ✅ a first-class perception layer replacing thrash-and-dig with routed navigation; large benefit (kills the ~179 events/min). |
| **Q4** dogma-aligned | ✅ D-2 zero-alloc, D-4 fixed-capacity (64×64 + fixed direction set), D-7 noexcept, D-10 stigmergic nav (the canonical use of PheromoneChannel), D-12 no-reinvent (reuses the primitive), D-13 honesty (visible-only). Checklist in impl §4.0. |
| **Q5** sound base | ✅ perception/arbitration/verify/craft are correct; this is the missing perception layer, not a patch for a defect. |
| **Q6** non-duplication | ✅ explicitly does NOT reinvent the grid/decay/gradient — reuses `architecture::PheromoneChannel`. The "reinventing primitives" anti-pattern is avoided by design. |
| **Q7** measurable | ✅ tests: (a) peril wall between agent+goal → routes around not through; (b) decay → unseen hazard fades to unknown; (c) input is RawPerception only (no world handle → can't X-ray); (d) boxed-in → dig-out fallback arms; (e) open terrain → gradient reduces distance-to-goal. Live: stuck/dig events/min drop sharply. |
| **Q8** self-contained | ✅ impl §4 carries the data model, the PheromoneChannel reuse, the classifier, the cost-field, the honesty gate, signatures, tests, and migration. |

## FR-PHYRIAGER-5 — Vista-2: real-pixel vision (the honest sensation upgrade)

- **Priority:** High — the root-cause fix. The agent acts on coarse *remembered* geometry,
  not on what it SEES; this gives it the player's actual view.
- **Status:** Pending — designed in depth (this entry + impl `PHYRIAGER_FR_IMPL.md` §5),
  from the 3-layer model in [`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md) `sight`. Builds ON
  FR-4 (the fan/cortex stays the FAST geometric stream; Vista-2 adds the slow visual stream).
- **Surfaced by:** live evidence that fan-only perception is too coarse —
  - the **chop-fail loop** (the gather branch aims at a *remembered* `seen_resource_x/z`,
    not at the log it sees → `ahead:11(solid)` while `see-wood:F3` → the attack misses the
    trunk → `VERIFIER Fail` forever, blocking GET WOOD);
  - **walking straight into water** (`peril:none` — the fan doesn't flag the water the agent
    is standing in);
  - the general inability to recognize/aim-at a specific block.
  Patching each symptom is whack-a-mole; the root is impoverished *sensation* (operator 2026-05-30).

### Problem

`sight`'s sensation layer is a 55-ray depth+category fan — honest GEOMETRY, but no visual
detail: no color, texture, object boundaries, mob identity, precise screen-space block
location, nor the HUD a player reads. The agent recognizes nothing precisely and acts on
coarse remembered coordinates. The cognition layer (the LLM planner) is **blind** — it
reasons over a text digest, never the actual view a human plays from.

### Generalization (Q1) — both scopes

- **Phyriager scope:** ✅ every perception-dependent behavior benefits — gather (aim at the
  log you SEE), nav (avoid the water you SEE), combat (identify the mob), mining, building.
  One frame pipeline serves all.
- **Phyriad scope:** the GENERAL core — large-payload latest-value cross-process transport —
  is **already `ipc::ShmRegion`** (Payload requires only standard-layout + trivially-copyable
  + alignof≥8; the 4096-byte cap is `PodMessage`/ring-only, NOT ShmRegion). So the frame
  channel **consumes** ShmRegion (D-12, no new primitive). A double-buffered **"media channel"**
  Phyriad FR is a **measurement-gated candidate** — surfaced ONLY if slice-5a's instrumentation
  shows the seqlock large-payload double-copy/retry bottlenecks at the chosen res/rate (impl
  §5.5). At the modest sizes a vision model needs, it is NOT a hard Phyriad need.

### Proposed capability — Vista-2 (the second visual stream)

Keep the fan/cortex as the fast geometric "where" stream (20 Hz, FR-4). ADD a slow visual
"what" stream:
- **Capture** — in-engine FBO/PBO readback of the real rendered world view (downsampled), into
  a new `frame.v1` grifo region.
- **Transport** — `frame.v1` = `ipc::ShmRegion<FrameHeader, FramePayload>`, seqlock latest-value,
  schema-hash gated, **instrumented**.
- **Analysis** — a `FrameAnalysis` seam the chosen model plugs into (VLM-planner / separate-VLM
  scene-digest / cortex-from-pixels). The model decision is **deferred + gated** by a VLM-latency
  measurement on the chosen GPU (§13 — the 4090 is MC-saturated; measured 2026-05-30).
The deliberate planner gains real sight; the fast reflex/routine stay cheap.

### Honesty decision (FLAGGED for the Phyriad holon)

The frame is the player's ACTUAL rendered view (pre-HUD world; vitals/HUD already arrive via
`proprioception`) — the most honest sensation possible (literally what the human sees). No
ground-truth labels; the agent must INFER from pixels like a human. This **strengthens** the
honesty contract — the fan's ground-truth-category read (this block IS a log, dist IS 11.0)
was its weakest point. Resolution/rate are honesty-neutral (human acuity is finite too).
Surfaced for review, not decided unilaterally.

### Criteria check (Q1–Q8)

| # | Verdict |
|---|---|
| **Q1** generalizable | ✅ all perception behaviors; transport core already a Phyriad primitive (ShmRegion) → consumed, not duplicated. |
| **Q2** placement | ✅ Phyriager `sight` (mod capture + brain analysis), CONSUMING `ipc::ShmRegion`; dep Phyriager→Phyriad only. |
| **Q3** structural benefit | ✅ a new sensation stream + analysis seam; root-fix for the whole perception-dependent bug class — large. |
| **Q4** dogma-aligned | ✅ D-1 max-perf (GPU downsample + async PBO + one-copy SHM), D-2 zero-alloc (pre-sized region/buffers), D-8 POD frame, D-11 measure (the §13 VLM probe + the seqlock instrumentation gate both the model AND the Phyriad FR), D-12 reuse ShmRegion, D-13 honesty (real pixels). Checklist in impl §5.0. |
| **Q5** sound base | ✅ perception/cortex/craft are correct; this is the missing sensation fidelity, not a patch. |
| **Q6** non-duplication | ✅ reuses `ipc::ShmRegion` (transport), the FR-4 cortex (fast stream), Ollama (the VLM). Invents only the capture hook + the frame POD + the analysis seam. |
| **Q7** measurable | ✅ 5a frames arrive + seqlock cost; 5b frames are the real view; 5c VLM latency + scene accuracy; 5d chop-precision/water-avoidance improve. Live metrics throughout. |
| **Q8** self-contained | ✅ impl §5 carries the GL capture, the SHM frame contract, native/JNI bindings, the brain FrameTap, the analysis seam, the instrumentation, the slices, the compute-placement gate, and the candidate Phyriad FR. |

> **Contract change → coordinated restart:** `frame.v1` is a NEW grifo region → rebuild the
> native dll + relaunch runClient + rebuild the brain (batch like the audition/craft change).

## Status lifecycle

`Pending` → `In development` → `Ready` (implemented + Q7 tests pass + sanitizers
clean + this registry and the impl doc updated). Only a `Ready` FR may be adopted
by the paused consumer.
