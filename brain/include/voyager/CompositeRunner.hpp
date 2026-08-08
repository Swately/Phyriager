// brain/include/voyager/CompositeRunner.hpp
// CompositeRunner — the COMPOSITE AUTOMATON (ROUTINE_LIBRARY_MASTER_PLAN §4.5).
//
// The operator's Teoría Computacional DFA notation — states · alphabet · initial · finals ·
// behaviour as triples [current],[symbol],[next] — lifted ONE LEVEL UP from the executor:
//
//   states   = ROUTINES (a MotionCatalog id + up to 3 params) — not steps
//   alphabet = the R2 TYPED COMPLETION RECORDS (ok + the ended step's gate) — not perception ticks
//   triples  = { from, on, to } with `on` in { success | fail | fail:<gate_kind> }
//   finals   = the built-ins `done` / `abort`
//   budgets  = per-activation fire counts on every arc that can close a cycle (the executor's
//              deadlock-abort pattern lifted one level: a budget-exhausted automaton ends Abort,
//              honestly, never silently spinning)
//
// WHAT THIS FILE IS NOT. It is not an executor and it drives nothing. Every function below is a
// PURE STATE TRANSITION: given the catalog, the cross-tick state, and one completion record, it
// returns what to do next (post this sub-routine / Done / Abort). The brain owns the actual
// posting through the SAME ScriptRequest slot one routine at a time — that wiring lives in
// phyriager_brain.cpp and is deliberately outside this module, which is why the whole automaton
// is unit-testable with no SHM, no Minecraft, and no brain (see brain/tests/voyager_composite_test.cpp).
//
// Dogmas: D-2 zero-alloc (nothing here allocates — the catalog loads cold, the step path is
// arithmetic over PODs); D-4 fixed caps (kMaxCompStates / kMaxCompTransitions / kMaxComposites,
// std::array); D-7 noexcept; D-8 POD defs/state. Honesty (D-13): an automaton that cannot match
// the completion it was handed ABORTS and says so — it never guesses an arm.
//
// v1 IS FLAT: a composite state references a LEAF routine (a MotionCatalog script), never another
// composite. Nesting is refused by the validator (loud) and is not expressible here — the
// §5-tournament verdict that froze verifiability at the top applies unchanged one level up
// (ROUTINE_LIBRARY §4.5). Prior art acknowledged, not copied [GK]: Harel statecharts / SCXML are
// the mature "automata of automata"; ours stays a flat DFA + budgets on purpose.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace phyriad::voyager::composite {

// ── fixed caps (D-4) ─────────────────────────────────────────────────────────────────────────
inline constexpr std::size_t kMaxCompStates      = 8;   // routines a composite may name
inline constexpr std::size_t kMaxCompTransitions = 16;  // triples
inline constexpr std::size_t kMaxComposites      = 8;   // composites in the catalog

// ── the `on` symbol kinds (CompTransition::on_kind) ──────────────────────────────────────────
// The alphabet is the completion record, so there are exactly three shapes of arm. Specificity
// order at match time is fixed and total: a fail:<gate> arm is tried BEFORE a plain fail arm, so
// "ran out of logs" can route somewhere other than "everything else that went wrong".
inline constexpr std::uint8_t kOnSuccess  = 0u;  // matches ok == true
inline constexpr std::uint8_t kOnFailAny  = 1u;  // matches ok == false, ANY gate  ("fail")
inline constexpr std::uint8_t kOnFailGate = 2u;  // matches ok == false AND gate == this->gate ("fail:<kind>")

// ── the built-in finals (CompTransition::to) ─────────────────────────────────────────────────
// A `to` byte is a STATE INDEX unless it is one of these two. 0xFE/0xFF are safe sentinels: the
// state cap is 8, so no real index can ever collide with them.
inline constexpr std::uint8_t kToDone  = 0xFEu;
inline constexpr std::uint8_t kToAbort = 0xFFu;

// ── ids ──────────────────────────────────────────────────────────────────────────────────────
// The id space is partitioned so a file can never redefine the wrong tier:
//   1-99    hand-written P0 scripts (survival machinery, compiled in, untouchable from disk)
//   100-199 leaf routines (RoutineScript v1 — <name>.routine.bin)
//   200+    COMPOSITES (routineautomaton.v1 — <name>.composite.bin)
// The validator refuses a composite below 200 and a leaf routine at/above it, so "is this id a
// composite?" is answerable without loading anything — which is what makes the no-nesting check
// cheap and total.
inline constexpr std::uint16_t kFirstCompositeId = 200u;

// ── the PODs ─────────────────────────────────────────────────────────────────────────────────
// Standard-layout + trivially-copyable (static_asserted in CompositeRunner.cpp), because the
// .composite.bin file IS these bytes — same contract as MotionScriptDef, same reason: no parser
// lands in the brain, and the Python compiler's emission is pinned byte-for-byte by a parity gate.

// One state = one leaf-routine invocation, fully bound (id + its params). `params` carries at
// most 3 because the executor binds exactly p0/p1/p2 (ROUTINE_LIBRARY §6's declared ceiling).
struct CompState {
    char          name[24] = {};   // authoring/telemetry label; unique snake_case (validator)
    std::uint16_t routine_id = 0u; // a LEAF routine id (builtin 1-4 or a 100-199 routine)
    std::uint8_t  n_params = 0u;   // 0..3 — how many of params[] the author supplied
    float         params[3] = {};  // p0/p1/p2 for the sub-routine run
};

// One triple. `budget` is the per-activation fire count for an arc that can close a cycle; 0
// means "not consumable" and is only legal on an arc the validator proved acyclic.
struct CompTransition {
    std::uint8_t from = 0u;     // source state index
    std::uint8_t on_kind = 0u;  // kOnSuccess / kOnFailAny / kOnFailGate
    std::uint8_t gate = 0u;     // motionscript::GateKind byte — meaningful only when on_kind == kOnFailGate
    std::uint8_t to = 0u;       // target state index, or kToDone / kToAbort
    std::uint8_t budget = 0u;   // 0 = not consumable (a forward arc); >=1 = fires at most `budget` times
};

struct CompositeDef {
    std::uint16_t id = 0u;
    char          name[24] = {};
    std::uint8_t  n_states = 0u, n_transitions = 0u, initial = 0u;
    std::uint16_t tick_bound = 0u;   // author-declared worst case; the validator RECOMPUTES and rejects
                                     // on mismatch (sum over states of activations x the leaf's tick_bound)
    std::array<CompState, kMaxCompStates> states{};
    std::array<CompTransition, kMaxCompTransitions> transitions{};
};

struct CompositeCatalog {
    std::array<CompositeDef, kMaxComposites> defs{};
    std::uint8_t n = 0u;
    [[nodiscard]] const CompositeDef* find(std::uint16_t id) const noexcept;
    [[nodiscard]] const CompositeDef* find_by_name(const char* name) const noexcept;
};

// ── the step contract ────────────────────────────────────────────────────────────────────────
// What the brain must post next: a leaf routine id + its three bound params, exactly the shape
// the existing ScriptRequest slot already takes.
struct SubRequest {
    std::uint16_t routine_id = 0u;
    float p0 = 0.0f, p1 = 0.0f, p2 = 0.0f;
};

enum class CompAction : std::uint8_t { PostSub, Done, Abort };

// `why` is ALWAYS a static string literal (never a pointer into `st` or a temporary), so a caller
// may hold it across ticks and log it verbatim. The pinned vocabulary:
//   PostSub : "start" | "success" | "fail" | <GateKind name, e.g. "InvHas"> (the arm that matched)
//   Done    : "done"
//   Abort   : "budget"          — the matched arm's budget was already spent (the honest deadlock end)
//             "no-arm"          — no transition of the current state matched this completion
//             "declared-abort"  — the matched arm's `to` is the built-in final `abort`
//             "unknown-id"      — composite_start was handed an id the catalog does not carry
//             "malformed"       — the def violates its own caps (n_states 0/over, initial out of range)
//             "not-active"      — a completion arrived while no composite was running
struct CompStep {
    CompAction   action = CompAction::Abort;
    SubRequest   next{};
    std::uint8_t state = 0u;    // the state index this step concerns (the one to post, or the one that ended)
    const char*  why = "";
};

// Cross-tick state (one per agent; default-constructible like MotionScriptState).
struct CompositeState {
    std::uint16_t active_id = 0;   // 0 = idle
    std::uint8_t  state_idx = 0;
    bool          awaiting = false;   // a sub-routine is out and its completion has not landed yet
    std::array<std::uint8_t, kMaxCompTransitions> budget_left{};  // filled from the def at start; NEVER reset mid-run
};

// ── the pure automaton (no I/O, no alloc, noexcept) ──────────────────────────────────────────

// START. Resets `st`, fills the per-arc budgets from the def, and returns PostSub for the initial
// state. Returns Abort (and leaves `st` idle) when the id is unknown or the def is malformed.
[[nodiscard]] CompStep composite_start(const CompositeCatalog& cat, std::uint16_t id,
                                       CompositeState& st) noexcept;

// ONE SYMBOL CONSUMED. The sub-routine that was out ended with (ok, gate_kind) — the R2 completion
// record's two machine-readable halves. Matches the arms of the CURRENT state in specificity order
// (fail:<gate> BEFORE fail; success only when ok), consumes the matched arm's budget when it has
// one, and routes. A matched arm whose budget is exhausted ends the automaton Abort why="budget".
// NO matching arm ends it Abort why="no-arm" — the validator makes that unreachable for a VALID
// def (every state must answer both outcome classes), and the runner still refuses honestly rather
// than inventing a fallback.
[[nodiscard]] CompStep composite_on_completion(const CompositeCatalog& cat, CompositeState& st,
                                               bool ok, std::uint8_t gate_kind) noexcept;

// ── gate-name -> GateKind byte (the alphabet's other half) ───────────────────────────────────
// The R2 completion record carries the gate as a NAME (phyriager_brain.cpp writes
// motionscript::gate_name(g.kind) into it). A composite's fail:<gate_kind> arm stores the enum
// BYTE. This is the bridge, and it is DERIVED, never a second hand-written table: the lookup is
// built cold by walking the GateKind ordinals through motionscript::gate_name and comparing
// case-insensitively while ignoring '_' — so "inv_has" (the routine.json token) and "InvHas"
// (the record's spelling) both resolve, and the table cannot drift from MotionScript.cpp.
// Returns false (and leaves `out` untouched) for a name that is not a GateKind.
[[nodiscard]] bool gate_kind_from_name(const char* name, std::uint8_t& out) noexcept;

// ── the codegen'd catalog ────────────────────────────────────────────────────────────────────
// Emitted into routine_catalog.gen.cpp by tools/routine_codegen.py from every
// brain/data/routines/*.routine.json whose type is "composite". Does NOT reset cat.n; stops
// appending (no overflow) when the fixed table fills — the same honest-stop the routine blocks use.
void build_composite_catalog(CompositeCatalog& cat) noexcept;

// ── RUNTIME COMPOSITE LOADER (mirrors motionscript::load_routine_bin exactly) ────────────────
// tools/routine_compile.py is the ONLY compiler: it validates a composite JSON and emits
// `<name>.composite.bin` = this header + the raw CompositeDef POD bytes. Same refuse-loud
// discipline, same reason — a .composite.bin is a BUILD ARTIFACT of one CompositeRunner.hpp
// layout, and reading a def whose fields moved would produce a plausible-looking automaton that
// routes wrong. Refuse, never reinterpret.
inline constexpr std::uint32_t kCompositeBinMagic   = 0x43544E42u;  // 'BNTC' when the LE u32 hits disk
inline constexpr std::uint32_t kCompositeBinVersion = 1u;

struct CompositeBinHeader {
    std::uint32_t magic;      // kCompositeBinMagic
    std::uint32_t version;    // kCompositeBinVersion
    std::uint32_t def_size;   // MUST equal sizeof(CompositeDef) — the layout-drift tripwire
    std::uint32_t reserved;   // 0
};

// Load ONE `<name>.composite.bin`. Refuses (returns false, logs why, changes NOTHING) on:
// unreadable file, short read, bad magic/version, def_size mismatch, id < kFirstCompositeId,
// n_states 0 or > kMaxCompStates, n_transitions > kMaxCompTransitions, or initial >= n_states.
// On success: REPLACES the entry with the same id (the hot-reload), else APPENDS (capacity guard).
// Cold path only. The caller must ensure no composite is ACTIVE (a replace under a running def
// would swap the states out from under the state index).
bool load_composite_bin(const char* path, CompositeCatalog& cat) noexcept;

// Load every `*.composite.bin` in `dir` (non-recursive). Returns how many loaded; a refused file
// is skipped, never fatal. Missing dir => 0, silently (the normal state of a brain with no
// runtime-installed composites).
int scan_composite_bins(const char* dir, CompositeCatalog& cat) noexcept;

} // namespace phyriad::voyager::composite
// Made with my soul - Swately <3
