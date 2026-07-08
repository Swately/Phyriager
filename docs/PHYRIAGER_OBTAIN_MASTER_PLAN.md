# PHYRIAGER — OBTAIN MASTER PLAN: the fractal, risk-aware "get anything" loop

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** Q6 was checked against the substrate:
the cost-weighted AND-OR decomposition algorithm ALREADY exists in the framework
(`search::plan_backward_cost`, verified — see §5). So this is consumer work that USES that pillar
better; it is not a framework feature. (If this same obtain-with-risk pattern later surfaces in a
*second* Phyriad holon, THAT is when it is lifted as a `search`/`architecture` FR.)

Companion: `PHYRIAGER_OBTAIN_IMPLEMENTATION_STRATEGIES.md` (the how, with code prototypes + tests).

---

## §0 — The honesty axis (inherited, operator-vetoed)
The obtain logic acts only on what the agent honestly perceives/knows:
- It uses PUBLIC game RULES (recipes, drop tables, fuel values, tool tiers, **ore Y-band
  DISTRIBUTIONS**) — never a specific unseen vein's coordinate. A mineable out of sight yields a
  **dig-toward-its-Y-band** strategy (the statistical depth, like a player who knows "diamonds are
  deep"), NOT a fake position. (`WorldGraph.hpp` already encodes this honesty.)
- **Risk** is computed from PERCEIVED self-state (armour, water bucket, health, light, the localmap
  ahead) — not omniscience. Choosing "dig straight down" vs "branch-mine" weighs the lava/fall risk
  the agent can actually assess.
- Time/threat awareness stays honest (the `is_day` tri-state + seen/heard mobs).

## §1 — The problem (verified against the code)
The dependency view shows iron_pickaxe ← iron_ingot ← deepslate_iron_ore correctly — the **materials**.
But the agent freezes / wanders instead of **executing a plan to get them**. Root cause, verified:

- **`WorldGraph.plan()` ALREADY decomposes the full obtain** — it emits `Gather / Mine(+`locate_y`
  dig-to-Y) / Smelt / Craft / Hunt(mob_id)` with counted prerequisites (`WorldGraph.hpp` Primitive +
  WorldPlan; `WorldGraph.cpp` plan() emits each). The "how to get iron when none is in sight"
  (`Mine` with `locate_y` = the resource_depth Y-band) is THERE.
- **BUT it runs INFORMATIONAL** — the brain logs its digest ("make iron_ingot: craft furnace") but
  EXECUTES via the maintenance selector → `RecipePlanner.plan_next` (craft-centric, no Mine-descend,
  no Hunt). So the rich plan never drives the agent.
- **The primitives are NOT EXECUTED** — there is no dispatch that turns `Mine(locate_y)` into "if the
  ore isn't in the FOV, staircase toward locate_y", `Hunt` into kill-a-passive, etc. → the agent
  falls back to explore/freeze.
- **No risk-weighted ALTERNATIVES** — `WorldGraph` uses `search::plan_backward` (reachability only);
  `PEdge` carries no cost; so it cannot choose "branch-mine (safe, slow)" vs "dig down (fast, lava-
  risk)". The framework's `plan_backward_cost` (cost-weighted OR-branch selection) exists but is
  unused.

This is the gap between a **material list** and **autonomy**: the *procedural strategy* (the how, with
alternatives + risk) is planned but neither executed nor risk-selected.

## §2 — The design (three consumer changes, building on what exists)
**A. Make `WorldGraph.plan()` the EXECUTING obtain-driver.** The maintenance selector picks the GOAL;
`world_graph.plan(perception, goal)` returns the next Primitive; the brain dispatches it. The narrow
RecipePlanner path is subsumed (kept only for craft-count helpers if needed).

**B. Execute EVERY primitive (the obtain dispatch).** A pure executor maps a `WorldPlan` → a
`RawCommand` sub-decision, reusing the landed loop modules as the strategies:
- `Craft` → `command.craft_item` (exists). `Smelt` → `command.smelt_item` (the seam, exists).
- `Gather` → chop the seen block (the existing gather override).
- `Mine` → if the ore's `block_cat` is in the FOV/localmap → mine it (hold the tier tool); **else if
  `locate_y` set → descend toward it** (reuse `Mining` DescendTo/branch-mine + Recovery's staircase).
- `Hunt` → approach + kill a seen passive of `mob_id`'s drop (reuse `HuntCook`/`Combat` targeting).
- `Locate`/out-of-sight → the descend strategy (same as Mine's locate_y branch).
Survival (Vitals/Combat/Shelter) still preempts via the `arb::` arbiter; the obtain runs in safe time.

**C. Risk-weighted ALTERNATIVES via `plan_backward_cost`.** Give `PEdge` a `cost` (or a parallel cost
table), add ALTERNATIVE producer edges for the risky-vs-safe ways to obtain a deep raw (e.g. a
deep-ore item gets a "branch-mine at Y-band" producer AND a "dig-straight-down" producer), and switch
`WorldGraph::plan` to `search::plan_backward_cost` with a **risk-aware `WeightFn`**. The WeightFn reads
the agent's perceived state (armour, water bucket, health) from the ctx and returns
`base_cost + risk_penalty·(1 − safety)` so the agent picks the safest viable path — and only takes the
fast-deadly route when desperate/well-equipped.

## §3 — Why this is "born-in", fractal, and stable (your requirement)
- **Born-in, not hardcoded:** the recursion IS `plan_backward_cost` over the data-built WorldGraph.
  No per-goal logic — feed it any goal, it decomposes. The strategies (mine/hunt/gather/descend) and
  their risks are GENERAL, parameterised by the shipped data (recipes, drops, resource_depth, fuels).
- **Fractal:** `obtain(x)` = the same AND-OR walk; an ingredient is just another `obtain(child)`.
- **Stable:** the planner is cycle-safe + returns an honest no-plan (never partial); the executor
  COMMITS to the chosen strategy for a few ticks (anti-thrash) and the demand resolver only emits an
  "execute" step when counts are satisfied (no half-actions). Termination is guaranteed by the
  memoized DFS.

## §4 — The risk model (derived from MC's gameplay loops, data-driven)
Per obtain-method, the cost/risk the WeightFn encodes (tunable, not hardcoded goals):
| Method | base cost | risk factors (perceived) |
|---|---|---|
| Craft / Smelt / Gather (surface) | low | ~none |
| Mine — branch at Y-band | medium (travel + dig) | low (controlled tunnel; avoid lava cells in localmap) |
| Mine — dig straight down | low (fast) | **HIGH**: fall into a cavern / drop into lava → death; mitigated by armour / water bucket / sneak-dig |
| Hunt | low–medium | mob retaliation (gated by Combat) |
The WeightFn maps perceived state → `safety` (armour worn? water bucket held? hp high? localmap clear
below?) and inflates the dig-down branch's cost when unsafe. Result: a fresh agent prefers the safe
branch-mine; a well-equipped one may dig down.

## §5 — Pinned seams (verified APIs — implement against these)
```cpp
// FRAMEWORK (search pillar) — VERIFIED in framework/search/include/phyriad/search/Plan.hpp:
//   OR node = item (cheapest producer via WeightFn); AND node = recipe (sum); cycle-safe; zero-alloc.
using WeightFn = float (*)(EdgeId, void* ctx) noexcept;   // from Search.hpp — cost on a producer edge
bool plan_backward_cost(const G& g, NodeId goal, SatisfiedFn sat, KindFn kind, WeightFn w,
                        void* ctx, SearchArena<MaxN>& a, PlanStep* steps, std::uint32_t* n) noexcept;
// plan_backward(...) == plan_backward_cost(..., w=nullptr) — what WorldGraph uses TODAY (no cost).

// CONSUMER (WorldGraph) — EXISTING (WorldGraph.hpp): plan() already returns this rich Primitive:
enum class Primitive { NoPlan, Done, Gather, Mine, Smelt, Craft, Hunt, Locate };
struct WorldPlan { Primitive kind; uint16_t result_item_id; uint8_t gather_block_cat; uint16_t gather_item_cat;
                   uint8_t tool_tier; uint16_t mob_id; int32_t locate_y; uint16_t want_item_id;
                   uint32_t need, have; char digest[112]; };
WorldPlan WorldGraph::plan(const shm::RawPerception& p, uint16_t goal_item_id) const noexcept;

// NEW (consumer) — the obtain executor seam the brain dispatches (pure, testable):
//   maps a WorldPlan + perception (+ the loop-module states) → a RawCommand sub-decision.
struct ObtainAct { /* has_move, attack, use, hold_slot, craft_item, smelt_item, move tx/tz, say, … */ };
ObtainAct obtain_execute(const WorldPlan& wp, const shm::RawPerception& p,
                         const shm::LocalMapPayload* lm, ObtainState& st) noexcept;
```

## §6 — Validation (honest, live) + dogmas
- **Live (supervisor):** with the goal iron_pickaxe and no iron in sight, the agent **descends toward
  the iron Y-band, mines it, smelts, crafts** — the dashboard's red `deepslate_iron_ore` node turns
  green and the chain completes. A well-equipped agent dig-downs; a fresh one branch-mines (risk pick
  observed). It does NOT dig blindly into a perceived lava cell. Survival still preempts.
- **Unit:** `plan_backward_cost` picks the lower-risk producer given a WeightFn (a fixture with two
  producers + a state that flips the safe/risky choice); the executor maps each Primitive to the
  right command; zero-alloc measured (D-2).
- **Dogmas:** D-2 zero-alloc (plan over the arena; executor pure), D-4 fixed-cap, D-7 noexcept, D-8
  POD seam, D-12 (reuses `search::plan_backward_cost` — no hand-rolled planner), D-13/honesty.
