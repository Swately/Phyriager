# PHYRIAGER — OBTAIN: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_OBTAIN_MASTER_PLAN.md`. Self-contained: an implementing Opus works from this
+ the codebase, with NO prior conversation. Read the master plan first (esp. §2 design, §5 pinned
seams). All APIs below are VERIFIED against the current code (paths cited).

---

## §0 — Dogma compliance preamble (tick each in your report)
- **D-2 zero-alloc hot path**: `plan()` runs over the WorldGraph's pre-built arena; the executor is a
  pure function over PODs; the WeightFn is captureless. Measure operator-new == 0 in the tests.
- **D-4 fixed-cap**: bounded loops over `kMaxEnt`/`kVisRays`/the localmap neighbourhood; no growth.
- **D-7 noexcept** on the executor + WeightFn. **D-8 POD** decision/state structs (standard-layout).
- **D-12 reuse the substrate**: use `search::plan_backward_cost` (do NOT hand-roll a planner) + reuse
  the landed `Mining`/`HuntCook`/`Combat`/`Recovery` modules as the obtain STRATEGIES.
- **D-13 / honesty (operator-vetoed)**: act only on perceived/known state; mine-out-of-sight →
  dig-toward-Y-band (public distribution), never a fake vein coordinate; risk from perceived self-state.
- **§9 footer** on every new file; **INVENTORY.md** in sync; `ctest -L voyager` green.

## §0.1 — Files
- READ: `framework/search/include/phyriad/search/Plan.hpp` (plan_backward_cost), `.../Search.hpp`
  (WeightFn, EdgeId), `.../Graph.hpp` (neighbors / edge access).
- EDIT: `apps/voyager_agent/src/WorldGraph.cpp` + `include/voyager/WorldGraph.hpp` (Phase C: cost +
  alternatives + switch plan to cost), `apps/voyager_agent/src/phyriager_brain.cpp` (Phase A wiring).
- NEW: `include/voyager/ObtainExecutor.hpp` + `src/ObtainExecutor.cpp` + `tests/voyager_obtain_test.cpp`.
- REUSE (do not duplicate): `Mining.hpp` (mining_decide — DescendTo/BranchMine), `HuntCook.hpp`
  (huntcook_decide — Hunt), `Combat.hpp`, `Recovery.hpp` (staircase/dig). `MaintenanceGoals.hpp`
  (the goal selector — already wired as the goal source).

---

## §1 — Phase B FIRST: the obtain executor (the autonomy fix; do before the risk layer)
**Objective:** turn the rich `WorldPlan` the WorldGraph ALREADY emits into actual commands — so the
agent executes Mine/Smelt/Craft/Hunt/Gather + the dig-to-Y descend, instead of freezing.

**Final API** (`include/voyager/ObtainExecutor.hpp`):
```cpp
namespace phyriad::voyager {
struct ObtainAct {
    bool          has_decision = false;   // false → defer to explore/idle this tick
    std::uint8_t  has_move = 0, walk = 0, attack = 0, use = 0;
    std::uint8_t  hold_slot = 0u;         // 0x80|slot to force-hold a tool, else 0
    std::uint16_t craft_item = 0u, smelt_item = 0u;
    float         move_x = 0.f, move_z = 0.f, yaw = 0.f, pitch = 0.f, jump = 0.f;
    float         action_value = 0.f;     // arb:: scale (so survival can preempt)
    char          say[64] = {};
};
struct ObtainState {                      // cross-tick sub-states for the reused strategies
    MineState     mine{};                 // Mining.hpp — DescendTo/BranchMine hysteresis
    HuntCookState hunt{};                 // HuntCook.hpp
    std::uint8_t  commit_ticks = 0;       // anti-thrash: hold the chosen strategy a few ticks
};
// Pure, noexcept, zero-alloc. Maps the WorldGraph's plan → a command sub-decision, reusing the
// loop modules as strategies. `lm` may be null (then no descend/branch — defer).
[[nodiscard]] ObtainAct obtain_execute(const WorldPlan& wp, const shm::RawPerception& p,
                                       const shm::LocalMapPayload* lm, ObtainState& st,
                                       const std::uint16_t* pickaxe_ids, int n_pick) noexcept;
}
```

**Strategy (per `wp.kind`):**
```cpp
switch (wp.kind) {
  case Primitive::Craft:  a.craft_item = wp.result_item_id; a.action_value = arb::VAL_MINE;
                          snprintf(a.say,…,"crafting %u", wp.result_item_id); a.has_decision=true; break;
  case Primitive::Smelt:  a.smelt_item = wp.result_item_id; a.action_value = arb::VAL_MINE; …; break;
  case Primitive::Gather: // hand-break the seen raw (logs): set the existing gather override path —
                          // seek wp.gather_block_cat in the FOV, move+attack toward it. (chop value.)
  case Primitive::Mine: {
      // 1) ore in sight (FOV ray cat == wp.gather_block_cat OR a localmap cell within reach)?
      //    → hold the tier pickaxe (pickaxe_ids by wp.tool_tier) + attack it (mine in place).
      // 2) NOT in sight AND wp.locate_y set → DESCEND: feed a synthetic goal to Mining —
      //    MineState.target_ore = wp.gather_item_cat; mining_decide(p, lm, st.mine) →
      //    DescendTo(target_y=wp.locate_y) / BranchMine → map to has_move + jump + attack (dig).
      //    Reuse Recovery (StaircaseDown) when local_nav has no path. NEVER dig into a perceived
      //    lava cell (Mining/Recovery already gate this).
      break; }
  case Primitive::Hunt:   // a seen ent whose drop is wp's mob → huntcook_decide(p, st.hunt) Hunt act
                          // → move toward + attack (hold a sword if any). VAL_FIGHT.
  default: a.has_decision = false;   // NoPlan/Done → defer to explore/idle
}
```
Commit to the chosen Mine sub-strategy for `commit_ticks` (anti-thrash) — don't flip descend↔mine
every tick.

**Tests (`tests/voyager_obtain_test.cpp`):** (a) Craft plan → craft_item set; (b) Smelt → smelt_item;
(c) Mine with the ore in a localmap cell ahead → attack + hold pickaxe; (d) Mine, ore NOT in sight,
locate_y=-16 → has_move toward a descent (DescendTo), never into a lava cell; (e) Hunt with a passive
seen → move+attack; (f) NoPlan → has_decision=false; (g) zero-alloc across N calls.

## §2 — Phase A: wire the WorldGraph plan as the EXECUTING driver
**Objective:** the brain executes the WorldGraph's plan via the executor, instead of the narrow
RecipePlanner path.

**Migration in `phyriager_brain.cpp`** (the maintenance selector already chooses the goal — keep it):
- Where the goal is resolved (after `select_maintenance_goal` → `goal_id`), call
  `const WorldPlan wp = world_graph.plan(ctx.perception, goal_id);` (this REPLACES, for execution, the
  `recipe_planner.plan_next` step — keep RecipePlanner only if a craft-count helper is still needed).
- After the existing craft/gather emit, add the OBTAIN dispatch (mirrors the explore-drive block,
  ABOVE it): `if (!ctx.command.has_move && !ctx.command.attack && wp.kind != NoPlan) { const ObtainAct
  oa = obtain_execute(wp, ctx.perception, lm_snap, obtain_state, pickaxe_ids, n_pick); if
  (oa.has_decision) { map oa → ctx.command (has_move/attack/use/hold_slot/craft_item/smelt_item/yaw/
  pitch/move/jump/say); ctx.action_value = oa.action_value; ctx.command_dirty = true; } }`
- Declare `ObtainState obtain_state{};` near the other holon states. The survival arbiter + shelter
  (already wired) stay ABOVE this (preempt). The explore drive stays BELOW (fallback when NoPlan).
- The mind-dashboard already emits the plan/goal; no change needed there (the digest now reflects the
  driving plan).

**Note (supervisor reconcile):** this edits `phyriager_brain.cpp` (the delicate main loop). If you
are the loop Opus, make ONLY this additive block + the state decl; do not refactor the survival/
explore order. The supervisor verifies the arbiter ordering on reconcile.

## §3 — Phase C: risk-weighted ALTERNATIVES (plan_backward_cost + a risk WeightFn)
**Objective:** choose the safest-cheapest way to obtain a deep raw (branch-mine vs dig-down), by risk.

**3.1 Give edges a method + switch to cost.** In `WorldGraph.cpp`:
- Extend `PEdge` (currently `{kind,count,prereq_id,prereq_kind}`) with `std::uint8_t method;` =
  the production method of this producer edge (CRAFT/SMELT/GATHER/MINE_BRANCH/MINE_DIGDOWN/HUNT).
- In the graph build, for a DEEP mineable raw (locate_y set / a deep ore), add a SECOND producer edge
  with `method = MINE_DIGDOWN` alongside the existing `MINE_BRANCH` — the two honest alternatives.
- Switch `plan()` from `search::plan_backward` to `search::plan_backward_cost(im.g, gnode, sat_cb,
  kind_cb, &Impl::weight_cb, this, arena, steps, &n)` — VERIFIED signature (Plan.hpp).

**3.2 The risk WeightFn** (`weight_cb`, ctx = the Impl, which holds the current perception ptr):
```cpp
static float weight_cb(search::EdgeId e, void* ctx) noexcept {
    const Impl* im = static_cast<const Impl*>(ctx);
    const PEdge& pe = im->edge_payload(e);                 // method of this producer
    float base, risk;                                     // base cost + inherent risk 0..1 by method
    switch (pe.method) {                                  // data-derived, NOT per-goal
        case CRAFT: case SMELT: case GATHER: base=1; risk=0;        break;
        case MINE_BRANCH:                     base=4; risk=0.15f;    break;
        case MINE_DIGDOWN:                    base=2; risk=0.85f;    break;  // fast but lava/fall
        case HUNT:                            base=3; risk=0.30f;    break;
        default:                              base=2; risk=0.2f;     break;
    }
    const float safety = self_safety(*im->cur_perception); // 0..1: armour worn + water bucket + hp/20
    return base + kRiskWeight * risk * (1.0f - safety);    // unsafe → dig-down gets expensive
}
```
`self_safety` reads the perceived self-state (armour from `gear[]`, a water_bucket in inv, health).
`plan_backward_cost` then picks the producer minimising (edge weight + downstream cost): a fresh agent
takes MINE_BRANCH; a well-equipped one may take MINE_DIGDOWN. Honest: risk is from perceived state.

**Tests:** a fixture WorldGraph with a deep ore having both producers + two perceptions (no-armour →
picks MINE_BRANCH; full-armour+water → MINE_DIGDOWN is cheapest). Assert the chosen plan's Primitive
+ that `plan_backward_cost` is used. Zero-alloc.

## §4 — Performance / threading
Plan + executor run on the brain tick (~20 Hz), single-threaded over the WorldGraph's heap PIMPL
arena (already D-2). The WeightFn is a pure read of the edge payload + the perception snapshot. No new
threads; no allocation.

## §5 — Migration checklist (every call-site)
1. `WorldGraph.hpp/.cpp`: PEdge.method; the alternative-edge build for deep raws; plan() →
   plan_backward_cost + weight_cb + self_safety. (Clean break: plan_backward call replaced — fine in 0.x.)
2. `phyriager_brain.cpp`: call world_graph.plan(goal) for execution; add the obtain dispatch block +
   `ObtainState`; the RecipePlanner.plan_next execution call is removed (kept only as a count helper if
   referenced). Verify the arbiter order (survival > shelter > obtain > explore).
3. CMake: add `src/ObtainExecutor.cpp` + `voyager_obtain_test`. INVENTORY refreshed.

## §6 — Estimation
Phase B (executor + tests): ~1 session. Phase A (brain wiring): supervisor reconcile, small. Phase C
(cost + alternatives + WeightFn): ~1 session. The big win (autonomy: actually executing the obtain) is
Phase B+A; Phase C is the risk refinement. Ship B+A first, validate live, then C.

## §7 — Acceptance (Q7, honest)
Live: goal iron_pickaxe, no iron in sight → the agent descends to the iron Y-band, mines it, smelts,
crafts — the dashboard's red node turns green and the chain completes; survival still preempts; the
risk pick (branch vs dig-down) flips with the agent's gear. Unit: the §1/§3 tests green, zero-alloc.
