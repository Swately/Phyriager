#!/usr/bin/env python3
# tools/routine_compile.py — RoutineScript v1 JSON -> `<name>.routine.bin` (the RUNTIME loader's input).
# ROUTINE_LIBRARY_MASTER_PLAN §4.7 point 4: "hot-load without recompiling the brain".
#
# WHAT THIS IS, AND WHAT IT IS NOT
# The brain stays JSON-free. The validated Python remains the ONLY compiler — this tool emits the
# MotionScriptDef POD BYTES (standard-layout + trivially-copyable, static_asserted brain-side) behind
# a versioned refuse-loud header, and motionscript::load_routine_bin() freads them straight into the
# catalog. No parser lands in the noexcept hot path; the admission gate (validate_routine.py) still
# runs FIRST and a routine that fails the walk never reaches bytes, exactly as in routine_codegen.py.
#
# It does NOT replace routine_codegen.py. Codegen compiles the repo's routines INTO the brain (they
# ship in the binary); this compiles a routine the LLM authored at runtime so it appears in a LIVE
# brain without a rebuild. Both must produce the SAME POD for the same JSON, which is not a hope:
# --parity memcmps this tool's bytes against a C++-dumped reference (voyager_routinebin_test --dump).
# The C++ side is the reference; when they disagree, THIS file is what gets fixed.
#
# THE OFFSETS ARE NOT HAND-DERIVED. ROUTINE_OFFSETS below is pasted verbatim from the stdout of
# tools/gen_routine_offsets.cpp (the proven tools/vision_ui/gen_offsets.cpp pattern). Regenerate and
# re-paste on ANY change to MotionScript.hpp's shape — the baked 'sizeof']['def'] is the tripwire.
#
# Usage:
#   python routine_compile.py                      # compile every routine -> brain/data/routines_compiled
#   python routine_compile.py craft_planks chop_tree
#   python routine_compile.py --out-dir <dir>
#   python routine_compile.py --parity craft_planks --ref-dir <dir>   # memcmp vs the C++ reference .bin
#   python routine_compile.py --parity craft_planks --ref <file.bin>
# Stdlib only. Paths via phyriager_paths.
import os
import struct
import sys
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import phyriager_paths  # noqa: E402
import validate_routine as vr  # noqa: E402  (the SAME admission gate routine_codegen.py runs)

# ── .bin container header (16 bytes, little-endian) ──────────────────────────────────────────────
# magic 'BNTR' on disk (0x52544E42 as a LE u32) | version | def_size | reserved.
# def_size is the refuse-loud drift check: the brain compares it to its own sizeof(MotionScriptDef)
# and REFUSES the file rather than partial-loading a def whose fields moved (the SeenMap pattern).
ROUTINE_BIN_MAGIC = 0x52544E42
ROUTINE_BIN_VERSION = 1
HEADER_FMT = "<IIII"
HEADER_SIZE = struct.calcsize(HEADER_FMT)
assert HEADER_SIZE == 16

# ── GENERATED — paste of `gen_routine_offsets.exe` stdout. DO NOT HAND-EDIT. ─────────────────────
# Source: tools/gen_routine_offsets.cpp, compiled against brain/include/voyager/MotionScript.hpp.
# Padding discovered at this layout (all of it MUST read as zero for parity to hold — it does, see
# the parity gate): GateSpec bytes 1-3 (after the u8 kind, before the float a); MotionStep bytes
# 15, 39, 46-47; MotionScriptDef byte 27, 4157-4159, 4321-4323.
# PF1 v2 note: MotionStep byte 14 USED to be padding and is now the `solver` byte. sizeof(MotionStep)
# (172) and sizeof(MotionScriptDef) (4464) are UNCHANGED by that — the field was placed into the
# existing hole deliberately — so no offset below moved and older .bin files still load, reading
# solver == solver::NONE from what was guaranteed-zero padding.
ROUTINE_OFFSETS = {
    'sizeof': {'def': 4464, 'step': 172, 'gate': 16, 'guard': 20, 'milestone': 16, 'name': 24, 'label': 24},
    'caps': {'steps': 24, 'guards': 8, 'milestones': 8, 'scripts': 32},
    'def': {
        'id': 0, 'name': 2, 'n_steps': 26, 'steps': 28,
        'n_guards': 4156, 'guards': 4160, 'n_milestones': 4320, 'milestones': 4324,
        'p0': 4452, 'p1': 4456, 'p2': 4460,
    },
    'step': {
        'max_ticks': 0, 'field_mask': 2,
        'attack': 4, 'use': 5, 'has_move': 6, 'jump': 7,
        'sneak': 8, 'sprint': 9, 'inspect': 10, 'capture_move': 11,
        'move_x_param': 12, 'move_z_param': 13, 'solver': 14,
        'yaw': 16, 'pitch': 20, 'move_x': 24, 'move_z': 28,
        'hold_item': 32, 'hold_slot_bits': 34,
        'menu_op': 35, 'menu_slot': 36, 'menu_button': 37, 'menu_click': 38,
        'menu_arg': 40, 'menu_arg_param': 42,
        'repeat_max': 43, 'repeat_count': 44, 'slot_stride': 45, 'repeat_until': 48,
        'craft_item': 64, 'smelt_item': 66, 'curate_item': 68, 'drop_item': 70,
        'hold_item_param': 72, 'craft_item_param': 73, 'smelt_item_param': 74,
        'curate_item_param': 75, 'drop_item_param': 76, 'pulse': 77,
        'label': 78,
        'on_success': 102, 'on_fail': 103, 'on_succ_to': 104, 'on_fail_to': 105,
        'succ_budget': 106, 'fail_budget': 107,
        'satisfied_when': 108, 'enter': 124, 'success': 140, 'abort': 156,
    },
    'gate': {'kind': 0, 'a': 4, 'b': 8, 'item': 12, 'a_param': 14, 'item_param': 15},
    'guard': {'when': 0, 'do_goto': 16, 'do_to': 17, 'budget': 18},
    'milestone': {'holds_when': 0},
    'step_param_fields_default_minus1': ['move_x_param', 'move_z_param', 'menu_arg_param', 'hold_item_param', 'craft_item_param', 'smelt_item_param', 'curate_item_param', 'drop_item_param'],
    'gate_param_fields_default_minus1': ['a_param', 'item_param'],
    'gate_kind': {
        'none': 0,
        'timeout_only': 1,
        'fall_dist_above': 2,
        'fall_dist_below': 3,
        'ground_below_within': 4,
        'on_ground': 5,
        'speed_below': 6,
        'arrived_within': 7,
        'in_water': 8,
        'not_in_water': 9,
        'air_below': 10,
        'health_below': 11,
        'food_above': 12,
        'inv_has': 13,
        'inv_lacks': 14,
        'holding_item': 15,
        'screen_is': 16,   # (y_above/y_below appended at 22/23 below — the ENUM APPEND RULE)
        'screen_not': 17,
        'screen_any': 18,
        'screen_none': 19,
        'milestone_holds': 20,
        'milestone_lost': 21,
        'y_above': 22,
        'y_below': 23,
    },
    'field_bit': {'attack': 1, 'use': 2, 'move': 4, 'jump': 8, 'yaw': 16, 'pitch': 32, 'hold': 64, 'sneak': 128, 'sprint': 256, 'menu': 512, 'byresult': 1024, 'inspect': 2048},
    'routing': {'next': 0, 'done': 1, 'fail': 2, 'goto': 3},
    'solver': {'escape_up': 1, 'dig_to': 2},
    'screen': {'none': 0, 'crafting': 1, 'furnace': 2, 'inventory': 3, 'chest': 4, 'other': 5, 'death': 6},
    'menu_op': {'respawn': 1, 'click': 2, 'close': 3, 'move_item': 4},
    'menu_click': {'pickup': 0, 'quick_move': 1, 'swap': 2, 'clone': 3, 'throw': 4, 'quick_craft': 5, 'pickup_all': 6},
}

# ── GENERATED — paste of `gen_routine_offsets.exe` stdout (composite half). DO NOT HAND-EDIT. ────
# The COMPOSITE POD (ROUTINE_LIBRARY §4.5), emitted as <name>.composite.bin behind its own
# refuse-loud header ('BNTC'). It drifts INDEPENDENTLY of MotionScriptDef, so it carries its own
# def_size tripwire; regenerate and re-paste on ANY change to CompositeRunner.hpp's shape.
# Padding at this layout (all of it MUST read as zero for parity — Python writes into a zeroed
# buffer and the C++ side's catalog value-init zeroes the whole table): CompositeDef byte 29
# (between initial@28 and the u16 tick_bound@30), and byte 27 of every CompState (between
# n_params@26 and the float params@28). 1 + 8 = 9 padding bytes per def.
# NOTE: unlike MotionStep, NO field of this POD defaults to -1 — every default is the zero byte, so
# the composite buffer needs no pre-seeding pass.
COMPOSITE_OFFSETS = {
    'sizeof': {'def': 432, 'state': 40, 'transition': 5, 'name': 24, 'state_name': 24},
    'caps': {'states': 8, 'transitions': 16, 'composites': 8},
    'def': {
        'id': 0, 'name': 2, 'n_states': 26, 'n_transitions': 27,
        'initial': 28, 'tick_bound': 30, 'states': 32, 'transitions': 352,
    },
    'state': {'name': 0, 'routine_id': 24, 'n_params': 26, 'params': 28},
    'transition': {'from': 0, 'on_kind': 1, 'gate': 2, 'to': 3, 'budget': 4},
    'on_kind': {'success': 0, 'fail_any': 1, 'fail_gate': 2},
    'to_final': {'done': 254, 'abort': 255},
    'first_composite_id': 200,
    'bin': {'magic': 1129598530, 'version': 1},
}
# ── end GENERATED ────────────────────────────────────────────────────────────────────────────────

OFF_DEF = ROUTINE_OFFSETS['def']
OFF_STEP = ROUTINE_OFFSETS['step']
OFF_GATE = ROUTINE_OFFSETS['gate']
OFF_GUARD = ROUTINE_OFFSETS['guard']
OFF_MS = ROUTINE_OFFSETS['milestone']
SZ = ROUTINE_OFFSETS['sizeof']
CAPS = ROUTINE_OFFSETS['caps']

MILESTONE_KINDS = {"milestone_holds", "milestone_lost"}
SCREEN_KINDS = {"screen_is", "screen_not"}


class CompileError(Exception):
    """A routine that cannot be turned into bytes FAITHFULLY. Never a partial/best-effort emission —
    the silent-mistranslation seam routine_codegen.py closed (bec59f3) stays closed here."""


def drift_message(found_def_size: int) -> str:
    return (
        f"LAYOUT DRIFT: this tool bakes sizeof(MotionScriptDef) = {SZ['def']}, but the C++ side "
        f"reports {found_def_size}. MotionScript.hpp changed shape and every offset in "
        f"ROUTINE_OFFSETS is now suspect. REGENERATE:\n"
        f"  $mingw = \"$env:LOCALAPPDATA\\Microsoft\\WinGet\\Packages\\BrechtSanders.WinLibs."
        f"POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\\mingw64\\bin\"\n"
        f"  & \"$mingw\\g++.exe\" -std=c++23 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -I brain/include "
        f"-I framework/ipc/include -I framework/schema/include -I framework/hal/include "
        f"-I framework/architecture/include tools/gen_routine_offsets.cpp -o gen_routine_offsets.exe\n"
        f"  ./gen_routine_offsets.exe   # paste its stdout over ROUTINE_OFFSETS in this file\n"
        f"Then re-run the parity gate (brain/tests/voyager_routinebin_test) before trusting a .bin."
    )


def check_def_size(found_def_size: int) -> None:
    """The layout-drift guard. Loud refusal, with the regeneration recipe in the message."""
    if found_def_size != SZ['def']:
        raise CompileError(drift_message(found_def_size))


# ── the POD buffer ───────────────────────────────────────────────────────────────────────────────
class DefBuffer:
    """A zeroed sizeof(MotionScriptDef) bytearray pre-seeded with the POD's NON-zero defaults.

    Zero-fill IS the C++ default for everything routine_codegen.py leaves unset — EXCEPT the int8
    `*_param` binding fields, which MotionScript.hpp declares `= -1` (meaning "no runtime binding,
    use the literal"). A packer that skips this seeding writes 0 there, which silently binds param
    slot p0 to every unbound field. So: seed -1 into all 8 step fields of all kMaxScriptSteps steps
    and into a_param/item_param of EVERY GateSpec in the def (5 per step + 8 guards + 8 milestones)."""

    def __init__(self):
        self.buf = bytearray(SZ['def'])
        for i in range(CAPS['steps']):
            base = OFF_DEF['steps'] + i * SZ['step']
            for f in ROUTINE_OFFSETS['step_param_fields_default_minus1']:
                self.i8(base + OFF_STEP[f], -1)
            for gk in ('repeat_until', 'satisfied_when', 'enter', 'success', 'abort'):
                self._gate_defaults(base + OFF_STEP[gk])
        for g in range(CAPS['guards']):
            self._gate_defaults(OFF_DEF['guards'] + g * SZ['guard'] + OFF_GUARD['when'])
        for m in range(CAPS['milestones']):
            self._gate_defaults(OFF_DEF['milestones'] + m * SZ['milestone'] + OFF_MS['holds_when'])

    def _gate_defaults(self, gbase: int) -> None:
        for f in ROUTINE_OFFSETS['gate_param_fields_default_minus1']:
            self.i8(gbase + OFF_GATE[f], -1)

    def u8(self, off: int, val: int) -> None:
        struct.pack_into("<B", self.buf, off, val & 0xFF)

    def i8(self, off: int, val: int) -> None:
        struct.pack_into("<b", self.buf, off, val)

    def u16(self, off: int, val: int) -> None:
        struct.pack_into("<H", self.buf, off, val & 0xFFFF)

    def f32(self, off: int, val: float) -> None:
        struct.pack_into("<f", self.buf, off, float(val))

    def cstr(self, off: int, cap: int, text: str) -> None:
        """snprintf(dst, cap, "%s", text) semantics: copy at most cap-1 bytes, NUL-terminate, and
        leave the tail as it was (zero here, because the buffer starts zeroed — same as the C++
        `d = MotionScriptDef{}` that precedes ms_set_name in the codegen)."""
        raw = str(text).encode("utf-8")[:cap - 1]
        self.buf[off:off + len(raw)] = raw
        self.buf[off + len(raw)] = 0

    def bytes(self) -> bytes:
        return bytes(self.buf)


# ── value helpers — mirror routine_codegen.py's _num_or_param / _uint_or_param EXACTLY ───────────
def _pidx(params_by_name, ref):
    """A "$name" ref -> its param index (0/1/2). The executor binds p0/p1/p2 ONLY."""
    name = ref[1:]
    if name not in params_by_name:
        raise CompileError(f"param ref {ref!r} not declared in envelope params[]")
    idx = params_by_name[name]
    if idx > 2:
        raise CompileError(f"param {ref!r} is index {idx}; the executor binds only p0/p1/p2 (params 0-2). "
                           f"Reorder so runtime-used params come first, or extend the param model.")
    return idx


def _num_or_param(val, params_by_name):
    """(float_value, param_index_or_-1) for a float slot. A $param slot stores 0.0 (the literal the
    codegen emits) and carries the binding in its *_param field."""
    if isinstance(val, str) and val.startswith("$"):
        return 0.0, _pidx(params_by_name, val)
    if val is None:
        return 0.0, -1
    return float(val), -1


def _uint_or_param(val, params_by_name):
    """(uint_value, param_index_or_-1) for a uint slot."""
    if isinstance(val, str) and val.startswith("$"):
        return 0, _pidx(params_by_name, val)
    if val is None:
        return 0, -1
    return int(val), -1


def pack_gate(buf: DefBuffer, off: int, gate, params_by_name, milestone_idx) -> None:
    """A gate dict -> the GateSpec at `off`. Mirrors routine_codegen.gate_cpp: `b` is ALWAYS 0.0f
    (no routine construct writes it), and a non-dict / kind-less gate leaves the POD default (which
    is `GateSpec{}` C++-side: zeros plus a_param/item_param = -1 — already seeded)."""
    if not isinstance(gate, dict) or not gate.get("kind"):
        return
    kind = gate["kind"]
    if kind not in ROUTINE_OFFSETS['gate_kind']:
        raise CompileError(f"unknown gate kind {kind!r}")
    buf.u8(off + OFF_GATE['kind'], ROUTINE_OFFSETS['gate_kind'][kind])
    a_val, a_param = _num_or_param(gate.get("a"), params_by_name)
    buf.f32(off + OFF_GATE['a'], a_val)
    buf.f32(off + OFF_GATE['b'], 0.0)
    item_param = -1
    if kind in SCREEN_KINDS:
        scr = gate.get("screen", "none")
        if scr not in ROUTINE_OFFSETS['screen']:
            raise CompileError(f"unknown screen kind {scr!r}")
        item_val = ROUTINE_OFFSETS['screen'][scr]
    elif kind in MILESTONE_KINDS:
        mname = gate.get("milestone")
        if mname not in milestone_idx:
            raise CompileError(f"gate references unknown milestone {mname!r}")
        item_val = milestone_idx[mname]
    else:
        item_val, item_param = _uint_or_param(gate.get("item"), params_by_name)
    buf.u16(off + OFF_GATE['item'], item_val)
    buf.i8(off + OFF_GATE['a_param'], a_param)
    buf.i8(off + OFF_GATE['item_param'], item_param)


def pack_act(buf: DefBuffer, sbase: int, act, params_by_name) -> int:
    """field_mask + commanded values + param bindings for a step's act. Mirrors _emit_act, including
    its LOUD refusals: an admitted-but-unimplemented channel, an unhandled key, or a $param in a
    position MotionStep has no binding for must FAIL, never emit a silently wrong byte."""
    if not isinstance(act, dict):
        return 0
    FB = ROUTINE_OFFSETS['field_bit']
    mask = 0
    pulse = {"hold": 0, "pulse": 1, "once": 2}.get(act.get("emit", "hold"), 0)

    if "attack" in act:  mask |= FB['attack'];  buf.u8(sbase + OFF_STEP['attack'], int(act['attack']))
    if "use" in act:     mask |= FB['use'];     buf.u8(sbase + OFF_STEP['use'], int(act['use']))
    if "jump" in act:    mask |= FB['jump'];    buf.u8(sbase + OFF_STEP['jump'], int(act['jump']))
    if "sneak" in act:   mask |= FB['sneak'];   buf.u8(sbase + OFF_STEP['sneak'], int(act['sneak']))
    if "sprint" in act:  mask |= FB['sprint'];  buf.u8(sbase + OFF_STEP['sprint'], int(act['sprint']))
    if "yaw" in act:
        mask |= FB['yaw']
        v, p = _num_or_param(act["yaw"], params_by_name)
        if p >= 0:
            raise CompileError("act.yaw does not support $param (no runtime binding in MotionStep)")
        buf.f32(sbase + OFF_STEP['yaw'], v)
    if "pitch" in act:
        mask |= FB['pitch']
        v, p = _num_or_param(act["pitch"], params_by_name)
        if p >= 0:
            raise CompileError("act.pitch does not support $param (no runtime binding in MotionStep)")
        buf.f32(sbase + OFF_STEP['pitch'], v)
    mv = act.get("move")
    if isinstance(mv, dict):
        mask |= FB['move']
        buf.u8(sbase + OFF_STEP['has_move'], 1)
        # capture-at-arm is the RoutineScript default; "absolute" makes dx/dz the WORLD target (goto).
        buf.u8(sbase + OFF_STEP['capture_move'], 2 if mv.get("absolute") else 1)
        dx, dx_p = _num_or_param(mv.get("dx"), params_by_name)
        dz, dz_p = _num_or_param(mv.get("dz"), params_by_name)
        buf.f32(sbase + OFF_STEP['move_x'], dx)
        buf.f32(sbase + OFF_STEP['move_z'], dz)
        if dx_p >= 0: buf.i8(sbase + OFF_STEP['move_x_param'], dx_p)
        if dz_p >= 0: buf.i8(sbase + OFF_STEP['move_z_param'], dz_p)
    if "hold_item" in act or "hold_slot_bits" in act:
        mask |= FB['hold']
        hi, hi_p = _uint_or_param(act.get("hold_item"), params_by_name)
        buf.u16(sbase + OFF_STEP['hold_item'], hi)
        if hi_p >= 0: buf.i8(sbase + OFF_STEP['hold_item_param'], hi_p)
        # hold_item present => default bits 0x10 (equip THIS item by id, from anywhere in the
        # inventory — Voyager.java's ensureHeldSlot branch). Without it the mod sees holdRaw=0,
        # holdSlotReq stays -1 and the client PLACE branch NEVER fires: the round-2 player proved
        # it live (pillar_up: 16 use pulses, zero placements, inventory never decremented).
        # An explicit author hold_slot_bits still overrides.
        default_bits = 0x10 if "hold_item" in act else 0
        buf.u8(sbase + OFF_STEP['hold_slot_bits'], int(act.get('hold_slot_bits', default_bits)))
    menu = act.get("menu")
    if isinstance(menu, dict):
        mask |= FB['menu']
        op = menu.get('op')
        if op not in ROUTINE_OFFSETS['menu_op']:
            raise CompileError(f"unknown menu.op {op!r}")
        buf.u8(sbase + OFF_STEP['menu_op'], ROUTINE_OFFSETS['menu_op'][op])
        if "slot" in menu:
            sl, sl_p = _uint_or_param(menu["slot"], params_by_name)
            if sl_p >= 0:
                # No menu_slot_param exists in MotionStep — a $param here would silently emit 0.
                raise CompileError("menu.slot does not support $param (no runtime binding); use a literal")
            buf.u8(sbase + OFF_STEP['menu_slot'], sl)
        if "button" in menu:
            buf.u8(sbase + OFF_STEP['menu_button'], int(menu['button']))
        if "click" in menu:
            ck = menu['click']
            if ck not in ROUTINE_OFFSETS['menu_click']:
                raise CompileError(f"unknown menu.click {ck!r}")
            buf.u8(sbase + OFF_STEP['menu_click'], ROUTINE_OFFSETS['menu_click'][ck])
        if "arg" in menu:
            ag, ag_p = _uint_or_param(menu["arg"], params_by_name)
            buf.u16(sbase + OFF_STEP['menu_arg'], ag)
            if ag_p >= 0: buf.i8(sbase + OFF_STEP['menu_arg_param'], ag_p)
    for chan in ("craft_item", "smelt_item", "curate_item", "drop_item"):
        if chan in act:
            mask |= FB['byresult']
            v, p = _uint_or_param(act[chan], params_by_name)
            buf.u16(sbase + OFF_STEP[chan], v)
            if p >= 0: buf.i8(sbase + OFF_STEP[chan + "_param"], p)
    if "inspect" in act:
        mask |= FB['inspect']
        buf.u8(sbase + OFF_STEP['inspect'], int(act['inspect']))
    if "solver" in act:
        # PF1 v2 — the solver byte, and DELIBERATELY no field_mask bit (mirrors _emit_act): the
        # solver overrides the command after step() writes it, so the step owns no field. dig_to's
        # target rides the `move` branch above as DATA; the validator enforces that pairing.
        sv = act["solver"]
        if sv not in ROUTINE_OFFSETS['solver']:
            raise CompileError(f"act.solver {sv!r} is not a known nav solver")
        buf.u8(sbase + OFF_STEP['solver'], ROUTINE_OFFSETS['solver'][sv])
    for k in ("say", "map_range"):
        if k in act:
            raise CompileError(f"act.{k} is admitted by the validator but has NO executor channel yet "
                               f"(no MotionStep field) — spec it before using it in a routine")
    _handled = {"emit", "attack", "use", "jump", "sneak", "sprint", "yaw", "pitch", "move",
                "hold_item", "hold_slot_bits", "menu", "craft_item", "smelt_item", "curate_item",
                "drop_item", "inspect", "say", "map_range", "solver"}
    for k in act:
        if k not in _handled:
            raise CompileError(f"act key {k!r} is not handled by the compiler (silent drop forbidden)")
    if pulse:
        buf.u8(sbase + OFF_STEP['pulse'], pulse)
    return mask


def pack_routing(buf: DefBuffer, sbase: int, step, label_idx, key) -> None:
    """on_success / on_fail -> the routing verb + goto target + budget. Mirrors _emit_routing: the
    defaults ("next" for on_success, "abort" for on_fail) are the zero byte and are NOT written —
    on_fail's ABORT is encoded as 0 exactly like the codegen's ROUTING_LITERAL comment says."""
    R = ROUTINE_OFFSETS['routing']
    v = step.get(key, "next" if key == "on_success" else "abort")
    if isinstance(v, dict) and "goto" in v:
        tgt = v["goto"]
        if tgt not in label_idx:
            raise CompileError(f"{key} goto references unknown label {tgt!r}")
        to_field = "on_succ_to" if key == "on_success" else "on_fail_to"
        bud_field = "succ_budget" if key == "on_success" else "fail_budget"
        buf.u8(sbase + OFF_STEP[key], R['goto'])
        buf.u8(sbase + OFF_STEP[to_field], label_idx[tgt])
        buf.u8(sbase + OFF_STEP[bud_field], int(v.get("budget", 0)))
    elif v not in ("next", "abort", None):
        buf.u8(sbase + OFF_STEP[key], R.get(v, R['next']))


def pack_routine(routine: dict) -> bytes:
    """A validated routine dict -> sizeof(MotionScriptDef) POD bytes. Byte-for-byte what
    build_routine_catalog() produces for the same JSON (pinned by the parity gate)."""
    body = routine["body"]
    steps = body.get("steps", []) or []
    guards = body.get("guards", []) or []
    milestones = body.get("milestones", []) or []

    if len(steps) == 0 or len(steps) > CAPS['steps']:
        raise CompileError(f"n_steps {len(steps)} out of range 1..{CAPS['steps']}")
    if len(guards) > CAPS['guards']:
        raise CompileError(f"n_guards {len(guards)} exceeds kMaxGuards {CAPS['guards']}")
    if len(milestones) > CAPS['milestones']:
        raise CompileError(f"n_milestones {len(milestones)} exceeds kMaxMilestones {CAPS['milestones']}")

    params_by_name = {}
    for i, p in enumerate(routine.get("params", []) or []):
        if isinstance(p, dict) and isinstance(p.get("name"), str):
            params_by_name[p["name"]] = i
    milestone_idx = {m["name"]: i for i, m in enumerate(milestones) if isinstance(m, dict) and "name" in m}
    label_idx = {s["label"]: i for i, s in enumerate(steps) if isinstance(s, dict) and "label" in s}

    buf = DefBuffer()
    buf.u16(OFF_DEF['id'], int(routine["id"]))
    buf.cstr(OFF_DEF['name'], SZ['name'], routine["name"])
    buf.u8(OFF_DEF['n_steps'], len(steps))

    # p0/p1/p2 <- the first three declared params' defaults (bools are NOT numbers here, matching
    # the codegen's `isinstance(dv, (int, float)) and not isinstance(dv, bool)`).
    for i, p in enumerate(routine.get("params", []) or []):
        if i > 2 or not isinstance(p, dict):
            continue
        dv = p.get("default")
        if isinstance(dv, (int, float)) and not isinstance(dv, bool):
            buf.f32(OFF_DEF[f"p{i}"], float(dv))

    for si, s in enumerate(steps):
        sbase = OFF_DEF['steps'] + si * SZ['step']
        buf.cstr(sbase + OFF_STEP['label'], SZ['label'], s.get("label", ""))
        buf.u16(sbase + OFF_STEP['max_ticks'], int(s.get("timeout_ticks", 1)))
        mask = pack_act(buf, sbase, s.get("act"), params_by_name)
        buf.u16(sbase + OFF_STEP['field_mask'], mask)
        for gk in ("enter", "success", "abort", "satisfied_when"):
            if isinstance(s.get(gk), dict):
                pack_gate(buf, sbase + OFF_STEP[gk], s[gk], params_by_name, milestone_idx)
        rep = s.get("repeat")
        if isinstance(rep, dict):
            buf.u8(sbase + OFF_STEP['repeat_max'], int(rep.get("max", 1)))
            if "count" in rep:
                if not vr._is_int(rep["count"]):
                    raise CompileError(f"repeat.count {rep['count']!r} must be a literal int (no runtime binding)")
                buf.u8(sbase + OFF_STEP['repeat_count'], int(rep["count"]))
            if "slot_stride" in rep:
                buf.u8(sbase + OFF_STEP['slot_stride'], int(rep["slot_stride"]))
            if isinstance(rep.get("until"), dict):
                pack_gate(buf, sbase + OFF_STEP['repeat_until'], rep["until"], params_by_name, milestone_idx)
        pack_routing(buf, sbase, s, label_idx, "on_success")
        pack_routing(buf, sbase, s, label_idx, "on_fail")

    for mi, m in enumerate(milestones):
        if isinstance(m, dict) and isinstance(m.get("holds_when"), dict):
            mbase = OFF_DEF['milestones'] + mi * SZ['milestone'] + OFF_MS['holds_when']
            pack_gate(buf, mbase, m["holds_when"], params_by_name, milestone_idx)
    if milestones:
        buf.u8(OFF_DEF['n_milestones'], len(milestones))

    for gi, g in enumerate(guards):
        if not isinstance(g, dict):
            continue
        gbase = OFF_DEF['guards'] + gi * SZ['guard']
        pack_gate(buf, gbase + OFF_GUARD['when'], g.get("when", {}), params_by_name, milestone_idx)
        do = g.get("do")
        if isinstance(do, dict) and "goto" in do:
            tgt = do["goto"]
            if tgt not in label_idx:
                raise CompileError(f"guard goto references unknown label {tgt!r}")
            buf.u8(gbase + OFF_GUARD['do_goto'], 1)
            buf.u8(gbase + OFF_GUARD['do_to'], label_idx[tgt])
            buf.u8(gbase + OFF_GUARD['budget'], int(do.get("budget", 1)))
        # else do == "abort" -> the POD defaults (do_goto = 0)
    if guards:
        buf.u8(OFF_DEF['n_guards'], len(guards))

    out = buf.bytes()
    assert len(out) == SZ['def']
    return out


def bin_image(pod: bytes) -> bytes:
    """HEADER + the raw POD bytes — the exact file motionscript::load_routine_bin() freads."""
    return struct.pack(HEADER_FMT, ROUTINE_BIN_MAGIC, ROUTINE_BIN_VERSION, len(pod), 0) + pod


# ── COMPOSITE (routineautomaton.v1) -> <name>.composite.bin ──────────────────────────────────────
# ROUTINE_LIBRARY §4.5. The composite's byte image, produced by the SAME compiler and pinned by the
# SAME kind of parity gate (brain/tests/voyager_composite_test --dump is the C++ reference). This
# packer only transcribes: the admission gate has already proved the state refs resolve, that no
# state names another composite, that every cycle-closing arc carries a budget, and that tick_bound
# is the recomputed value. It re-decides nothing.
COMPOSITE_BIN_MAGIC = COMPOSITE_OFFSETS['bin']['magic']       # 0x43544E42 -> 'BNTC' on disk
COMPOSITE_BIN_VERSION = COMPOSITE_OFFSETS['bin']['version']
C_OFF_DEF = COMPOSITE_OFFSETS['def']
C_OFF_STATE = COMPOSITE_OFFSETS['state']
C_OFF_TRANS = COMPOSITE_OFFSETS['transition']
C_SZ = COMPOSITE_OFFSETS['sizeof']
C_CAPS = COMPOSITE_OFFSETS['caps']


def composite_drift_message(found_def_size: int) -> str:
    return (
        f"LAYOUT DRIFT: this tool bakes sizeof(CompositeDef) = {C_SZ['def']}, but the C++ side "
        f"reports {found_def_size}. CompositeRunner.hpp changed shape and every offset in "
        f"COMPOSITE_OFFSETS is now suspect. Regenerate tools/gen_routine_offsets.cpp's stdout and "
        f"re-paste it, then re-run the parity gate (brain/tests/voyager_composite_test)."
    )


def check_composite_def_size(found_def_size: int) -> None:
    if found_def_size != C_SZ['def']:
        raise CompileError(composite_drift_message(found_def_size))


class CompDefBuffer:
    """A zeroed sizeof(CompositeDef) bytearray. No pre-seeding pass: unlike MotionStep (whose eight
    int8 *_param fields declare `= -1`), EVERY field of the composite POD defaults to the zero byte,
    so zero-fill IS the C++ default and the alignment holes Python never writes stay 0 — which is
    exactly what the catalog-resident C++ def holds too."""

    def __init__(self):
        self.buf = bytearray(C_SZ['def'])

    def u8(self, off: int, val: int) -> None:
        struct.pack_into("<B", self.buf, off, val & 0xFF)

    def u16(self, off: int, val: int) -> None:
        struct.pack_into("<H", self.buf, off, val & 0xFFFF)

    def f32(self, off: int, val: float) -> None:
        struct.pack_into("<f", self.buf, off, float(val))

    def cstr(self, off: int, cap: int, text: str) -> None:
        """snprintf(dst, cap, "%s", text) semantics — the same call the codegen emits."""
        raw = str(text).encode("utf-8")[:cap - 1]
        self.buf[off:off + len(raw)] = raw
        self.buf[off + len(raw)] = 0

    def bytes(self) -> bytes:
        return bytes(self.buf)


def pack_composite(routine: dict) -> bytes:
    """A validated composite dict -> sizeof(CompositeDef) POD bytes. Byte-for-byte what
    build_composite_catalog() produces for the same JSON (pinned by the parity gate)."""
    body = routine["body"]
    states = body.get("states", []) or []
    transitions = body.get("transitions", []) or []

    if len(states) == 0 or len(states) > C_CAPS['states']:
        raise CompileError(f"n_states {len(states)} out of range 1..{C_CAPS['states']}")
    if len(transitions) == 0 or len(transitions) > C_CAPS['transitions']:
        raise CompileError(f"n_transitions {len(transitions)} out of range 1..{C_CAPS['transitions']}")
    if int(routine["id"]) < COMPOSITE_OFFSETS['first_composite_id']:
        raise CompileError(f"composite id {routine['id']} is below "
                           f"{COMPOSITE_OFFSETS['first_composite_id']} (the leaf-routine id space)")

    name_to_idx = {s["name"]: i for i, s in enumerate(states) if isinstance(s, dict) and "name" in s}
    initial = body.get("initial")
    if initial not in name_to_idx:
        raise CompileError(f"initial {initial!r} does not resolve to a state")

    buf = CompDefBuffer()
    buf.u16(C_OFF_DEF['id'], int(routine["id"]))
    buf.cstr(C_OFF_DEF['name'], C_SZ['name'], routine["name"])
    buf.u8(C_OFF_DEF['n_states'], len(states))
    buf.u8(C_OFF_DEF['n_transitions'], len(transitions))
    buf.u8(C_OFF_DEF['initial'], name_to_idx[initial])
    buf.u16(C_OFF_DEF['tick_bound'], int(body["tick_bound"]))

    for si, s in enumerate(states):
        sbase = C_OFF_DEF['states'] + si * C_SZ['state']
        buf.cstr(sbase + C_OFF_STATE['name'], C_SZ['state_name'], s["name"])
        buf.u16(sbase + C_OFF_STATE['routine_id'], int(s["routine"]))
        params = s.get("params", []) or []
        if len(params) > 3:
            raise CompileError(f"state {s['name']!r} declares {len(params)} params; the executor "
                               f"binds only p0/p1/p2")
        buf.u8(sbase + C_OFF_STATE['n_params'], len(params))
        for pi, pv in enumerate(params):
            buf.f32(sbase + C_OFF_STATE['params'] + pi * 4, float(pv))

    for ti, t in enumerate(transitions):
        tbase = C_OFF_DEF['transitions'] + ti * C_SZ['transition']
        if t.get("from") not in name_to_idx:
            raise CompileError(f"transition[{ti}] from {t.get('from')!r} does not resolve to a state")
        kind, gate_tok = vr._parse_on(t.get("on"))
        if kind == "success":
            on_kind, gate_byte = COMPOSITE_OFFSETS['on_kind']['success'], 0
        elif kind == "fail":
            on_kind, gate_byte = COMPOSITE_OFFSETS['on_kind']['fail_any'], 0
        elif kind == "fail_gate":
            if gate_tok not in ROUTINE_OFFSETS['gate_kind']:
                raise CompileError(f"transition[{ti}] `on` names gate kind {gate_tok!r}, which is "
                                   f"not in the GateKind vocabulary")
            on_kind = COMPOSITE_OFFSETS['on_kind']['fail_gate']
            gate_byte = ROUTINE_OFFSETS['gate_kind'][gate_tok]
        else:
            raise CompileError(f"transition[{ti}] symbol {t.get('on')!r} is not in the alphabet "
                               f"(success | fail | fail:<gate_kind>)")
        to = t.get("to")
        if to == "done":
            to_byte = COMPOSITE_OFFSETS['to_final']['done']
        elif to == "abort":
            to_byte = COMPOSITE_OFFSETS['to_final']['abort']
        elif to in name_to_idx:
            to_byte = name_to_idx[to]
        else:
            raise CompileError(f"transition[{ti}] targets {to!r}, which is neither a state nor a final")

        buf.u8(tbase + C_OFF_TRANS['from'], name_to_idx[t["from"]])
        buf.u8(tbase + C_OFF_TRANS['on_kind'], on_kind)
        buf.u8(tbase + C_OFF_TRANS['gate'], gate_byte)
        buf.u8(tbase + C_OFF_TRANS['to'], to_byte)
        buf.u8(tbase + C_OFF_TRANS['budget'], int(t.get("budget", 0)))

    out = buf.bytes()
    assert len(out) == C_SZ['def']
    return out


def composite_bin_image(pod: bytes) -> bytes:
    """HEADER + the raw POD bytes — the exact file composite::load_composite_bin() freads."""
    return struct.pack(HEADER_FMT, COMPOSITE_BIN_MAGIC, COMPOSITE_BIN_VERSION, len(pod), 0) + pod


def read_composite_bin(path: Path) -> bytes:
    """Read a .composite.bin and return its POD bytes. Refuses loud on every header disagreement —
    the same checks the brain loader makes, so a file this tool accepts is a file it loads."""
    raw = path.read_bytes()
    if len(raw) < HEADER_SIZE:
        raise CompileError(f"{path}: {len(raw)} bytes is shorter than the {HEADER_SIZE}-byte header")
    magic, version, def_size, _reserved = struct.unpack_from(HEADER_FMT, raw, 0)
    if magic != COMPOSITE_BIN_MAGIC:
        raise CompileError(f"{path}: bad magic 0x{magic:08X} (expected 0x{COMPOSITE_BIN_MAGIC:08X} 'BNTC')")
    if version != COMPOSITE_BIN_VERSION:
        raise CompileError(f"{path}: version {version} (this tool speaks {COMPOSITE_BIN_VERSION})")
    check_composite_def_size(def_size)
    if len(raw) != HEADER_SIZE + def_size:
        raise CompileError(f"{path}: {len(raw)} bytes, header declares {HEADER_SIZE + def_size}")
    return raw[HEADER_SIZE:]


def is_composite(routine: dict) -> bool:
    return (routine.get("body") or {}).get("shape") == vr.COMPOSITE_SHAPE


def read_bin(path: Path) -> bytes:
    """Read a .routine.bin and return its POD bytes. Refuses loud on every header disagreement —
    the same three checks the brain loader makes, so a file this tool accepts is a file it loads."""
    raw = path.read_bytes()
    if len(raw) < HEADER_SIZE:
        raise CompileError(f"{path}: {len(raw)} bytes is shorter than the {HEADER_SIZE}-byte header")
    magic, version, def_size, _reserved = struct.unpack_from(HEADER_FMT, raw, 0)
    if magic != ROUTINE_BIN_MAGIC:
        raise CompileError(f"{path}: bad magic 0x{magic:08X} (expected 0x{ROUTINE_BIN_MAGIC:08X} 'BNTR')")
    if version != ROUTINE_BIN_VERSION:
        raise CompileError(f"{path}: version {version} (this tool speaks {ROUTINE_BIN_VERSION})")
    check_def_size(def_size)   # the layout-drift guard, loud
    if len(raw) != HEADER_SIZE + def_size:
        raise CompileError(f"{path}: {len(raw)} bytes, header declares {HEADER_SIZE + def_size}")
    return raw[HEADER_SIZE:]


# ── validation front door (the admission gate runs FIRST, always) ────────────────────────────────
def _load_ctx():
    rdir = vr.routines_dir()
    return (rdir, vr._load_json(rdir / "routine.schema.json"), vr.load_permitted_actions(),
            vr.load_perception_fields(), vr.load_routine_index(rdir))


def compile_file(path: Path, ctx) -> bytes:
    """Validate, then pack. A routine with ANY validation error is REFUSED — no bytes are produced.
    Dispatches on body.shape: a composite packs to a CompositeDef, a leaf to a MotionScriptDef."""
    _rdir, schema, permitted, perception, routines_index = ctx
    errors, _info = vr.validate_routine_file(path, schema, permitted, perception, routines_index)
    if errors:
        raise CompileError(f"{path.name} FAILED validation ({len(errors)} error(s)); first: {errors[0]}")
    routine = vr._load_json(path)
    return pack_composite(routine) if is_composite(routine) else pack_routine(routine)


def _resolve_targets(rdir: Path, names):
    if not names:
        return sorted(rdir.glob("*.routine.json"))
    out = []
    for n in names:
        p = Path(n) if str(n).endswith(".json") else rdir / f"{n}.routine.json"
        if not p.is_file():
            raise CompileError(f"no such routine JSON: {p}")
        out.append(p)
    return out


def _arg(argv, flag, default=None):
    return argv[argv.index(flag) + 1] if flag in argv else default


def main(argv) -> int:
    rdir, schema, permitted, perception, routines_index = ctx = _load_ctx()

    # ── --parity <name>: compile the JSON and memcmp against the C++-dumped reference .bin ───────
    if "--parity" in argv:
        name = _arg(argv, "--parity")
        ref = _arg(argv, "--ref")
        ref_dir = _arg(argv, "--ref-dir")
        try:
            target = _resolve_targets(rdir, [name])[0]
        except CompileError as e:
            print(f"parity: {e}")
            return 2
        comp = is_composite(vr._load_json(target))
        suffix = ".composite.bin" if comp else ".routine.bin"
        dumper = "voyager_composite_test" if comp else "voyager_routinebin_test"
        if not ref:
            if not ref_dir:
                print("parity: need --ref <file.bin> or --ref-dir <dir> (the C++ dump's output)")
                return 2
            ref = str(Path(ref_dir) / f"{name}{suffix}")
        ref_path = Path(ref)
        if not ref_path.is_file():
            print(f"parity: reference not found: {ref_path}\n"
                  f"  produce it with:  {dumper} --dump <dir>")
            return 2
        try:
            mine = compile_file(target, ctx)
            theirs = read_composite_bin(ref_path) if comp else read_bin(ref_path)
        except CompileError as e:
            print(f"parity: REFUSED — {e}")
            return 2
        if mine == theirs:
            print(f"parity {name}: MATCH — {len(mine)} bytes identical (python == C++ reference)")
            return 0
        diffs = [i for i in range(min(len(mine), len(theirs))) if mine[i] != theirs[i]]
        print(f"parity {name}: MISMATCH — python {len(mine)} B vs C++ {len(theirs)} B, "
              f"{len(diffs)} differing byte(s)")
        for i in diffs[:24]:
            print(f"    @{i:5d}: python 0x{mine[i]:02X}  c++ 0x{theirs[i]:02X}")
        if len(diffs) > 24:
            print(f"    ... and {len(diffs) - 24} more")
        return 1

    # ── default: compile routines to <out-dir> ───────────────────────────────────────────────────
    out_dir = Path(_arg(argv, "--out-dir", str(Path(phyriager_paths.root()) / "brain" / "data" / "routines_compiled")))
    names = [a for a in argv[1:] if not a.startswith("--") and a != _arg(argv, "--out-dir")]
    try:
        targets = _resolve_targets(rdir, names)
    except CompileError as e:
        print(f"routine_compile: {e}")
        return 2
    out_dir.mkdir(parents=True, exist_ok=True)

    ok, refused = [], []
    for path in targets:
        try:
            pod = compile_file(path, ctx)
            routine = vr._load_json(path)
            comp = is_composite(routine)
            suffix = ".composite.bin" if comp else ".routine.bin"
            dest = out_dir / f"{routine['name']}{suffix}"
            dest.write_bytes(composite_bin_image(pod) if comp else bin_image(pod))
            ok.append((routine["name"], int(routine["id"]), dest, len(pod)))
        except CompileError as e:
            refused.append((path.name, str(e)))

    print(f"routine_compile -> {out_dir}  (routine def_size {SZ['def']}, composite def_size "
          f"{C_SZ['def']}, header {HEADER_SIZE} B)")
    for nm, rid, dest, podlen in ok:
        print(f"  ok      {nm} (id {rid}) -> {dest.name} [{HEADER_SIZE + podlen} B]")
    for nm, err in refused:
        print(f"  REFUSED {nm}: {err}")
    return 1 if refused else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))

# Made with my soul - Swately <3
