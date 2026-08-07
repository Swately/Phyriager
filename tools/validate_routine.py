#!/usr/bin/env python3
# tools/validate_routine.py — the P0 admission gate for declarative routines.
#
# ROUTINE_AUTOMATA_MASTER_PLAN §2 makes verifiability the load-bearing reason the routine
# format exists: a routine is "verifiable by construction — a static walk that checks every
# predicate reads only contract fields and every action is in the permitted primitive set".
# This validator is the SHAPE-INDEPENDENT half of that gate (P0):
#
#   1. ENVELOPE  — validate the metadata envelope against brain/data/routines/routine.schema.json
#                  (hand-rolled JSON-Schema subset; the `jsonschema` package is used if installed,
#                  but stdlib-only is the supported path — it is NOT a dependency).
#   2. LEAF CHECKS — every action the routine references must be in permitted_actions.json, and
#                    every predicate field it reads must be in perception_fields.json.
#   3. BODY WALK — the SHAPE-AWARE structural validation of the automaton body. The automaton
#                  shape was decided (ROUTINE_AUTOMATA §5): "RoutineScript v1", a flat labelled
#                  step-list. The walk now enforces: shape tag; label uniqueness + goto resolution
#                  + backward-budget; leaf mapping (act channels -> permitted_actions, gate kinds
#                  -> perception_fields, no milestone-on-milestone); param discipline (float->u16
#                  forbidden); pulse discipline; slot sweep; segment-charged tick-bound recompute;
#                  reachability. Capability/risk cross-check is informational for now.
#
# Stdlib only. Paths via tools/phyriager_paths.py (the project-root contract).
# Self-test: `python validate_routine.py --selftest` injects deliberately-broken bodies and proves
# each shape-aware check REJECTS them (the negative-test discipline — checks that fire, not vacuous).
import json
import os
import re
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phyriager_paths  # noqa: E402  (after sys.path fix-up, the tools/ twin of ProjectPaths.hpp)

# Optional: use the real json-schema validator if the operator has it installed. NOT required.
try:
    import jsonschema  # type: ignore
    _HAVE_JSONSCHEMA = True
except Exception:
    _HAVE_JSONSCHEMA = False


def routines_dir() -> Path:
    """<data_dir>/routines — the one typed routine home (REPO_MAP §3 / this dir's README)."""
    return phyriager_paths.data_dir() / "routines"


def _load_json(path: Path):
    return json.loads(path.read_text(encoding="utf-8"))


# ── (1) ENVELOPE — a small, honest JSON-Schema subset interpreter ────────────────────────────
# Supports exactly the keywords routine.schema.json uses: type, required, properties,
# additionalProperties, enum, minimum, maximum, minItems, uniqueItems, items, pattern. Unknown
# keywords (title, description, $comment, $schema, $id, _note) are ignored — so the `body`
# sub-schema ({"type":"object"}) validates as "is an object" and makes NO shape assumption.
_JSON_TYPE = {
    "object": dict,
    "array": list,
    "string": str,
    "integer": int,      # NB: bool is excluded explicitly below (bool is a Python int)
    "number": (int, float),
    "boolean": bool,
}


def _type_ok(value, tname: str) -> bool:
    if tname == "integer":
        return isinstance(value, int) and not isinstance(value, bool)
    if tname == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    py = _JSON_TYPE.get(tname)
    return isinstance(value, py) if py is not None else True


def _validate_subschema(value, schema: dict, path: str, errors: list) -> None:
    """Hand-rolled recursive check for the JSON-Schema subset used by the envelope schema."""
    t = schema.get("type")
    if t is not None and not _type_ok(value, t):
        errors.append(f"{path}: expected type {t}, got {type(value).__name__}")
        return  # a wrong container type makes deeper checks meaningless

    if "enum" in schema and value not in schema["enum"]:
        errors.append(f"{path}: {value!r} not in enum {schema['enum']}")

    if "pattern" in schema and isinstance(value, str):
        if re.search(schema["pattern"], value) is None:
            errors.append(f"{path}: {value!r} does not match pattern {schema['pattern']!r}")

    if isinstance(value, (int, float)) and not isinstance(value, bool):
        if "minimum" in schema and value < schema["minimum"]:
            errors.append(f"{path}: {value} < minimum {schema['minimum']}")
        if "maximum" in schema and value > schema["maximum"]:
            errors.append(f"{path}: {value} > maximum {schema['maximum']}")

    if isinstance(value, list):
        if "minItems" in schema and len(value) < schema["minItems"]:
            errors.append(f"{path}: {len(value)} items < minItems {schema['minItems']}")
        if schema.get("uniqueItems") and len(value) != len({json.dumps(v, sort_keys=True) for v in value}):
            errors.append(f"{path}: items are not unique")
        item_schema = schema.get("items")
        if isinstance(item_schema, dict):
            for i, elem in enumerate(value):
                _validate_subschema(elem, item_schema, f"{path}[{i}]", errors)

    if isinstance(value, dict):
        props = schema.get("properties", {})
        for req in schema.get("required", []):
            if req not in value:
                errors.append(f"{path}: missing required property '{req}'")
        if schema.get("additionalProperties") is False:
            for key in value:
                if key not in props:
                    errors.append(f"{path}: unexpected property '{key}' (additionalProperties: false)")
        for key, sub in props.items():
            if key in value and isinstance(sub, dict):
                _validate_subschema(value[key], sub, f"{path}.{key}", errors)


def validate_envelope(routine: dict, schema: dict) -> list:
    """Validate the routine ENVELOPE against routine.schema.json. Returns a list of error strings."""
    if _HAVE_JSONSCHEMA:
        errors = []
        v = jsonschema.Draft202012Validator(schema)
        for e in sorted(v.iter_errors(routine), key=lambda e: list(e.path)):
            loc = "/".join(str(p) for p in e.path) or "<root>"
            errors.append(f"{loc}: {e.message}")
        return errors
    errors: list = []
    _validate_subschema(routine, schema, "<root>", errors)
    return errors


# ── (2) LEAF CHECKS — the closed permitted-action / perception-field sets ─────────────────────
def load_permitted_actions() -> set:
    data = _load_json(routines_dir() / "permitted_actions.json")
    return {a["action"] for a in data.get("actions", [])}


def load_perception_fields() -> set:
    data = _load_json(routines_dir() / "perception_fields.json")
    return {f["field"] for f in data.get("fields", [])}


def check_actions(referenced, permitted: set) -> list:
    """Leaf check: every referenced action must be in the permitted-action set."""
    return [f"action '{a}' is not in permitted_actions.json"
            for a in referenced if a not in permitted]


def check_fields(referenced, perception: set) -> list:
    """Leaf check: every referenced predicate field must be in the perception-field set."""
    return [f"predicate field '{f}' is not in perception_fields.json"
            for f in referenced if f not in perception]


def extract_body_references(body: dict):
    """Pull the (actions, fields) a routine body references, for the leaf checks.

    SHAPE-INDEPENDENT P0 BRIDGE. The AUTHORITATIVE extraction is a shape-aware walk of the body
    (it must visit every transition/node once the automaton shape is chosen — see
    walk_body_structure's TODO(shape)). Until that shape exists there is no body graph to walk,
    so this reads two OPTIONAL, flat, shape-agnostic declared-reference lists that a P0 placeholder
    body may carry:
        body["uses_actions"]  : list[str]  — actuation primitives the body will emit
        body["reads_fields"]  : list[str]  — perception fields the body's predicates will read
    These are leaf metadata (no states/nodes/transitions implied), so they are valid regardless of
    which shape §5 picks; the shape-aware walk will supersede them by DERIVING the same lists from
    the real body and cross-checking against these declarations.
    """
    if not isinstance(body, dict):
        return [], []
    actions = list(body.get("uses_actions", []) or [])
    fields = list(body.get("reads_fields", []) or [])
    return actions, fields


# ── (3) BODY-STRUCTURE WALK — SHAPE-AWARE (RoutineScript v1, ROUTINE_AUTOMATA §5) ──────────────
# The automaton shape is a flat labelled step-list. The walk below is the authoritative
# verifiability gate: a static graph walk over the body that proves every predicate reads only
# contract fields, every action is permitted, every jump resolves, the worst-case tick bound is
# honest, and no step is dead. Stdlib only; each check is its own clear function.

SHAPE = "routinescript.v1"

# Gate kind -> the perception_fields.json field(s) the predicate READS. [] = reads no raw field
# (timeout / milestone gates). Every non-empty entry is cross-checked against perception_fields.json.
GATE_KIND_FIELDS = {
    "none": [], "timeout_only": [],
    "fall_dist_above": ["vitals.fall_distance"], "fall_dist_below": ["vitals.fall_distance"],
    "ground_below_within": ["vision"], "on_ground": ["on_ground"],
    "speed_below": ["vitals.vx", "vitals.vz"], "arrived_within": ["px", "pz"],
    "in_water": ["in_water"], "not_in_water": ["in_water"],
    "air_below": ["vitals.air"], "health_below": ["health"], "food_above": ["food"],
    "inv_has": ["inv"], "inv_lacks": ["inv"], "holding_item": ["gear"],
    "screen_is": ["open_screen"], "screen_not": ["open_screen"],
    "screen_any": ["open_screen"], "screen_none": ["open_screen"],
    "milestone_holds": [], "milestone_lost": [],
}
GATE_KINDS = set(GATE_KIND_FIELDS)
MILESTONE_GATE_KINDS = {"milestone_holds", "milestone_lost"}

# act channel key -> the permitted_actions.json action it emits. `emit` is a mode, not a channel.
ACT_KEY_ACTION = {
    "attack": "F_ATTACK", "use": "F_USE", "move": "F_MOVE", "jump": "F_JUMP",
    "yaw": "F_YAW", "pitch": "F_PITCH", "hold_item": "F_HOLD", "hold_slot_bits": "F_HOLD",
    "sneak": "F_SNEAK", "sprint": "F_SPRINT", "menu": "F_MENU",
    "craft_item": "craft_item", "smelt_item": "smelt_item", "curate_item": "curate_item",
    "drop_item": "drop_item", "say": "say", "inspect": "inspect", "map_range": "map_range",
}
MENU_OP_ACTION = {"respawn": "menu:respawn", "click": "menu:click", "close": "menu:close",
                  "move_item": "menu:move_item"}

# act channels that MUST be single-edge (emit in {pulse, once}) — a menu click / craft / say is a
# discrete event, never a held level (PULSE discipline).
PULSE_REQUIRED_KEYS = {"menu", "craft_item", "smelt_item", "curate_item", "drop_item", "say"}

# param kinds (envelope params[].kind) that fit each numeric slot domain. A uint slot is an
# item_id / screen / count / index; a float slot is a threshold / coordinate / angle. float in a
# uint slot is the FORBIDDEN float->u16 coercion. bool/string fit no numeric slot.
UINT_OK_KINDS = {"int", "item_id", "block_id", "screen"}
FLOAT_OK_KINDS = {"float", "int"}

# Informational cross-check (9) sets.
ACTUATION_ACT_KEYS = {
    "attack", "use", "move", "jump", "menu", "craft_item", "smelt_item", "curate_item",
    "drop_item", "hold_item", "say", "sneak", "sprint", "yaw", "pitch", "map_range", "inspect",
}
WORLD_MUTATING_ACT_KEYS = {"attack", "use", "craft_item", "smelt_item", "curate_item", "drop_item"}


def _is_int(v) -> bool:
    return isinstance(v, int) and not isinstance(v, bool)


def _index_labels(steps) -> tuple:
    """Map label -> step index; report duplicates. (check 2 — uniqueness.)"""
    idx, errors = {}, []
    for i, s in enumerate(steps):
        lbl = s.get("label") if isinstance(s, dict) else None
        if not isinstance(lbl, str):
            errors.append(f"step[{i}]: missing/invalid 'label' (all jump targets are labels)")
            continue
        if lbl in idx:
            errors.append(f"step[{i}]: duplicate label {lbl!r} (labels MUST be unique)")
        else:
            idx[lbl] = i
    return idx, errors


def _collect_edges(steps, guards, label_to_idx) -> list:
    """Every goto edge: step on_success/on_fail + guard do. A step edge is backward when its target
    index <= its source index. A guard edge is a body-wide loop (it can fire at any step), so it is
    charged as backward with span [target .. last step]."""
    edges = []
    n = len(steps)
    for i, s in enumerate(steps):
        for key in ("on_success", "on_fail"):
            v = s.get(key)
            if isinstance(v, dict) and "goto" in v:
                tgt = v["goto"]
                tidx = label_to_idx.get(tgt) if isinstance(tgt, str) else None
                edges.append({
                    "where": f"step[{i}]({s.get('label', '?')}).{key}", "kind": "step",
                    "source": i, "target_label": tgt, "target_idx": tidx,
                    "budget": v.get("budget"), "backward": (tidx is not None and tidx <= i),
                })
    for j, g in enumerate(guards):
        do = g.get("do") if isinstance(g, dict) else None
        if isinstance(do, dict) and "goto" in do:
            tgt = do["goto"]
            tidx = label_to_idx.get(tgt) if isinstance(tgt, str) else None
            edges.append({
                "where": f"guard[{j}]({g.get('name', '?')}).do", "kind": "guard",
                "source": (n - 1), "target_label": tgt, "target_idx": tidx,
                "budget": do.get("budget"), "backward": True,
            })
    return edges


def _iter_gates(steps, guards, milestones):
    """Yield (gate, context) for EVERY gate in the body — step enter/success/abort/satisfied_when,
    repeat.until, milestone.holds_when, guard.when."""
    for i, s in enumerate(steps):
        lbl = s.get("label", "?")
        for key in ("enter", "success", "abort", "satisfied_when"):
            g = s.get(key)
            if isinstance(g, dict):
                yield g, f"step[{i}]({lbl}).{key}"
        rep = s.get("repeat")
        if isinstance(rep, dict) and isinstance(rep.get("until"), dict):
            yield rep["until"], f"step[{i}]({lbl}).repeat.until"
    for m in milestones:
        if isinstance(m, dict) and isinstance(m.get("holds_when"), dict):
            yield m["holds_when"], f"milestone[{m.get('name')}].holds_when"
    for j, g in enumerate(guards):
        if isinstance(g, dict) and isinstance(g.get("when"), dict):
            yield g["when"], f"guard[{j}]({g.get('name', '?')}).when"


def _iter_param_slots(steps, guards, milestones):
    """Yield (value, domain, context) for every slot that accepts a $param — domain in {float,uint}.
    Float slots: gate.a, act.yaw/pitch, act.move.dx/dz. Uint slots: gate.item, act.hold_item,
    act.menu.slot/arg, act.{craft,smelt,curate,drop}_item, repeat.count."""
    for gate, ctx in _iter_gates(steps, guards, milestones):
        if "a" in gate:
            yield gate["a"], "float", f"{ctx}.a"
        if "item" in gate:
            yield gate["item"], "uint", f"{ctx}.item"
    for i, s in enumerate(steps):
        lbl = s.get("label", "?")
        act = s.get("act")
        if isinstance(act, dict):
            for k in ("yaw", "pitch"):
                if k in act:
                    yield act[k], "float", f"step[{i}]({lbl}).act.{k}"
            mv = act.get("move")
            if isinstance(mv, dict):
                for k in ("dx", "dz"):
                    if k in mv:
                        yield mv[k], "float", f"step[{i}]({lbl}).act.move.{k}"
            for k in ("hold_item", "craft_item", "smelt_item", "curate_item", "drop_item"):
                if k in act:
                    yield act[k], "uint", f"step[{i}]({lbl}).act.{k}"
            menu = act.get("menu")
            if isinstance(menu, dict):
                for k in ("slot", "arg"):
                    if k in menu:
                        yield menu[k], "uint", f"step[{i}]({lbl}).act.menu.{k}"
        rep = s.get("repeat")
        if isinstance(rep, dict) and "count" in rep:
            yield rep["count"], "uint", f"step[{i}]({lbl}).repeat.count"


def check_labels(steps, guards, label_to_idx) -> list:
    """(2) Every goto resolves to a label; backward edges MUST carry a budget; total backward
    budget <= 32. (Uniqueness is reported by _index_labels.)"""
    errors = []
    total = 0
    for e in _collect_edges(steps, guards, label_to_idx):
        if e["target_idx"] is None:
            errors.append(f"{e['where']}: goto {e['target_label']!r} does not resolve to a step label")
            continue
        if e["backward"]:
            if not _is_int(e["budget"]):
                errors.append(f"{e['where']}: backward goto to {e['target_label']!r} MUST carry an integer budget")
            else:
                total += e["budget"]
    if total > 32:
        errors.append(f"total backward budget {total} exceeds the cap of 32")
    return errors


def check_leaves(steps, guards, milestones, permitted, perception) -> list:
    """(3) Every act channel -> permitted_actions.json; every gate kind's field(s) ->
    perception_fields.json; a milestone's holds_when may not itself be a milestone gate."""
    errors = []
    milestone_names = {m.get("name") for m in milestones if isinstance(m, dict)}

    for i, s in enumerate(steps):
        act = s.get("act")
        if not isinstance(act, dict):
            continue
        lbl = s.get("label", "?")
        for key in act:
            if key == "emit":
                continue
            action = ACT_KEY_ACTION.get(key)
            if action is None:
                errors.append(f"step[{i}]({lbl}).act: unknown channel {key!r}")
                continue
            if action not in permitted:
                errors.append(f"step[{i}]({lbl}).act.{key} -> action {action!r} not in permitted_actions.json")
            if key == "menu" and isinstance(act[key], dict):
                op = act[key].get("op")
                mv = MENU_OP_ACTION.get(op)
                if mv is None:
                    errors.append(f"step[{i}]({lbl}).act.menu.op {op!r} is not a known menu verb")
                elif mv not in permitted:
                    errors.append(f"step[{i}]({lbl}).act.menu.op -> {mv!r} not in permitted_actions.json")

    for gate, ctx in _iter_gates(steps, guards, milestones):
        kind = gate.get("kind")
        if kind not in GATE_KINDS:
            errors.append(f"{ctx}: unknown gate kind {kind!r}")
            continue
        for f in GATE_KIND_FIELDS[kind]:
            if f not in perception:
                errors.append(f"{ctx}: gate kind {kind!r} reads field {f!r} not in perception_fields.json")
        if kind in MILESTONE_GATE_KINDS and gate.get("milestone") not in milestone_names:
            errors.append(f"{ctx}: references unknown milestone {gate.get('milestone')!r}")

    for m in milestones:
        if not isinstance(m, dict):
            continue
        hw = m.get("holds_when")
        if isinstance(hw, dict) and hw.get("kind") in MILESTONE_GATE_KINDS:
            errors.append(f"milestone[{m.get('name')}].holds_when uses {hw.get('kind')!r}: "
                          f"milestone-on-milestone is forbidden")
    return errors


def check_params(routine, steps, guards, milestones) -> list:
    """(4) Every $ref exists in envelope params[]; its kind fits the slot domain. float->u16
    (a float param in a uint slot) is FORBIDDEN."""
    errors = []
    param_kinds = {}
    for p in routine.get("params", []) or []:
        if isinstance(p, dict) and isinstance(p.get("name"), str):
            param_kinds[p["name"]] = p.get("kind")

    for value, domain, ctx in _iter_param_slots(steps, guards, milestones):
        if not (isinstance(value, str) and value.startswith("$")):
            continue
        name = value[1:]
        if name not in param_kinds:
            errors.append(f"{ctx}: {value!r} does not reference any envelope params[] entry")
            continue
        kind = param_kinds[name]
        if domain == "uint":
            if kind == "float":
                errors.append(f"{ctx}: float param {value!r} in a uint slot -- float->u16 coercion FORBIDDEN")
            elif kind not in UINT_OK_KINDS:
                errors.append(f"{ctx}: param {value!r} kind {kind!r} does not fit a uint slot")
        else:  # float slot
            if kind not in FLOAT_OK_KINDS:
                errors.append(f"{ctx}: param {value!r} kind {kind!r} does not fit a float slot")
    return errors


def check_pulse(steps) -> list:
    """(5) menu/craft/smelt/curate/drop/say require emit in {pulse,once}; emit==once needs
    timeout_ticks >= 2 (so the single edge survives the >=2-tick channel wall)."""
    errors = []
    for i, s in enumerate(steps):
        act = s.get("act")
        if not isinstance(act, dict):
            continue
        lbl = s.get("label", "?")
        emit = act.get("emit", "hold")
        present = sorted(k for k in PULSE_REQUIRED_KEYS if k in act)
        if present and emit not in ("pulse", "once"):
            errors.append(f"step[{i}]({lbl}).act: channels {present} require emit in (pulse,once), got {emit!r}")
        if emit == "once":
            t = s.get("timeout_ticks", 0)
            if not _is_int(t) or t < 2:
                errors.append(f"step[{i}]({lbl}): emit=once requires timeout_ticks >= 2, got {t!r}")
    return errors


def check_slot_sweep(steps) -> list:
    """(6) If a repeat has slot_stride and the act's menu.slot is numeric, the last swept slot
    menu.slot + (max-1)*slot_stride must stay <= 53 (POD container-slot range)."""
    errors = []
    for i, s in enumerate(steps):
        rep, act = s.get("repeat"), s.get("act")
        if not (isinstance(rep, dict) and "slot_stride" in rep and isinstance(act, dict)):
            continue
        menu = act.get("menu")
        if not isinstance(menu, dict):
            continue
        slot, stride, mx = menu.get("slot"), rep.get("slot_stride"), rep.get("max", 1)
        if not all(_is_int(x) for x in (slot, stride, mx)):
            continue
        last = slot + (mx - 1) * stride
        if last > 53:
            errors.append(f"step[{i}]({s.get('label', '?')}): slot sweep menu.slot({slot}) + "
                          f"(max-1={mx - 1})*stride({stride}) = {last} > 53")
    return errors


def recompute_tick_bound(body) -> int:
    """(7) The segment-charged worst-case brain-tick bound.

    BOUND = sum_i  timeout_i * (enter_i present ? 2 : 1) * repeat_max_i * mult_i
    where mult_i = 1 + sum of budget(e) over backward edges e whose span covers step i. A step edge
    spans [target .. source]; a guard edge (a body-wide loop) spans [target .. last step].
    'enter present' = the step carries an enter gate whose kind != none (a real wait charged at the
    executor's separate enter-wait budget of up to timeout, on top of the armed run of up to
    timeout -- MotionScript's enter_wait and ticks_in_step are distinct max_ticks counters)."""
    steps = body.get("steps") or []
    guards = body.get("guards") or []
    label_to_idx, _ = _index_labels(steps)
    edges = _collect_edges(steps, guards, label_to_idx)
    n = len(steps)

    def mult(i):
        m = 1
        for e in edges:
            if not e["backward"] or e["target_idx"] is None or not _is_int(e["budget"]):
                continue
            lo = e["target_idx"]
            hi = (n - 1) if e["kind"] == "guard" else e["source"]
            if lo <= i <= hi:
                m += e["budget"]
        return m

    total = 0
    for i, s in enumerate(steps):
        timeout = s.get("timeout_ticks", 0)
        if not _is_int(timeout):
            timeout = 0
        enter = s.get("enter")
        efac = 2 if (isinstance(enter, dict) and enter.get("kind") not in (None, "none")) else 1
        rep = s.get("repeat")
        rmax = rep.get("max", 1) if isinstance(rep, dict) else 1
        if not _is_int(rmax) or rmax < 1:
            rmax = 1
        total += timeout * efac * rmax * mult(i)
    return total


def check_tick_bound(body) -> list:
    """(7) Reject if the recomputed bound differs from the declared tick_bound, or exceeds 6000."""
    errors = []
    computed = recompute_tick_bound(body)
    declared = body.get("tick_bound")
    if computed != declared:
        errors.append(f"tick_bound: declared {declared!r} != recomputed {computed} (segment-charged worst case)")
    if computed > 6000:
        errors.append(f"tick_bound: recomputed {computed} exceeds the 6000-tick cap (5 min @20Hz)")
    return errors


def check_reachability(steps, guards, label_to_idx) -> list:
    """(8) Every step reachable from step 0 via fallthrough (on_success 'next') + resolved edges +
    guard gotos (a guard can fire during any reached step). Dead steps are rejected."""
    errors = []
    n = len(steps)
    if n == 0:
        return ["body has no steps"]

    succ = {i: set() for i in range(n)}
    for i, s in enumerate(steps):
        os_ = s.get("on_success", "next")
        if isinstance(os_, dict) and "goto" in os_:
            t = label_to_idx.get(os_["goto"]) if isinstance(os_["goto"], str) else None
            if t is not None:
                succ[i].add(t)
        elif os_ in ("next", None):
            if i + 1 < n:
                succ[i].add(i + 1)
        # "done" / "fail" terminate — no successor edge.
        of = s.get("on_fail", "abort")
        if isinstance(of, dict) and "goto" in of:
            t = label_to_idx.get(of["goto"]) if isinstance(of["goto"], str) else None
            if t is not None:
                succ[i].add(t)
        # "abort" terminates — no successor edge.

    guard_targets = set()
    for g in guards:
        do = g.get("do") if isinstance(g, dict) else None
        if isinstance(do, dict) and "goto" in do:
            t = label_to_idx.get(do["goto"]) if isinstance(do["goto"], str) else None
            if t is not None:
                guard_targets.add(t)

    reachable, frontier = set(), {0}
    while frontier:
        i = frontier.pop()
        if i in reachable:
            continue
        reachable.add(i)
        frontier |= (succ[i] - reachable)
        frontier |= (guard_targets - reachable)  # guards fire during any reached step

    for i, s in enumerate(steps):
        if i not in reachable:
            errors.append(f"step[{i}]({s.get('label', '?')}) is unreachable from step 0 (dead step)")
    return errors


def capability_risk_info(routine) -> list:
    """(9) Capability / risk cross-check — INFORMATIONAL only for now (never fails admission)."""
    notes = []
    body = routine.get("body") or {}
    used = set()
    for s in (body.get("steps") or []):
        act = s.get("act")
        if isinstance(act, dict):
            used |= {k for k in act if k != "emit"}
    cap = routine.get("capability") or ""
    if ("perception" in cap or cap == "meta") and (used & ACTUATION_ACT_KEYS):
        notes.append(f"capability {cap!r} but body emits actuation channels "
                     f"{sorted(used & ACTUATION_ACT_KEYS)}")
    mut = used & WORLD_MUTATING_ACT_KEYS
    if routine.get("risk") == "safe" and mut:
        notes.append(f"risk 'safe' but body emits world-mutating channels {sorted(mut)}")
    return notes


def walk_body_structure(routine: dict, body: dict, permitted: set, perception: set) -> list:
    """The shape-aware admission walk. Returns [] on PASS, else a list of structural error strings.
    Self-sufficient (does not assume the envelope layer validated the body deeply, since the
    stdlib envelope interpreter ignores oneOf/$ref/allOf)."""
    # (1) shape — everything below assumes RoutineScript v1.
    shape = body.get("shape")
    if shape != SHAPE:
        return [f"body.shape {shape!r} != required {SHAPE!r}"]

    steps = body.get("steps")
    if not isinstance(steps, list) or not steps:
        return ["body.steps must be a non-empty array"]
    guards = body.get("guards") or []
    milestones = body.get("milestones") or []

    label_to_idx, errors = _index_labels(steps)          # (2) uniqueness
    errors += check_labels(steps, guards, label_to_idx)  # (2) resolution + budget
    errors += check_leaves(steps, guards, milestones, permitted, perception)  # (3)
    errors += check_params(routine, steps, guards, milestones)                # (4)
    errors += check_pulse(steps)                          # (5)
    errors += check_slot_sweep(steps)                     # (6)
    errors += check_tick_bound(body)                      # (7)
    errors += check_reachability(steps, guards, label_to_idx)  # (8)
    return errors


# ── Orchestration ─────────────────────────────────────────────────────────────────────────────
def validate_routine_file(path: Path, schema: dict, permitted: set, perception: set) -> tuple:
    """Validate one <name>.routine.json. Returns (errors, info): errors=[] on PASS; info carries the
    informational capability/risk notes (never a failure)."""
    errors: list = []
    info: list = []
    try:
        routine = _load_json(path)
    except Exception as e:
        return [f"could not parse JSON: {e}"], []

    # (1) envelope
    errors += validate_envelope(routine, schema)

    # (2) legacy flat-list leaf checks (inert for RoutineScript bodies; kept for placeholder bodies)
    #     + (3) the shape-aware walk = the authoritative leaf + structure gate.
    body = routine.get("body")
    if isinstance(body, dict):
        ref_actions, ref_fields = extract_body_references(body)
        errors += check_actions(ref_actions, permitted)
        errors += check_fields(ref_fields, perception)
        errors += walk_body_structure(routine, body, permitted, perception)
        info += capability_risk_info(routine)  # (9) informational only
    elif "body" in routine:
        errors.append("<root>.body: expected an object")

    # name/filename agreement (cheap consistency guard)
    stem = path.name[:-len(".routine.json")] if path.name.endswith(".routine.json") else path.stem
    if isinstance(routine.get("name"), str) and routine["name"] != stem:
        errors.append(f"name '{routine['name']}' != filename stem '{stem}'")

    return errors, info


def main(argv) -> int:
    if "--selftest" in argv:
        return _selftest()

    rdir = routines_dir()
    schema_path = rdir / "routine.schema.json"
    if not schema_path.is_file():
        print(f"FATAL: schema not found at {schema_path}")
        return 2
    schema = _load_json(schema_path)
    permitted = load_permitted_actions()
    perception = load_perception_fields()

    # Explicit file args, else every *.routine.json in the routines home.
    args = [a for a in argv[1:] if not a.startswith("--")]
    if args:
        targets = [Path(a) for a in args]
    else:
        targets = sorted(rdir.glob("*.routine.json"))

    if not targets:
        print(f"(no *.routine.json found in {rdir})")
        return 0

    print(f"validate_routine: {len(permitted)} permitted actions, "
          f"{len(perception)} perception fields, {len(targets)} routine file(s)\n")

    n_fail = 0
    for path in targets:
        errors, info = validate_routine_file(path, schema, permitted, perception)
        if errors:
            n_fail += 1
            print(f"FAIL  {path.name}")
            for e in errors:
                print(f"        - {e}")
        else:
            print(f"PASS  {path.name}")
        for m in info:
            print(f"        (info) {m}")

    print(f"\n{len(targets) - n_fail}/{len(targets)} passed"
          + ("" if not n_fail else f", {n_fail} FAILED"))
    return 1 if n_fail else 0


# ── Negative self-test — prove the shape-aware checks FIRE (not vacuously) ────────────────────
def _valid_selftest_routine() -> dict:
    """A minimal VALID RoutineScript v1 routine (chop_tree-shaped): 3 steps, one milestone, one
    guard, a backward budgeted edge, a repeat. Its recomputed tick_bound is 2100. Each negative
    case below mutates a COPY of this so exactly one violation is injected at a time."""
    return {
        "id": 999, "name": "selftest", "type": "coroutine", "tier": 1,
        "tags": ["world"],
        "params": [
            {"name": "max_logs", "kind": "int", "doc": "count"},
            {"name": "search_radius", "kind": "float", "doc": "blocks"},
        ],
        "doc": "self-test fixture", "risk": "reversible",
        "capability": "game_action", "version": "1.0",
        "body": {
            "shape": "routinescript.v1",
            "tick_bound": 2100,
            "milestones": [
                {"name": "has_axe", "holds_when": {"kind": "holding_item", "item": 1248}},
            ],
            "guards": [
                {"name": "bail_low_health", "when": {"kind": "health_below", "a": 6}, "do": "abort"},
            ],
            "steps": [
                {"label": "approach", "timeout_ticks": 200,
                 "act": {"emit": "hold", "move": {"dx": 0, "dz": 8}, "sprint": 1},
                 "success": {"kind": "arrived_within", "a": 1.5},
                 "on_success": "next", "on_fail": "abort"},
                {"label": "equip_axe", "timeout_ticks": 20,
                 "act": {"emit": "hold", "hold_item": 1248},
                 "success": {"kind": "holding_item", "item": 1248},
                 "on_success": "next", "on_fail": "abort"},
                {"label": "mine", "timeout_ticks": 40,
                 "enter": {"kind": "milestone_holds", "milestone": "has_axe"},
                 "satisfied_when": {"kind": "inv_has", "item": 894, "a": "$max_logs"},
                 "act": {"emit": "pulse", "attack": 1},
                 "repeat": {"max": 6, "until": {"kind": "inv_has", "item": 894, "a": "$max_logs"}},
                 "success": {"kind": "inv_has", "item": 894, "a": "$max_logs"},
                 "on_success": "done", "on_fail": {"goto": "approach", "budget": 2}},
            ],
        },
    }


def _selftest() -> int:
    """Inject one broken construct at a time and assert the walk REJECTS each with the expected
    error. Proves the checks are live, not vacuous. Exit 0 iff every violation is caught AND the
    untouched baseline passes cleanly."""
    permitted = load_permitted_actions()
    perception = load_perception_fields()

    def m_numeric_goto(r):            # (2) a goto by index, not a label
        r["body"]["steps"][2]["on_fail"] = {"goto": 2, "budget": 2}

    def m_backward_no_budget(r):      # (2) a backward goto missing its budget
        r["body"]["steps"][2]["on_fail"] = {"goto": "approach"}

    def m_wrong_tick_bound(r):        # (7) declared bound != recomputed
        r["body"]["tick_bound"] = 999

    def m_unknown_gate(r):            # (3) a gate kind that is not in the vocabulary
        r["body"]["steps"][0]["success"] = {"kind": "teleport_within", "a": 1.5}

    def m_milestone_on_milestone(r):  # (3) a milestone whose holds_when is itself a milestone gate
        r["body"]["milestones"][0]["holds_when"] = {"kind": "milestone_holds", "milestone": "has_axe"}

    def m_float_to_u16(r):            # (4) a float param dropped into a uint slot
        r["body"]["steps"][1]["act"]["hold_item"] = "$search_radius"

    def m_unknown_param(r):           # (4) a $ref to a non-existent envelope param
        r["body"]["steps"][2]["success"] = {"kind": "inv_has", "item": 894, "a": "$nope"}

    def m_dead_step(r):               # (8) make later steps unreachable
        r["body"]["steps"][0]["on_success"] = "done"

    def m_bad_shape(r):               # (1) wrong shape tag
        r["body"]["shape"] = "behaviour_tree.v9"

    cases = [
        ("(1) wrong shape tag", m_bad_shape, "!= required"),
        ("(2) numeric goto (index, not label)", m_numeric_goto, "does not resolve to a step label"),
        ("(2) backward goto without budget", m_backward_no_budget, "MUST carry an integer budget"),
        ("(3) unknown gate kind", m_unknown_gate, "unknown gate kind"),
        ("(3) milestone-on-milestone", m_milestone_on_milestone, "milestone-on-milestone is forbidden"),
        ("(4) float->u16 coercion", m_float_to_u16, "float->u16 coercion FORBIDDEN"),
        ("(4) unknown $param ref", m_unknown_param, "does not reference any envelope params"),
        ("(7) wrong declared tick_bound", m_wrong_tick_bound, "declared 999"),
        ("(8) unreachable / dead step", m_dead_step, "unreachable from step 0"),
    ]

    print("negative self-test -- proving the shape-aware checks fire (not vacuous):\n")
    ok = True

    base = _valid_selftest_routine()
    base_errors = walk_body_structure(base, base["body"], permitted, perception)
    if base_errors:
        ok = False
        print("  BASELINE valid routine was UNEXPECTEDLY rejected:")
        for e in base_errors:
            print(f"      - {e}")
    else:
        print(f"  baseline valid routine: PASS (0 errors); recomputed tick_bound = "
              f"{recompute_tick_bound(base['body'])}\n")

    for desc, mutate, expect in cases:
        r = json.loads(json.dumps(base))   # deep copy
        mutate(r)
        errs = walk_body_structure(r, r["body"], permitted, perception)
        hit = any(expect in e for e in errs)
        caught = bool(errs) and hit
        ok = ok and caught
        print(f"  [{'REJECTED' if caught else 'NOT-CAUGHT'}] {desc}")
        if errs:
            for e in errs:
                print(f"      - {e}{'   <-- expected' if expect in e else ''}")
        else:
            print("      - (no errors produced!)")
        print()

    print("SELF-TEST", "PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))

# Made with my soul - Swately <3
