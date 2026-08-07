# COCKPIT_MASTER_PLAN — the operator's control-and-observation surface

**Plan tier:** **Tier 2** (PLAN_TIER §1.1.3 — it adds a *write* control endpoint on a LAN-exposed
port, i.e. a new actuation surface reachable off-box; that bears on the same trust boundary as
`SOCIAL_GUARD_MASTER_PLAN.md`, so it gets a risk register). **Status:** `designed`. **Governing
contracts:** `../../role/PHYRIAGER_ROLE.md` (the LLM occupies the role; the body sequences),
`PHYRIAGER_CANON §2` (the mod owns no decision logic), `../VISION.md §5` (trust boundary). **Date:**
2026-08-06. Grounded in a first-hand map of `tools/vision_ui/bridge.py`, `EventLog.hpp`, the
`ToolRegistry`/`MotionCatalog`/`OperatorInbox` catalogs, and the `VoyagerPlannerLogic` action loop.

---

## §1 — What the operator asked for (adopted verbatim)

Phyriager should NOT be a bot that is simply "always on". It should be **a large set of selectable
routines and coroutines** that an LLM *and* the human operator choose from to play Minecraft —
tool-call-like commands — with the **HTTP view synchronised in real time**, showing the branching of
those calls as they run. The view rises to **co-priority with the agent itself**: it is where the
human operator sees everything.

**Name:** **the Cockpit** — the one place the operator (LLM or human) sits: works the **controls**
(the routine catalog) and reads the **instruments** (the live view). Its parts: **Playbook** (the
routine catalog), **Dashboard** (the live view, today `vision_ui`), **Control bus** (the channel both
drivers write). (Alternatives offered: Console / Helm / Bridge — operator's call.)

## §2 — What already exists (the pleasant surprise — do NOT rebuild)

The map overturned the assumption that the view is a static poll. It is already substantial:

- **Real-time transport EXISTS.** `bridge.py` serves `/events` as **SSE**, already pushing
  `perception` @10 Hz (reconstructed absolute geometry), **`telemetry` live** (every new EventLog
  JSONL line as it lands), and `mind`/`digest`/`status` @1 Hz — plus `/frame.png` (the VLM camera,
  seq-guarded), `/localmap.bin` (3-D map), `/status.json` (cheap merged snapshot for LLM wake-ups).
  The push channel the Cockpit needs is **already there**.
- **Ground-truth event stream EXISTS.** `EventLog` (`EventLog.hpp`) — a PINNED append-only JSONL,
  envelope `{t,w,k,d}`, ~24 kinds incl. `prim_s`/`prim_e` (routine start/end pairs), `plan`, `goal`,
  `llm`, `act`, `combat`, `death`. Extensible by ADDING fields to `d` (consumers ignore unknowns).
- **Two catalogs EXIST** (but are disjoint — the core gap, §3): the LLM **`ToolRegistry`** (17
  schema-carrying, capability-tagged, name-dispatched JSON tools) and the **`MotionCatalog`** (id-
  dispatched, parameterised `p0/p1/p2`, urgency-leased, **preemptible, gate-honest** coroutines —
  mlg/melee/swim/respawn). The MotionCatalog is the natural spine for a unified routine catalog.
- **A control channel EXISTS.** `OperatorInbox` (JSONL inbox/outbox with an ack loop) — but
  **goal-level only** (pursue item id). No way yet to say "run routine X with these params".

## §3 — The architecture

### §3.1 — The keystone decision: the operator drives at the ROUTINE level, not the tick level

The map surfaced a trap: **the LLM's tool call is NOT the executed action.** `shm_emit_action`
overrides the LLM's raw tick-level choice with ~15 brain-owned drives (gather/drop/explore/survival),
and purpose-gates some tools to no-ops. A "tool-call tree" built from the LLM's `tool_calls` would
*misrepresent what the body actually did.*

Resolution — and it happens to match the operator's framing exactly: **the Playbook's unit is the
ROUTINE, not the keypress.** An LLM (or the human) selects a *routine* — an honest, gated, preemptible
coroutine (respawn, chop-a-tree, deposit-in-chest, go-to-landmark) — and the body's drives + survival
own the tick-level actuation *inside* it. The routine has a real start / success / abort, so the tree
reflects **what truly ran**. This dissolves the "override" problem instead of fighting it, and it is
the concrete form of the operator's destination: *LLMs operating routines by complexity.*

### §3.2 — Playbook: one catalog over the two that exist

A uniform **RoutineDescriptor** { id, name, tier (primitive / coroutine / composite), params-schema,
one-line doc, capability tag } that maps each entry to its existing executor:
- **coroutine** → a `MotionCatalog` script (activate via `ScriptRequest`);
- **composite** → a goal / obtain plan (the existing WorldGraph goal path);
- **primitive** → a `ToolRegistry` tool *only where it honestly actuates* (most are perception/meta).
The descriptor list is emitted as JSON (a new `/playbook.json`) so the Dashboard renders the catalog
and the LLM gets the same list as its selectable menu. **Reuse** the `ToolDescriptor` capability
tags + `MotionScriptDef` metadata; do not invent a third registry — the Playbook is a *view over* them.

### §3.3 — Control bus: OperatorInbox extended to routine level + a Dashboard POST

- Extend `OperatorInbox` ops from goal-level to **routine-level**: a new op `run` (routine id/name +
  params + urgency), plus `stop`/`queue`. Both drivers write the same JSONL — the human via the
  Dashboard, the LLM operator via the router. The brain dispatches a `run` op into a `ScriptRequest`
  (coroutine) or a goal (composite) — reusing the exact seam the auto-requesters already use.
- Add ONE **POST endpoint** to `bridge.py` (`/control`) that appends a validated op to the inbox JSONL.
  The bridge stays **read-only against SHM** (its safety invariant — it can never create a phantom
  region); the write is to a FILE (the inbox), so that invariant is preserved. See §6 (trust).

### §3.4 — Dashboard: the live call tree + the control panel

- Extend `EventLog` **additively**: `prim_s`/`prim_e` gain an optional `id` + `parent` in `d`, and a
  new kind `routine` d={id,parent,name,tier,src} marks a routine invocation (src = human|llm|drive).
  A routine that triggers a child routine sets the child's `parent`. The flat stream becomes a tree
  with zero schema break (PINNED = no dropped/renamed fields; adding is safe).
- Upgrade `index.html` (the Dashboard) to render, live from the SSE `telemetry` events: the **routine
  tree** (goal → routine → child routine → outcome, with honest aborts shown), the current state, and
  a **control panel** — the Playbook as buttons that POST to `/control`. Keeps the existing perception
  / frame / localmap panels.

### §3.5 — The LLM operator loop (Claude via the router)

The operator model (Claude via `tools/llm_router.py`, per the operator's affinity-phase choice) reads
`/status.json` + guard-passed chat (SOCIAL_GUARD), and picks routines from `/playbook.json`, writing
`run` ops to the inbox. This is the same control bus the human uses — one channel, two drivers.

## §4 — What to build (phased; each phase ships + is visible on the Dashboard)

- **P0 — un-break the view on ABI v5 (bug, do first).** `bridge.py` only knows perception ABI v3/v4;
  the v5 deploy bumped `kChannelVersion` to 5, so the perception header now reads 5 and the bridge
  **refuses the grifo** (the perception stream is dark right now). Fix: add `OFFSETS_V5` = a clone of
  `OFFSETS_V4` (perception layout is UNCHANGED in v5) with `version:5`, and register it in `PROFILES`.
  Small, safe (accepts v4 OR v5), necessary. Redeploy `bridge.py` + restart `PhyriagerView`.
- **P1 — Playbook read-only.** RoutineDescriptor + `/playbook.json` + a Dashboard catalog panel
  (display only). No control yet — just make the catalog visible and real.
- **P2 — the call tree.** EventLog additive `id`/`parent` + the `routine` kind; wire the existing
  auto-requesters (respawn/MLG) and the goal/obtain path to emit them; Dashboard renders the tree.
- **P3 — the control bus.** OperatorInbox `run`/`stop` ops + brain dispatch; `bridge.py` `/control`
  POST; Dashboard control-panel buttons. First human-triggered routine from the browser.
- **P4 — the LLM operator loop.** The router-driven operator selecting routines into the same bus,
  under SOCIAL_GUARD. This is where Cockpit and the social/guard plan meet.
- **P5 — grow the Playbook.** The "large set" — chest deposit/withdraw (also MENU_PRIMITIVE P2),
  craft (MENU_PRIMITIVE P3), go-to-landmark, patrol, follow, gather-N — each a routine, each a button.

## §5 — Reuse / build split (so nothing is reinvented)

| Need | Reuse (exists) | Build |
|---|---|---|
| Real-time push | `bridge.py` SSE `/events` | +`/playbook.json`, +`/control` POST |
| Event ground truth | `EventLog` JSONL {t,w,k,d} | +additive `id`/`parent`, +`routine` kind |
| Coroutine executor | `MotionCatalog`+`ScriptRequest`+activate/step | Playbook descriptors over it |
| Composite goals | WorldGraph goal path | route `run`(composite) into it |
| Control channel | `OperatorInbox` inbox/outbox+ack | +`run`/`stop`/`queue` ops |
| LLM driving | `llm_router.py` 2-tier | the operator loop (P4) |
| View surface | `index.html` perception/frame/localmap | +routine tree +control panel |

## §6 — Trust / risk register (Tier-2 obligation)

- **The `/control` POST is a new off-box actuation surface.** `bridge.py` binds `0.0.0.0` (LAN) so the
  bot can be watched from another machine — which now also means anyone on the LAN could POST a routine
  trigger. This is the SAME trust boundary as chat (`SOCIAL_GUARD` / VISION §5): whoever can write the
  control bus is effectively T4 by possession. Mitigations: bind the control endpoint to a token /
  loopback by default, keep `0.0.0.0` for the read-only view only, and treat browser triggers as the
  operator tier explicitly. **No routine may cross the PHYRIAGER_ROLE walls** (no cheat, no PVP-attack,
  no out-of-channel act) regardless of who triggers it — the routine catalog itself is capability-bounded.
- **The call tree must stay honest.** It reflects routines that *actually ran* (from EventLog ground
  truth), never the LLM's *intended* tool_calls — else the operator watches a fiction (§3.1).
- Inherited: SOCIAL_GUARD SR1–SR6, VISION §5.1 authority ladder (T0 default; UUID-keyed).

## §7 — Rejected alternatives

- **Build the tree from the LLM's `tool_calls`.** Rejected — the tool call ≠ the executed action
  (§3.1); the tree would lie. Ground it in EventLog routine start/end instead.
- **A third unified registry replacing ToolRegistry + MotionCatalog.** Rejected — needless churn; the
  Playbook is a *descriptor view* over the two existing executors, not a rewrite.
- **A new websocket / a second server for real-time.** Rejected — SSE already exists in `bridge.py`
  and carries the load; add endpoints, don't add a server.
- **Make the LLM drive tick-level tools.** Rejected — those get overridden by brain drives; routine-
  level is both honest and what the operator asked for.

<!-- Made with my soul - Swately <3 -->
