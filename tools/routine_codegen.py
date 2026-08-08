#!/usr/bin/env python3
# tools/routine_codegen.py — RoutineScript v1 JSON -> C++ POD catalog (ROUTINE_AUTOMATA §9 inc 7).
#
# The routine.json files are the SOURCE OF TRUTH; this emits a C++ initializer (build_routine_catalog)
# that fills MotionScriptDef PODs the brain compiles. It is the "compiler" from the declarative,
# statically-validated automaton to the executor's POD. Every routine is VALIDATED (validate_routine.py)
# before it is emitted — the admission gate runs first, so a routine that fails the walk never reaches C++.
#
# WHY codegen and not a runtime JSON parser: the brain has no JSON library (hand-rolled table parsers),
# and a recursive runtime parser in the noexcept hot path is cost + risk for no benefit until routines are
# authored AT RUNTIME (ROUTINE_AUTOMATA P4, the Tier-2 line, deliberately deferred). Codegen reuses the
# already-validated Python and keeps the brain simple; the runtime loader replaces it when P4 arrives.
#
# Usage:  python routine_codegen.py [--out <file.cpp>]   (default: brain/src/routine_catalog.gen.cpp)
# Stdlib only. Paths via phyriager_paths.
import os
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phyriager_paths  # noqa: E402
import validate_routine as vr  # noqa: E402  (reuse the parser, validator, and the constant maps)

# ── JSON token -> C++ symbol maps (kept adjacent to validate_routine's vocabularies) ─────────────
GATE_KIND_CPP = {
    "none": "None", "timeout_only": "TimeoutOnly",
    "fall_dist_above": "FallDistAbove", "fall_dist_below": "FallDistBelow",
    "ground_below_within": "GroundBelowWithin", "on_ground": "OnGroundInferred",
    "speed_below": "SpeedBelow", "arrived_within": "ArrivedWithin",
    "in_water": "InWater", "not_in_water": "NotInWater",
    "y_above": "YAbove", "y_below": "YBelow",
    "air_below": "AirBelow", "health_below": "HealthBelow", "food_above": "FoodAbove",
    "inv_has": "InvHas", "inv_lacks": "InvLacks", "holding_item": "HoldingItem",
    "screen_is": "ScreenIs", "screen_not": "ScreenNot", "screen_any": "ScreenAny", "screen_none": "ScreenNone",
    "milestone_holds": "MilestoneHolds", "milestone_lost": "MilestoneLost",
}
SCREEN_CPP = {"none": "NONE", "crafting": "CRAFTING", "furnace": "FURNACE", "inventory": "INVENTORY",
              "chest": "CHEST", "other": "OTHER", "death": "DEATH"}
MENU_OP_CPP = {"respawn": "RESPAWN", "click": "CLICK", "close": "CLOSE", "move_item": "MOVE_ITEM"}
# PF1 v2 — act.solver name -> the motionscript::solver::* constant (MotionScript.hpp).
SOLVER_CPP = {"escape_up": "ESCAPE_UP", "dig_to": "DIG_TO"}
MENU_CLICK_CPP = {"pickup": "PICKUP", "quick_move": "QUICK_MOVE", "swap": "SWAP", "clone": "CLONE",
                  "throw": "THROW", "quick_craft": "QUICK_CRAFT", "pickup_all": "PICKUP_ALL"}
ROUTING_LITERAL = {"next": "routing::NEXT", "done": "routing::DONE", "fail": "routing::FAIL", "abort": "routing::NEXT"}
# ^ on_fail "abort" == the fail-side default (route_step treats a non-GOTO fail verb as ABORT); NEXT(0) encodes it.

MILESTONE_KINDS = {"milestone_holds", "milestone_lost"}
SCREEN_KINDS = {"screen_is", "screen_not"}


class GenError(Exception):
    pass


def _pidx(params_by_name, ref):
    """A "$name" ref -> its param index (0/1/2). Raises if >3 (executor has p0/p1/p2 only)."""
    name = ref[1:]
    if name not in params_by_name:
        raise GenError(f"param ref {ref!r} not declared in envelope params[]")
    idx = params_by_name[name]
    if idx > 2:
        raise GenError(f"param {ref!r} is index {idx}; the executor binds only p0/p1/p2 (params 0-2). "
                       f"Reorder so runtime-used params come first, or extend the param model.")
    return idx


def _num_or_param(val, params_by_name):
    """Return (c_literal_float, param_index_or_-1) for a float slot value."""
    if isinstance(val, str) and val.startswith("$"):
        return "0.0f", _pidx(params_by_name, val)
    if val is None:
        return "0.0f", -1
    return f"{float(val)}f", -1


def _uint_or_param(val, params_by_name):
    """Return (c_literal_uint_str, param_index_or_-1) for a uint slot value."""
    if isinstance(val, str) and val.startswith("$"):
        return "0u", _pidx(params_by_name, val)
    if val is None:
        return "0u", -1
    return f"{int(val)}u", -1


def gate_cpp(gate, params_by_name, milestone_idx):
    """A gate dict -> a GateSpec braced-init: { ms::GateKind::X, a, 0.0f, item, a_param, item_param }."""
    if not isinstance(gate, dict) or not gate.get("kind"):
        return "{}"
    kind = gate["kind"]
    if kind not in GATE_KIND_CPP:
        raise GenError(f"unknown gate kind {kind!r}")
    kcpp = f"ms::GateKind::{GATE_KIND_CPP[kind]}"
    a_lit, a_param = _num_or_param(gate.get("a"), params_by_name)
    # item slot: screen kind / milestone index / inv item-id (or param) / else 0
    item_param = -1
    if kind in SCREEN_KINDS:
        scr = gate.get("screen", "none")
        item_lit = f"sh::screen::{SCREEN_CPP[scr]}"
    elif kind in MILESTONE_KINDS:
        mname = gate.get("milestone")
        if mname not in milestone_idx:
            raise GenError(f"gate references unknown milestone {mname!r}")
        item_lit = f"{milestone_idx[mname]}u"
    else:
        item_lit, item_param = _uint_or_param(gate.get("item"), params_by_name)
    return f"{{ {kcpp}, {a_lit}, 0.0f, {item_lit}, {a_param}, {item_param} }}"


def _emit_act(lines, sref, act, params_by_name):
    """Emit field_mask + commanded values + param bindings for a step's act. Returns the field_mask expr."""
    if not isinstance(act, dict):
        return "0u"
    bits = []
    emit = act.get("emit", "hold")
    pulse = {"hold": 0, "pulse": 1, "once": 2}.get(emit, 0)

    def set(field, val):
        lines.append(f"        {sref}.{field} = {val};")

    if "attack" in act:  bits.append("ms::F_ATTACK"); set("attack", f"{int(act['attack'])}u")
    if "use" in act:     bits.append("ms::F_USE");    set("use", f"{int(act['use'])}u")
    if "jump" in act:    bits.append("ms::F_JUMP");   set("jump", f"{int(act['jump'])}u")
    if "sneak" in act:   bits.append("ms::F_SNEAK");  set("sneak", f"{int(act['sneak'])}u")
    if "sprint" in act:  bits.append("ms::F_SPRINT"); set("sprint", f"{int(act['sprint'])}u")
    if "yaw" in act:
        bits.append("ms::F_YAW"); lit, p = _num_or_param(act["yaw"], params_by_name)
        if p >= 0: raise GenError("act.yaw does not support $param (no runtime binding in MotionStep)")
        set("yaw", lit)
    if "pitch" in act:
        bits.append("ms::F_PITCH"); lit, p = _num_or_param(act["pitch"], params_by_name)
        if p >= 0: raise GenError("act.pitch does not support $param (no runtime binding in MotionStep)")
        set("pitch", lit)
    mv = act.get("move")
    if isinstance(mv, dict):
        bits.append("ms::F_MOVE"); set("has_move", "1u")
        # RoutineScript move = capture-at-arm; "absolute": true makes dx/dz the WORLD target (goto).
        set("capture_move", "2u" if mv.get("absolute") else "1u")
        dx, dx_p = _num_or_param(mv.get("dx"), params_by_name)
        dz, dz_p = _num_or_param(mv.get("dz"), params_by_name)
        set("move_x", dx); set("move_z", dz)
        if dx_p >= 0: set("move_x_param", str(dx_p))
        if dz_p >= 0: set("move_z_param", str(dz_p))
    if "hold_item" in act or "hold_slot_bits" in act:
        bits.append("ms::F_HOLD")
        hi_lit, hi_p = _uint_or_param(act.get("hold_item"), params_by_name)
        set("hold_item", hi_lit)
        if hi_p >= 0: set("hold_item_param", str(hi_p))
        # Same default as routine_compile.py (byte-parity): hold_item => bits 0x10 (equip by id).
        _hb = act.get('hold_slot_bits', 0x10 if "hold_item" in act else 0)
        if _hb: set("hold_slot_bits", f"{int(_hb)}u")
    menu = act.get("menu")
    if isinstance(menu, dict):
        bits.append("ms::F_MENU")
        set("menu_op", f"sh::menu_op::{MENU_OP_CPP[menu['op']]}")
        if "slot" in menu:
            sl, sl_p = _uint_or_param(menu["slot"], params_by_name)
            if sl_p >= 0:
                # No menu_slot_param exists in MotionStep — a $param here would silently emit 0.
                raise GenError("menu.slot does not support $param (no runtime binding); use a literal")
            set("menu_slot", sl)
        if "button" in menu: set("menu_button", f"{int(menu['button'])}u")
        if "click" in menu:  set("menu_click", f"sh::menu_click::{MENU_CLICK_CPP[menu['click']]}")
        if "arg" in menu:
            ag, ag_p = _uint_or_param(menu["arg"], params_by_name)
            set("menu_arg", ag)
            if ag_p >= 0: set("menu_arg_param", str(ag_p))
    for chan in ("craft_item", "smelt_item", "curate_item", "drop_item"):
        if chan in act:
            if "ms::F_BYRESULT" not in bits: bits.append("ms::F_BYRESULT")
            lit, prm = _uint_or_param(act[chan], params_by_name)
            set(chan, lit)
            if prm >= 0: set(f"{chan}_param", str(prm))
    if "inspect" in act:
        bits.append("ms::F_INSPECT"); set("inspect", f"{int(act['inspect'])}u")
    # PF1 v2 nav solver — sets the solver byte and DELIBERATELY contributes NO field_mask bit: the
    # solver overrides the command after step() has written it, so there is no field for the step
    # to "own". dig_to's move {dx,dz,absolute} is emitted by the `move` branch above (it carries the
    # target as DATA); the validator enforces that pairing.
    if "solver" in act:
        sv = act["solver"]
        if sv not in SOLVER_CPP:
            raise GenError(f"act.solver {sv!r} is not a known nav solver")
        set("solver", f"ms::solver::{SOLVER_CPP[sv]}")
    # Admitted-but-unimplemented channels fail LOUD (the silent-drop seam class): the validator's
    # ACT_KEY_ACTION admits these, but MotionStep has no field for them yet.
    for k in ("say", "map_range"):
        if k in act:
            raise GenError(f"act.{k} is admitted by the validator but has NO executor channel yet "
                           f"(no MotionStep field) — spec it before using it in a routine")
    # Catch-all: an act key this emitter does not handle must never vanish silently.
    _handled = {"emit", "attack", "use", "jump", "sneak", "sprint", "yaw", "pitch", "move",
                "hold_item", "hold_slot_bits", "menu", "craft_item", "smelt_item", "curate_item",
                "drop_item", "inspect", "say", "map_range", "solver"}
    for k in act:
        if k not in _handled:
            raise GenError(f"act key {k!r} is not handled by the codegen (silent drop forbidden)")
    if pulse:
        set("pulse", f"{pulse}u")
    return " | ".join(bits) if bits else "0u"


def routine_cpp(routine, index):
    """Emit the C++ block for one routine into a MotionScriptDef at cat.defs[cat.n]."""
    body = routine["body"]
    steps = body.get("steps", [])
    guards = body.get("guards", []) or []
    milestones = body.get("milestones", []) or []

    params_by_name = {}
    for i, p in enumerate(routine.get("params", []) or []):
        if isinstance(p, dict) and isinstance(p.get("name"), str):
            params_by_name[p["name"]] = i
    milestone_idx = {m["name"]: i for i, m in enumerate(milestones) if isinstance(m, dict) and "name" in m}
    label_idx = {s["label"]: i for i, s in enumerate(steps) if isinstance(s, dict) and "label" in s}

    L = []
    a = L.append
    a("    {")
    a("        if (cat.n >= ms::kMaxScripts) return;  // fixed table full — honest stop, no overflow")
    a(f"        ms::MotionScriptDef& d = cat.defs[cat.n]; d = ms::MotionScriptDef{{}};")
    a(f"        d.id = {int(routine['id'])}u; ms_set_name(d, {c_str(routine['name'])}); "
      f"d.n_steps = {len(steps)}u;")
    # p0/p1/p2 defaults from the first three declared params (if any carry a default)
    for i, p in enumerate(routine.get("params", []) or []):
        if i > 2 or not isinstance(p, dict):
            continue
        dv = p.get("default")
        if isinstance(dv, (int, float)) and not isinstance(dv, bool):
            a(f"        d.p{i} = {float(dv)}f;")

    for si, s in enumerate(steps):
        sref = f"s{si}"
        a(f"        ms::MotionStep& {sref} = d.steps[{si}]; ms_set_label({sref}, {c_str(s.get('label',''))});")
        a(f"        {sref}.max_ticks = {int(s.get('timeout_ticks', 1))}u;")
        mask = _emit_act(L, sref, s.get("act"), params_by_name)
        a(f"        {sref}.field_mask = {mask};")
        for gk in ("enter", "success", "abort", "satisfied_when"):
            if isinstance(s.get(gk), dict):
                a(f"        {sref}.{gk} = {gate_cpp(s[gk], params_by_name, milestone_idx)};")
        rep = s.get("repeat")
        if isinstance(rep, dict):
            a(f"        {sref}.repeat_max = {int(rep.get('max', 1))}u;")
            if "count" in rep:
                if not vr._is_int(rep["count"]):
                    # $param (or any non-int) here was silently SKIPPED — no repeat_count_param exists.
                    raise GenError(f"repeat.count {rep['count']!r} must be a literal int (no runtime binding)")
                a(f"        {sref}.repeat_count = {int(rep['count'])}u;")
            if "slot_stride" in rep: a(f"        {sref}.slot_stride = {int(rep['slot_stride'])}u;")
            if isinstance(rep.get("until"), dict):
                a(f"        {sref}.repeat_until = {gate_cpp(rep['until'], params_by_name, milestone_idx)};")
        _emit_routing(L, sref, s, label_idx, "on_success")
        _emit_routing(L, sref, s, label_idx, "on_fail")

    for mi, m in enumerate(milestones):
        if isinstance(m, dict) and isinstance(m.get("holds_when"), dict):
            a(f"        d.milestones[{mi}].holds_when = {gate_cpp(m['holds_when'], params_by_name, milestone_idx)};")
    if milestones:
        a(f"        d.n_milestones = {len(milestones)}u;")

    for gi, g in enumerate(guards):
        if not isinstance(g, dict):
            continue
        a(f"        d.guards[{gi}].when = {gate_cpp(g.get('when', {}), params_by_name, milestone_idx)};")
        do = g.get("do")
        if isinstance(do, dict) and "goto" in do:
            a(f"        d.guards[{gi}].do_goto = 1u; d.guards[{gi}].do_to = {label_idx[do['goto']]}u; "
              f"d.guards[{gi}].budget = {int(do.get('budget', 1))}u;")
        # else do == "abort" -> defaults (do_goto = 0)
    if guards:
        a(f"        d.n_guards = {len(guards)}u;")

    a("        ++cat.n;")
    a("    }")
    return "\n".join(L)


def _emit_routing(lines, sref, step, label_idx, key):
    """on_success / on_fail -> the routing verb + goto target index + budget."""
    v = step.get(key, "next" if key == "on_success" else "abort")
    field = "on_success" if key == "on_success" else "on_fail"
    if isinstance(v, dict) and "goto" in v:
        tgt = label_idx[v["goto"]]
        budget = int(v.get("budget", 0))
        bud_field = "succ_budget" if key == "on_success" else "fail_budget"
        to_field = "on_succ_to" if key == "on_success" else "on_fail_to"
        lines.append(f"        {sref}.{field} = ms::routing::GOTO; {sref}.{to_field} = {tgt}u; "
                     f"{sref}.{bud_field} = {budget}u;")
    else:
        lit = ROUTING_LITERAL.get(v, "routing::NEXT" if key == "on_success" else "routing::NEXT")
        # only emit if non-default (default on_success = NEXT, on_fail = NEXT-encoded ABORT)
        if v not in ("next", "abort", None):
            lines.append(f"        {sref}.{field} = ms::{lit};")


def c_str(s: str) -> str:
    """A C string literal (labels/names are validated snake_case, so this is escape-free, but be safe)."""
    return '"' + str(s).replace("\\", "\\\\").replace('"', '\\"') + '"'


# ── COMPOSITE (routineautomaton.v1) -> composite::CompositeDef ───────────────────────────────────
# ROUTINE_LIBRARY §4.5. Same discipline as the routine blocks above: the JSON is the source of
# truth, the validator has already ADMITTED it (state refs resolve, no nesting, every cycle-closing
# arc budgeted, tick_bound recomputed), and this only transcribes. Nothing here re-decides anything
# the admission gate settled — which is why it can be this small.
def composite_cpp(routine):
    """Emit the C++ block for one composite into a CompositeDef at cat.defs[cat.n]."""
    body = routine["body"]
    states = body.get("states", []) or []
    transitions = body.get("transitions", []) or []
    name_to_idx = {s["name"]: i for i, s in enumerate(states) if isinstance(s, dict) and "name" in s}

    L = []
    a = L.append
    a("    {")
    a("        if (cat.n >= cp::kMaxComposites) return;  // fixed table full — honest stop, no overflow")
    a("        cp::CompositeDef& d = cat.defs[cat.n]; d = cp::CompositeDef{};")
    a(f"        d.id = {int(routine['id'])}u; comp_set_name(d, {c_str(routine['name'])});")
    a(f"        d.n_states = {len(states)}u; d.n_transitions = {len(transitions)}u; "
      f"d.initial = {name_to_idx[body['initial']]}u; d.tick_bound = {int(body['tick_bound'])}u;")

    for si, s in enumerate(states):
        params = s.get("params", []) or []
        a(f"        comp_set_state_name(d.states[{si}], {c_str(s['name'])}); "
          f"d.states[{si}].routine_id = {int(s['routine'])}u; "
          f"d.states[{si}].n_params = {len(params)}u;")
        for pi, pv in enumerate(params):
            a(f"        d.states[{si}].params[{pi}] = {float(pv)}f;")

    for ti, t in enumerate(transitions):
        kind, gate_tok = vr._parse_on(t["on"])
        if kind == "success":
            on_expr, gate_expr = "cp::kOnSuccess", "0u"
        elif kind == "fail":
            on_expr, gate_expr = "cp::kOnFailAny", "0u"
        elif kind == "fail_gate":
            if gate_tok not in GATE_KIND_CPP:
                raise GenError(f"transition[{ti}] `on` names gate kind {gate_tok!r}, which has no "
                               f"C++ GateKind symbol")
            on_expr = "cp::kOnFailGate"
            gate_expr = f"static_cast<std::uint8_t>(ms::GateKind::{GATE_KIND_CPP[gate_tok]})"
        else:
            # Unreachable for an admitted composite; loud anyway (the silent-drop seam class).
            raise GenError(f"transition[{ti}] has symbol {t['on']!r}, which is not in the alphabet")

        to = t["to"]
        if to == "done":
            to_expr = "cp::kToDone"
        elif to == "abort":
            to_expr = "cp::kToAbort"
        elif to in name_to_idx:
            to_expr = f"{name_to_idx[to]}u"
        else:
            raise GenError(f"transition[{ti}] targets {to!r}, which is neither a state nor a final")

        a(f"        d.transitions[{ti}] = {{ {name_to_idx[t['from']]}u, {on_expr}, {gate_expr}, "
          f"{to_expr}, {int(t.get('budget', 0))}u }};")

    a("        ++cat.n;")
    a("    }")
    return "\n".join(L)


HEADER = """// routine_catalog.gen.cpp — GENERATED by tools/routine_codegen.py. DO NOT EDIT.
// Source of truth: brain/data/routines/*.routine.json (each validated by tools/validate_routine.py
// before emission). Regenerate on any routine change: python tools/routine_codegen.py.
// ROUTINE_AUTOMATA §9 inc 7 — the declarative RoutineScript v1 JSON compiled to the executor POD.
// ROUTINE_LIBRARY §4.5 — the routineautomaton.v1 composites compiled to composite::CompositeDef.
#include "voyager/MotionScript.hpp"
#include "voyager/CompositeRunner.hpp"
#include <cstdint>
#include <cstdio>

namespace phyriad::voyager::motionscript {
namespace ms = phyriad::voyager::motionscript;
namespace sh = phyriad::voyager::shm;

namespace {
inline void ms_set_name(ms::MotionScriptDef& d, const char* n) noexcept {
    std::snprintf(d.name, sizeof(d.name), "%s", n);
}
inline void ms_set_label(ms::MotionStep& s, const char* n) noexcept {
    std::snprintf(s.label, sizeof(s.label), "%s", n);
}
} // namespace

// Append every codegen'd routine to the catalog (does NOT reset cat.n — call after build_p0_catalog).
void build_routine_catalog(ms::MotionCatalog& cat) noexcept {
"""

ROUTINE_FOOTER = """}

} // namespace phyriad::voyager::motionscript

// ── COMPOSITES (ROUTINE_LIBRARY §4.5) ────────────────────────────────────────────────────────────
namespace phyriad::voyager::composite {
namespace cp = phyriad::voyager::composite;
namespace ms = phyriad::voyager::motionscript;

namespace {
inline void comp_set_name(cp::CompositeDef& d, const char* n) noexcept {
    std::snprintf(d.name, sizeof(d.name), "%s", n);
}
inline void comp_set_state_name(cp::CompState& s, const char* n) noexcept {
    std::snprintf(s.name, sizeof(s.name), "%s", n);
}
} // namespace

// Append every codegen'd composite to the catalog (does NOT reset cat.n).
void build_composite_catalog(cp::CompositeCatalog& cat) noexcept {
"""

FOOTER = """}

} // namespace phyriad::voyager::composite
// Made with my soul - Swately <3
"""


def main(argv) -> int:
    rdir = vr.routines_dir()
    schema = vr._load_json(rdir / "routine.schema.json")
    permitted = vr.load_permitted_actions()
    perception = vr.load_perception_fields()

    out_path = Path(phyriager_paths.root()) / "brain" / "src" / "routine_catalog.gen.cpp"
    if "--out" in argv:
        out_path = Path(argv[argv.index("--out") + 1])

    routines_index = vr.load_routine_index(rdir)

    targets = sorted(rdir.glob("*.routine.json"))
    blocks, comp_blocks, emitted, comp_emitted, skipped = [], [], [], [], []
    for path in targets:
        routine = vr._load_json(path)
        errors, _ = vr.validate_routine_file(path, schema, permitted, perception, routines_index)
        if errors:
            skipped.append((path.name, errors))
            continue
        is_composite = (routine.get("body") or {}).get("shape") == vr.COMPOSITE_SHAPE
        try:
            if is_composite:
                comp_blocks.append(composite_cpp(routine))
                comp_emitted.append(path.name)
            else:
                blocks.append(routine_cpp(routine, len(blocks)))
                emitted.append(path.name)
        except GenError as e:
            skipped.append((path.name, [str(e)]))

    out_path.write_text(HEADER + "\n".join(blocks) + "\n"
                        + ROUTINE_FOOTER + "\n".join(comp_blocks) + "\n" + FOOTER,
                        encoding="utf-8")

    print(f"routine_codegen -> {out_path}")
    print(f"  emitted {len(emitted)} routine(s): {', '.join(emitted) if emitted else '(none)'}")
    print(f"  emitted {len(comp_emitted)} composite(s): "
          f"{', '.join(comp_emitted) if comp_emitted else '(none)'}")
    for name, errs in skipped:
        print(f"  SKIPPED {name}: {errs[0]}" + (f" (+{len(errs)-1} more)" if len(errs) > 1 else ""))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))

# Made with my soul - Swately <3
