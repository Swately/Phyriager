// brain/include/voyager/Lessons.hpp
// P7 (ADVANCEMENT_GRAPH plan S8) - context-keyed lessons store: measured
// auto-derivation + evidence-linked distilled lessons + top-K digest injection.
//
// Design contract (ADVANCEMENT_GRAPH_MASTER_PLAN.md §1.6 + IMPLEMENTATION_STRATEGIES S8):
// a structured, context-keyed knowledge store distilled from the telemetry — what to do /
// not do per (routine × context). Two write paths:
//   (a) MEASURED — derive_measured(): a PURE function over aggregated per-(primitive×context)
//       attempt/failure counters (no LLM, no I/O); deterministic thresholds.
//   (b) PROPOSED — the strategic tier's post-mortem builds a LessonRow by hand (evidence refs
//       from the reconstructed telemetry timeline) and calls add()/append_to_file().
// One read path: top_k(ctx_key) — bounded, zero-alloc, injected into the planner digest
// (see compose_lessons_block() below + VoyagerPlannerLogic::set_lessons()).
//
// THE HONESTY GATE (load-bearing, tested): a LessonRow with an empty evidence[] is a
// hypothesis, not knowledge. load() and add() BOTH reject such rows (counted, never silently
// dropped) — "a lesson without linked evidence is a hypothesis... `proposed` until measurement
// promotes it" (§1.6 point 6). There is no path in this file that lets an evidence-less row
// reach the store.
//
// Wire schema (one LessonRow per JSONL line, default location by convention —
// G:/Phyriager/state/lessons.jsonl, NOT hardcoded here; callers pass paths explicitly):
//   {"ctx":"<routine>|<dimension-or-biome-class>|<situation>","verdict":"do|dont|param",
//    "text":"<short>","evidence":[{"run":"<file>","t":<tick>}...],
//    "author":"measured|tier2","status":"proposed|measured","created":<tick>}
//
// Dogmas: D-2 (load()/add()/append_to_file() are cold/warm — file I/O only there, never on the
// planner's decision tick; top_k() and derive_measured() are zero-alloc, fixed-buffer, noexcept).
// D-4 (kMaxLessons / kMaxEvidencePerLesson are explicit fixed caps, not growable containers).
#pragma once

#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

// ── Row schema enums (string forms are the wire schema above) ─────────────────
enum class LessonVerdict : std::uint8_t { Do = 0, Dont = 1, Param = 2 };
enum class LessonAuthor  : std::uint8_t { Measured = 0, Tier2 = 1 };
enum class LessonStatus  : std::uint8_t { Proposed = 0, Measured = 1 };

[[nodiscard]] const char* lesson_verdict_to_str(LessonVerdict v) noexcept;
[[nodiscard]] const char* lesson_author_to_str(LessonAuthor a) noexcept;
[[nodiscard]] const char* lesson_status_to_str(LessonStatus s) noexcept;

// One evidence reference: the telemetry file/run this lesson is grounded in, plus the tick
// anchor inside it (a `pos`/`prim_e`/`death`/... event ref per EventLog.hpp's schema — this
// file does not read EventLog itself, it only carries the ref).
struct LessonEvidence {
    char          run[64];   // source file / run id, NUL-padded (e.g. an EventLog path)
    std::uint64_t t;         // game tick the evidence anchors to
};

// A single lesson row (POD; trivially copyable — safe to assign/memcpy).
struct LessonRow {
    static constexpr std::size_t kCtxLen  = 96;
    static constexpr std::size_t kTextLen = 160;
    static constexpr std::size_t kMaxEvidence = 4;   // D-4: a lesson cites a HANDFUL of events

    char            ctx[kCtxLen];                 // "<routine>|<dimension-or-biome-class>|<situation>"
    LessonVerdict   verdict;
    char            text[kTextLen];                // short human-readable lesson text
    LessonEvidence  evidence[kMaxEvidence];
    std::uint8_t    evidence_count;                 // valid entries in evidence[] (0 == hypothesis, REJECTED)
    LessonAuthor    author;
    LessonStatus    status;
    std::uint64_t   created;                        // game tick this row was written
};

// Pure input to derive_measured(): one aggregated (primitive × context) attempt/failure
// counter, plus the caller-supplied provenance (which telemetry run/tick this aggregate was
// built from — derive_measured() does not read telemetry itself, so IT cannot manufacture
// evidence; the caller (the offline aggregator, e.g. tools/telemetry_report.py's C++ sibling
// or a future S6-style aggregator) must hand it in).
struct LessonCounter {
    char          ctx[LessonRow::kCtxLen];         // context key this counter was aggregated under
    std::uint32_t attempts;
    std::uint32_t failures;
    char          evidence_run[64];                 // provenance: source telemetry file/run id
    std::uint64_t evidence_t;                        // provenance: tick anchor for that ref
};

// ── Lessons store ───────────────────────────────────────────────────────────
class Lessons {
public:
    // D-4 fixed caps. kMaxLessons is an MVP-scale bound (headroom over a handful of routines ×
    // a handful of situations each) — raise once real P4/P8 telemetry volume is measured; this
    // is NOT harvested-data-derived (no jar/wiki source to size against for a knowledge store),
    // so it is deliberately conservative rather than guessed large.
    static constexpr std::size_t kMaxLessons = 64;

    // Bounded planner-digest injection (VoyagerPlannerLogic §S8 contract: "≤ 512 chars total").
    static constexpr std::size_t kDigestMaxChars = 512;
    static constexpr std::size_t kDigestTopK     = 4;    // rows considered per digest compose

    // Measured-lesson auto-derivation thresholds (S8 design contract) — named, not magic
    // numbers. A (primitive × context) counter needs >= kMeasuredMinSamples attempts before
    // ANY measured lesson is derived from it (small-n noise guard). Above that floor,
    // failure_rate >= kFailRateDontThreshold emits a "dont"; failure_rate <=
    // (1 - kSuccessRateDoThreshold) emits a "do". The band between the two thresholds is
    // intentionally silent — derive_measured() never emits a lesson on ambiguous signal.
    static constexpr std::uint32_t kMeasuredMinSamples     = 5;
    static constexpr float         kFailRateDontThreshold  = 0.8f;
    static constexpr float         kSuccessRateDoThreshold = 0.9f;

    struct LoadStats {
        std::size_t loaded   = 0;   // rows accepted into the store
        std::size_t rejected = 0;   // rows rejected (malformed, evidence-less, or capacity overflow)
    };

    Lessons() noexcept = default;

    // Cold: parse a JSONL file at `path`, one LessonRow per line. Clears any prior in-memory
    // state first. Each row passes the SAME honesty gate as add() (evidence[] non-empty) plus
    // basic shape validation (ctx + a recognised verdict are required; missing author/status/
    // text/created fall back to conservative defaults — see Lessons.cpp). Rows failing either
    // check are REJECTED and counted, never silently dropped. A file missing entirely is not a
    // row-level failure (LoadStats stays {0,0}) — an honest "nothing to load" rather than an
    // error. Capacity overflow beyond kMaxLessons is also counted as rejected: a persisted file
    // is trusted append-order truth, so load() takes rows in file order up to kMaxLessons and
    // rejects the rest rather than silently evicting on cold start (evicting is add()'s job,
    // for the live/warm path only).
    [[nodiscard]] LoadStats load(const char* path) noexcept;

    // Warm/cold: insert one row into the in-memory store. Returns false (row REJECTED, nothing
    // changed) when:
    //   - row.evidence_count == 0, or row.ctx is empty (the honesty + shape gate)
    //   - the store is at kMaxLessons capacity AND no `proposed` row exists to evict
    //     (`measured` rows are permanent by design — "measured survive", §1.6 point 6)
    // Eviction policy when full: evict the OLDEST `proposed` row (rows_[] is insertion-ordered,
    // ascending; the oldest live at the lowest index), never a `measured` row.
    [[nodiscard]] bool add(const LessonRow& row) noexcept;

    // Cold: append ONE row as a JSONL line to `path` (creates the parent directory tree if
    // missing; opens in append mode, writes, closes — this is the post-mortem/aggregation write
    // path, never the decision tick, so buffered FILE* I/O here is fine per D-2). Applies the
    // same honesty gate as add() (refuses to persist an evidence-less row). Does NOT touch the
    // in-memory store — callers that want both call add() too (see the round-trip test).
    [[nodiscard]] bool append_to_file(const char* path, const LessonRow& row) noexcept;

    // Bounded retrieval, zero-alloc: fills out[0..k) with the K most relevant rows for
    // `ctx_key`. Pass 1 = EXACT ctx match (most-recently-added first). Pass 2 (only if pass 1
    // did not fill k) = PREFIX match on the routine segment — the substring of ctx_key before
    // its first '|' — against the same segment of each stored row's ctx, most-recently-added
    // first, skipping rows already emitted in pass 1. NEVER writes more than k entries.
    // Returns the count actually written (<= k, <= count()).
    [[nodiscard]] std::size_t top_k(const char* ctx_key, LessonRow* out, std::size_t k) const noexcept;

    [[nodiscard]] std::size_t count() const noexcept { return count_; }

    // PURE function (no I/O, no member state touched, deterministic): aggregates
    // per-(primitive × context) attempt/failure counters into `measured` LessonRows above the
    // named thresholds above. `created_tick` stamps every emitted row's `created` field.
    // Returns the number of rows written into out[0..out_cap). Each counter's caller-supplied
    // evidence_run/evidence_t becomes the emitted row's sole evidence entry — the aggregate IS
    // the evidence (the counters were themselves built from telemetry by the caller; this
    // function does not read telemetry itself, which is what keeps it pure and unit-testable
    // without a live EventLog).
    [[nodiscard]] static std::size_t derive_measured(const LessonCounter* counters,
                                                       std::size_t counter_count,
                                                       LessonRow* out, std::size_t out_cap,
                                                       std::uint64_t created_tick) noexcept;

private:
    LessonRow   rows_[kMaxLessons] {};
    std::size_t count_ = 0;
};

// ── Digest injection helper (the "injection helper" S8/P7 tests call directly) ─────────────
// Composes a bounded "lessons: ..." text block from `store`'s top_k(ctx_key) results into
// out[0..out_cap). Truncates by WHOLE ENTRY only — an entry that would not fit is dropped
// entirely, never emitted partially. The written length (including the "lessons: " prefix)
// never exceeds min(out_cap - 1, Lessons::kDigestMaxChars); out is always NUL-terminated when
// out_cap > 0. Returns the written length; 0 means "no relevant lessons, or none fit" — the
// caller should skip the block entirely (mirrors VoyagerPlannerLogic's own skip-if-empty
// pattern for the vision digest). Plain text out (not JSON) — the caller JSON-escapes it when
// splicing into a prompt, same as the existing gamestate/vision digest composition.
// No Ollama / no VoyagerPlannerLogic dependency — callable standalone from tests.
[[nodiscard]] std::size_t compose_lessons_block(const Lessons& store, const char* ctx_key,
                                                 char* out, std::size_t out_cap) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
