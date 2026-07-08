// brain/tests/voyager_lessons_test.cpp
// P7 (ADVANCEMENT_GRAPH plan S8) gates for the Lessons store (see Lessons.hpp for the design
// contract). No Ollama, no MockWorld, no Minecraft — pure logic over Lessons/LessonRow/
// LessonCounter + the standalone compose_lessons_block() injection helper.
//
// Gates covered (per the P7 plan-phase table + S8 validation bullets):
//   T1 — load(): a fixture with valid rows + an evidence-less (and a malformed) row -> the bad
//        rows are REJECTED and counted; the valid rows load.
//   T2 — derive_measured(): a seeded counter set emits "dont" for a high-fail-rate primitive
//        (Mine in desert: 5/5 fail), "do" for a high-success one, and NOTHING for below-threshold
//        / ambiguous-band counters.
//   T3 — top_k(): bounded (never > k) even with an overfull store (forces eviction), exact ctx
//        match preferred over routine-prefix match, most-recently-added first within each pass.
//   T4 — append_to_file() + load() round-trips a row byte-for-field, including multi-evidence and
//        text needing JSON escaping.
//   T5 — compose_lessons_block(): the bounded "lessons: ..." digest block — present, <= 512
//        chars, whole-entries-only truncation, empty-ctx returns 0/"".
#include "voyager/Lessons.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

LessonRow make_row(const char* ctx, LessonVerdict v, const char* text,
                    const char* ev_run, std::uint64_t ev_t,
                    LessonAuthor a, LessonStatus st, std::uint64_t created,
                    const char* ev_run2 = nullptr, std::uint64_t ev_t2 = 0) {
    LessonRow r{};
    std::strncpy(r.ctx, ctx, sizeof(r.ctx) - 1);
    r.verdict = v;
    std::strncpy(r.text, text, sizeof(r.text) - 1);
    std::strncpy(r.evidence[0].run, ev_run, sizeof(r.evidence[0].run) - 1);
    r.evidence[0].t = ev_t;
    r.evidence_count = 1;
    if (ev_run2) {
        std::strncpy(r.evidence[1].run, ev_run2, sizeof(r.evidence[1].run) - 1);
        r.evidence[1].t = ev_t2;
        r.evidence_count = 2;
    }
    r.author = a;
    r.status = st;
    r.created = created;
    return r;
}

void write_lines(const char* path, const char* const* lines, std::size_t n) {
    std::FILE* f = std::fopen(path, "wb");
    if (!f) { std::fprintf(stderr, "cannot write fixture %s\n", path); return; }
    for (std::size_t i = 0; i < n; ++i) std::fprintf(f, "%s\n", lines[i]);
    std::fclose(f);
}
} // namespace

int main() {
    std::puts("=== voyager_lessons_test (P7 / ADVANCEMENT_GRAPH S8 lessons store) ===");

    // ── T1 — load(): evidence-less + malformed rows REJECTED and counted; valid rows load. ────
    {
        const char* path = "voyager_lessons_test_t1_fixture.jsonl";
        const char* lines[] = {
            R"({"ctx":"mine|desert|branch_mine","verdict":"do","text":"stay above y40 for shade","evidence":[{"run":"events_a.jsonl","t":10}],"author":"tier2","status":"proposed","created":10})",
            R"({"ctx":"mine|desert|branch_mine","verdict":"dont","text":"do not surface-mine at noon","evidence":[{"run":"events_a.jsonl","t":20}],"author":"tier2","status":"proposed","created":20})",
            R"({"ctx":"explore|jungle|canopy","verdict":"param","text":"torch every 8 blocks","evidence":[{"run":"events_b.jsonl","t":30}],"author":"measured","status":"measured","created":30})",
            // REJECT 1: evidence-less (the honesty gate).
            R"({"ctx":"hunt|plains|night","verdict":"do","text":"no evidence for this","evidence":[],"author":"tier2","status":"proposed","created":40})",
            // REJECT 2: malformed (no ctx key at all).
            R"({"verdict":"do","text":"missing ctx entirely","evidence":[{"run":"x","t":1}]})",
        };
        write_lines(path, lines, sizeof(lines) / sizeof(lines[0]));

        Lessons store;
        const Lessons::LoadStats st = store.load(path);
        std::printf("  T1 load: loaded=%zu rejected=%zu count()=%zu\n",
                    st.loaded, st.rejected, store.count());
        check(st.loaded == 3, "T1a: 3 valid rows loaded");
        check(st.rejected == 2, "T1b: evidence-less + malformed rows rejected and counted");
        check(store.count() == 3, "T1c: store holds exactly the 3 accepted rows");

        std::filesystem::remove(path);
    }

    // ── T2 — derive_measured(): thresholds (kMeasuredMinSamples=5, kFailRateDontThreshold=0.8, ─
    //         kSuccessRateDoThreshold=0.9); below-threshold / ambiguous counters emit nothing.
    {
        LessonCounter counters[4] = {};
        // "Mine in desert": 5 attempts, 0 ok -> fail_rate 1.0 >= 0.8 -> "dont".
        std::strncpy(counters[0].ctx, "mine|desert|branch_mine", sizeof(counters[0].ctx) - 1);
        counters[0].attempts = 5; counters[0].failures = 5;
        std::strncpy(counters[0].evidence_run, "events_c.jsonl", sizeof(counters[0].evidence_run) - 1);
        counters[0].evidence_t = 100;

        // Below the sample floor (n=3 < 5) -> silent regardless of fail rate.
        std::strncpy(counters[1].ctx, "mine|desert|shaft", sizeof(counters[1].ctx) - 1);
        counters[1].attempts = 3; counters[1].failures = 3;
        std::strncpy(counters[1].evidence_run, "events_c.jsonl", sizeof(counters[1].evidence_run) - 1);
        counters[1].evidence_t = 110;

        // High success: fail_rate 0.1 <= (1-0.9) -> "do".
        std::strncpy(counters[2].ctx, "hunt|plains|day", sizeof(counters[2].ctx) - 1);
        counters[2].attempts = 10; counters[2].failures = 1;
        std::strncpy(counters[2].evidence_run, "events_c.jsonl", sizeof(counters[2].evidence_run) - 1);
        counters[2].evidence_t = 120;

        // Ambiguous band (fail_rate 0.5, n>=5) -> silent.
        std::strncpy(counters[3].ctx, "hunt|plains|dusk", sizeof(counters[3].ctx) - 1);
        counters[3].attempts = 6; counters[3].failures = 3;
        std::strncpy(counters[3].evidence_run, "events_c.jsonl", sizeof(counters[3].evidence_run) - 1);
        counters[3].evidence_t = 130;

        LessonRow out[8]{};
        const std::size_t n = Lessons::derive_measured(counters, 4, out, 8, /*created_tick=*/500);
        std::printf("  T2 derive_measured emitted n=%zu\n", n);
        check(n == 2, "T2a: exactly 2 lessons derived (the below-threshold + ambiguous ones are silent)");

        bool saw_dont = false, saw_do = false;
        for (std::size_t i = 0; i < n; ++i) {
            check(out[i].evidence_count == 1, "T2b: derived row carries exactly the caller's evidence ref");
            check(out[i].status == LessonStatus::Measured && out[i].author == LessonAuthor::Measured,
                  "T2c: derived rows are author=measured status=measured");
            check(out[i].created == 500, "T2d: derived row stamped with created_tick");
            if (std::strcmp(out[i].ctx, "mine|desert|branch_mine") == 0) {
                saw_dont = true;
                check(out[i].verdict == LessonVerdict::Dont, "T2e: 5/5 fail -> verdict dont");
                check(std::strcmp(out[i].evidence[0].run, "events_c.jsonl") == 0 && out[i].evidence[0].t == 100,
                      "T2f: dont row's evidence ref matches the counter's provenance");
            }
            if (std::strcmp(out[i].ctx, "hunt|plains|day") == 0) {
                saw_do = true;
                check(out[i].verdict == LessonVerdict::Do, "T2g: 9/10 success -> verdict do");
            }
            check(std::strcmp(out[i].ctx, "mine|desert|shaft") != 0,
                  "T2h: below-sample-floor counter never emitted");
            check(std::strcmp(out[i].ctx, "hunt|plains|dusk") != 0,
                  "T2i: ambiguous-band counter never emitted");
        }
        check(saw_dont, "T2j: the dont lesson is present");
        check(saw_do, "T2k: the do lesson is present");
    }

    // ── T3 — top_k(): bounded, overfull store, exact-before-prefix, most-recent-first. ─────────
    {
        Lessons store;
        // Fill the store to capacity with unrelated filler rows so later inserts force eviction.
        for (std::size_t i = 0; i < Lessons::kMaxLessons; ++i) {
            char text[32];
            std::snprintf(text, sizeof(text), "filler-%zu", i);
            const LessonRow filler = make_row("filler|plains|noise", LessonVerdict::Param, text,
                                               "events_d.jsonl", i, LessonAuthor::Tier2,
                                               LessonStatus::Proposed, i);
            check(store.add(filler), "T3 setup: filler row accepted");
        }
        check(store.count() == Lessons::kMaxLessons, "T3a: store filled to kMaxLessons capacity");

        // 3 exact-ctx matches (E1 oldest .. E3 newest) + 2 routine-prefix matches (P1 .. P2),
        // each insertion forcing eviction of the oldest remaining `proposed` filler.
        const LessonRow e1 = make_row("mine|desert|branch_mine", LessonVerdict::Do,   "E1", "events_e.jsonl", 1,
                                       LessonAuthor::Tier2, LessonStatus::Proposed, 1000);
        const LessonRow e2 = make_row("mine|desert|branch_mine", LessonVerdict::Dont, "E2", "events_e.jsonl", 2,
                                       LessonAuthor::Tier2, LessonStatus::Proposed, 1001);
        const LessonRow e3 = make_row("mine|desert|branch_mine", LessonVerdict::Do,   "E3", "events_e.jsonl", 3,
                                       LessonAuthor::Measured, LessonStatus::Measured, 1002);
        const LessonRow p1 = make_row("mine|jungle|shaft",  LessonVerdict::Dont, "P1", "events_e.jsonl", 4,
                                       LessonAuthor::Tier2, LessonStatus::Proposed, 1003);
        const LessonRow p2 = make_row("mine|taiga|surface", LessonVerdict::Do,   "P2", "events_e.jsonl", 5,
                                       LessonAuthor::Tier2, LessonStatus::Proposed, 1004);
        check(store.add(e1), "T3 setup: E1 accepted (evicts oldest filler)");
        check(store.add(e2), "T3 setup: E2 accepted");
        check(store.add(e3), "T3 setup: E3 accepted");
        check(store.add(p1), "T3 setup: P1 accepted");
        check(store.add(p2), "T3 setup: P2 accepted");
        check(store.count() == Lessons::kMaxLessons,
              "T3b: store stays capped at kMaxLessons after 5 more inserts (overfull -> evicted, not grown)");

        // k=1: bounded, exact match, most recent (E3).
        LessonRow out1[1]{};
        std::size_t n1 = store.top_k("mine|desert|branch_mine", out1, 1);
        check(n1 == 1, "T3c: k=1 never returns more than 1");
        check(std::strcmp(out1[0].text, "E3") == 0, "T3d: k=1 returns the most-recent exact match (E3)");

        // k=2: still exact-only (2 of the 3 exact rows exist -> both from pass 1).
        LessonRow out2[2]{};
        std::size_t n2 = store.top_k("mine|desert|branch_mine", out2, 2);
        check(n2 == 2, "T3e: k=2 returns exactly 2");
        check(std::strcmp(out2[0].text, "E3") == 0 && std::strcmp(out2[1].text, "E2") == 0,
              "T3f: exact matches come back most-recent-first (E3, E2) before any prefix match");

        // k=5: 3 exact + 2 prefix, never more than the true match count, prefix after exact.
        LessonRow out5[5]{};
        std::size_t n5 = store.top_k("mine|desert|branch_mine", out5, 5);
        check(n5 == 5, "T3g: k=5 returns all 5 relevant rows (3 exact + 2 prefix)");
        check(std::strcmp(out5[0].text, "E3") == 0 && std::strcmp(out5[1].text, "E2") == 0 &&
              std::strcmp(out5[2].text, "E1") == 0,
              "T3h: exact-match block is E3,E2,E1 (recency order), first");
        check(std::strcmp(out5[3].text, "P2") == 0 && std::strcmp(out5[4].text, "P1") == 0,
              "T3i: routine-prefix block (mine|*) is P2,P1 (recency order), after the exact block");

        // A ctx with zero matches returns 0, never garbage.
        LessonRow out0[3]{};
        std::size_t n0 = store.top_k("hunt|desert|nonexistent_situation", out0, 3);
        check(n0 == 0, "T3j: an unmatched ctx (no exact, no routine prefix) returns 0");
    }

    // ── T4 — append_to_file() + load() round-trip (multi-evidence + escaping). ─────────────────
    {
        const char* path = "voyager_lessons_test_t4_roundtrip.jsonl";
        std::filesystem::remove(path);

        const LessonRow r1 = make_row("craft|any|tool_repair", LessonVerdict::Param,
                                       "quote \" and backslash \\ and newline\nin text",
                                       "events_f.jsonl", 700, LessonAuthor::Tier2, LessonStatus::Proposed, 777,
                                       "events_g.jsonl", 701);   // 2 evidence entries
        const LessonRow r2 = make_row("build|any|scaffold", LessonVerdict::Dont, "never scaffold over lava",
                                       "events_h.jsonl", 800, LessonAuthor::Measured, LessonStatus::Measured, 888);

        check(r1.evidence_count == 2, "T4 setup: r1 carries 2 evidence entries");
        check(Lessons().append_to_file(path, r1), "T4a: append_to_file writes r1");
        check(Lessons().append_to_file(path, r2), "T4b: append_to_file appends r2 (does not clobber r1)");

        Lessons reloaded;
        const Lessons::LoadStats st = reloaded.load(path);
        std::printf("  T4 reload: loaded=%zu rejected=%zu\n", st.loaded, st.rejected);
        check(st.loaded == 2 && st.rejected == 0, "T4c: both appended rows reload cleanly");

        LessonRow got[1]{};
        check(reloaded.top_k("craft|any|tool_repair", got, 1) == 1, "T4d: r1 retrievable by exact ctx after reload");
        check(got[0].verdict == LessonVerdict::Param, "T4e: verdict round-trips");
        check(std::strcmp(got[0].text, "quote \" and backslash \\ and newline\nin text") == 0,
              "T4f: text (incl. quote/backslash/newline) round-trips byte-for-byte");
        check(got[0].evidence_count == 2, "T4g: both evidence entries round-trip");
        check(std::strcmp(got[0].evidence[0].run, "events_f.jsonl") == 0 && got[0].evidence[0].t == 700,
              "T4h: evidence[0] round-trips");
        check(std::strcmp(got[0].evidence[1].run, "events_g.jsonl") == 0 && got[0].evidence[1].t == 701,
              "T4i: evidence[1] round-trips");
        check(got[0].author == LessonAuthor::Tier2 && got[0].status == LessonStatus::Proposed,
              "T4j: author/status round-trip");
        check(got[0].created == 777, "T4k: created tick round-trips");

        std::filesystem::remove(path);
    }

    // ── T5 — compose_lessons_block(): bounded digest injection block, whole-entries-only. ──────
    {
        Lessons store;
        check(store.add(make_row("planner|biome5|survival", LessonVerdict::Do,   "keep a torch supply",
                                  "events_i.jsonl", 1, LessonAuthor::Tier2, LessonStatus::Proposed, 1)),
              "T5 setup: lesson 1 added");
        check(store.add(make_row("planner|biome5|survival", LessonVerdict::Dont, "do not mine straight down",
                                  "events_i.jsonl", 2, LessonAuthor::Measured, LessonStatus::Measured, 2)),
              "T5 setup: lesson 2 added");
        check(store.add(make_row("planner|biome5|survival", LessonVerdict::Param, "sleep before midnight",
                                  "events_i.jsonl", 3, LessonAuthor::Tier2, LessonStatus::Proposed, 3)),
              "T5 setup: lesson 3 added");

        char block[Lessons::kDigestMaxChars + 1] = {};
        const std::size_t len = compose_lessons_block(store, "planner|biome5|survival", block, sizeof(block));
        std::printf("  T5 block (%zu chars): %s\n", len, block);
        check(len > 0, "T5a: block is non-empty for a ctx with relevant lessons");
        check(len == std::strlen(block), "T5b: reported length matches the NUL-terminated string length");
        check(len <= Lessons::kDigestMaxChars, "T5c: block respects the 512-char cap");
        check(std::strncmp(block, "lessons: ", 9) == 0, "T5d: block carries the \"lessons: \" prefix");
        check(std::strstr(block, "keep a torch supply") != nullptr &&
              std::strstr(block, "do not mine straight down") != nullptr &&
              std::strstr(block, "sleep before midnight") != nullptr,
              "T5e: all 3 relevant entries are present WHOLE (kDigestTopK=4 >= 3, all fit under 512)");
        // Exact-match the full expected string (not just substrings) — catches trailing garbage
        // past the last real entry (e.g. an un-terminated scratch buffer leaking stack bytes).
        check(std::strcmp(block,
                  "lessons: param: sleep before midnight; dont: do not mine straight down; "
                  "do: keep a torch supply") == 0,
              "T5e2: block is EXACTLY the 3 entries joined, no trailing garbage after the last one");

        // No relevant lessons for this ctx -> 0 / empty string.
        char empty_block[64] = {};
        const std::size_t elen = compose_lessons_block(store, "nonexistent|ctx|key", empty_block, sizeof(empty_block));
        check(elen == 0 && empty_block[0] == '\0', "T5f: an unmatched ctx yields an empty block (caller skips it)");

        // Whole-entry truncation: a tiny out_cap must never emit a partial entry.
        Lessons tiny_store;
        check(tiny_store.add(make_row("tiny|ctx|x", LessonVerdict::Do,
                                       "this text is intentionally long enough to not fit in a tiny buffer at all",
                                       "events_j.jsonl", 1, LessonAuthor::Tier2, LessonStatus::Proposed, 1)),
              "T5 setup: tiny_store lesson added");
        char tiny_block[24] = {};   // smaller than "lessons: " + the long entry
        const std::size_t tlen = compose_lessons_block(tiny_store, "tiny|ctx|x", tiny_block, sizeof(tiny_block));
        std::printf("  T5g tiny block (%zu chars): '%s'\n", tlen, tiny_block);
        check(tlen < sizeof(tiny_block), "T5h: tiny-buffer result still NUL-terminated within out_cap");
        check(std::strstr(tiny_block, "this text is intentionally") == nullptr,
              "T5i: an entry that cannot fit whole is dropped entirely, never emitted partially");
    }

    if (failures == 0) {
        std::puts("\nvoyager_lessons_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_lessons_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
