// brain/tests/voyager_composite_test.cpp
// ROUTINE_LIBRARY_MASTER_PLAN §4.5 — THE COMPOSITE AUTOMATON's test bench.
//
// The composite is the operator's coursework DFA one level up: routines are states, the R2 typed
// completion records are the alphabet, behaviour is triples [from],[on],[to] with budgets on the
// arcs that can close a cycle. Because composite_start / composite_on_completion are PURE (no SHM,
// no perception, no brain), the automaton's behaviour is provable right here — this file drives the
// real codegen'd wood_bootstrap through a whole retry cycle and off the end of its budget.
//
//   ALPHABET    (a) gate_kind_from_name resolves BOTH spellings of the alphabet's gate half — the
//                   record's "InvHas" (motionscript::gate_name) and the JSON's "inv_has" — to the
//                   same byte, and refuses a non-gate.
//   PADDING     (b) the codegen'd CompositeDef's alignment holes read ZERO. Precondition for byte
//                   parity, and a property of HOW the def was built (catalog value-init), not of
//                   the type — the lesson voyager_routinebin_test measured the hard way.
//   RUNNER      (c) the wood_bootstrap walk: start posts chop_tree(4); success posts
//                   craft_planks(8,9,8); fail:inv_has routes BACK to chop_tree and SPENDS that
//                   arc's budget; exhausting it Aborts why="budget"; success from make_planks is
//                   Done. Plus specificity (fail:<gate> beats fail) and the honest "no-arm" refusal.
//   PARITY      (d) the codegen'd def written as header+POD, read back through load_composite_bin,
//                   is memcmp-identical — and --dump emits the reference the Python compiler is
//                   measured against.
//   REFUSE LOUD (e) bad magic / wrong version / def_size mismatch / id below 200 / n_states 0 or
//                   over cap / n_transitions over cap / initial out of range are each REFUSED and
//                   leave the catalog BYTE-UNCHANGED.
//   REPLACE     (f) same id REPLACES in place (the hot-reload); a new id APPENDS; a full catalog
//                   refuses instead of overflowing.
//   SCAN        (g) scan_composite_bins counts what it loaded, ignores non-.composite.bin files
//                   (including .routine.bin decoys), and returns 0 for a missing directory.
//
// --dump <dir> mode: writes wood_bootstrap.composite.bin from the codegen'd catalog into <dir>:
//   voyager_composite_test --dump <dir>
//   python tools/routine_compile.py --parity wood_bootstrap --ref-dir <dir>
// The C++ side is the reference; when they disagree, routine_compile.py is what gets fixed.
#include "voyager/CompositeRunner.hpp"
#include "voyager/MotionScript.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

namespace cp = phyriad::voyager::composite;
namespace ms = phyriad::voyager::motionscript;
namespace fs = std::filesystem;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// The .bin writer (the reference emitter). Hand-rolled here rather than shared with the loader:
// the parity gate must not be able to pass because both sides call the same buggy helper.
bool write_bin(const fs::path& out, const cp::CompositeDef& d,
               std::uint32_t magic = cp::kCompositeBinMagic,
               std::uint32_t version = cp::kCompositeBinVersion,
               std::uint32_t def_size = static_cast<std::uint32_t>(sizeof(cp::CompositeDef))) {
    std::FILE* f = std::fopen(out.string().c_str(), "wb");
    if (!f) return false;
    const cp::CompositeBinHeader h{magic, version, def_size, 0u};
    const bool ok = std::fwrite(&h, 1u, sizeof h, f) == sizeof h
                 && std::fwrite(&d, 1u, sizeof d, f) == sizeof d;
    std::fclose(f);
    return ok;
}

fs::path scratch_dir() {
    std::error_code ec;
    const fs::path p = fs::temp_directory_path(ec) / "phyriager_composite_test";
    fs::remove_all(p, ec);
    fs::create_directories(p, ec);
    return p;
}

cp::CompositeCatalog full_catalog() {
    cp::CompositeCatalog cat{};
    cp::build_composite_catalog(cat);
    return cat;
}

constexpr std::uint16_t kWoodBootstrap = 200u;
constexpr std::uint16_t kChopTree = 101u;
constexpr std::uint16_t kCraftPlanks = 104u;
const std::uint8_t kInvHas = static_cast<std::uint8_t>(ms::GateKind::InvHas);
const std::uint8_t kHealthBelow = static_cast<std::uint8_t>(ms::GateKind::HealthBelow);
const std::uint8_t kNoGate = static_cast<std::uint8_t>(ms::GateKind::None);

// ── (a) ALPHABET — the gate name -> byte bridge ───────────────────────────────────────────────
// The R2 completion record spells the gate the way motionscript::gate_name does ("InvHas"); the
// routine.json / validator vocabulary spells it "inv_has". A composite's fail:<gate> arm stores one
// byte, so BOTH must land on it or the arm silently never matches — a routing bug that looks like
// "the automaton just took the generic fail path", which is exactly the class this checks against.
void test_gate_name_bridge() {
    std::uint8_t b = 0xEEu;
    check(cp::gate_kind_from_name("InvHas", b) && b == kInvHas,
          "gate_kind_from_name resolves the RECORD spelling 'InvHas'");
    b = 0xEEu;
    check(cp::gate_kind_from_name("inv_has", b) && b == kInvHas,
          "gate_kind_from_name resolves the JSON spelling 'inv_has' to the SAME byte");
    b = 0xEEu;
    check(cp::gate_kind_from_name("ArrivedWithin", b)
              && b == static_cast<std::uint8_t>(ms::GateKind::ArrivedWithin),
          "gate_kind_from_name resolves 'ArrivedWithin'");
    b = 0xEEu;
    check(cp::gate_kind_from_name("arrived_within", b)
              && b == static_cast<std::uint8_t>(ms::GateKind::ArrivedWithin),
          "gate_kind_from_name resolves 'arrived_within'");
    // The ONE spelling gap between the enum name and the JSON token, handled by an explicit alias.
    b = 0xEEu;
    check(cp::gate_kind_from_name("on_ground", b)
              && b == static_cast<std::uint8_t>(ms::GateKind::OnGroundInferred),
          "gate_kind_from_name resolves the aliased 'on_ground' -> OnGroundInferred");
    b = 0xEEu;
    check(cp::gate_kind_from_name("OnGroundInferred", b)
              && b == static_cast<std::uint8_t>(ms::GateKind::OnGroundInferred),
          "gate_kind_from_name resolves 'OnGroundInferred'");
    // Near-misses must NOT resolve: loose matching ignores case and '_', nothing more.
    b = 0xEEu;
    check(!cp::gate_kind_from_name("in_water_maybe", b) && b == 0xEEu,
          "a non-gate name is REFUSED and leaves the out-param untouched");
    check(!cp::gate_kind_from_name("", b), "an empty name is REFUSED");
    check(!cp::gate_kind_from_name(nullptr, b), "a nullptr name is REFUSED");
    // "in_water" and "not_in_water" are distinct kinds; loose matching must not conflate them.
    std::uint8_t w = 0, nw = 0;
    check(cp::gate_kind_from_name("in_water", w) && cp::gate_kind_from_name("not_in_water", nw)
              && w != nw,
          "in_water and not_in_water resolve to DIFFERENT bytes (no prefix conflation)");
}

// ── (b) PADDING — the byte-parity precondition ────────────────────────────────────────────────
// CompositeDef is not densely packed: 1 byte after `initial` (before the u16 tick_bound) and 1 in
// every CompState (after n_params, before the float params). Python writes fields at offsets into a
// ZEROED buffer, so it emits 0 there; parity therefore requires the C++ side's holes to read zero
// too. That is a property of HOW the def was built, not of the type — so this measures the def the
// CODEGEN produced, which is the def that gets dumped and shipped. The catalog path zeroes it
// (CompositeCatalog's value-init memsets the whole table before build_composite_catalog fills it);
// a bare stack-local would NOT, which is the finding voyager_routinebin_test recorded for the
// routine POD and which applies here unchanged: a .composite.bin must be written from a def that
// LIVES IN A CATALOG.
void test_padding() {
    const cp::CompositeCatalog cat = full_catalog();
    const cp::CompositeDef* d = cat.find(kWoodBootstrap);
    check(d != nullptr, "padding check has the codegen'd wood_bootstrap def to measure");
    if (!d) return;

    // Enumerate the holes from the layout itself (offsetof arithmetic, not literals), so this keeps
    // telling the truth if CompositeRunner.hpp is reshaped.
    std::vector<std::size_t> pad;
    for (std::size_t i = offsetof(cp::CompositeDef, initial) + 1;
         i < offsetof(cp::CompositeDef, tick_bound); ++i)
        pad.push_back(i);
    for (std::size_t s = 0; s < cp::kMaxCompStates; ++s) {
        const std::size_t b = offsetof(cp::CompositeDef, states) + s * sizeof(cp::CompState);
        for (std::size_t i = offsetof(cp::CompState, n_params) + 1;
             i < offsetof(cp::CompState, params); ++i)
            pad.push_back(b + i);
    }
    // Any tail slack after the transitions array (none at this layout, but derived, not assumed).
    for (std::size_t i = offsetof(cp::CompositeDef, transitions)
                         + cp::kMaxCompTransitions * sizeof(cp::CompTransition);
         i < sizeof(cp::CompositeDef); ++i)
        pad.push_back(i);

    const auto* raw = reinterpret_cast<const unsigned char*>(d);
    std::size_t bad = 0, first = 0;
    for (std::size_t off : pad)
        if (raw[off] != 0u) { if (!bad) first = off; ++bad; }
    if (bad) std::fprintf(stderr, "  %zu non-zero padding byte(s); first at %zu = 0x%02X\n",
                          bad, first, raw[first]);
    check(bad == 0, "every alignment-padding byte of the codegen'd composite reads ZERO (parity precondition)");
    std::printf("  [layout] sizeof(def)=%zu state=%zu transition=%zu; %zu padding bytes, all zero\n",
                sizeof(cp::CompositeDef), sizeof(cp::CompState), sizeof(cp::CompTransition),
                pad.size());
}

// ── (c) THE RUNNER — the wood_bootstrap walk, driven pure ─────────────────────────────────────
void test_wood_bootstrap_shape() {
    const cp::CompositeCatalog cat = full_catalog();
    const cp::CompositeDef* d = cat.find(kWoodBootstrap);
    check(d != nullptr, "the codegen'd catalog carries wood_bootstrap (200)");
    if (!d) return;

    check(std::strcmp(d->name, "wood_bootstrap") == 0, "composite name = wood_bootstrap");
    check(d->n_states == 2u && d->n_transitions == 4u, "2 states, 4 transitions");
    check(d->initial == 0u, "initial = state 0 (find_wood)");
    check(d->tick_bound == 13008u,
          "tick_bound 13008 = find_wood 6 activations x 2100 + make_planks 4 x 102");
    check(std::strcmp(d->states[0].name, "find_wood") == 0
              && d->states[0].routine_id == kChopTree
              && d->states[0].n_params == 1u && d->states[0].params[0] == 4.0f,
          "state 0 = find_wood -> chop_tree(101) with params[4]");
    check(std::strcmp(d->states[1].name, "make_planks") == 0
              && d->states[1].routine_id == kCraftPlanks
              && d->states[1].n_params == 3u && d->states[1].params[0] == 8.0f
              && d->states[1].params[1] == 9.0f && d->states[1].params[2] == 8.0f,
          "state 1 = make_planks -> craft_planks(104) with params[8,9,8]");
    check(d->transitions[2].on_kind == cp::kOnFailGate && d->transitions[2].gate == kInvHas
              && d->transitions[2].to == 0u && d->transitions[2].budget == 2u,
          "the fail:inv_has arc: make_planks --InvHas--> find_wood, budget 2");
    check(d->transitions[3].to == cp::kToDone, "make_planks --success--> the built-in final `done`");
    check(cat.find_by_name("wood_bootstrap") == d, "find_by_name agrees with find");
    check(cat.find(9999u) == nullptr && cat.find_by_name("nope") == nullptr,
          "an unknown id / name finds nothing");
}

void test_runner_walk() {
    const cp::CompositeCatalog cat = full_catalog();
    if (!cat.find(kWoodBootstrap)) { check(false, "runner walk needs wood_bootstrap"); return; }
    cp::CompositeState st{};

    // START — the initial state is posted with its bound params.
    cp::CompStep s = cp::composite_start(cat, kWoodBootstrap, st);
    check(s.action == cp::CompAction::PostSub && s.next.routine_id == kChopTree
              && s.next.p0 == 4.0f && s.state == 0u && std::strcmp(s.why, "start") == 0,
          "start posts chop_tree(101) with p0 = 4");
    check(st.active_id == kWoodBootstrap && st.state_idx == 0u && st.awaiting,
          "start leaves the automaton awaiting state 0");
    check(st.budget_left[0] == 3u && st.budget_left[1] == 3u && st.budget_left[2] == 2u
              && st.budget_left[3] == 0u,
          "start fills the per-arc budgets from the def (3, 3, 2, 0)");

    // SUCCESS from find_wood -> make_planks, with ALL THREE params bound.
    s = cp::composite_on_completion(cat, st, /*ok*/true, kNoGate);
    check(s.action == cp::CompAction::PostSub && s.next.routine_id == kCraftPlanks
              && s.next.p0 == 8.0f && s.next.p1 == 9.0f && s.next.p2 == 8.0f
              && std::strcmp(s.why, "success") == 0,
          "success from find_wood posts craft_planks(104) with params 8/9/8");
    check(st.state_idx == 1u && st.budget_left[0] == 2u,
          "the success arc advanced to state 1 and SPENT its budget (3 -> 2)");

    // fail:inv_has from make_planks -> back to find_wood, spending THAT arc's budget.
    s = cp::composite_on_completion(cat, st, /*ok*/false, kInvHas);
    check(s.action == cp::CompAction::PostSub && s.next.routine_id == kChopTree
              && s.next.p0 == 4.0f && s.state == 0u,
          "fail:inv_has from make_planks posts chop_tree(101) again — 'ran out of logs'");
    check(std::strcmp(s.why, "InvHas") == 0,
          "the step reports the SYMBOL that matched (the gate's own name)");
    check(st.budget_left[2] == 1u, "the fail:inv_has arc CONSUMED its budget (2 -> 1)");
}

void test_budget_exhaustion_on_gate_arc() {
    const cp::CompositeCatalog cat = full_catalog();
    if (!cat.find(kWoodBootstrap)) { check(false, "budget test needs wood_bootstrap"); return; }
    cp::CompositeState st{};
    (void)cp::composite_start(cat, kWoodBootstrap, st);

    // Ride the retry cycle until the fail:inv_has arc (budget 2) is spent, then once more.
    for (int i = 0; i < 2; ++i) {
        cp::CompStep up = cp::composite_on_completion(cat, st, true, kNoGate);      // -> make_planks
        cp::CompStep back = cp::composite_on_completion(cat, st, false, kInvHas);   // -> find_wood
        check(up.action == cp::CompAction::PostSub && back.action == cp::CompAction::PostSub,
              "the retry cycle keeps posting while budget remains");
    }
    check(st.budget_left[2] == 0u, "the fail:inv_has arc's budget is now spent");

    (void)cp::composite_on_completion(cat, st, true, kNoGate);   // -> make_planks one last time
    const cp::CompStep s = cp::composite_on_completion(cat, st, false, kInvHas);
    check(s.action == cp::CompAction::Abort && std::strcmp(s.why, "budget") == 0,
          "a matched arm with an exhausted budget ABORTS why=\"budget\" (the deadlock-abort, lifted)");
    check(st.active_id == 0u, "an aborted automaton is left idle");
}

void test_budget_exhaustion_on_self_loop() {
    const cp::CompositeCatalog cat = full_catalog();
    if (!cat.find(kWoodBootstrap)) { check(false, "self-loop test needs wood_bootstrap"); return; }
    cp::CompositeState st{};
    (void)cp::composite_start(cat, kWoodBootstrap, st);

    // find_wood --fail--> find_wood carries budget 3: three retries, then the automaton ends.
    for (int i = 0; i < 3; ++i) {
        const cp::CompStep s = cp::composite_on_completion(cat, st, false, kNoGate);
        check(s.action == cp::CompAction::PostSub && s.next.routine_id == kChopTree
                  && std::strcmp(s.why, "fail") == 0,
              "a generic fail re-posts chop_tree (the self-loop retry)");
    }
    const cp::CompStep s = cp::composite_on_completion(cat, st, false, kNoGate);
    check(s.action == cp::CompAction::Abort && std::strcmp(s.why, "budget") == 0,
          "the 4th failure exhausts the self-loop's budget 3 -> Abort why=\"budget\"");
}

void test_done() {
    const cp::CompositeCatalog cat = full_catalog();
    if (!cat.find(kWoodBootstrap)) { check(false, "done test needs wood_bootstrap"); return; }
    cp::CompositeState st{};
    (void)cp::composite_start(cat, kWoodBootstrap, st);
    (void)cp::composite_on_completion(cat, st, true, kNoGate);        // find_wood -> make_planks
    const cp::CompStep s = cp::composite_on_completion(cat, st, true, kNoGate);
    check(s.action == cp::CompAction::Done && std::strcmp(s.why, "done") == 0 && s.state == 1u,
          "success from make_planks reaches the built-in final `done`");
    check(st.active_id == 0u, "a finished automaton is left idle");
}

// A generic fail must NOT steal a completion the fail:<gate> arm claims, and a gate with no
// specific arm must fall through to the generic one. The order is a property of the AUTOMATON, not
// of how the author happened to sort the transitions array — so it is tested from both sides.
void test_specificity_order() {
    const cp::CompositeCatalog cat = full_catalog();
    if (!cat.find(kWoodBootstrap)) { check(false, "specificity test needs wood_bootstrap"); return; }

    // make_planks (state 1) has only a fail:inv_has arm — a DIFFERENT gate finds no arm at all.
    cp::CompositeState st{};
    (void)cp::composite_start(cat, kWoodBootstrap, st);
    (void)cp::composite_on_completion(cat, st, true, kNoGate);   // -> make_planks
    const cp::CompStep s = cp::composite_on_completion(cat, st, false, kHealthBelow);
    check(s.action == cp::CompAction::Abort && std::strcmp(s.why, "no-arm") == 0,
          "a failure gate with no matching arm and no generic fail arm ABORTS why=\"no-arm\"");

    // find_wood (state 0) has a generic fail arm and NO fail:<gate> arm: any gate takes it.
    cp::CompositeState st2{};
    (void)cp::composite_start(cat, kWoodBootstrap, st2);
    const cp::CompStep g = cp::composite_on_completion(cat, st2, false, kInvHas);
    check(g.action == cp::CompAction::PostSub && std::strcmp(g.why, "fail") == 0,
          "a gated failure falls through to the generic fail arm when no fail:<gate> arm matches");
}

// A HAND-BUILT def the validator would REFUSE (state 0 answers success but is silent on failure).
// The runner must still refuse honestly rather than invent a fallback arm — "no-arm" is the
// contract for a definition bug that reached the runtime anyway.
void test_no_arm_refusal() {
    cp::CompositeCatalog cat{};
    cp::CompositeDef& d = cat.defs[0];
    d = cp::CompositeDef{};
    d.id = 250u;
    std::snprintf(d.name, sizeof(d.name), "%s", "silent_on_failure");
    d.n_states = 1u; d.n_transitions = 1u; d.initial = 0u; d.tick_bound = 100u;
    std::snprintf(d.states[0].name, sizeof(d.states[0].name), "%s", "only_state");
    d.states[0].routine_id = kChopTree; d.states[0].n_params = 0u;
    d.transitions[0] = { 0u, cp::kOnSuccess, 0u, cp::kToDone, 0u };
    cat.n = 1u;

    cp::CompositeState st{};
    const cp::CompStep s0 = cp::composite_start(cat, 250u, st);
    check(s0.action == cp::CompAction::PostSub && s0.next.routine_id == kChopTree,
          "the hand-built def starts normally");
    const cp::CompStep s = cp::composite_on_completion(cat, st, /*ok*/false, kNoGate);
    check(s.action == cp::CompAction::Abort && std::strcmp(s.why, "no-arm") == 0,
          "a completion no arm matches ABORTS why=\"no-arm\" (never a guessed fallback)");
    check(st.active_id == 0u, "the no-arm abort leaves the automaton idle");
}

// The built-in final `abort`, and the runner's refusals around a malformed / absent def.
void test_declared_abort_and_guards() {
    cp::CompositeCatalog cat{};
    cp::CompositeDef& d = cat.defs[0];
    d = cp::CompositeDef{};
    d.id = 251u;
    std::snprintf(d.name, sizeof(d.name), "%s", "gives_up");
    d.n_states = 1u; d.n_transitions = 2u; d.initial = 0u; d.tick_bound = 100u;
    std::snprintf(d.states[0].name, sizeof(d.states[0].name), "%s", "only_state");
    d.states[0].routine_id = kChopTree;
    d.transitions[0] = { 0u, cp::kOnSuccess, 0u, cp::kToDone, 0u };
    d.transitions[1] = { 0u, cp::kOnFailAny, 0u, cp::kToAbort, 0u };
    cat.n = 1u;

    cp::CompositeState st{};
    (void)cp::composite_start(cat, 251u, st);
    const cp::CompStep s = cp::composite_on_completion(cat, st, false, kNoGate);
    check(s.action == cp::CompAction::Abort && std::strcmp(s.why, "declared-abort") == 0,
          "an arm targeting the built-in final `abort` ends why=\"declared-abort\"");

    cp::CompositeState fresh{};
    const cp::CompStep u = cp::composite_start(cat, 9999u, fresh);
    check(u.action == cp::CompAction::Abort && std::strcmp(u.why, "unknown-id") == 0
              && fresh.active_id == 0u,
          "starting an unknown id ABORTS why=\"unknown-id\" and leaves the state idle");

    cp::CompositeState idle{};
    const cp::CompStep n = cp::composite_on_completion(cat, idle, true, kNoGate);
    check(n.action == cp::CompAction::Abort && std::strcmp(n.why, "not-active") == 0,
          "a completion arriving with nothing running ABORTS why=\"not-active\"");

    // A def whose header contradicts its caps must be refused at START, before anything is posted.
    cp::CompositeCatalog bad{};
    bad.defs[0] = d;
    bad.defs[0].id = 252u;
    bad.defs[0].initial = 7u;      // not a state (n_states == 1)
    bad.n = 1u;
    cp::CompositeState bst{};
    const cp::CompStep b = cp::composite_start(bad, 252u, bst);
    check(b.action == cp::CompAction::Abort && std::strcmp(b.why, "malformed") == 0
              && bst.active_id == 0u,
          "a def whose `initial` is not a state is REFUSED at start why=\"malformed\"");
}

// ── (d) PARITY / ROUND-TRIP ───────────────────────────────────────────────────────────────────
void test_roundtrip(const fs::path& dir) {
    const cp::CompositeCatalog src = full_catalog();
    const cp::CompositeDef* c = src.find(kWoodBootstrap);
    if (!c) { check(false, "round-trip needs wood_bootstrap"); return; }
    const cp::CompositeDef orig = *c;

    check(write_bin(dir / "wood_bootstrap.composite.bin", orig), "wrote wood_bootstrap.composite.bin");

    cp::CompositeCatalog fresh{};
    check(cp::load_composite_bin((dir / "wood_bootstrap.composite.bin").string().c_str(), fresh),
          "load_composite_bin accepts the wood_bootstrap .bin");
    check(fresh.n == 1u, "the composite APPENDED to the fresh catalog");
    const cp::CompositeDef* l = fresh.find(kWoodBootstrap);
    check(l && std::memcmp(l, &orig, sizeof orig) == 0,
          "wood_bootstrap: reloaded def is BYTE-IDENTICAL to the codegen'd def");

    // The reloaded def is a WORKING automaton, not merely equal bytes.
    cp::CompositeState st{};
    const cp::CompStep s = cp::composite_start(fresh, kWoodBootstrap, st);
    check(s.action == cp::CompAction::PostSub && s.next.routine_id == kChopTree && s.next.p0 == 4.0f,
          "the RELOADED composite starts and posts chop_tree(4)");

    const auto sz = fs::file_size(dir / "wood_bootstrap.composite.bin");
    check(sz == sizeof(cp::CompositeBinHeader) + sizeof(cp::CompositeDef),
          "the .bin is exactly header + one POD, no slack");
    std::printf("  [bin] %zu B = %zu header + %zu def\n", static_cast<std::size_t>(sz),
                sizeof(cp::CompositeBinHeader), sizeof(cp::CompositeDef));
}

// ── (e) REFUSE LOUD — every rejection leaves the catalog byte-unchanged ────────────────────────
void test_refusals(const fs::path& dir) {
    const cp::CompositeCatalog src = full_catalog();
    const cp::CompositeDef* g = src.find(kWoodBootstrap);
    if (!g) { check(false, "refusal tests need wood_bootstrap"); return; }
    const cp::CompositeDef good = *g;

    cp::CompositeCatalog base = full_catalog();
    const cp::CompositeCatalog snapshot = base;

    auto unchanged = [&]() {
        return base.n == snapshot.n
            && std::memcmp(base.defs.data(), snapshot.defs.data(),
                           sizeof(cp::CompositeDef) * cp::kMaxComposites) == 0;
    };

    std::fputs("  (the REFUSED lines below are the point of this section)\n", stdout);
    const fs::path p = dir / "bad.composite.bin";

    write_bin(p, good, /*magic*/0xDEADBEEFu);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "bad magic REFUSED, catalog untouched");

    write_bin(p, good, cp::kCompositeBinMagic, /*version*/99u);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "wrong version REFUSED, catalog untouched");

    write_bin(p, good, cp::kCompositeBinMagic, cp::kCompositeBinVersion, /*def_size*/999u);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "def_size mismatch REFUSED (layout drift), catalog untouched");

    // A composite may not squat in the leaf-routine id space.
    cp::CompositeDef low = good; low.id = 104u;
    write_bin(p, low);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "id 104 (< 200) REFUSED — that is the leaf-routine id space");

    cp::CompositeDef zero = good; zero.id = 900u; zero.n_states = 0u;
    write_bin(p, zero);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "n_states == 0 REFUSED, catalog untouched");

    cp::CompositeDef many = good; many.id = 901u;
    many.n_states = static_cast<std::uint8_t>(cp::kMaxCompStates + 1u);
    write_bin(p, many);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "n_states > kMaxCompStates REFUSED, catalog untouched");

    cp::CompositeDef manyt = good; manyt.id = 902u;
    manyt.n_transitions = static_cast<std::uint8_t>(cp::kMaxCompTransitions + 1u);
    write_bin(p, manyt);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "n_transitions > kMaxCompTransitions REFUSED, catalog untouched");

    cp::CompositeDef badinit = good; badinit.id = 903u; badinit.initial = 5u;   // n_states == 2
    write_bin(p, badinit);
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "initial >= n_states REFUSED, catalog untouched");

    // A truncated body: the header promises a full def, the file stops early.
    {
        std::FILE* f = std::fopen(p.string().c_str(), "wb");
        const cp::CompositeBinHeader h{cp::kCompositeBinMagic, cp::kCompositeBinVersion,
                                       static_cast<std::uint32_t>(sizeof(cp::CompositeDef)), 0u};
        std::fwrite(&h, 1u, sizeof h, f);
        std::fwrite(&good, 1u, 32u, f);   // 32 of 432 bytes
        std::fclose(f);
    }
    check(!cp::load_composite_bin(p.string().c_str(), base) && unchanged(),
          "truncated body REFUSED, catalog untouched");

    check(!cp::load_composite_bin((dir / "nope.composite.bin").string().c_str(), base) && unchanged(),
          "missing file REFUSED, catalog untouched");
    check(!cp::load_composite_bin(nullptr, base) && unchanged(), "nullptr path REFUSED");
}

// ── (f) REPLACE vs APPEND ─────────────────────────────────────────────────────────────────────
void test_replace_and_append(const fs::path& dir) {
    cp::CompositeCatalog cat = full_catalog();
    const std::uint8_t before = cat.n;
    const cp::CompositeDef* pre = cat.find(kWoodBootstrap);
    check(pre != nullptr, "200 present before the reload");
    if (!pre) return;

    cp::CompositeDef edited = *pre;
    edited.tick_bound = 4321u;
    const fs::path p = dir / "edited.composite.bin";
    write_bin(p, edited);
    check(cp::load_composite_bin(p.string().c_str(), cat), "reload of an existing id accepted");
    check(cat.n == before, "same id REPLACES: catalog size unchanged");
    check(cat.find(kWoodBootstrap)->tick_bound == 4321u,
          "the replacement def is what the catalog now holds");

    cp::CompositeDef fresh_id = edited; fresh_id.id = 777u;
    write_bin(dir / "new_id.composite.bin", fresh_id);
    check(cp::load_composite_bin((dir / "new_id.composite.bin").string().c_str(), cat),
          "a new id is accepted");
    check(cat.n == before + 1u && cat.find(777u) != nullptr, "new id APPENDS");

    cp::CompositeDef filler = fresh_id;
    std::uint16_t next = 1000u;
    while (cat.n < cp::kMaxComposites) {
        filler.id = next++;
        write_bin(p, filler);
        if (!cp::load_composite_bin(p.string().c_str(), cat)) break;
    }
    check(cat.n == cp::kMaxComposites, "catalog filled to kMaxComposites");
    filler.id = next;
    write_bin(p, filler);
    check(!cp::load_composite_bin(p.string().c_str(), cat) && cat.n == cp::kMaxComposites,
          "a full catalog REFUSES the next append (no overflow)");
}

// ── (g) SCAN ──────────────────────────────────────────────────────────────────────────────────
void test_scan(const fs::path& dir) {
    const fs::path sdir = dir / "scan";
    std::error_code ec;
    fs::create_directories(sdir, ec);

    const cp::CompositeCatalog src = full_catalog();
    const cp::CompositeDef* w = src.find(kWoodBootstrap);
    if (!w) { check(false, "scan test needs wood_bootstrap"); return; }
    write_bin(sdir / "wood_bootstrap.composite.bin", *w);
    cp::CompositeDef second = *w; second.id = 201u;
    write_bin(sdir / "second.composite.bin", second);
    // Decoys: a .routine.bin is the OTHER format and must not be opened by this scan.
    { std::FILE* f = std::fopen((sdir / "chop_tree.routine.bin").string().c_str(), "wb");
      std::fputs("not a composite", f); std::fclose(f); }
    { std::FILE* f = std::fopen((sdir / "notes.txt").string().c_str(), "wb");
      std::fputs("not a composite", f); std::fclose(f); }

    cp::CompositeCatalog cat{};
    const int n = cp::scan_composite_bins(sdir.string().c_str(), cat);
    check(n == 2, "scan_composite_bins loaded exactly the 2 .composite.bin files");
    check(cat.n == 2u && cat.find(200u) && cat.find(201u),
          "both composites are addressable after the scan");

    const int again = cp::scan_composite_bins(sdir.string().c_str(), cat);
    check(again == 2 && cat.n == 2u, "rescan replaces in place (idempotent, no growth)");

    check(cp::scan_composite_bins((dir / "nope_not_here").string().c_str(), cat) == 0,
          "a missing directory scans to 0, quietly");
    check(cp::scan_composite_bins(nullptr, cat) == 0, "nullptr dir scans to 0");
}

// --dump <dir>: emit the reference .bin the Python parity check measures itself against.
int dump_mode(const char* out_dir) {
    std::error_code ec;
    fs::create_directories(fs::path(out_dir), ec);
    const cp::CompositeCatalog cat = full_catalog();
    int wrote = 0;
    for (std::uint8_t i = 0; i < cat.n; ++i) {
        const cp::CompositeDef& d = cat.defs[i];
        const fs::path out = fs::path(out_dir) / (std::string(d.name) + ".composite.bin");
        if (write_bin(out, d)) { ++wrote; std::printf("dumped %s\n", out.string().c_str()); }
        else                   { std::fprintf(stderr, "dump: could not write %s\n", out.string().c_str()); }
    }
    std::printf("dump: %d reference .composite.bin file(s), def_size %zu\n",
                wrote, sizeof(cp::CompositeDef));
    return wrote > 0 ? 0 : 1;
}

// --load <dir>: scan a directory of .composite.bin through the REAL loader and report what landed.
// How a PYTHON-emitted composite gets verified end-to-end without starting the brain.
int load_mode(const char* in_dir) {
    cp::CompositeCatalog cat{};
    const int n = cp::scan_composite_bins(in_dir, cat);
    std::printf("scanned %s: %d .composite.bin loaded (catalog %u)\n",
                in_dir, n, static_cast<unsigned>(cat.n));
    for (std::uint8_t i = 0; i < cat.n; ++i)
        std::printf("  id %-5u %-20s %u state(s), %u transition(s), initial %u, tick_bound %u\n",
                    static_cast<unsigned>(cat.defs[i].id), cat.defs[i].name,
                    static_cast<unsigned>(cat.defs[i].n_states),
                    static_cast<unsigned>(cat.defs[i].n_transitions),
                    static_cast<unsigned>(cat.defs[i].initial),
                    static_cast<unsigned>(cat.defs[i].tick_bound));
    return n > 0 ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) {
    if (argc >= 3 && std::strcmp(argv[1], "--dump") == 0) return dump_mode(argv[2]);
    if (argc >= 3 && std::strcmp(argv[1], "--load") == 0) return load_mode(argv[2]);

    const fs::path dir = scratch_dir();
    std::printf("scratch: %s\n", dir.string().c_str());

    test_gate_name_bridge();
    test_padding();
    test_wood_bootstrap_shape();
    test_runner_walk();
    test_budget_exhaustion_on_gate_arc();
    test_budget_exhaustion_on_self_loop();
    test_done();
    test_specificity_order();
    test_no_arm_refusal();
    test_declared_abort_and_guards();
    test_roundtrip(dir);
    test_refusals(dir);
    test_replace_and_append(dir);
    test_scan(dir);

    if (failures == 0) std::fprintf(stdout, "\nALL COMPOSITE TESTS PASSED\n");
    else               std::fprintf(stderr, "\n%d COMPOSITE TEST(S) FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
// Made with my soul - Swately <3
