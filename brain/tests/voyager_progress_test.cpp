// brain/tests/voyager_progress_test.cpp
// S2 gates — ProgressReader unit tests, driven against the REAL captured save fixtures
// (SAVE_READBACK_SCHEMA.md; brain/tests/fixtures/fixture_{advancements,stats}_0b0c5cc9.json).
//
// Hand-counted expectations (verified by grep over the real fixture before writing this file —
// see the P1 recon note in SAVE_READBACK_SCHEMA.md §3 for the source table):
//   - 120 total advancement-file entries (`"criteria": {` occurs exactly 120 times) + a sibling
//     "DataVersion" key.
//   - 114 of those 120 are minecraft:recipes/* (filtered out); exactly 6 are real advancements.
//   - Of the 6 real advancements, 5 are done:true (story/root, story/mine_stone,
//     story/upgrade_tools, adventure/root, adventure/sleep_in_bed) and exactly 1 is done:false
//     (adventure/adventuring_time, with 10 biome criteria present).
//   - So: visible done_count == 5, and exactly one multi-criterion (>1 criteria) non-recipe
//     advancement exists: adventure/adventuring_time, done=false, 10/10 criteria.
//   - Stats fixture: minecraft:custom.minecraft:deaths == 8; minecraft:killed_by has exactly one
//     entry, minecraft:husk -> 1 (the COMPOSITE death truth: 8 total, only 1 mob-attributed).
//
// No Ollama, no SHM, no Minecraft — pure file I/O over real fixtures + one runtime-generated
// truncated copy for the torn-file gate.
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/ProgressReader.hpp"

#include <cstdio>
#include <cstring>
#include <type_traits>

using namespace phyriad::voyager;

// ── D-8 compile-time POD assertions (redundant with the header's own static_asserts; kept here
// too so a POD regression fails loudly from the test that actually exercises the type). ─────────
static_assert(std::is_standard_layout_v<AdvancementCriteriaProgress>, "D-8");
static_assert(std::is_standard_layout_v<KilledByEntry>,               "D-8");
static_assert(std::is_standard_layout_v<ProgressSnapshot>,            "D-8");

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

const char* kAdvFixture   = paths::temp_fixture("fixture_advancements_0b0c5cc9.json");
const char* kStatsFixture = paths::temp_fixture("fixture_stats_0b0c5cc9.json");
const char* kTornPath     = paths::temp_fixture("_tmp_torn_advancements.json");

bool snapshot_has_done_id(const ProgressSnapshot& s, const char* id) {
    for (std::uint16_t i = 0u; i < s.done_count; ++i)
        if (std::strcmp(s.done_ids[i], id) == 0) return true;
    return false;
}

} // namespace

// ── (1) real advancements fixture: counts + filter rule + the partial example ───────────────────
static void test_1_parse_real_advancements() {
    std::puts("--- 1: parse the real advancements fixture (+ recipes/ filter, + partial example) ---");
    ProgressReader r;
    r.set_paths(kAdvFixture, kStatsFixture);
    const ProgressPollStatus st = r.poll(1000u);
    check(st == ProgressPollStatus::Fresh, "1: first poll on a fresh reader returns Fresh");

    const ProgressSnapshot& snap = r.snapshot();
    std::printf("  done_count=%u n_partial=%u adv_version=%u\n",
                snap.done_count, snap.n_partial, snap.advancements_data_version);

    check(snap.done_count == 5u, "1a: visible (non-recipe) done_count == 5 (hand-counted)");
    check(snap.advancements_data_version == 4790u, "1b: advancements DataVersion == 4790");

    check(snapshot_has_done_id(snap, "minecraft:story/root"),           "1c: story/root present");
    check(snapshot_has_done_id(snap, "minecraft:story/mine_stone"),     "1d: story/mine_stone present");
    check(snapshot_has_done_id(snap, "minecraft:story/upgrade_tools"),  "1e: story/upgrade_tools present");
    check(snapshot_has_done_id(snap, "minecraft:adventure/root"),       "1f: adventure/root present");
    check(snapshot_has_done_id(snap, "minecraft:adventure/sleep_in_bed"), "1g: adventure/sleep_in_bed present");
    // The partial one must NOT appear in done_ids (done:false), and NO recipes/ id must ever appear.
    check(!snapshot_has_done_id(snap, "minecraft:adventure/adventuring_time"),
          "1h: the partial advancement is NOT in done_ids");
    for (std::uint16_t i = 0u; i < snap.done_count; ++i)
        check(std::strncmp(snap.done_ids[i], "minecraft:recipes/", 19) != 0,
              "1i: no recipes/-prefixed id ever appears in done_ids");

    check(snap.n_partial == 1u, "1j: exactly one multi-criterion non-recipe advancement");
    if (snap.n_partial >= 1u) {
        const AdvancementCriteriaProgress& p = snap.partials[0];
        std::printf("  partial[0]: id=%s done=%d done_criteria=%u total_known=%u\n",
                    p.id, static_cast<int>(p.done), p.done_criteria_count, p.total_criteria_known);
        check(std::strcmp(p.id, "minecraft:adventure/adventuring_time") == 0,
              "1k: partial id == adventure/adventuring_time");
        check(p.done == false,                "1l: adventuring_time reports done=false");
        check(p.done_criteria_count == 10u,    "1m: adventuring_time reports 10 criteria met");
        check(p.total_criteria_known == 10u,   "1n: adventuring_time total_criteria_known == 10");
    }
}

// ── (2) real stats fixture: composite death truth ────────────────────────────────────────────────
static void test_2_parse_real_stats() {
    std::puts("--- 2: parse the real stats fixture (composite death truth) ---");
    ProgressReader r;
    r.set_paths(kAdvFixture, kStatsFixture);
    const ProgressPollStatus st = r.poll(2000u);
    check(st == ProgressPollStatus::Fresh, "2: first poll on a fresh reader returns Fresh");

    const ProgressSnapshot& snap = r.snapshot();
    std::printf("  deaths_total=%u killed_by_count=%u stats_version=%u\n",
                snap.deaths_total, snap.killed_by_count, snap.stats_data_version);

    check(snap.deaths_total == 8u,          "2a: deaths_total == 8 (the TOTAL, not killed_by-only)");
    check(snap.stats_data_version == 4790u, "2b: stats DataVersion == 4790");
    check(snap.killed_by_count == 1u,       "2c: killed_by has exactly 1 attributed entry (partial)");
    bool found_husk = false;
    for (std::uint16_t i = 0u; i < snap.killed_by_count; ++i) {
        if (std::strcmp(snap.killed_by[i].mob, "minecraft:husk") == 0 && snap.killed_by[i].count == 1u)
            found_husk = true;
    }
    check(found_husk, "2d: killed_by contains minecraft:husk == 1");
    check(snap.killed_by_count < snap.deaths_total,
          "2e: killed_by is a PARTIAL breakdown (1 < 8) — never the exhaustive death log");
}

// ── (3) torn file: a truncated copy must retain the last good snapshot ──────────────────────────
static void test_3_torn_file_keeps_last_good() {
    std::puts("--- 3: torn advancements file -> TornRetry, last-good snapshot retained ---");

    // First: a real, successful poll establishes a known-good snapshot to protect.
    ProgressReader r;
    r.set_paths(kAdvFixture, kStatsFixture);
    const ProgressPollStatus good_st = r.poll(0u);
    check(good_st == ProgressPollStatus::Fresh, "3 precondition: initial real poll is Fresh");
    const ProgressSnapshot good_copy = r.snapshot();
    check(good_copy.done_count == 5u, "3 precondition: good snapshot has done_count == 5");

    // Build a torn copy of the real advancements file: any strict prefix of a valid file is
    // guaranteed incomplete (the top-level '{' opened at byte 0 never gets its matching '}').
    {
        std::FILE* src = std::fopen(kAdvFixture, "rb");
        check(src != nullptr, "3 setup: real advancements fixture opens for reading");
        if (src) {
            static char buf[32 * 1024];
            const std::size_t n = std::fread(buf, 1u, sizeof(buf), src);
            std::fclose(src);
            check(n > 8000u, "3 setup: real fixture is bigger than the truncation point (sanity)");
            std::FILE* dst = std::fopen(kTornPath, "wb");
            check(dst != nullptr, "3 setup: torn scratch file opens for writing");
            if (dst) {
                std::fwrite(buf, 1u, 8000u, dst);   // first 8000 of ~18432 bytes — mid-object cut
                std::fclose(dst);
            }
        }
    }

    // Repoint at the torn file (stats stays the real, valid fixture). Advance now_ms past the
    // throttle floor so this is a genuine second real read, not a throttled Unchanged.
    r.set_paths(kTornPath, kStatsFixture);
    const ProgressPollStatus torn_st = r.poll(ProgressReader::kMinPollIntervalMs);
    std::printf("  torn poll status = %d\n", static_cast<int>(torn_st));
    check(torn_st == ProgressPollStatus::TornRetry, "3a: torn content reports TornRetry");

    const ProgressSnapshot& after = r.snapshot();
    check(after.done_count == good_copy.done_count,
          "3b: done_count unchanged after a torn read (last-good retained)");
    check(after.deaths_total == good_copy.deaths_total,
          "3c: deaths_total unchanged after a torn read (last-good retained)");
    check(after.n_partial == good_copy.n_partial,
          "3d: n_partial unchanged after a torn read (last-good retained)");
    check(snapshot_has_done_id(after, "minecraft:story/root"),
          "3e: previously-known done id still present after a torn read");

    std::remove(kTornPath);   // best-effort cleanup of the runtime scratch file
}

// ── (4) missing file: no crash, empty snapshot ───────────────────────────────────────────────────
static void test_4_missing_file() {
    std::puts("--- 4: missing files -> MissingFile, empty snapshot, no crash ---");
    ProgressReader r;
    r.set_paths(paths::temp_fixture("does_not_exist_advancements.json"),
                paths::temp_fixture("does_not_exist_stats.json"));
    const ProgressPollStatus st = r.poll(0u);
    check(st == ProgressPollStatus::MissingFile, "4a: nonexistent paths report MissingFile");

    const ProgressSnapshot& snap = r.snapshot();
    check(snap.done_count == 0u,     "4b: empty snapshot: done_count == 0");
    check(snap.n_partial == 0u,      "4c: empty snapshot: n_partial == 0");
    check(snap.deaths_total == 0u,   "4d: empty snapshot: deaths_total == 0");
    check(snap.killed_by_count == 0u,"4e: empty snapshot: killed_by_count == 0");
}

// ── (5) throttle: two poll() calls 0 ms apart must hit the disk exactly once ────────────────────
static void test_5_throttle() {
    std::puts("--- 5: throttle — two poll() calls 0 ms apart hit the disk once ---");
    ProgressReader r;
    r.set_paths(kAdvFixture, kStatsFixture);

    const ProgressPollStatus st1 = r.poll(5000u);
    check(st1 == ProgressPollStatus::Fresh, "5a: first poll (fresh reader) performs a real read");
    check(r.real_read_count() == 1u, "5b: real_read_count == 1 after the first poll");

    const ProgressPollStatus st2 = r.poll(5000u);   // 0 ms later — must be throttled
    std::printf("  real_read_count after 2 polls 0ms apart = %u\n", r.real_read_count());
    check(st2 == ProgressPollStatus::Unchanged, "5c: throttled second poll reports Unchanged");
    check(r.real_read_count() == 1u, "5d: real_read_count STILL == 1 (throttle held; disk hit once)");

    const ProgressPollStatus st3 = r.poll(5000u + ProgressReader::kMinPollIntervalMs);
    check(st3 == ProgressPollStatus::Unchanged,
          "5e: identical content past the throttle window reports Unchanged (not Fresh)");
    check(r.real_read_count() == 2u, "5f: real_read_count == 2 once the throttle window elapses");
}

int main() {
    std::puts("=== voyager_progress_test (S2 — ProgressReader: save read-back) ===");

    test_1_parse_real_advancements();
    test_2_parse_real_stats();
    test_3_torn_file_keeps_last_good();
    test_4_missing_file();
    test_5_throttle();

    if (failures == 0) { std::puts("\nvoyager_progress_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_progress_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
