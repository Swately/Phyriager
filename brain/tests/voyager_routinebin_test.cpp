// brain/tests/voyager_routinebin_test.cpp
// ROUTINE_LIBRARY_MASTER_PLAN §4.7 point 4 — THE PARITY GATE for the runtime routine loader.
//
// The loader lets a routine authored at RUNTIME appear in a live brain by freading POD bytes that
// tools/routine_compile.py produced from Python. That is only trustworthy if the Python emission is
// byte-identical to what the C++ codegen builds for the same JSON. This test is the C++ half of
// pinning that, and it deliberately invokes NO Python:
//
//   PADDING     (a) a default MotionScriptDef is EXACTLY: all zero, except 0xFF in the int8 *_param
//                   fields MotionScript.hpp declares `= -1`. This is the precondition for parity —
//                   if padding held garbage, no Python packer could ever match, and the failure
//                   would look like a packing bug instead of a layout fact. Proven, not assumed.
//   ROUND-TRIP  (b) the CODEGEN'd defs (craft_planks 104, chop_tree 101) written as header+POD and
//                   read back through load_routine_bin() are memcmp-identical to the originals.
//   BEHAVIOUR   (c) the RELOADED def is not just equal bytes but a working routine: activate 104
//                   with params and assert the first steps' fields (menu verbs, param bindings,
//                   repeat gate) — bytes that are equal AND mean what they meant.
//   REFUSE LOUD (d) bad magic / wrong version / def_size mismatch / id below 100 / n_steps 0 / over
//                   kMaxScriptSteps are each REFUSED and leave the catalog BYTE-UNCHANGED. A partial
//                   load is the one outcome this format exists to make impossible.
//   REPLACE     (e) same id => the entry is REPLACED in place (the hot-reload), catalog size steady;
//                   a new id APPENDS; a full catalog refuses instead of overflowing.
//   SCAN        (f) scan_routine_bins() counts what it loaded, ignores non-.bin files, and returns
//                   0 (not a crash) for a directory that does not exist.
//
// --dump <dir> mode: writes craft_planks.routine.bin + chop_tree.routine.bin from the codegen'd
// catalog into <dir>. That is the REFERENCE the Python side is measured against:
//   voyager_routinebin_test --dump <dir>
//   python tools/routine_compile.py --parity craft_planks --ref-dir <dir>
// The C++ side is the reference; when they disagree, routine_compile.py is what gets fixed.
#include "voyager/MotionScript.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace ms = phyriad::voyager::motionscript;
namespace sh = phyriad::voyager::shm;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// ── the .bin writer (the reference emitter) ──────────────────────────────────────────────────
// Deliberately hand-rolled here rather than shared with the loader: the parity gate must not be
// able to pass because both sides call the same buggy helper.
bool write_bin(const fs::path& out, const ms::MotionScriptDef& d,
               std::uint32_t magic = ms::kRoutineBinMagic,
               std::uint32_t version = ms::kRoutineBinVersion,
               std::uint32_t def_size = static_cast<std::uint32_t>(sizeof(ms::MotionScriptDef))) {
    std::FILE* f = std::fopen(out.string().c_str(), "wb");
    if (!f) return false;
    const ms::RoutineBinHeader h{magic, version, def_size, 0u};
    const bool ok = std::fwrite(&h, 1u, sizeof h, f) == sizeof h
                 && std::fwrite(&d, 1u, sizeof d, f) == sizeof d;
    std::fclose(f);
    return ok;
}

fs::path scratch_dir() {
    std::error_code ec;
    const fs::path p = fs::temp_directory_path(ec) / "phyriager_routinebin_test";
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

ms::MotionCatalog full_catalog() {
    ms::MotionCatalog cat{};
    ms::build_p0_catalog(cat);
    ms::build_routine_catalog(cat);
    return cat;
}

// ── (a) PADDING + DEFAULTS — the two preconditions byte parity stands on ──────────────────────
// MotionScriptDef is not densely packed: alignment leaves 3 bytes after every GateSpec's u8 kind,
// 5 inside every MotionStep, 1 after Guard::budget, and 7 in the def envelope. Python writes fields
// at offsets into a ZEROED buffer, so it emits 0 for all of them — parity therefore requires that
// the C++ side's padding also read as zero. That is a property of HOW the def was built, not of the
// type, and this is the honest form of the check: measure the def the CODEGEN produced, which is
// the def that gets dumped and shipped.
//
// MEASURED FINDING (g++ 15.2, this worktree): a bare stack-local `MotionScriptDef def{}` does NOT
// have zeroed padding — value-init is applied member-wise and the holes keep whatever was on the
// stack (observed 0x7F in a GateSpec pad byte). The catalog path DOES zero it: MotionCatalog's
// value-init memsets the whole 142 KB table before build_p0_catalog/build_routine_catalog fill it.
// The practical rule that falls out, and the reason this test measures the catalog: a .routine.bin
// must be written from a def that LIVES IN A CATALOG. Dumping a locally-constructed def would put
// indeterminate padding on disk and break parity for reasons that look nothing like the cause.
void test_padding_and_defaults() {
    const ms::MotionCatalog cat = full_catalog();
    const ms::MotionScriptDef* d = cat.find(104u);
    check(d != nullptr, "padding check has the codegen'd craft_planks def to measure");
    if (!d) return;

    // Enumerate the alignment holes from the layout itself (offsetof arithmetic, not literals, so
    // this keeps telling the truth if MotionScript.hpp is reshaped).
    std::vector<std::size_t> pad;
    auto span = [&pad](std::size_t from, std::size_t to, std::size_t base) {
        for (std::size_t i = from; i < to; ++i) pad.push_back(base + i);
    };
    auto gate_pad = [&](std::size_t base) {                       // after u8 kind, before float a
        span(offsetof(ms::GateSpec, kind) + 1, offsetof(ms::GateSpec, a), base);
    };
    for (std::size_t i = 0; i < ms::kMaxScriptSteps; ++i) {
        const std::size_t b = offsetof(ms::MotionScriptDef, steps) + i * sizeof(ms::MotionStep);
        // PF1 v2: the byte after move_z_param is no longer a hole — it is MotionStep::solver
        // (deliberately placed into the existing padding so sizeof and every later offset stayed
        // put). The remaining hole is what is left between `solver` and the 4-aligned `yaw`.
        span(offsetof(ms::MotionStep, solver) + 1, offsetof(ms::MotionStep, yaw), b);
        span(offsetof(ms::MotionStep, menu_click) + 1,   offsetof(ms::MotionStep, menu_arg), b);
        span(offsetof(ms::MotionStep, slot_stride) + 1,  offsetof(ms::MotionStep, repeat_until), b);
        span(offsetof(ms::MotionStep, abort) + sizeof(ms::GateSpec), sizeof(ms::MotionStep), b);
        for (std::size_t g : {offsetof(ms::MotionStep, repeat_until), offsetof(ms::MotionStep, satisfied_when),
                              offsetof(ms::MotionStep, enter), offsetof(ms::MotionStep, success),
                              offsetof(ms::MotionStep, abort)})
            gate_pad(b + g);
    }
    for (std::size_t g = 0; g < ms::kMaxGuards; ++g) {
        const std::size_t b = offsetof(ms::MotionScriptDef, guards) + g * sizeof(ms::Guard);
        gate_pad(b + offsetof(ms::Guard, when));
        span(offsetof(ms::Guard, budget) + 1, sizeof(ms::Guard), b);
    }
    for (std::size_t m = 0; m < ms::kMaxMilestones; ++m)
        gate_pad(offsetof(ms::MotionScriptDef, milestones) + m * sizeof(ms::Milestone)
                 + offsetof(ms::Milestone, holds_when));
    span(offsetof(ms::MotionScriptDef, n_steps) + 1,      offsetof(ms::MotionScriptDef, steps), 0);
    span(offsetof(ms::MotionScriptDef, n_guards) + 1,     offsetof(ms::MotionScriptDef, guards), 0);
    span(offsetof(ms::MotionScriptDef, n_milestones) + 1, offsetof(ms::MotionScriptDef, milestones), 0);
    span(offsetof(ms::MotionScriptDef, milestones) + ms::kMaxMilestones * sizeof(ms::Milestone),
         offsetof(ms::MotionScriptDef, p0), 0);
    span(offsetof(ms::MotionScriptDef, p2) + sizeof(float), sizeof(ms::MotionScriptDef), 0);

    const auto* raw = reinterpret_cast<const unsigned char*>(d);
    std::size_t bad = 0, first = 0;
    for (std::size_t off : pad)
        if (raw[off] != 0u) { if (!bad) first = off; ++bad; }
    if (bad) std::fprintf(stderr, "  %zu non-zero padding byte(s); first at %zu = 0x%02X\n",
                          bad, first, raw[first]);
    check(bad == 0, "every alignment-padding byte of the codegen'd def reads ZERO (parity precondition)");
    std::printf("  [layout] sizeof(def)=%zu step=%zu gate=%zu guard=%zu milestone=%zu; "
                "%zu padding bytes, all zero\n",
                sizeof(ms::MotionScriptDef), sizeof(ms::MotionStep), sizeof(ms::GateSpec),
                sizeof(ms::Guard), sizeof(ms::Milestone), pad.size());

    // The OTHER precondition: zero-fill is NOT the whole default. The int8 `*_param` fields are
    // `= -1`, and Python must seed them for every step/gate the routine leaves untouched. Verify on
    // the steps past n_steps — territory the codegen never writes, so what stands there IS the POD
    // default, exactly what tools/routine_compile.py's DefBuffer pre-seeds.
    std::size_t wrong = 0;
    for (std::size_t i = d->n_steps; i < ms::kMaxScriptSteps; ++i) {
        const ms::MotionStep& s = d->steps[i];
        for (std::int8_t v : {s.move_x_param, s.move_z_param, s.menu_arg_param, s.hold_item_param,
                              s.craft_item_param, s.smelt_item_param, s.curate_item_param,
                              s.drop_item_param})
            if (v != -1) ++wrong;
        for (const ms::GateSpec* g : {&s.repeat_until, &s.satisfied_when, &s.enter, &s.success, &s.abort})
            if (g->a_param != -1 || g->item_param != -1) ++wrong;
    }
    for (std::size_t g = 0; g < ms::kMaxGuards; ++g)
        if (d->guards[g].when.a_param != -1 || d->guards[g].when.item_param != -1) ++wrong;
    for (std::size_t m = 0; m < ms::kMaxMilestones; ++m)
        if (d->milestones[m].holds_when.a_param != -1 || d->milestones[m].holds_when.item_param != -1) ++wrong;
    check(wrong == 0, "untouched steps/guards/milestones keep the -1 param defaults (NOT zero)");
}

// ── (b) ROUND-TRIP — dump the codegen'd defs, load them back, memcmp ──────────────────────────
void test_roundtrip(const fs::path& dir) {
    const ms::MotionCatalog src = full_catalog();
    const ms::MotionScriptDef* c104 = src.find(104u);
    const ms::MotionScriptDef* c101 = src.find(101u);
    check(c104 != nullptr && c101 != nullptr,
          "codegen'd catalog carries craft_planks (104) and chop_tree (101)");
    if (!c104 || !c101) return;

    const ms::MotionScriptDef orig104 = *c104;
    const ms::MotionScriptDef orig101 = *c101;
    check(write_bin(dir / "craft_planks.routine.bin", orig104), "wrote craft_planks.routine.bin");
    check(write_bin(dir / "chop_tree.routine.bin", orig101), "wrote chop_tree.routine.bin");

    // A FRESH catalog with only the P0 scripts: the .bins must be able to introduce 101/104 alone.
    ms::MotionCatalog fresh{};
    ms::build_p0_catalog(fresh);
    const std::uint8_t p0_n = fresh.n;
    check(ms::load_routine_bin((dir / "craft_planks.routine.bin").string().c_str(), fresh),
          "load_routine_bin accepts the craft_planks .bin");
    check(ms::load_routine_bin((dir / "chop_tree.routine.bin").string().c_str(), fresh),
          "load_routine_bin accepts the chop_tree .bin");
    check(fresh.n == p0_n + 2u, "both routines APPENDED to the fresh catalog");

    const ms::MotionScriptDef* l104 = fresh.find(104u);
    const ms::MotionScriptDef* l101 = fresh.find(101u);
    check(l104 && std::memcmp(l104, &orig104, sizeof orig104) == 0,
          "craft_planks: reloaded def is BYTE-IDENTICAL to the codegen'd def");
    check(l101 && std::memcmp(l101, &orig101, sizeof orig101) == 0,
          "chop_tree: reloaded def is BYTE-IDENTICAL to the codegen'd def");
    check(l104 && std::strcmp(l104->name, "craft_planks") == 0, "reloaded name survives the round-trip");

    const auto sz = fs::file_size(dir / "craft_planks.routine.bin");
    check(sz == sizeof(ms::RoutineBinHeader) + sizeof(ms::MotionScriptDef),
          "the .bin is exactly header + one POD, no slack");
    std::printf("  [bin] %zu B = %zu header + %zu def\n", static_cast<std::size_t>(sz),
                sizeof(ms::RoutineBinHeader), sizeof(ms::MotionScriptDef));
}

// ── (c) BEHAVIOUR — the reloaded def is a WORKING routine, not just equal bytes ────────────────
void test_behaviour(const fs::path& dir) {
    ms::MotionCatalog fresh{};
    ms::build_p0_catalog(fresh);
    if (!ms::load_routine_bin((dir / "craft_planks.routine.bin").string().c_str(), fresh)) {
        check(false, "behaviour: craft_planks .bin loaded");
        return;
    }
    const ms::MotionScriptDef* d = fresh.find(104u);
    if (!d) { check(false, "behaviour: craft_planks present after load"); return; }

    // Envelope: 4 steps, and the three declared param DEFAULTS landed in p0/p1/p2 (log 8, planks 9, count 8).
    check(d->n_steps == 4u, "craft_planks reloaded with 4 steps");
    check(d->p0 == 8.0f && d->p1 == 9.0f && d->p2 == 8.0f,
          "param defaults survived: p0=log_item 8, p1=planks_item 9, p2=count 8");

    // step0 "grab_logs": ONCE-emitted MOVE_ITEM pickup whose item comes from param 0, armed by inv_has($log_item).
    const ms::MotionStep& s0 = d->steps[0];
    check(std::strcmp(s0.label, "grab_logs") == 0, "step0 label = grab_logs");
    check(s0.max_ticks == 6u, "step0 timeout = 6 ticks");
    check(s0.field_mask == ms::F_MENU, "step0 drives ONLY the menu channel");
    check(s0.menu_op == sh::menu_op::MOVE_ITEM && s0.menu_click == sh::menu_click::PICKUP,
          "step0 emits MOVE_ITEM + PICKUP");
    check(s0.pulse == 2u, "step0 emit=once => pulse mode 2 (exactly one edge)");
    check(s0.menu_arg_param == 0, "step0 menu_arg is BOUND to param 0 ($log_item)");
    check(s0.enter.kind == ms::GateKind::InvHas && s0.enter.item_param == 0 && s0.enter.a == 1.0f,
          "step0 enter gate = inv_has($log_item) >= 1");
    check(s0.success.kind == ms::GateKind::TimeoutOnly, "step0 success = timeout_only");

    // step1 "stack_to_grid": a literal-slot CLICK (slot 1 = the 2x2 grid's first cell).
    const ms::MotionStep& s1 = d->steps[1];
    check(std::strcmp(s1.label, "stack_to_grid") == 0 && s1.menu_op == sh::menu_op::CLICK
              && s1.menu_slot == 1u && s1.menu_click == sh::menu_click::PICKUP,
          "step1 = pickup-click into grid slot 1");

    // step2 "take_planks": the bounded repeat with an inv_has($planks_item, $count) early exit.
    const ms::MotionStep& s2 = d->steps[2];
    check(std::strcmp(s2.label, "take_planks") == 0 && s2.pulse == 1u && s2.repeat_max == 8u,
          "step2 = pulsed repeat, max 8 iterations");
    check(s2.repeat_until.kind == ms::GateKind::InvHas && s2.repeat_until.item_param == 1
              && s2.repeat_until.a_param == 2,
          "step2 repeat.until = inv_has($planks_item) >= $count (BOTH slots param-bound)");

    // And it actually activates through the ordinary executor entry point, with params.
    ms::MotionScriptState st{};
    check(ms::activate(fresh, 104u, 60.0f, /*log*/8.0f, /*planks*/9.0f, /*count*/4.0f, st),
          "activate(104) succeeds on the RELOADED def");
    check(st.active_id == 104u && st.step == 0u && st.p0 == 8.0f && st.p2 == 4.0f,
          "activation state: id 104, step 0, caller params bound (p2 = 4 overrides the default 8)");
}

// ── (d) REFUSE LOUD — every rejection leaves the catalog byte-unchanged ────────────────────────
void test_refusals(const fs::path& dir) {
    const ms::MotionCatalog src = full_catalog();
    const ms::MotionScriptDef good = *src.find(104u);

    ms::MotionCatalog base{};
    ms::build_p0_catalog(base);
    ms::build_routine_catalog(base);
    const ms::MotionCatalog snapshot = base;   // the "nothing changed" reference

    auto unchanged = [&]() {
        return base.n == snapshot.n
            && std::memcmp(base.defs.data(), snapshot.defs.data(),
                           sizeof(ms::MotionScriptDef) * ms::kMaxScripts) == 0;
    };

    std::fputs("  (the REFUSED lines below are the point of this section)\n", stdout);

    const fs::path p = dir / "bad.routine.bin";

    write_bin(p, good, /*magic*/0xDEADBEEFu);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "bad magic REFUSED, catalog untouched");

    write_bin(p, good, ms::kRoutineBinMagic, /*version*/99u);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "wrong version REFUSED, catalog untouched");

    write_bin(p, good, ms::kRoutineBinMagic, ms::kRoutineBinVersion, /*def_size*/12345u);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "def_size mismatch REFUSED (layout drift), catalog untouched");

    // id below the runtime floor: a .bin must never redefine a hand-written P0 script.
    ms::MotionScriptDef low = good;
    low.id = 4u;   // respawn — survival machinery
    write_bin(p, low);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "id 4 (< 100) REFUSED — P0 scripts are not replaceable from disk");

    ms::MotionScriptDef zero_steps = good;
    zero_steps.id = 900u; zero_steps.n_steps = 0u;
    write_bin(p, zero_steps);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "n_steps == 0 REFUSED, catalog untouched");

    ms::MotionScriptDef too_many = good;
    too_many.id = 901u; too_many.n_steps = static_cast<std::uint8_t>(ms::kMaxScriptSteps + 1u);
    write_bin(p, too_many);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "n_steps > kMaxScriptSteps REFUSED, catalog untouched");

    ms::MotionScriptDef bad_guards = good;
    bad_guards.id = 902u; bad_guards.n_guards = static_cast<std::uint8_t>(ms::kMaxGuards + 1u);
    write_bin(p, bad_guards);
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "n_guards > kMaxGuards REFUSED, catalog untouched");

    // A truncated body: header says a full def, the file stops early.
    {
        std::FILE* f = std::fopen(p.string().c_str(), "wb");
        const ms::RoutineBinHeader h{ms::kRoutineBinMagic, ms::kRoutineBinVersion,
                                     static_cast<std::uint32_t>(sizeof(ms::MotionScriptDef)), 0u};
        std::fwrite(&h, 1u, sizeof h, f);
        std::fwrite(&good, 1u, 64u, f);   // 64 of 4464 bytes
        std::fclose(f);
    }
    check(!ms::load_routine_bin(p.string().c_str(), base) && unchanged(),
          "truncated body REFUSED, catalog untouched");

    check(!ms::load_routine_bin((dir / "does_not_exist.routine.bin").string().c_str(), base)
              && unchanged(),
          "missing file REFUSED, catalog untouched");
    check(!ms::load_routine_bin(nullptr, base) && unchanged(), "nullptr path REFUSED");
}

// ── (e) REPLACE vs APPEND — the hot-reload semantics ──────────────────────────────────────────
void test_replace_and_append(const fs::path& dir) {
    ms::MotionCatalog cat{};
    ms::build_p0_catalog(cat);
    ms::build_routine_catalog(cat);
    const std::uint8_t before = cat.n;
    const ms::MotionScriptDef* pre = cat.find(104u);
    check(pre != nullptr, "104 present before the reload");
    if (!pre) return;

    // Same id, a DIFFERENT definition: the entry must be replaced in place.
    ms::MotionScriptDef edited = *pre;
    edited.steps[0].max_ticks = 999u;
    const fs::path p = dir / "edited.routine.bin";
    write_bin(p, edited);
    check(ms::load_routine_bin(p.string().c_str(), cat), "reload of an existing id accepted");
    check(cat.n == before, "same id REPLACES: catalog size unchanged");
    check(cat.find(104u)->steps[0].max_ticks == 999u, "the replacement def is what the catalog now holds");

    // A brand-new id appends.
    ms::MotionScriptDef fresh_id = edited;
    fresh_id.id = 777u;
    write_bin(dir / "new_id.routine.bin", fresh_id);
    check(ms::load_routine_bin((dir / "new_id.routine.bin").string().c_str(), cat),
          "a new id is accepted");
    check(cat.n == before + 1u && cat.find(777u) != nullptr, "new id APPENDS");

    // Fill the table and prove the capacity guard refuses instead of overflowing.
    ms::MotionScriptDef filler = fresh_id;
    std::uint16_t next = 1000u;
    while (cat.n < ms::kMaxScripts) {
        filler.id = next++;
        write_bin(p, filler);
        if (!ms::load_routine_bin(p.string().c_str(), cat)) break;
    }
    check(cat.n == ms::kMaxScripts, "catalog filled to kMaxScripts");
    filler.id = next;
    write_bin(p, filler);
    check(!ms::load_routine_bin(p.string().c_str(), cat) && cat.n == ms::kMaxScripts,
          "a full catalog REFUSES the next append (no overflow)");
}

// ── (f) SCAN — the directory sweep the brain calls at startup and on cadence ───────────────────
void test_scan(const fs::path& dir) {
    const fs::path sdir = dir / "scan";
    std::error_code ec;
    fs::create_directories(sdir, ec);

    const ms::MotionCatalog src = full_catalog();
    write_bin(sdir / "craft_planks.routine.bin", *src.find(104u));
    write_bin(sdir / "chop_tree.routine.bin", *src.find(101u));
    // Decoys: neither is a .routine.bin, so neither may be opened.
    { std::FILE* f = std::fopen((sdir / "notes.txt").string().c_str(), "wb");
      std::fputs("not a routine", f); std::fclose(f); }
    { std::FILE* f = std::fopen((sdir / "craft_planks.routine.json").string().c_str(), "wb");
      std::fputs("{}", f); std::fclose(f); }

    ms::MotionCatalog cat{};
    ms::build_p0_catalog(cat);
    const std::uint8_t p0_n = cat.n;
    const int n = ms::scan_routine_bins(sdir.string().c_str(), cat);
    check(n == 2, "scan_routine_bins loaded exactly the 2 .routine.bin files");
    check(cat.n == p0_n + 2u, "scan appended both routines to the catalog");
    check(cat.find(101u) && cat.find(104u), "both ids are addressable after the scan");

    // A rescan of the same directory RELOADS the same ids: count 2 again, catalog size steady.
    const int again = ms::scan_routine_bins(sdir.string().c_str(), cat);
    check(again == 2 && cat.n == p0_n + 2u, "rescan replaces in place (idempotent, no growth)");

    check(ms::scan_routine_bins((dir / "nope_not_here").string().c_str(), cat) == 0,
          "a missing directory scans to 0, quietly");
    check(ms::scan_routine_bins(nullptr, cat) == 0, "nullptr dir scans to 0");
}

// --dump <dir>: emit the reference .bins the Python parity check measures itself against.
int dump_mode(const char* out_dir) {
    std::error_code ec;
    fs::create_directories(fs::path(out_dir), ec);
    const ms::MotionCatalog cat = full_catalog();
    int wrote = 0;
    for (const auto& [id, name] : std::initializer_list<std::pair<std::uint16_t, const char*>>{
             {101u, "chop_tree"}, {102u, "chest_deposit"}, {103u, "chest_withdraw"},
             {104u, "craft_planks"}, {105u, "inspect_panorama"}, {100u, "respawn"},
             // PF1 v2: the two solver routines carry the new MotionStep::solver byte — without them
             // in the reference dump, NOTHING would byte-compare the Python packer against the C++
             // codegen for that field, and a wrong solver id would ship silently.
             {113u, "escape_to_surface"}, {114u, "dig_to"}}) {
        const ms::MotionScriptDef* d = cat.find(id);
        if (!d) { std::fprintf(stderr, "dump: id %u not in the catalog\n", (unsigned)id); continue; }
        const fs::path out = fs::path(out_dir) / (std::string(name) + ".routine.bin");
        if (write_bin(out, *d)) { ++wrote; std::printf("dumped %s\n", out.string().c_str()); }
        else                    { std::fprintf(stderr, "dump: could not write %s\n", out.string().c_str()); }
    }
    std::printf("dump: %d reference .bin file(s), def_size %zu\n", wrote, sizeof(ms::MotionScriptDef));
    return wrote > 0 ? 0 : 1;
}

// --load <dir>: scan a directory of .routine.bin through the REAL loader and report what landed.
// This is how a PYTHON-emitted routine gets verified end-to-end without starting the brain:
//   python tools/routine_compile.py --out-dir <dir>
//   voyager_routinebin_test --load <dir>
// It is also the operator's answer to "will the brain actually accept what I just installed?" —
// same code path, same refusals, no Minecraft and no SHM required.
int load_mode(const char* in_dir) {
    ms::MotionCatalog cat{};
    ms::build_p0_catalog(cat);
    const std::uint8_t p0_n = cat.n;
    const int n = ms::scan_routine_bins(in_dir, cat);
    std::printf("scanned %s: %d .routine.bin loaded (catalog %u -> %u)\n",
                in_dir, n, static_cast<unsigned>(p0_n), static_cast<unsigned>(cat.n));
    for (std::uint8_t i = p0_n; i < cat.n; ++i)
        std::printf("  id %-5u %-20s %u step(s), %u guard(s), %u milestone(s), p=[%g %g %g]\n",
                    static_cast<unsigned>(cat.defs[i].id), cat.defs[i].name,
                    static_cast<unsigned>(cat.defs[i].n_steps),
                    static_cast<unsigned>(cat.defs[i].n_guards),
                    static_cast<unsigned>(cat.defs[i].n_milestones),
                    static_cast<double>(cat.defs[i].p0), static_cast<double>(cat.defs[i].p1),
                    static_cast<double>(cat.defs[i].p2));
    return n > 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--dump") == 0) return dump_mode(argv[2]);
    if (argc >= 3 && std::strcmp(argv[1], "--load") == 0) return load_mode(argv[2]);

    const fs::path dir = scratch_dir();
    std::printf("scratch: %s\n", dir.string().c_str());

    test_padding_and_defaults();
    test_roundtrip(dir);
    test_behaviour(dir);
    test_refusals(dir);
    test_replace_and_append(dir);
    test_scan(dir);

    if (failures == 0) std::fprintf(stdout, "\nALL ROUTINEBIN TESTS PASSED\n");
    else               std::fprintf(stderr, "\n%d ROUTINEBIN TEST(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
