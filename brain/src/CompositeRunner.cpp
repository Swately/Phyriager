// brain/src/CompositeRunner.cpp
// CompositeRunner — see CompositeRunner.hpp for the contract (ROUTINE_LIBRARY_MASTER_PLAN §4.5).
//
// The whole automaton is four small pure functions plus a loader. There is deliberately no
// executor here: composite_start / composite_on_completion are total state transitions over PODs,
// so the automaton's behaviour is provable at a test bench with no SHM, no Minecraft, no brain.
// Zero-alloc (D-2), noexcept (D-7), POD state (D-8). The loader is COLD path only and is the one
// place std::filesystem/stdio appear — mirroring motionscript::load_routine_bin line for line,
// because a second loader that "mostly" agrees with the first is exactly the drift this format
// exists to make impossible.
#include "voyager/CompositeRunner.hpp"
#include "voyager/MotionScript.hpp"   // motionscript::GateKind + gate_name (the reverse lookup's source)

#include <cstdio>
#include <cstring>
#include <type_traits>
// Cold path ONLY (startup + a cadence rescan). Nothing in the step path touches these.
#include <filesystem>
#include <string>
#include <system_error>

namespace phyriad::voyager::composite {

namespace ms = phyriad::voyager::motionscript;

// ── the POD contract the loader + the Python packer both stand on ────────────────────────────
// If either of these breaks, the .composite.bin is not a byte image of the def any more and BOTH
// sides must be revisited, not patched.
static_assert(std::is_standard_layout_v<CompositeDef>,    "CompositeDef must be standard-layout");
static_assert(std::is_trivially_copyable_v<CompositeDef>, "CompositeDef must be trivially copyable");
static_assert(std::is_standard_layout_v<CompState>,       "CompState must be standard-layout");
static_assert(std::is_standard_layout_v<CompTransition>,  "CompTransition must be standard-layout");
// The finals must never collide with a real state index. With kMaxCompStates == 8 that is a wide
// margin, but it is the invariant the `to` byte's whole encoding rests on, so it is asserted.
static_assert(kMaxCompStates < kToDone,  "kToDone must not alias a state index");
static_assert(kMaxCompStates < kToAbort, "kToAbort must not alias a state index");

// ── catalog lookup ───────────────────────────────────────────────────────────────────────────
const CompositeDef* CompositeCatalog::find(std::uint16_t id) const noexcept {
    for (std::uint8_t i = 0; i < n; ++i)
        if (defs[static_cast<std::size_t>(i)].id == id) return &defs[static_cast<std::size_t>(i)];
    return nullptr;
}

const CompositeDef* CompositeCatalog::find_by_name(const char* name) const noexcept {
    if (!name || !*name) return nullptr;
    for (std::uint8_t i = 0; i < n; ++i) {
        const CompositeDef& d = defs[static_cast<std::size_t>(i)];
        if (std::strncmp(d.name, name, sizeof(d.name)) == 0) return &d;
    }
    return nullptr;
}

// ── gate-name -> GateKind byte ───────────────────────────────────────────────────────────────
// DERIVED, not duplicated. motionscript::gate_name is the single source of the spelling; this
// walks the ordinals through it and matches loosely (case-insensitive, '_' ignored) so BOTH
// vocabularies resolve to the same byte:
//   "InvHas"  — how phyriager_brain.cpp writes the R2 completion record's gate field
//   "inv_has" — how routine.json / the validator spell the same kind
// The one place the two spellings are not loose-equal is OnGroundInferred vs the JSON token
// "on_ground" (the C++ name carries the "Inferred" qualifier the token drops). That single
// mismatch is handled by an explicit alias rather than by loosening the comparison further —
// loosening would start matching kinds that merely share a prefix, which is how a routing table
// silently routes to the wrong arm.
namespace {

// The GateKind ordinals, in declaration order (MotionScript.hpp). Kept as a list rather than a
// numeric range so a reordered/extended enum is a COMPILE-time edit here, not a silent reindex.
constexpr ms::GateKind kAllGateKinds[] = {
    ms::GateKind::None,              ms::GateKind::TimeoutOnly,
    ms::GateKind::FallDistAbove,     ms::GateKind::FallDistBelow,
    ms::GateKind::GroundBelowWithin, ms::GateKind::OnGroundInferred,
    ms::GateKind::SpeedBelow,        ms::GateKind::ArrivedWithin,
    ms::GateKind::InWater,           ms::GateKind::NotInWater,
    ms::GateKind::AirBelow,          ms::GateKind::HealthBelow,
    ms::GateKind::FoodAbove,         ms::GateKind::InvHas,
    ms::GateKind::InvLacks,          ms::GateKind::HoldingItem,
    ms::GateKind::ScreenIs,          ms::GateKind::ScreenNot,
    ms::GateKind::ScreenAny,         ms::GateKind::ScreenNone,
    ms::GateKind::MilestoneHolds,    ms::GateKind::MilestoneLost,
};

constexpr char lower_ascii(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

// Equal ignoring case and '_' on both sides. "inv_has" == "InvHas"; "in_water" != "not_in_water".
bool loose_equal(const char* a, const char* b) noexcept {
    while (true) {
        while (*a == '_') ++a;
        while (*b == '_') ++b;
        if (lower_ascii(*a) != lower_ascii(*b)) return false;
        if (*a == '\0') return true;
        ++a; ++b;
    }
}

} // namespace

bool gate_kind_from_name(const char* name, std::uint8_t& out) noexcept {
    if (!name || !*name) return false;
    for (const ms::GateKind k : kAllGateKinds) {
        if (loose_equal(name, ms::gate_name(k))) {
            out = static_cast<std::uint8_t>(k);
            return true;
        }
    }
    // The one spelling gap between the C++ enum name and the routine.json token (see above).
    if (loose_equal(name, "on_ground")) {
        out = static_cast<std::uint8_t>(ms::GateKind::OnGroundInferred);
        return true;
    }
    return false;
}

// ── the pure automaton ───────────────────────────────────────────────────────────────────────
namespace {

// Build the PostSub step for `state_idx` of `def`. The params the author did not supply stay 0.0f,
// which is exactly what the executor binds for an unsupplied p-slot.
CompStep post_state(const CompositeDef& def, std::uint8_t state_idx, const char* why) noexcept {
    const CompState& s = def.states[static_cast<std::size_t>(state_idx)];
    CompStep out{};
    out.action = CompAction::PostSub;
    out.state  = state_idx;
    out.why    = why;
    out.next.routine_id = s.routine_id;
    out.next.p0 = (s.n_params > 0u) ? s.params[0] : 0.0f;
    out.next.p1 = (s.n_params > 1u) ? s.params[1] : 0.0f;
    out.next.p2 = (s.n_params > 2u) ? s.params[2] : 0.0f;
    return out;
}

CompStep abort_with(std::uint8_t state_idx, const char* why) noexcept {
    CompStep out{};
    out.action = CompAction::Abort;
    out.state  = state_idx;
    out.why    = why;
    return out;
}

// A def whose own header contradicts its caps can never be run coherently. Checked at start (and
// again by the loader) so a malformed def is refused BEFORE anything is posted, never mid-run.
bool def_is_sane(const CompositeDef& d) noexcept {
    return d.n_states != 0u
        && d.n_states <= kMaxCompStates
        && d.n_transitions <= kMaxCompTransitions
        && d.initial < d.n_states;
}

} // namespace

CompStep composite_start(const CompositeCatalog& cat, std::uint16_t id, CompositeState& st) noexcept {
    st = CompositeState{};   // idle until the def has been proven runnable

    const CompositeDef* d = cat.find(id);
    if (!d) return abort_with(0u, "unknown-id");
    if (!def_is_sane(*d)) return abort_with(0u, "malformed");

    // Budgets are filled ONCE, here, and never reset mid-run — that is what makes them bound the
    // whole activation rather than each visit (the executor's per-activation budget rule, lifted).
    for (std::size_t i = 0; i < kMaxCompTransitions; ++i)
        st.budget_left[i] = (i < d->n_transitions) ? d->transitions[i].budget : 0u;

    st.active_id = id;
    st.state_idx = d->initial;
    st.awaiting  = true;
    return post_state(*d, d->initial, "start");
}

CompStep composite_on_completion(const CompositeCatalog& cat, CompositeState& st,
                                 bool ok, std::uint8_t gate_kind) noexcept {
    if (st.active_id == 0u) return abort_with(st.state_idx, "not-active");

    const CompositeDef* d = cat.find(st.active_id);
    if (!d || !def_is_sane(*d) || st.state_idx >= d->n_states) {
        st = CompositeState{};
        return abort_with(0u, "malformed");
    }

    const std::uint8_t here = st.state_idx;

    // SPECIFICITY ORDER, and it is total: scan once for a fail:<gate> arm of this state, then (only
    // if none matched) once for a generic arm. Doing it in two passes rather than "first match
    // wins" is what makes the order a PROPERTY OF THE AUTOMATON instead of a property of how the
    // author happened to sort the transitions array.
    int matched = -1;
    if (!ok) {
        for (std::uint8_t i = 0; i < d->n_transitions; ++i) {
            const CompTransition& t = d->transitions[i];
            if (t.from == here && t.on_kind == kOnFailGate && t.gate == gate_kind) { matched = i; break; }
        }
    }
    if (matched < 0) {
        const std::uint8_t want = ok ? kOnSuccess : kOnFailAny;
        for (std::uint8_t i = 0; i < d->n_transitions; ++i) {
            const CompTransition& t = d->transitions[i];
            if (t.from == here && t.on_kind == want) { matched = i; break; }
        }
    }

    if (matched < 0) {
        // The validator refuses a def that is silent on an outcome class, so a VALID composite can
        // never land here. The runner still refuses honestly instead of inventing a fallback arm:
        // guessing would turn a definition bug into a behaviour that looks deliberate.
        st = CompositeState{};
        return abort_with(here, "no-arm");
    }

    const CompTransition& t = d->transitions[static_cast<std::size_t>(matched)];

    // Budget: only a consumable arc (budget > 0 in the def) spends. Exhaustion is the deadlock-abort
    // lifted one level — the automaton ends, loudly, rather than cycling forever.
    if (t.budget > 0u) {
        std::uint8_t& left = st.budget_left[static_cast<std::size_t>(matched)];
        if (left == 0u) {
            st = CompositeState{};
            return abort_with(here, "budget");
        }
        --left;
    }

    if (t.to == kToDone) {
        st = CompositeState{};
        CompStep out{};
        out.action = CompAction::Done;
        out.state  = here;
        out.why    = "done";
        return out;
    }
    if (t.to == kToAbort) {
        st = CompositeState{};
        return abort_with(here, "declared-abort");
    }
    if (t.to >= d->n_states) {   // an out-of-range target survived neither the validator nor the loader
        st = CompositeState{};
        return abort_with(here, "malformed");
    }

    // The arm that matched IS the reported reason — success / fail / the gate's own name — so the
    // telemetry line says which symbol the automaton consumed, not merely that it moved.
    const char* why = (t.on_kind == kOnSuccess)  ? "success"
                    : (t.on_kind == kOnFailAny)  ? "fail"
                    : ms::gate_name(static_cast<ms::GateKind>(t.gate));

    st.state_idx = t.to;
    st.awaiting  = true;
    return post_state(*d, t.to, why);
}

// ── RUNTIME COMPOSITE LOADER ─────────────────────────────────────────────────────────────────
// Mirrors motionscript::load_routine_bin exactly: every rejection is LOGGED and TOTAL. The loader
// never partial-loads, never repairs, never half-updates the catalog. A composite that is wrong on
// disk simply does not exist to the brain — the only failure mode an operator can diagnose from a
// log line.
bool load_composite_bin(const char* path, CompositeCatalog& cat) noexcept {
    if (!path || !*path) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;   // the file may have just been removed; not worth shouting about

    CompositeBinHeader h{};
    if (std::fread(&h, 1u, sizeof h, f) != sizeof h) {
        std::fprintf(stderr, "[composite] REFUSED %s: shorter than the %u-byte header\n",
                     path, static_cast<unsigned>(sizeof h));
        std::fclose(f);
        return false;
    }
    if (h.magic != kCompositeBinMagic) {
        std::fprintf(stderr, "[composite] REFUSED %s: bad magic 0x%08X (expected 0x%08X 'BNTC')\n",
                     path, static_cast<unsigned>(h.magic), static_cast<unsigned>(kCompositeBinMagic));
        std::fclose(f);
        return false;
    }
    if (h.version != kCompositeBinVersion) {
        std::fprintf(stderr, "[composite] REFUSED %s: version %u, this brain speaks %u\n",
                     path, static_cast<unsigned>(h.version), static_cast<unsigned>(kCompositeBinVersion));
        std::fclose(f);
        return false;
    }
    // THE drift check. A .composite.bin is a build artifact of one CompositeRunner.hpp layout; a
    // mismatch means the fields moved, so the bytes are NOT this def. Refuse — never reinterpret.
    if (h.def_size != static_cast<std::uint32_t>(sizeof(CompositeDef))) {
        std::fprintf(stderr,
                     "[composite] REFUSED %s: def_size %u != sizeof(CompositeDef) %u — the .bin was "
                     "compiled against a DIFFERENT brain layout. Recompile it: "
                     "python tools/routine_compile.py (regenerate tools/gen_routine_offsets.cpp first "
                     "if CompositeRunner.hpp changed shape).\n",
                     path, static_cast<unsigned>(h.def_size),
                     static_cast<unsigned>(sizeof(CompositeDef)));
        std::fclose(f);
        return false;
    }

    CompositeDef def{};
    const std::size_t rd = std::fread(&def, 1u, sizeof def, f);
    std::fclose(f);
    if (rd != sizeof def) {
        std::fprintf(stderr, "[composite] REFUSED %s: truncated body (%u of %u bytes)\n",
                     path, static_cast<unsigned>(rd), static_cast<unsigned>(sizeof def));
        return false;
    }

    // The id partition is load-bearing: below 200 is a LEAF routine's id space, and a composite
    // squatting there would shadow a routine in every by-id lookup the brain makes.
    if (def.id < kFirstCompositeId) {
        std::fprintf(stderr, "[composite] REFUSED %s: id %u is below %u (1-99 are the hand-written P0 "
                             "scripts, 100-199 are leaf routines; composites start at %u)\n",
                     path, static_cast<unsigned>(def.id),
                     static_cast<unsigned>(kFirstCompositeId), static_cast<unsigned>(kFirstCompositeId));
        return false;
    }
    // Malformed shape — the same bounds composite_start enforces, checked BEFORE the def enters the
    // catalog so a bad file can never be started at all.
    if (def.n_states == 0u || def.n_states > kMaxCompStates) {
        std::fprintf(stderr, "[composite] REFUSED %s: n_states %u out of range 1..%u\n",
                     path, static_cast<unsigned>(def.n_states), static_cast<unsigned>(kMaxCompStates));
        return false;
    }
    if (def.n_transitions > kMaxCompTransitions) {
        std::fprintf(stderr, "[composite] REFUSED %s: n_transitions %u exceeds %u\n",
                     path, static_cast<unsigned>(def.n_transitions),
                     static_cast<unsigned>(kMaxCompTransitions));
        return false;
    }
    if (def.initial >= def.n_states) {
        std::fprintf(stderr, "[composite] REFUSED %s: initial %u is not a state (n_states %u)\n",
                     path, static_cast<unsigned>(def.initial), static_cast<unsigned>(def.n_states));
        return false;
    }

    // REPLACE by id (the hot-reload), else APPEND. Same id = same composite, newer definition.
    for (std::uint8_t i = 0u; i < cat.n; ++i) {
        if (cat.defs[i].id == def.id) {
            cat.defs[i] = def;
            return true;
        }
    }
    if (cat.n >= kMaxComposites) {
        std::fprintf(stderr, "[composite] REFUSED %s: catalog full (%u/%u composites)\n",
                     path, static_cast<unsigned>(cat.n), static_cast<unsigned>(kMaxComposites));
        return false;
    }
    cat.defs[cat.n] = def;
    ++cat.n;
    return true;
}

int scan_composite_bins(const char* dir, CompositeCatalog& cat) noexcept {
    if (!dir || !*dir) return 0;
    int loaded = 0;
    // std::filesystem allocates and can throw; this is a COLD path but it is called from the brain
    // loop, so the whole body is contained. Whatever loaded before a throw stays loaded — the
    // catalog is only ever mutated by a fully-verified def.
    try {
        std::error_code ec;
        std::filesystem::directory_iterator it(std::filesystem::path(dir), ec);
        if (ec) return 0;   // no directory = no runtime composites; the normal state, not an error
        const std::filesystem::directory_iterator end;
        for (; it != end; it.increment(ec)) {
            if (ec) break;
            const std::filesystem::path& p = it->path();
            const std::string fn = p.filename().string();
            static constexpr char kSuffix[] = ".composite.bin";
            static constexpr std::size_t kSufLen = sizeof(kSuffix) - 1u;
            if (fn.size() <= kSufLen || fn.compare(fn.size() - kSufLen, kSufLen, kSuffix) != 0) continue;
            std::error_code fec;
            if (!std::filesystem::is_regular_file(p, fec) || fec) continue;
            if (load_composite_bin(p.string().c_str(), cat)) ++loaded;
        }
    } catch (...) {
        return loaded;
    }
    return loaded;   // iteration order is unspecified; `find` keys on id, so order is inert
}

} // namespace phyriad::voyager::composite
// Made with my soul - Swately <3
