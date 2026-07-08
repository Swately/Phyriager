// brain/include/voyager/ProgressReader.hpp
// S2 (ADVANCEMENT_GRAPH plan) - read-only save read-back: advancements bitset +
// per-criterion partials + composite death truth (custom.deaths + killed_by).
//
// Reads the per-player save JSON pair straight from disk: players/advancements/<uuid>.json +
// players/stats/<uuid>.json (SAVE_READBACK_SCHEMA.md §1). Paths are supplied FULL and EXPLICIT
// via set_paths() — this class never hardcodes a world or a uuid; the caller (who already knows
// the world dir) composes the two paths. Read-only: never writes to the save.
//
// HONESTY (D-13 / SAVE_READBACK_SCHEMA.md §4): death ground truth is COMPOSITE.
// minecraft:custom.minecraft:deaths is the TOTAL; minecraft:killed_by is a PARTIAL mob-attribution
// breakdown only (verified on the real fixture: 1 killed_by entry for 8 real deaths — 7 deaths had
// no mob cause). Both are surfaced on the snapshot; killed_by must never be read as exhaustive.
//
// Per-criterion partials (SAVE_READBACK_SCHEMA.md §3): the save format only ever records a FIRED
// criterion (with its completion timestamp) — an unmet criterion simply isn't present in the file
// at all. So `total_criteria_known` below is honestly bounded to "criteria observed in the save so
// far" (== done_criteria_count); the TRUE required-total per advancement lives in the game jar's
// definition data (the S1 harvest, consumed by WorldGraph) — NOT available here by design (see
// Decoupling below). A future consumer that has both this snapshot and the S1 table can compute
// the real completion fraction; this reader alone cannot, and does not pretend to.
//
// Decoupling: NO WorldGraph / ItemTable / RecipeBook includes. Advancement ids come out as plain
// strings (char buffers); a later module maps id -> goal index. This keeps ProgressReader
// buildable and testable in total isolation from the planning graph (S2 is pure read-back).
//
// Cadence: poll() may be called every tick — it is internally throttled to >= kMinPollIntervalMs
// between REAL disk reads, regardless of call rate. On a torn/unparseable read (caught the save
// mid-write) the LAST GOOD snapshot is retained and ProgressPollStatus::TornRetry is returned —
// never a partial commit, never a crash. A missing file is a DIFFERENT, more severe failure class
// (there is no prior state to trust as "still probably right") and returns MissingFile + resets
// the snapshot to empty, explicitly.
//
// Dogmas: D-2 (parsing is the only cold path; snapshot()/real_read_count() are noexcept + alloc-
// free); D-4 (fixed kMax* arrays, no heap, no std::string); D-7 (noexcept public surface); D-12
// (reuses the strstr/strchr/match_close JSON-navigation style of WorldGraph.cpp / ItemTable.cpp —
// no new JSON library); D-13 (composite death truth + honest partial-vs-total labelling above);
// D-16 (per-file DataVersion is read, not assumed constant — a mismatch between the two files'
// DataVersion is treated as an inconsistent/torn read, not silently accepted).
#pragma once
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

// ── result of one poll() call ──────────────────────────────────────────────────────────────────
enum class ProgressPollStatus : std::uint8_t {
    Fresh,        // a real read happened and the resulting snapshot differs from the prior one
    Unchanged,    // no new information this call (throttled, or a real read matched prior state)
    TornRetry,    // a real read happened but the content was unparseable/torn; last good snapshot kept
    MissingFile,  // one or both configured files could not be opened; snapshot reset to empty
};

// ── one non-recipe advancement's per-criterion progress (multi-criterion entries only) ──────────
struct AdvancementCriteriaProgress {
    static constexpr std::size_t kMaxIdLen = 64u;

    char          id[kMaxIdLen]        = {};
    std::uint16_t done_criteria_count  = 0u;   // criteria present in the save (each present == fired)
    std::uint16_t total_criteria_known = 0u;   // == done_criteria_count; see the honesty note above
    bool          done                 = false;
};
static_assert(std::is_standard_layout_v<AdvancementCriteriaProgress>,
              "AdvancementCriteriaProgress must be standard-layout (D-8)");

// ── one mob-attributed death tally (minecraft:killed_by — PARTIAL, see the header note) ─────────
struct KilledByEntry {
    static constexpr std::size_t kMaxMobLen = 48u;

    char          mob[kMaxMobLen] = {};
    std::uint32_t count           = 0u;
};
static_assert(std::is_standard_layout_v<KilledByEntry>, "KilledByEntry must be standard-layout (D-8)");

// ── ProgressSnapshot: the whole read-back surface. Fixed-size (D-4), POD-style (D-8). ────────────
struct ProgressSnapshot {
    static constexpr std::size_t kMaxDone     = 160u;  // visible (non-recipe) done advancement ids
    static constexpr std::size_t kMaxPartial  = 32u;   // multi-criterion non-recipe advancements
    static constexpr std::size_t kMaxKilledBy = 32u;   // distinct killed_by mob attributions

    // Visible advancements DONE (minecraft:recipes/* filtered out — SAVE_READBACK_SCHEMA.md §3).
    std::uint16_t done_count = 0u;
    char          done_ids[kMaxDone][AdvancementCriteriaProgress::kMaxIdLen] = {};

    // Multi-criterion (>1 criterion observed) non-recipe advancements, done or not.
    std::uint16_t                n_partial = 0u;
    AdvancementCriteriaProgress  partials[kMaxPartial] = {};

    // Composite death truth (SAVE_READBACK_SCHEMA.md §4 — killed_by is a PARTIAL breakdown).
    std::uint32_t  deaths_total    = 0u;   // minecraft:custom.minecraft:deaths (the total)
    std::uint16_t  killed_by_count = 0u;
    KilledByEntry  killed_by[kMaxKilledBy] = {};

    // Per-file DataVersion, read not assumed (D-16). 0 == never successfully read.
    std::uint32_t advancements_data_version = 0u;
    std::uint32_t stats_data_version        = 0u;
};
static_assert(std::is_standard_layout_v<ProgressSnapshot>,
              "ProgressSnapshot must be standard-layout (D-8)");

// ── ProgressReader ────────────────────────────────────────────────────────────────────────────
class ProgressReader {
public:
    // Throttle floor (design contract): a real disk read never happens more often than this,
    // no matter how often the caller invokes poll().
    static constexpr std::uint64_t kMinPollIntervalMs = 2000u;

    ProgressReader() noexcept = default;

    // Full explicit paths (the caller composes them from the world dir it already knows —
    // players/advancements/<uuid>.json + players/stats/<uuid>.json per SAVE_READBACK_SCHEMA.md
    // §1). Safe to call again later to repoint the reader (e.g. a different save/uuid).
    void set_paths(const char* advancements_json_path, const char* stats_json_path) noexcept;

    // Call as often as you like — internally throttled to >= kMinPollIntervalMs between real
    // disk reads. Read-only; never crashes on malformed/partial content (a save caught mid-write
    // is an expected, handled condition — see ProgressPollStatus).
    ProgressPollStatus poll(std::uint64_t now_ms) noexcept;

    // The last committed good snapshot. Persists across TornRetry / throttled-Unchanged polls;
    // reset to empty on MissingFile. noexcept + alloc-free (D-2).
    [[nodiscard]] const ProgressSnapshot& snapshot() const noexcept { return snap_; }

    // Diagnostic: how many times poll() actually crossed the throttle gate and touched disk
    // (NOT how many times poll() was called) — lets a caller (or a test) verify the throttle.
    [[nodiscard]] std::uint32_t real_read_count() const noexcept { return real_read_count_; }

private:
    char adv_path_[512]   = {};
    char stats_path_[512] = {};

    ProgressSnapshot snap_{};

    bool          ever_polled_     = false;
    std::uint64_t last_read_ms_    = 0u;
    std::uint32_t real_read_count_ = 0u;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
