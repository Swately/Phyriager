# ROUTINE_LIBRARY_MASTER_PLAN — the action inventory, typed results, and chaining

> **What this is:** the operator's 2026-08-07 directive analyzed to depth: make Phyriager's
> callable surface work like an LLM tool engine — a large inventory of general, parameterizable
> actions; each invocation returns a TYPED result (ok, or an error carrying its reason); a
> concatenation mechanism lets the LLM order actions freely (find_wood → chop → craft_table) and
> REPLAN when a step reports why it failed (craft says "missing planks" → the LLM goes for wood).
> **Tier:** T1 (PLAN_TIER). **Status:** `designed` — proposal for the operator's green light.
> **Audience:** LLMs + the operator. Chat stays Spanish; this doc is English (LANGUAGE_POLICY).

---

## §1. The analogy, made exact

An LLM tool engine has three halves. Phyriager already has two of them, in pieces:

| Tool-engine half | What it is there | Phyriager today | Gap |
|---|---|---|---|
| **Registry** (tools + schemas + docs) | named tools, JSON param schema, description the model reads | THREE registries exist: `ToolRegistry` (S2: 17 tools, each registered with name + CapabilityTag + JSON schema — verified first-hand in ToolCatalog.cpp), `permitted_actions.json` (30 atomic actuation channels), the **playbook** (`/playbook.json`: 10 routines with typed envelopes + params + docs) | coverage: most of the brain's ~30 internal capabilities are not yet routines |
| **Invocation** (tool_call) | model emits {name, args} | `{"op":"run","routine":id,"params":[...]}` over the control bus — live, human+LLM proven | one call at a time; no chaining |
| **Result** (typed tool_result) | ok / error + machine-readable reason the model replans on | `prim_e {ok, why:"abort@step0"}` — executor-mechanical, does not say WHAT was missing; acks only say QUEUED | the missing half: semantic, per-run completion records |

The keystone stays (COCKPIT §3.1): the tool_call is never the executed action — the routine's
telemetry is the ground truth. Everything below builds on that, it does not replace it.

## §2. The action inventory — what exists and is NOT yet on the list

Swept from the brain's module roster (brain/CMakeLists.txt source list — every module named
there was read or its charter comment verified this session; entries marked [inferred] carry
only the charter comment as evidence and get a first-hand read in R1).

### §2.1 Already routines (10)
respawn (4/100) · chop_tree (101) · chest_deposit (102) · chest_withdraw (103) ·
craft_planks (104) · inspect_panorama (105) · mlg_bucket (1) · melee_chain (2) · swim_out (3).

### §2.2 Expressible TODAY with existing constructs (candidate batch A)
| Action | Source capability | Sketch | Params |
|---|---|---|---|
| `eat_food` | SurvivalVitals eat path | hold_item($food) + use held; success food_above($n) | $food_id, $target_food |
| `equip_item` | Equipment/curate channel | curate_item($id) pulse + hold_item($id); success holding_item | $item_id |
| `drop_item` | by-result drop channel | drop_item($id) pulse; success inv_lacks | $item_id |
| `smelt_in_furnace` | Base/HuntCook furnace legs + MOVE_ITEM | at-furnace: F_USE open → move_item($raw, quick_move) → move_item($fuel, quick_move) → dwell → move_item($out, quick_move) → close | $raw, $fuel, $out |
| `place_torch` | VisionLight | hold_item(torch) + pitch down + use pulse | $torch_id |
| `craft_sticks` / `craft_table` / 2x2 family | craft_planks pattern | same click-craft shape, different grid fill | $in, $out, $count |
| `look_at_heading` | F_YAW/F_PITCH | single step yaw+pitch literals per variant | — (blocked param) |

### §2.3 Blocked on ONE missing construct: move/param bindings (candidate batch B)
`move_x_param`/`move_z_param` (and `menu_slot_param`) do not exist in MotionStep — the codegen
now fails LOUD on them (bec59f3) instead of silently emitting 0. Adding these two bindings
(same 10-line pattern as menu_arg_param, 69d3fa2) unlocks the whole navigation class:
| Action | Sketch |
|---|---|
| `goto_xz` | capture-move to ($x,$z), success arrived_within($r) — THE general approach primitive |
| `approach_landmark` | goto_xz fed by landmark coords (params from the caller; the LLM reads landmarks from status) |
| `return_to_base` / `patrol` / `follow` | goto_xz compositions (patrol/follow also want chain, §4) |
| `find_tree` | explore leg toward wood: goto_xz sweep + chop_tree's search step generalized |
Cost: MotionStep +4 bytes, apply_fields 2 lines, codegen 6 lines, tests. **This is the single
highest-leverage construct on the table.**

### §2.4 Wants new executor/mod constructs (batch C — spec'd, not started)
| Action | Missing piece |
|---|---|
| `say_text` | no MotionStep say channel (codegen fails loud today); + say→game-chat is social/guard's |
| `mine_descend`, `dig_to_surface` | the dig-nav (A*) runs as a brain drive; exposing it = a "nav program" primitive, not a flat step list — needs design (it is not a fixed step sequence) |
| `hunt_animal`, `farm_harvest` | target SELECTION is perception-dependent (nearest passive/crop) — needs a target-by-perception binding or stays composite-with-LLM-supplied-coords |
| `build_structure` | BuildPlanner is a whole planner; expose as goal-tier op, not a routine |
| `enchant`, `trade` | menu sequences on those screens — MOVE_ITEM covers most; blocked on screen kinds for enchant table (perception `screen::OTHER` today) [inferred] |
| double-chest / size-aware sweeps | container-size gate (chest agent's spec #4) |
### §2.5 Stays internal (correctly NOT tools)
Reflexes, SurvivalDrives, watchdog, cortex, verifier, SeenMap, maintenance/goal selection —
these are the body's autonomic layer; in manual they stand down, in auto they arbitrate. The
LLM drives at routine level, never tick level (the settled conceptual model).

## §3. Typed results — the missing half (design)

**R2 contract:** every `run` gets a COMPLETION RECORD, written to the outbox (the channel the
LLM already reads) and mirrored as telemetry kind `routine_e`:

```json
{"run":17,"routine":"craft_planks","id":104,"ok":false,
 "why":"gate:inv_has","step":"grab_logs",
 "detail":{"item":8,"need":1,"have":0},"t":1720021}
```

- `run` = the invocation counter (the `routine` event already carries it) — the LLM's
  correlation key between its POST, the ack, and the outcome.
- `why` = mechanical end cause (the executor already knows it: end_script's tag + step).
- `detail` = the SEMANTIC reason, generated MECHANICALLY from the failing gate: the executor
  knows the gate spec (kind, item, threshold) and perception knows the measured value — 
  "inv_has(item 8, need 1) have 0" is exactly the operator's "craft without wood returns
  error with the why". No new intelligence, no fabrication: the reason IS the gate + the
  measurement. A timeout on arrived_within reports target/actual distance the same way.
- Restart-safe: completion records ride the outbox; the replay guard already watermarks it.

This turns the LLM loop from "queued, hope" into the operator's replan cycle: craft fails
with `{item:9, need:4, have:0}` → the model maps item 9 → planks → runs chop_tree+craft chain.

## §4. Concatenation — SUPERSEDED by §4.5 (the operator's automaton, 2026-08-07)

> The linear chain below is kept as the degenerate case; the operator brought the general
> shape from their automata coursework and it is strictly better: see §4.5.

### §4-old. The chain op (now = a linear automaton)

**R3 contract:** one new inbox op, the composite tier landing exactly where the envelope
already reserved it (`type: composite`):

```json
{"op":"chain","name":"table_from_scratch","steps":[
  {"routine":101,"params":[2]},
  {"routine":104,"params":[8,9,4]},
  {"routine":106,"params":[]}
]}
```

- Brain-side: a bounded queue (≤8 steps) drained through the SAME ScriptRequest slot,
  sequentially, at operator tier. **Fail-fast**: a step's ok:false completion ends the chain;
  the chain's own completion record names the failed step index + carries its detail. No
  branching, no retries brain-side — **the LLM is the planner**; branching on results is its
  job on completion records (§3), per the §5-tournament decision that rejected GOAP-style
  auto-selection. `{"op":"stop"}` aborts step + chain.
- Ordering with survival (auto mode): the chain WAITS while survival overrides, like any run.
- Restart: an in-flight chain dies with the process (per-process, like manual mode) — the LLM
  re-issues; its audit has the failed-at index. Documented, not hidden.

Split of labor, stated plainly: **chain = dumb honest sequencing (machine, 20 Hz); ordering
and reaction = the LLM (the operator's stated destination).** The alternative — putting
conditionals/retries in the chain — rebuilds a worse planner inside the brain and was
already reasoned against in ROUTINE_AUTOMATA §5.

## §4.5 The composite automaton — the operator's notation, matured (2026-08-07)

The operator's coursework DFA notation — states · alphabet · initial · finals · behavior as
triples `[current],[symbol],[next]` — maps onto the routine system at BOTH levels:

**Level 1 (already true, invisible):** every RoutineScript v1 routine IS that automaton — steps
are states, GATES are the alphabet (perception predicates), on_success/on_fail/goto are the
triples, per-activation budgets bound backward arcs. The cockpit renders none of it (the playbook
strips the body). UI debt, registered: render each routine's automaton as a state diagram.

**Level 2 (the new shape):** `type: composite`, body shape `routineautomaton.v1` — routines as
NODES, typed COMPLETION RECORDS (§3/R2) as the alphabet:

```json
{ "id": 200, "name": "wood_bootstrap", "type": "composite",
  "body": { "shape": "routineautomaton.v1",
    "states": [
      { "name": "find_wood",   "routine": 101, "params": [4] },
      { "name": "make_planks", "routine": 104, "params": [8, 9, 8] }
    ],
    "initial": "find_wood",
    "transitions": [
      { "from": "find_wood",   "on": "success",      "to": "make_planks" },
      { "from": "find_wood",   "on": "fail",         "to": "find_wood", "budget": 3 },
      { "from": "make_planks", "on": "fail:inv_has", "to": "find_wood", "budget": 2 },
      { "from": "make_planks", "on": "success",      "to": "done" }
    ] } }
```

The triple IS the operator's `0,+,1`. Alphabet vocabulary: `success` · `fail` (any) ·
`fail:<gate_kind>` (the R2 detail's gate — e.g. planks failing on inv_has = "ran out of logs" →
back to find_wood). `done`/`abort` are built-in finals. Transition BUDGETS bound every backward
arc (the executor's deadlock-abort pattern lifted one level; a budget-exhausted automaton ends
`abort` with the last completion record attached — honest, never silent). Prior art
acknowledged, not copied: Harel statecharts / SCXML [GK] are the mature "automata of automata";
our form stays a flat DFA + budgets because the §5-tournament verdict (flat + verifiability
frozen top) applies one level up unchanged. The LLM remains the OUTER planner: it runs/aborts
composites and replans on their completion records; the automaton is the machine's dependable
middle layer between single routines and LLM turns.

Execution: the brain drives the composite through the SAME ScriptRequest slot, one routine at a
time, consuming R2 completion records as transition symbols. Dependencies: **R2 first** (the
alphabet), then the composite validator/codegen (state refs, transition symbols against the gate
vocabulary, reachability, budget presence on backward arcs, worst-path tick bound), then the
executor, then the cockpit UI (both levels rendered as state diagrams; hand-rolled SVG — no
external libs on the LAN-only bridge).

## §4.7 The LLM authoring loop (operator ask 2026-08-07; the answering LLM is the consumer)

What an LLM actually needs to author routines comfortably — stated first-hand by one:
1. **The whole vocabulary in one GET** — `/schema.json`: routine.schema.json + permitted_actions +
   perception_fields + param model + two canonical examples, served together. LLMs author JSON
   well against a visible contract and badly from memory.
2. **Surgical validation errors, returned in-band** — the validator's exact-path reports (already
   built) come back in the POST response; an LLM one-shots the fix when told the exact path, and
   loops forever on "invalid". The loud codegen (no silent mistranslation) is the same principle.
3. **The full loop over HTTP, no human, no recompile:** author → POST dry-run → install → appears
   in /playbook.json → run → typed completion record (R2) → correct. The alphabet closing the
   loop is why R2 shipped first.
4. **Hot-load without recompiling the brain** — the missing piece. The original codegen-not-
   runtime-parser decision explicitly deferred the loader "until routines are authored AT
   RUNTIME"; the operator just ordered that era open. The honest shape that keeps the brain
   JSON-free: the validated Python stays the ONLY compiler and emits `<name>.routine.bin` — the
   MotionScriptDef POD BYTES (standard-layout + trivially-copyable, already static_asserted) with
   a versioned refuse-loud header (magic, kRoutineBinVersion, sizeof(MotionScriptDef) — the
   SeenMap persistence pattern). The brain's loader: fread → header check → catalog append/replace
   (ids >= 100 only; hand-written 1-4 untouchable), cold cadence rescan. Byte parity Python↔C++
   is pinned by a PARITY GATE (a C++ test dumps the compiled catalog's def bytes; the Python
   emission must match exactly — the house rule for every new engine) and the offsets come from
   an offsetof generator (the proven gen_offsets.cpp pattern).
5. **Install surface:** bridge `POST /routines` (token-gated like /control): body = the routine
   JSON; the bridge runs validate (+ compile on pass) via the Python toolchain ALREADY on the
   box, installs .json+.bin into the routines dir, and returns the full validation report either
   way. `?dry_run=1` validates without installing. The composite (routineautomaton.v1) rides the
   same pipeline with its own POD (TransitionTable) when its executor lands.

## §4.9 The TAS core — micro-composition against adversity (operator ask 2026-08-08, corrected)

The operator's insight: the transferable nucleus of a TAS is composing a PRECISE, situation-
specific micro-plan against the KNOWN current state and executing it deterministically. The
correction applied (stated to the operator): an LLM picking individual blocks is the LAST
resort, not the first — the LLM decides at ~turn cadence while the dig-aware A* decides at
20 Hz with a fresh localmap, and that solver already exists live (LocalNav dig edges, Recovery's
23 maneuvers). The layered answer:

| Layer | Cadence | Owner | Status |
|---|---|---|---|
| Reflex (survival, MLG) | 20 Hz | machine | live |
| **Invocable solver-routines** — goto_xz, escape_to_surface, dig_to(x,y,z), bridge_to, scaffold_up | 20 Hz under LLM command | machine solves, LLM commands | **the gap = PF1/PF3**: today the solvers are autonomous drives, NOT routines; a stuck bot in manual has no button. Covers the operator's cave example in ONE call. |
| **TAS hatch** — LLM-composed block-order micro-routines | turn cadence | LLM authors, machine executes | needs: (a) `/terrain.json?x&y&z&r` — the localmap/SeenMap slice AS TEXT (columns, air pockets, block names, walkability); (b) coordinate-targeted act channels `dig_at{x,y,z}` / `place_at{x,y,z}` (each a per-block mini-solver: aim + sustained act + perception-verified change — the ObtainExecutor's existing mechanics, lifted to an act channel). The authoring loop (§4.7, LIVE) is the rest. |
| Composite automaton (§4.5) | event cadence | LLM authors the triples | in construction |

The escalation contract that makes it honest: each layer's FAILURE is a typed completion record
the next layer up replans on — solver fails "no-path-in-memory" → the LLM opens the TAS hatch
with /terrain.json → composes dig_at sequence → runs → typed result. Mobs half: combat dmg
events exist (amt); src attribution is the declared gap. Build order: composite lands first,
then PF1/PF3 solver-routines, then the hatch (/terrain.json + dig_at/place_at).

## §5. Phases (each ships + is visible in the cockpit)

- **R1 — the inventory + batch A+B.** Add move/menu-slot param bindings (the §2.3 construct);
  first-hand sweep of the [inferred] modules; ship batch A routines + `goto_xz` and friends;
  ACTION_INVENTORY.md becomes the registry of record for what is/isn't exposed and why.
- **R2 — typed results.** Completion records (outbox + routine_e), gate-derived `detail`,
  run-id correlation end-to-end; operator_loop consumes them (its prompt already carries acks).
- **R3 — the chain op.** Inbox op + brain queue + chain completion records + a cockpit
  chain-builder (the Dashboard already renders the feed; a small step-list UI).
- **R4 — close the LLM loop for real.** ANTHROPIC_API_KEY on the OMEN, operator_loop on the
  real model, replan demonstrated live: craft fails "missing planks" → model chains
  chop_tree→craft_planks→craft_table unaided. That demo IS the operator's example, verified.

Sizing (calibrated): R1 ≈ one session (the bindings are small; the sweep + ~8 routines is the
bulk). R2 ≈ half a session. R3 ≈ half a session. R4 ≈ small + spend.

## §6. Blind-spot flags ([GK] general knowledge, dispositions inline)

- **p0-p2 is only 3 floats** — the param model is the real ceiling for "general y
  parametrizable" (goto+radius+count fits; anything richer does not). Disposition: accept for
  R1-R3; spec a wider param block (p0..p7?) as its own future change — POD + ABI-untouched
  (params live brain-side), so it is cheap but not free (tests, codegen).
- **Outbox growth** — completion records make it chattier. Disposition: rotation is a later
  maid task; volume is tiny (records, not telemetry).
- **Semantic detail is gate-bounded** — a nav abort says "arrived_within failed d=7.2>1.5",
  not "a creeper blocked the path". Honest limit, declared: reasons are measurements, not
  narratives. The LLM gets the cortex/status for context.
- **Chain + auto mode** — a chain paused by survival for minutes surprises the LLM.
  Disposition: completion records carry a `waited` tick count [cheap]; manual mode avoids it.
- **Prior art** — this converges on MCP-style tool registries + typed results; nothing novel,
  which is the point: the shape is proven where the operator's LLMs already live.

## §7. Rejected alternatives
- **Runtime routine authoring now** (ROUTINE_AUTOMATA P4 Tier-2): heavier, needs a brain-side
  parser; chains + params cover the operator's composition need today. Deferred, not dead.
- **Brain-side conditional chains** (if/else in the chain op): rebuilds a planner below the
  LLM; contradicts the settled model. The LLM branches; the machine sequences.
- **One giant "do_anything" tool**: schema-free calls destroy the validator's admission gate
  and the playbook's honesty. The registry IS the contract.

Made with my soul - Swately <3
