// brain/include/voyager/ProjectPaths.hpp
// Project-root resolution — the single place that answers "where does Phyriager live?".
//
// WHY THIS EXISTS (2026-08-02): every default path in the brain was a hardcoded absolute
// drive letter (`G:/Phyriager/...`, 36 occurrences across 17 files). When the container moved
// from G: to F: on 2026-08-02 those defaults pointed at a disk that no longer exists, and four
// test suites failed on save/load and fixture paths. Repointing them to `F:/...` would only
// move the bomb; this module removes the class of failure by deriving every default from the
// running executable's own location.
//
// RESOLUTION ORDER for root():
//   1. `$PHYRIAGER_ROOT` if set and non-empty — the explicit override always wins.
//   2. Walk UP from the directory of the running executable (max kMaxWalkUp levels) looking
//      for the marker directory `brain/data`. The first hit is the root.
//   3. The current working directory — a DECLARED fallback: root_resolved() returns false so
//      callers can report "could not locate the project root" instead of silently reading
//      files that are not there. A silent wrong path is exactly what cost four test suites.
//
// ENV CONTRACT PRESERVED: the per-directory accessors honour the SAME environment variables
// the codebase already documented (`PHYRIAGER_DATA_DIR`, `PHYRIAGER_STATE_DIR`,
// `PHYRIAGER_TELEMETRY_DIR`). An existing deployment that sets them keeps working byte for
// byte; only the *fallback* changed, from a dead drive letter to a derived path.
//
// Dogmas: D-2 no heap (fixed static buffers, resolved once); D-7 noexcept throughout;
// thread-safe first call via function-local statics (C++11 magic statics).
#pragma once
#include <cstddef>

namespace phyriad::voyager::paths {

// Max buffer any path accessor writes into, and the cap used by the internal caches.
inline constexpr std::size_t kMaxPath = 512u;

// How many directory levels above the executable are searched for the marker.
// The deepest real layout is <root>/build/brain/phyriager_brain.exe (2 levels), so 8 is
// slack for out-of-tree and installed layouts without ever walking off a drive.
inline constexpr int kMaxWalkUp = 8;

// The project root, resolved once on first call (see the order above). Never nullptr,
// never with a trailing separator.
const char* root() noexcept;

// False when root() fell back to the CWD because the marker was not found. Callers that
// are about to read a data file SHOULD report this rather than fail obscurely later.
bool root_resolved() noexcept;

// Join root() with `relative` into `out` (forward slashes). Returns `out`, always
// NUL-terminated; truncates rather than overflowing.
const char* join(char* out, std::size_t cap, const char* relative) noexcept;

// The four standard directories. Each returns its environment override when set and
// non-empty, otherwise the derived default. Resolved once; never nullptr.
const char* data_dir()      noexcept;  // $PHYRIAGER_DATA_DIR      | <root>/brain/data
const char* state_dir()     noexcept;  // $PHYRIAGER_STATE_DIR     | <root>/state
const char* telemetry_dir() noexcept;  // $PHYRIAGER_TELEMETRY_DIR | <root>/telemetry
const char* fixtures_dir()  noexcept;  // $PHYRIAGER_FIXTURES_DIR  | <root>/brain/tests/fixtures

// Build a path to a versioned data file: <data_dir()>/<stem>_<version>.json
// e.g. data_file(buf, cap, "block_table") -> ".../brain/data/block_table_26.2.json".
// The version comes from kDataVersion below — the ONE place the game version is written.
const char* data_file(char* out, std::size_t cap, const char* stem) noexcept;

// ── inline convenience (call sites that need a `const char*` in an expression) ──
// Both return a pointer into a small ROTATING set of static buffers: the value stays valid
// until kTempSlots further calls to either function, then it is reused. Use them for reads
// that consume the string immediately (test paths, one-shot config lookups). For anything
// stored beyond that, pass your own buffer to join()/data_file() instead.
inline constexpr int kTempSlots = 8;
const char* temp_data_file(const char* stem) noexcept;      // <data_dir>/<stem>_<version>.json
const char* temp_fixture(const char* relative) noexcept;    // <fixtures_dir>/<relative>

// ── the data version: ONE place, and it is NOT the game version ──────────────────
// This is the version of the HARVESTED DATA TABLES in data_dir(), which is not the same
// thing as the version of the game being played. As of 2026-08-02 the game target moved to
// 26.2 but the tables on disk are still the 26.1.2 harvest; SERVERBOT phase P2 re-runs the
// extractors and flips this ONE constant.
//
// Why it is centralised: SERVERBOT risk DR1. `block_id`/`item_id` are INDICES into these
// tables, so a brain holding one version's tables against another version's world mines the
// wrong block, crafts the wrong item, and reports success — every layer stays internally
// consistent, so nothing detects it. The mitigation DR1 requires is a hard startup refusal
// when this version does not match the connected server's; centralising the string here is
// the precondition for that check, not the check itself. Do NOT read this as the game version.
#define PHYRIAGER_DATA_VERSION "26.1.2"

// Same value, for runtime use (formatting, comparisons, the future DR1 assertion).
inline constexpr const char* kDataVersion = PHYRIAGER_DATA_VERSION;

}  // namespace phyriad::voyager::paths

// Made with my soul - Swately <3
