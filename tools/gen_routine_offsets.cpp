// tools/gen_routine_offsets.cpp
// One-shot ABI dumper for the RUNTIME ROUTINE LOADER (ROUTINE_LIBRARY_MASTER_PLAN §4.7 point 4).
// Includes the executor POD (voyager/MotionScript.hpp) and prints offsetof/sizeof of EVERY field
// tools/routine_compile.py packs — plus every enum constant the packer needs (GateKind, FieldBit,
// routing, shm::screen / menu_op / menu_click) — as a Python dict literal.
//
// Its stdout is pasted VERBATIM into routine_compile.py as ROUTINE_OFFSETS. The Python side NEVER
// hand-derives an offset or an enum value: the C++ layout is the reference, exactly the discipline
// tools/vision_ui/gen_offsets.cpp established for the SHM channel (VISION_UI_MASTER_PLAN §2
// "Python SHM layout risk"). Regenerate + re-embed whenever MotionScript.hpp changes shape; the
// baked ROUTINE_OFFSETS['sizeof']['def'] is the drift tripwire (routine_compile.py refuses loud
// when the brain's def_size disagrees, and the .bin header carries def_size for the same reason).
//
// Build (ad hoc; NOT wired into CMake) — MotionScript.hpp pulls ShmChannels.hpp, which pulls
// <phyriad/ipc/ShmRegion.hpp>, so the framework include dirs are REQUIRED:
//   $mingw = "$env:LOCALAPPDATA\Microsoft\WinGet\Packages\BrechtSanders.WinLibs.POSIX.UCRT_Microsoft.Winget.Source_8wekyb3d8bbwe\mingw64\bin"
//   & "$mingw\g++.exe" -std=c++23 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -I brain/include \
//       -I framework/ipc/include -I framework/schema/include -I framework/hal/include \
//       -I framework/architecture/include tools/gen_routine_offsets.cpp -o gen_routine_offsets.exe
//   ./gen_routine_offsets.exe
//
#include <voyager/CompositeRunner.hpp>
#include <voyager/MotionScript.hpp>

#include <cstddef>
#include <cstdio>
#include <type_traits>

namespace ms = phyriad::voyager::motionscript;
namespace sh = phyriad::voyager::shm;
namespace cp = phyriad::voyager::composite;

using D = ms::MotionScriptDef;
using S = ms::MotionStep;
using G = ms::GateSpec;
using U = ms::Guard;
using M = ms::Milestone;

using CD = cp::CompositeDef;
using CS = cp::CompState;
using CT = cp::CompTransition;

#define OFF(T, m)  static_cast<unsigned long>(offsetof(T, m))
#define SZ(T)      static_cast<unsigned long>(sizeof(T))

// The POD contract the loader + the packer both stand on. If any of these break, the .bin format
// is not a byte image of the def any more and BOTH sides must be revisited, not patched.
static_assert(std::is_standard_layout_v<D>,      "MotionScriptDef must be standard-layout");
static_assert(std::is_trivially_copyable_v<D>,   "MotionScriptDef must be trivially copyable");
static_assert(std::is_standard_layout_v<S>,      "MotionStep must be standard-layout");
static_assert(std::is_standard_layout_v<G>,      "GateSpec must be standard-layout");
static_assert(std::is_standard_layout_v<CD>,     "CompositeDef must be standard-layout");
static_assert(std::is_trivially_copyable_v<CD>,  "CompositeDef must be trivially copyable");

int main() {
    std::printf("ROUTINE_OFFSETS = {\n");

    std::printf("    'sizeof': {'def': %lu, 'step': %lu, 'gate': %lu, 'guard': %lu, "
                "'milestone': %lu, 'name': %lu, 'label': %lu},\n",
        SZ(D), SZ(S), SZ(G), SZ(U), SZ(M),
        (unsigned long)sizeof(D::name), (unsigned long)sizeof(S::label));

    std::printf("    'caps': {'steps': %lu, 'guards': %lu, 'milestones': %lu, 'scripts': %lu},\n",
        (unsigned long)ms::kMaxScriptSteps, (unsigned long)ms::kMaxGuards,
        (unsigned long)ms::kMaxMilestones, (unsigned long)ms::kMaxScripts);

    // ── MotionScriptDef ────────────────────────────────────────────────────────
    std::printf("    'def': {\n");
    std::printf("        'id': %lu, 'name': %lu, 'n_steps': %lu, 'steps': %lu,\n",
        OFF(D, id), OFF(D, name), OFF(D, n_steps), OFF(D, steps));
    std::printf("        'n_guards': %lu, 'guards': %lu, 'n_milestones': %lu, 'milestones': %lu,\n",
        OFF(D, n_guards), OFF(D, guards), OFF(D, n_milestones), OFF(D, milestones));
    std::printf("        'p0': %lu, 'p1': %lu, 'p2': %lu,\n", OFF(D, p0), OFF(D, p1), OFF(D, p2));
    std::printf("    },\n");

    // ── MotionStep — every field routine_codegen.py's set() calls can touch ────
    std::printf("    'step': {\n");
    std::printf("        'max_ticks': %lu, 'field_mask': %lu,\n", OFF(S, max_ticks), OFF(S, field_mask));
    std::printf("        'attack': %lu, 'use': %lu, 'has_move': %lu, 'jump': %lu,\n",
        OFF(S, attack), OFF(S, use), OFF(S, has_move), OFF(S, jump));
    std::printf("        'sneak': %lu, 'sprint': %lu, 'inspect': %lu, 'capture_move': %lu,\n",
        OFF(S, sneak), OFF(S, sprint), OFF(S, inspect), OFF(S, capture_move));
    std::printf("        'move_x_param': %lu, 'move_z_param': %lu, 'solver': %lu,\n",
        OFF(S, move_x_param), OFF(S, move_z_param), OFF(S, solver));
    std::printf("        'yaw': %lu, 'pitch': %lu, 'move_x': %lu, 'move_z': %lu,\n",
        OFF(S, yaw), OFF(S, pitch), OFF(S, move_x), OFF(S, move_z));
    std::printf("        'hold_item': %lu, 'hold_slot_bits': %lu,\n",
        OFF(S, hold_item), OFF(S, hold_slot_bits));
    std::printf("        'menu_op': %lu, 'menu_slot': %lu, 'menu_button': %lu, 'menu_click': %lu,\n",
        OFF(S, menu_op), OFF(S, menu_slot), OFF(S, menu_button), OFF(S, menu_click));
    std::printf("        'menu_arg': %lu, 'menu_arg_param': %lu,\n",
        OFF(S, menu_arg), OFF(S, menu_arg_param));
    std::printf("        'repeat_max': %lu, 'repeat_count': %lu, 'slot_stride': %lu, 'repeat_until': %lu,\n",
        OFF(S, repeat_max), OFF(S, repeat_count), OFF(S, slot_stride), OFF(S, repeat_until));
    std::printf("        'craft_item': %lu, 'smelt_item': %lu, 'curate_item': %lu, 'drop_item': %lu,\n",
        OFF(S, craft_item), OFF(S, smelt_item), OFF(S, curate_item), OFF(S, drop_item));
    std::printf("        'hold_item_param': %lu, 'craft_item_param': %lu, 'smelt_item_param': %lu,\n",
        OFF(S, hold_item_param), OFF(S, craft_item_param), OFF(S, smelt_item_param));
    std::printf("        'curate_item_param': %lu, 'drop_item_param': %lu, 'pulse': %lu,\n",
        OFF(S, curate_item_param), OFF(S, drop_item_param), OFF(S, pulse));
    std::printf("        'label': %lu,\n", OFF(S, label));
    std::printf("        'on_success': %lu, 'on_fail': %lu, 'on_succ_to': %lu, 'on_fail_to': %lu,\n",
        OFF(S, on_success), OFF(S, on_fail), OFF(S, on_succ_to), OFF(S, on_fail_to));
    std::printf("        'succ_budget': %lu, 'fail_budget': %lu,\n",
        OFF(S, succ_budget), OFF(S, fail_budget));
    std::printf("        'satisfied_when': %lu, 'enter': %lu, 'success': %lu, 'abort': %lu,\n",
        OFF(S, satisfied_when), OFF(S, enter), OFF(S, success), OFF(S, abort));
    std::printf("    },\n");

    // ── GateSpec / Guard / Milestone ───────────────────────────────────────────
    std::printf("    'gate': {'kind': %lu, 'a': %lu, 'b': %lu, 'item': %lu, "
                "'a_param': %lu, 'item_param': %lu},\n",
        OFF(G, kind), OFF(G, a), OFF(G, b), OFF(G, item), OFF(G, a_param), OFF(G, item_param));
    std::printf("    'guard': {'when': %lu, 'do_goto': %lu, 'do_to': %lu, 'budget': %lu},\n",
        OFF(U, when), OFF(U, do_goto), OFF(U, do_to), OFF(U, budget));
    std::printf("    'milestone': {'holds_when': %lu},\n", OFF(M, holds_when));

    // ── the int8 param fields that default to -1 (NOT zero) ────────────────────
    // Zero-fill is the POD default for everything else; these ten are the exception, and a packer
    // that forgets them silently binds param slot 0 to every unbound field. Emitted as data so the
    // Python never re-derives the list by hand — read off MotionScript.hpp's `= -1` initializers.
    std::printf("    'step_param_fields_default_minus1': ['move_x_param', 'move_z_param', "
                "'menu_arg_param', 'hold_item_param', 'craft_item_param', 'smelt_item_param', "
                "'curate_item_param', 'drop_item_param'],\n");
    std::printf("    'gate_param_fields_default_minus1': ['a_param', 'item_param'],\n");

    // ── GateKind ordinals, keyed by the routine.json token (validate_routine vocabulary) ──
    std::printf("    'gate_kind': {\n");
#define GK(tok, sym) std::printf("        '%s': %u,\n", tok, (unsigned)ms::GateKind::sym)
    GK("none", None);                       GK("timeout_only", TimeoutOnly);
    GK("fall_dist_above", FallDistAbove);   GK("fall_dist_below", FallDistBelow);
    GK("ground_below_within", GroundBelowWithin); GK("on_ground", OnGroundInferred);
    GK("speed_below", SpeedBelow);          GK("arrived_within", ArrivedWithin);
    GK("in_water", InWater);                GK("not_in_water", NotInWater);
    GK("air_below", AirBelow);              GK("health_below", HealthBelow);
    GK("food_above", FoodAbove);            GK("inv_has", InvHas);
    GK("inv_lacks", InvLacks);              GK("holding_item", HoldingItem);
    GK("screen_is", ScreenIs);              GK("screen_not", ScreenNot);
    GK("screen_any", ScreenAny);            GK("screen_none", ScreenNone);
    GK("milestone_holds", MilestoneHolds);  GK("milestone_lost", MilestoneLost);
#undef GK
    std::printf("    },\n");

    // ── field_mask bits ────────────────────────────────────────────────────────
    std::printf("    'field_bit': {'attack': %u, 'use': %u, 'move': %u, 'jump': %u, 'yaw': %u, "
                "'pitch': %u, 'hold': %u, 'sneak': %u, 'sprint': %u, 'menu': %u, "
                "'byresult': %u, 'inspect': %u},\n",
        (unsigned)ms::F_ATTACK, (unsigned)ms::F_USE, (unsigned)ms::F_MOVE, (unsigned)ms::F_JUMP,
        (unsigned)ms::F_YAW, (unsigned)ms::F_PITCH, (unsigned)ms::F_HOLD, (unsigned)ms::F_SNEAK,
        (unsigned)ms::F_SPRINT, (unsigned)ms::F_MENU, (unsigned)ms::F_BYRESULT, (unsigned)ms::F_INSPECT);

    // ── routing verbs ──────────────────────────────────────────────────────────
    std::printf("    'routing': {'next': %u, 'done': %u, 'fail': %u, 'goto': %u},\n",
        (unsigned)ms::routing::NEXT, (unsigned)ms::routing::DONE,
        (unsigned)ms::routing::FAIL, (unsigned)ms::routing::GOTO);

    // ── PF1 v2 nav-solver ids, keyed by the routine.json act.solver token ──────
    // Emitted as data for the same reason the gate ordinals are: the Python must never re-derive a
    // WIRE VALUE by hand. Note `solver` carries NO field_mask bit — the solver overrides the command.
    std::printf("    'solver': {'escape_up': %u, 'dig_to': %u},\n",
        (unsigned)ms::solver::ESCAPE_UP, (unsigned)ms::solver::DIG_TO);

    // ── shm constants a gate/act embeds in the POD ─────────────────────────────
    std::printf("    'screen': {'none': %u, 'crafting': %u, 'furnace': %u, 'inventory': %u, "
                "'chest': %u, 'other': %u, 'death': %u},\n",
        (unsigned)sh::screen::NONE, (unsigned)sh::screen::CRAFTING, (unsigned)sh::screen::FURNACE,
        (unsigned)sh::screen::INVENTORY, (unsigned)sh::screen::CHEST, (unsigned)sh::screen::OTHER,
        (unsigned)sh::screen::DEATH);
    std::printf("    'menu_op': {'respawn': %u, 'click': %u, 'close': %u, 'move_item': %u},\n",
        (unsigned)sh::menu_op::RESPAWN, (unsigned)sh::menu_op::CLICK,
        (unsigned)sh::menu_op::CLOSE, (unsigned)sh::menu_op::MOVE_ITEM);
    std::printf("    'menu_click': {'pickup': %u, 'quick_move': %u, 'swap': %u, 'clone': %u, "
                "'throw': %u, 'quick_craft': %u, 'pickup_all': %u},\n",
        (unsigned)sh::menu_click::PICKUP, (unsigned)sh::menu_click::QUICK_MOVE,
        (unsigned)sh::menu_click::SWAP, (unsigned)sh::menu_click::CLONE,
        (unsigned)sh::menu_click::THROW, (unsigned)sh::menu_click::QUICK_CRAFT,
        (unsigned)sh::menu_click::PICKUP_ALL);

    std::printf("}\n");

    // ── COMPOSITE (routineautomaton.v1) — ROUTINE_LIBRARY §4.5 ─────────────────
    // The second POD the Python packer emits: <name>.composite.bin is a byte image of CompositeDef
    // behind its own refuse-loud header ('BNTC'). Same discipline, same reason — and its own
    // def_size tripwire, independent of MotionScriptDef's, because the two layouts drift separately.
    // NOTE the composite POD has NO `= -1` defaults: every field's default is the zero byte, so the
    // Python side needs no pre-seeding pass (contrast MotionStep's eight int8 *_param fields).
    std::printf("\nCOMPOSITE_OFFSETS = {\n");

    std::printf("    'sizeof': {'def': %lu, 'state': %lu, 'transition': %lu, 'name': %lu, "
                "'state_name': %lu},\n",
        SZ(CD), SZ(CS), SZ(CT),
        (unsigned long)sizeof(CD::name), (unsigned long)sizeof(CS::name));

    std::printf("    'caps': {'states': %lu, 'transitions': %lu, 'composites': %lu},\n",
        (unsigned long)cp::kMaxCompStates, (unsigned long)cp::kMaxCompTransitions,
        (unsigned long)cp::kMaxComposites);

    std::printf("    'def': {\n");
    std::printf("        'id': %lu, 'name': %lu, 'n_states': %lu, 'n_transitions': %lu,\n",
        OFF(CD, id), OFF(CD, name), OFF(CD, n_states), OFF(CD, n_transitions));
    std::printf("        'initial': %lu, 'tick_bound': %lu, 'states': %lu, 'transitions': %lu,\n",
        OFF(CD, initial), OFF(CD, tick_bound), OFF(CD, states), OFF(CD, transitions));
    std::printf("    },\n");

    std::printf("    'state': {'name': %lu, 'routine_id': %lu, 'n_params': %lu, 'params': %lu},\n",
        OFF(CS, name), OFF(CS, routine_id), OFF(CS, n_params), OFF(CS, params));
    std::printf("    'transition': {'from': %lu, 'on_kind': %lu, 'gate': %lu, 'to': %lu, "
                "'budget': %lu},\n",
        OFF(CT, from), OFF(CT, on_kind), OFF(CT, gate), OFF(CT, to), OFF(CT, budget));

    std::printf("    'on_kind': {'success': %u, 'fail_any': %u, 'fail_gate': %u},\n",
        (unsigned)cp::kOnSuccess, (unsigned)cp::kOnFailAny, (unsigned)cp::kOnFailGate);
    std::printf("    'to_final': {'done': %u, 'abort': %u},\n",
        (unsigned)cp::kToDone, (unsigned)cp::kToAbort);
    std::printf("    'first_composite_id': %u,\n", (unsigned)cp::kFirstCompositeId);
    std::printf("    'bin': {'magic': %u, 'version': %u},\n",
        (unsigned)cp::kCompositeBinMagic, (unsigned)cp::kCompositeBinVersion);

    std::printf("}\n");
    return 0;
}
// Made with my soul - Swately <3
