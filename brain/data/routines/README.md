# brain/data/routines — the declarative routine home (ROUTINE_AUTOMATA P0)

**The one typed, labelled home for Phyriager routines.** This directory holds the
*shape-independent* half of the declarative routine format — the metadata **envelope**, the two
**leaf registries** that bound what a routine may touch, and example stubs. It is P0 of
[`../../../docs/planning/ROUTINE_AUTOMATA_MASTER_PLAN.md`](../../../docs/planning/ROUTINE_AUTOMATA_MASTER_PLAN.md)
and the concrete form of the Playbook in
[`../../../docs/planning/COCKPIT_MASTER_PLAN.md`](../../../docs/planning/COCKPIT_MASTER_PLAN.md) §3.2.

> **Scope note — the body is NOT here yet.** The automaton *body* (its internal shape:
> states-vs-tree-nodes, transitions, per-node timeouts, gate wiring) is owned by a separate
> `ARCHITECTURE_ANALYSIS_PROTOCOL` decision (ROUTINE_AUTOMATA §5). Everything in this directory
> treats `body` as an **opaque object** and marks every body-dependent piece `TODO(shape)`. The
> envelope + registries + validator leaf-checks are stable and can ship before that decision.

## Naming convention

- **One file per routine:** `<name>.routine.json`, where `<name>` is snake_case and equals the
  `name` field inside. (Example: `respawn.routine.json`, `chop_tree.routine.json`.)
- These routine files carry their version in an internal `version` field, **not** in the filename —
  distinct from the harvested-table convention `<name>_<version>.json` used elsewhere in
  `brain/data/`. A routine's identity is its `name`; its `version` evolves in place.
- Supporting files (fixed, one each, not per-routine):
  - `routine.schema.json` — the JSON Schema for the **envelope** (`body` opaque, `TODO(shape)`).
  - `permitted_actions.json` — the closed set of actuation primitives a body MAY emit.
  - `perception_fields.json` — the closed set of honest perception a predicate MAY read.

## The envelope (what `routine.schema.json` types)

| Field | Type | Meaning |
|---|---|---|
| `id` | int | Stable numeric id (Playbook / MotionCatalog key). Never reused. |
| `name` | string | snake_case; matches `<name>.routine.json`. |
| `type` | enum | `primitive` \| `coroutine` \| `composite` \| `operator` (executor family — see below). |
| `tier` | 0–3 | Complexity (0 = trivial one-shot … 3 = deep multi-stage). Orthogonal to `type`. |
| `tags` | enum[] | `movement` \| `combat` \| `craft` \| `inventory` \| `nav` \| `social` \| `meta` \| `world`. |
| `params` | obj[] | Formal params `{name, kind, default, doc}` (mirrors `MotionScriptDef` p0/p1/p2, named). |
| `doc` | string | One-line human description. |
| `risk` | enum | `safe` \| `reversible` \| `destructive`. |
| `capability` | string | Coarse capability tag (mirrors `ToolDescriptor` CapabilityTag); the routine may not exceed it. |
| `version` | string | semver-ish routine version. |
| `body` | object | **OPAQUE — `TODO(shape)`.** The automaton itself; sub-schema pending §5. |

## The type taxonomy — how a routine maps to an existing executor (COCKPIT §3.2)

`type` says *which executor already runs this*; the Playbook is a descriptor **view** over them, not
a third registry (COCKPIT §7 rejected a unifying rewrite):

- **`primitive`** → a **`ToolRegistry`** tool (`brain/src/tools/`, name-dispatched) — *only where it
  honestly actuates* (the 8 `GAME_ACTION` tools; most registry entries are perception/meta).
- **`coroutine`** → a **`MotionCatalog`** script (`MotionScript.hpp`, id-dispatched, `p0/p1/p2`,
  urgency-leased, **preemptible, gate-honest**). This is the natural spine; `respawn` mirrors
  `script_id::kRespawn`.
- **`composite`** → a **WorldGraph goal / obtain plan** (planning *what* to obtain — the routine
  layer must NOT duplicate WorldGraph + `search`; ROUTINE_AUTOMATA §4 corollary).
- **`operator`** → an **`OperatorInbox`** meta op (goal/pause/say and, per COCKPIT §3.3, the new
  `run`/`stop`/`queue` routine-level ops).

## The two leaf registries (the admission gate's leaves)

Verifiability is the load-bearing reason for this format (ROUTINE_AUTOMATA §2): a routine is
*verifiable by construction* — a static walk that (a) checks every predicate reads only contract
fields and (b) checks every action is in the permitted set. These two files are the ground truth for
(a) and (b); the walk that *extracts* references from the body is the `TODO(shape)` part.

- **`permitted_actions.json`** — the closed actuation set, derived first-hand from four sources
  (`source` names each): `motionscript-fieldbit` (the `FieldBit` enum), `rawcommand-field`
  (`RawCommand` fields), `menu-verb` (ABI v5 `menu_op::*`), `tool` (the `GAME_ACTION` tools).
- **`perception_fields.json`** — the closed predicate-readable set, derived from `RawPerception` +
  `RawVitals` and cross-checked against the `GateKind` predicate vocabulary. Honest only: no
  privileged telemetry, only what a player perceives.

## Validation

`../../../tools/validate_routine.py` (stdlib-only) validates each `*.routine.json`:
1. **envelope** against `routine.schema.json` (hand-rolled schema subset; `jsonschema` used if present);
2. **leaf-checks** — referenced actions ⊆ `permitted_actions.json`, referenced fields ⊆
   `perception_fields.json`;
3. the **body-structure walk** is a `TODO(shape)` stub (it cannot run until the body shape exists).

Run: `python tools/validate_routine.py` → prints `PASS`/`FAIL` per routine file.

<!-- Made with my soul - Swately <3 -->
