// brain/tests/voyager_eventlog_test.cpp
// EventLog wave-1 telemetry surface — unit tests for the NEW emission kinds + the plan dedupe +
// the extended (back-compatible) death form. Emission-only: the call-site wiring lands in a later
// wave, so these tests drive EventLog directly and read the on-disk JSONL back.
//
// Covers:
//   T1  every NEW kind (run/inv/act/env/sense/cmd/goal/combat/recov/nav/ent/sfx) emits ONE line that
//       is structurally valid JSON (a mini balanced-brace/string validator) and carries its pinned
//       key + payload fields.
//   T2  free-text escaping — a why with a quote/backslash/newline stays valid JSON (escaped, bounded).
//   T3  optional fields — env omits `biome` at the kNoBiome sentinel and emits it otherwise; sfx omits
//       x,z without a position and emits them with one.
//   T4  bounded arrays — inv snapshot caps at kInvSnapMax(40) pairs; goal alt caps at kGoalAltMax(3).
//   T5  plan DEDUPE — an identical consecutive plan is NOT re-emitted; a `have` change re-emits; a
//       `method`-only change is deduped (method is NOT in the key, per the pinned contract); a digest
//       change re-emits. Verified by the emitted "plan" line count.
//   T6  death back-compat — the OLD 2-arg call still compiles + emits the pinned base d={cause}; the
//       extended call adds {hp,src,dim,tod,food}.
//
// No MockWorld, no SHM, no Ollama, no Minecraft — pure logger I/O over a temp telemetry dir.
#include "voyager/EventLog.hpp"

#include <cstdint>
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

// Point the logger at a chosen directory for the next open() (portable env set).
void set_telemetry_dir(const char* dir) {
#ifdef _WIN32
    _putenv_s("PHYRIAGER_TELEMETRY_DIR", dir);
#else
    setenv("PHYRIAGER_TELEMETRY_DIR", dir, 1);
#endif
}

// Read a whole (small) file into buf; returns the byte count (NUL-terminated).
std::size_t read_file(const char* path, char* buf, std::size_t cap) {
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return 0u;
    const std::size_t n = std::fread(buf, 1u, cap - 1u, f);
    std::fclose(f);
    buf[n] = '\0';
    return n;
}

bool contains(const char* hay, const char* needle) { return std::strstr(hay, needle) != nullptr; }

int count_occurrences(const char* hay, const char* needle) {
    int c = 0; const char* p = hay; const std::size_t nl = std::strlen(needle);
    while ((p = std::strstr(p, needle)) != nullptr) { ++c; p += nl; }
    return c;
}

// Structural JSON validator (mini): balanced {}/[] outside strings, strings terminated, escapes
// honoured. Catches the failure class this surface risks — an unescaped quote or a truncation that
// breaks the object shape. Not a full value parser; a bracket/quote well-formedness gate.
bool json_wellformed(const char* s, std::size_t len) {
    int depth = 0; bool in_str = false; bool esc = false; bool any = false;
    for (std::size_t i = 0; i < len; ++i) {
        const char c = s[i];
        if (c == '\n' || c == '\r') continue;
        if (in_str) {
            if (esc)            esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"')  in_str = false;
        } else {
            if      (c == '"')                 in_str = true;
            else if (c == '{' || c == '[')   { ++depth; any = true; }
            else if (c == '}' || c == ']')   { if (--depth < 0) return false; }
        }
    }
    return any && depth == 0 && !in_str && !esc;
}

// Every non-empty line in buf is structurally valid JSON.
bool all_lines_wellformed(const char* buf) {
    const char* line = buf;
    while (*line) {
        const char* nl = std::strchr(line, '\n');
        const std::size_t len = nl ? static_cast<std::size_t>(nl - line) : std::strlen(line);
        if (len > 0u && !json_wellformed(line, len)) {
            std::fprintf(stderr, "  malformed line: %.*s\n", static_cast<int>(len), line);
            return false;
        }
        if (!nl) break;
        line = nl + 1;
    }
    return true;
}

constexpr std::size_t kBuf = 256u * 1024u;
char g_buf[kBuf];
} // namespace

int main() {
    std::puts("=== voyager_eventlog_test (wave-1 telemetry surface: new kinds + plan dedupe + death) ===");

    namespace fs = std::filesystem;
    const fs::path base = fs::temp_directory_path() / "phyriager_eventlog_test";
    std::error_code ec; fs::remove_all(base, ec);   // start from a clean slate

    // ── T1/T2/T3: one line per new kind, valid JSON, fields present, escaping + optionals. ──
    {
        const std::string dir = (base / "all").string();
        set_telemetry_dir(dir.c_str());
        EventLog log;
        check(log.open(), "T1a: open() the telemetry log in a temp dir");
        char path[600]; std::snprintf(path, sizeof(path), "%s", log.path());
        check(log.is_open() && path[0] != '\0', "T1b: is_open() and path() are populated");

        log.run(0u, "abc1234", "http://127.0.0.1:11434/api/chat",
                "http://127.0.0.1:11500/api/chat", "world_seed42", "flags: dead-llm,mock");
        log.inv_delta(100u, 262u, 3, 27);                          // cobblestone +3 -> 27
        const EventLog::InvPair snap2[] = { {320u, 1}, {1245u, 2} };
        log.inv_snapshot(101u, snap2, 2u);
        // T2: free text with a quote, a backslash and a newline must survive as valid JSON.
        log.act(102u, "craft", 1255u, false, "no table: boxed \"1-wide\" shaft \\ here\nretry", 4u);
        log.env(103u, 13000u, 15u, 7u, 1u, true, 0, 20.0f, 18);    // no biome -> omitted (T3)
        log.env(104u, 6000u, 4u, 0u, 0u, false, -1, 6.0f, 8, 5u);  // biome present (T3)
        log.sense(105u, 0.250f, 12u, 3u, 45u, 900u);
        log.cmd(106u, 0.500f, 0.125f, true, 0.031f, 0.750f, 7u, "Crafting item #1255");
        const EventLog::GoalAlt g2[] = { {201u, 1.0f}, {202u, 2.0f} };
        log.goal(107u, 42u, "spare pickaxe (min_count=2)", 3u, g2, 2u);
        log.combat(108u, "dmg", 0u, 77u, 4.0f);
        log.recov(109u, "dig_out", 2u, true);
        log.nav(110u, 8u, 3u, true, false);
        log.ent(111u, 1u, 5001u, 1.50f, 64.00f, -12.25f);
        log.sfx(112u, "Cow says moo");                             // no pos (T3)
        log.sfx(113u, "Explosion", true, 10.50f, -3.25f);          // pos (T3)
        log.close();

        const std::size_t n = read_file(path, g_buf, kBuf);
        check(n > 0u, "T1c: the log file read back non-empty");
        check(all_lines_wellformed(g_buf), "T1d: EVERY emitted line is structurally valid JSON");

        check(contains(g_buf, "\"k\":\"run\"") && contains(g_buf, "\"commit\":\"abc1234\"") &&
              contains(g_buf, "\"ep\":\"http://127.0.0.1:11434/api/chat\"") &&
              contains(g_buf, "\"vlm\":\"http://127.0.0.1:11500/api/chat\"") &&
              contains(g_buf, "\"world\":\"world_seed42\""),
              "T1e: run header carries commit/ep/vlm/world/note");
        check(contains(g_buf, "\"k\":\"inv\"") && contains(g_buf, "\"item\":262,\"d\":3,\"n\":27"),
              "T1f: inv delta carries item/d/n");
        check(contains(g_buf, "\"snap\":1,\"items\":[[320,1],[1245,2]]"),
              "T1g: inv snapshot is a bounded [[item,n],...] array");
        check(contains(g_buf, "\"k\":\"act\"") && contains(g_buf, "\"act\":\"craft\"") &&
              contains(g_buf, "\"item\":1255,\"ok\":0") && contains(g_buf, "\"tries\":4"),
              "T1h: act carries act/item/ok/why/tries");
        check(contains(g_buf, "\\\"1-wide\\\"") && contains(g_buf, "\\\\ here\\nretry"),
              "T2:  free-text why is JSON-escaped (quote/backslash/newline) and still valid");
        check(contains(g_buf, "\"k\":\"sense\"") &&
              contains(g_buf, "\"fan\":0.250,\"walk\":12,\"seen\":3,\"fage\":45,\"lage\":900"),
              "T1i: sense carries fan/walk/seen/fage/lage");
        check(contains(g_buf, "\"k\":\"cmd\"") && contains(g_buf, "\"aps\":0.500,\"ups\":0.125,\"mv\":1") &&
              contains(g_buf, "\"pd\":7,\"say\":\"Crafting item #1255\""),
              "T1j: cmd carries aps/ups/mv/yvar/cps/pd/say");
        check(contains(g_buf, "\"k\":\"goal\"") && contains(g_buf, "\"goal\":42") &&
              contains(g_buf, "\"stag\":3,\"alt\":[[201,1.0],[202,2.0]]"),
              "T1k: goal carries goal/why/stag/alt array");
        check(contains(g_buf, "\"k\":\"combat\"") && contains(g_buf, "\"ev\":\"dmg\",\"src\":0,\"tgt\":77,\"amt\":4.0"),
              "T1l: combat carries ev/src/tgt/amt");
        check(contains(g_buf, "\"k\":\"recov\"") && contains(g_buf, "\"man\":\"dig_out\",\"esc\":2,\"ok\":1"),
              "T1m: recov carries man/esc/ok");
        check(contains(g_buf, "\"k\":\"nav\"") && contains(g_buf, "\"pl\":8,\"obs\":3,\"dig\":1,\"ok\":0"),
              "T1n: nav carries pl/obs/dig/ok");
        check(contains(g_buf, "\"k\":\"ent\"") && contains(g_buf, "\"cat\":1,\"id\":5001,\"x\":1.50,\"y\":64.00,\"z\":-12.25"),
              "T1o: ent carries cat/id/x/y/z");

        // T3: env biome optional (omitted then present).
        check(contains(g_buf, "\"tod\":13000,\"sky\":15,\"bl\":7,\"wx\":1,\"sees\":1,\"dim\":0,\"hp\":20.0,\"food\":18}"),
              "T3a: env omits `biome` at the kNoBiome sentinel");
        check(contains(g_buf, "\"tod\":6000,") && contains(g_buf, "\"food\":8,\"biome\":5}"),
              "T3b: env emits `biome` when provided");
        // T3: sfx position optional.
        check(contains(g_buf, "\"sub\":\"Cow says moo\"}"),
              "T3c: sfx omits x,z without a position");
        check(contains(g_buf, "\"sub\":\"Explosion\",\"x\":10.50,\"z\":-3.25}"),
              "T3d: sfx emits x,z with a position");
    }

    // ── T4: bounded arrays (inv snapshot ≤40, goal alt ≤3). ──
    {
        const std::string dir = (base / "bounds").string();
        set_telemetry_dir(dir.c_str());
        EventLog log;
        check(log.open(), "T4a: open() the bounds log");
        char path[600]; std::snprintf(path, sizeof(path), "%s", log.path());

        EventLog::InvPair many[45];
        for (int i = 0; i < 45; ++i) { many[i].item = static_cast<std::uint32_t>(1000 + i); many[i].n = i; }
        log.inv_snapshot(1u, many, 45u);   // 45 requested -> 40 emitted
        EventLog::GoalAlt alts[5];
        for (int i = 0; i < 5; ++i) { alts[i].goal = static_cast<std::uint32_t>(200 + i); alts[i].cost = static_cast<float>(i); }
        log.goal(2u, 9u, "rotate", 0u, alts, 5u);  // 5 requested -> 3 emitted
        log.close();

        const std::size_t n = read_file(path, g_buf, kBuf);
        check(n > 0u && all_lines_wellformed(g_buf), "T4b: bounds log lines are valid JSON");
        check(contains(g_buf, "[1000,0]") && contains(g_buf, "[1039,39]") && !contains(g_buf, "[1040,40]"),
              "T4c: inv snapshot capped at kInvSnapMax(40) pairs (41st dropped)");
        check(contains(g_buf, "[200,0.0]") && contains(g_buf, "[202,2.0]") && !contains(g_buf, "[203,3.0]"),
              "T4d: goal alt capped at kGoalAltMax(3) pairs (4th dropped)");
        check(EventLog::kInvSnapMax == 40u && EventLog::kGoalAltMax == 3u,
              "T4e: the caps are the pinned values");
    }

    // ── T5: plan DEDUPE (identical no-reemit; have-change re-emit; method-only dedup; digest re-emit). ──
    {
        const std::string dir = (base / "dedupe").string();
        set_telemetry_dir(dir.c_str());
        EventLog log;
        check(log.open(), "T5a: open() the dedupe log");
        char path[600]; std::snprintf(path, sizeof(path), "%s", log.path());

        log.plan(1u, 1u, "Mine", 10u, "mine", 3u, 0u, "d1");   // (1) emit
        log.plan(2u, 1u, "Mine", 10u, "mine", 3u, 0u, "d1");   //     dedup (identical)
        log.plan(3u, 1u, "Mine", 10u, "mine", 3u, 0u, "d1");   //     dedup (identical)
        log.plan(4u, 1u, "Mine", 10u, "mine", 3u, 1u, "d1");   // (2) emit (have 0->1)
        log.plan(5u, 1u, "Mine", 10u, "mine", 3u, 1u, "d1");   //     dedup (identical)
        log.plan(6u, 1u, "Mine", 10u, "mine2", 3u, 1u, "d1");  //     dedup (method-only; NOT in key)
        log.plan(7u, 1u, "Mine", 10u, "mine", 3u, 1u, "d2");   // (3) emit (digest d1->d2)
        log.close();

        const std::size_t n = read_file(path, g_buf, kBuf);
        check(n > 0u && all_lines_wellformed(g_buf), "T5b: dedupe log lines are valid JSON");
        check(count_occurrences(g_buf, "\"k\":\"plan\"") == 3,
              "T5c: exactly 3 plan lines emitted from 7 calls (dedupe collapsed the repeats)");
        check(count_occurrences(g_buf, "\"have\":0") == 1 && count_occurrences(g_buf, "\"have\":1") == 2,
              "T5d: a `have` change re-emits (have:0 once, have:1 twice)");
        check(contains(g_buf, "\"digest\":\"d1\"") && contains(g_buf, "\"digest\":\"d2\""),
              "T5e: a `digest` change re-emits (both d1 and d2 present)");
        check(!contains(g_buf, "mine2"),
              "T5f: a `method`-only change is deduped (mine2 never written — method is NOT in the key)");
    }

    // ── T6: death back-compat (old 2-arg call compiles + emits base; extended call adds context). ──
    {
        const std::string dir = (base / "death").string();
        set_telemetry_dir(dir.c_str());
        EventLog log;
        check(log.open(), "T6a: open() the death log");
        char path[600]; std::snprintf(path, sizeof(path), "%s", log.path());

        log.death(500u, "fall");                                  // OLD signature — must still compile
        log.death(600u, "lava", 7.5f, 42u, -1, 13000u, 8);        // extended context
        log.close();

        const std::size_t n = read_file(path, g_buf, kBuf);
        check(n > 0u && all_lines_wellformed(g_buf), "T6b: death log lines are valid JSON");
        check(contains(g_buf, "\"k\":\"death\",\"d\":{\"cause\":\"fall\"}}"),
              "T6c: the OLD 2-arg death emits the pinned base d={cause} byte-for-byte");
        check(contains(g_buf, "\"cause\":\"lava\",\"hp\":7.5,\"src\":42,\"dim\":-1,\"tod\":13000,\"food\":8}"),
              "T6d: the extended death adds {hp,src,dim,tod,food}");
    }

    fs::remove_all(base, ec);

    if (failures == 0) { std::puts("\nvoyager_eventlog_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_eventlog_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
