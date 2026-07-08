// brain/src/Lessons.cpp
// P7 (S8) lessons store implementation. See Lessons.hpp for the full design contract
// (the honesty gate, the eviction policy, the digest-injection helper).
//
// This TU rolls its own small, local JSON read/write helpers (no shared JSON pillar exists in
// this codebase — verified: framework/ has no json target; EventLog.cpp / VoyagerPlannerLogic.cpp
// each do the same thing locally). The schema is small and fixed, so a generic parser would be
// overkill; these helpers are TU-private and mirror the style already established by EventLog.cpp
// (append_lit/append_escaped) and VoyagerPlannerLogic.cpp (str_append/json_esc_append/find_json_key).
#include "voyager/Lessons.hpp"

#include <cstdio>
#include <cstring>
#include <filesystem>

namespace phyriad::voyager {

// ── enum <-> string ──────────────────────────────────────────────────────────
const char* lesson_verdict_to_str(LessonVerdict v) noexcept {
    switch (v) {
        case LessonVerdict::Do:    return "do";
        case LessonVerdict::Dont:  return "dont";
        case LessonVerdict::Param: return "param";
    }
    return "do";
}
const char* lesson_author_to_str(LessonAuthor a) noexcept {
    return (a == LessonAuthor::Measured) ? "measured" : "tier2";
}
const char* lesson_status_to_str(LessonStatus s) noexcept {
    return (s == LessonStatus::Measured) ? "measured" : "proposed";
}

namespace {

[[nodiscard]] bool verdict_from_str(const char* s, LessonVerdict* out) noexcept {
    if (std::strcmp(s, "do") == 0)    { *out = LessonVerdict::Do;    return true; }
    if (std::strcmp(s, "dont") == 0)  { *out = LessonVerdict::Dont;  return true; }
    if (std::strcmp(s, "param") == 0) { *out = LessonVerdict::Param; return true; }
    return false;
}

// ── Compose-side helpers (mirrors EventLog.cpp's append_lit/append_escaped) ──────────────────

// Append a NUL-terminated literal into dst[pos..cap), truncation-safe. Returns the new cursor.
[[nodiscard]] std::size_t append_lit(char* dst, std::size_t pos, std::size_t cap,
                                      const char* s) noexcept {
    if (!s) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    return pos;
}

// Append src (NUL-terminated) into dst[pos..cap), JSON-escaping the two mandatory escapes plus
// the common control-char short forms. Never overflows dst. Returns the new cursor.
[[nodiscard]] std::size_t append_escaped(char* dst, std::size_t pos, std::size_t cap,
                                          const char* src) noexcept {
    if (!src) return pos;
    for (const char* p = src; *p; ++p) {
        const unsigned char c = static_cast<unsigned char>(*p);
        char esc[2]; std::size_t elen;
        switch (c) {
            case '"':  esc[0] = '\\'; esc[1] = '"';  elen = 2; break;
            case '\\': esc[0] = '\\'; esc[1] = '\\'; elen = 2; break;
            case '\n': esc[0] = '\\'; esc[1] = 'n';  elen = 2; break;
            case '\r': esc[0] = '\\'; esc[1] = 'r';  elen = 2; break;
            case '\t': esc[0] = '\\'; esc[1] = 't';  elen = 2; break;
            default:   esc[0] = static_cast<char>(c); elen = 1; break;
        }
        if (pos + elen + 1u >= cap) break;   // leave room for the terminator; drop the tail
        for (std::size_t i = 0; i < elen; ++i) dst[pos++] = esc[i];
    }
    return pos;
}

std::size_t serialize_row(const LessonRow& row, char* buf, std::size_t cap) noexcept {
    std::size_t p = 0;
    p = append_lit(buf, p, cap, "{\"ctx\":\"");
    p = append_escaped(buf, p, cap, row.ctx);
    p = append_lit(buf, p, cap, "\",\"verdict\":\"");
    p = append_lit(buf, p, cap, lesson_verdict_to_str(row.verdict));
    p = append_lit(buf, p, cap, "\",\"text\":\"");
    p = append_escaped(buf, p, cap, row.text);
    p = append_lit(buf, p, cap, "\",\"evidence\":[");
    const std::uint8_t ecount = (row.evidence_count < LessonRow::kMaxEvidence)
                                  ? row.evidence_count : static_cast<std::uint8_t>(LessonRow::kMaxEvidence);
    for (std::uint8_t i = 0; i < ecount; ++i) {
        if (i) p = append_lit(buf, p, cap, ",");
        p = append_lit(buf, p, cap, "{\"run\":\"");
        p = append_escaped(buf, p, cap, row.evidence[i].run);
        char tbuf[40];
        std::snprintf(tbuf, sizeof(tbuf), "\",\"t\":%llu}",
                      static_cast<unsigned long long>(row.evidence[i].t));
        p = append_lit(buf, p, cap, tbuf);
    }
    p = append_lit(buf, p, cap, "],\"author\":\"");
    p = append_lit(buf, p, cap, lesson_author_to_str(row.author));
    p = append_lit(buf, p, cap, "\",\"status\":\"");
    p = append_lit(buf, p, cap, lesson_status_to_str(row.status));
    char cbuf[48];
    std::snprintf(cbuf, sizeof(cbuf), "\",\"created\":%llu}\n",
                  static_cast<unsigned long long>(row.created));
    p = append_lit(buf, p, cap, cbuf);
    return p;
}

// ── Parse-side helpers ────────────────────────────────────────────────────────────────────────

const char* skip_ws(const char* p, const char* e) noexcept {
    while (p < e && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p;
    return p;
}

// Find the value position for `"key":` anywhere in s..e (flat scan — good enough for this
// small, at-most-one-level-of-array-nesting schema). Returns nullptr if the key is absent.
const char* find_key(const char* s, const char* e, const char* key) noexcept {
    const std::size_t klen = std::strlen(key);
    const char* p = s;
    while (p < e) {
        if (*p == '"') {
            const char* kstart = p + 1;
            const char* kend = kstart;
            while (kend < e && *kend != '"') { if (*kend == '\\') ++kend; if (kend < e) ++kend; }
            if (static_cast<std::size_t>(kend - kstart) == klen &&
                std::memcmp(kstart, key, klen) == 0) {
                const char* v = skip_ws(kend + 1, e);
                if (v < e && *v == ':') return skip_ws(v + 1, e);
            }
            p = (kend < e) ? kend + 1 : e;
        } else {
            ++p;
        }
    }
    return nullptr;
}

// Extract a JSON string value at v (v must point at the opening '"') into buf, unescaping the
// common short forms. Returns the number of chars written (0 if v is not a string).
std::size_t extract_str(const char* v, const char* e, char* buf, std::size_t cap) noexcept {
    if (cap) buf[0] = '\0';
    if (!v || v >= e || *v != '"') return 0;
    ++v;
    std::size_t o = 0;
    while (v < e && *v != '"') {
        char put = *v;
        if (*v == '\\' && v + 1 < e) {
            ++v;
            switch (*v) {
                case 'n': put = '\n'; break;
                case 't': put = '\t'; break;
                case 'r': put = '\r'; break;
                default:  put = *v;   break;
            }
        }
        if (o + 1 < cap) buf[o++] = put;
        ++v;
    }
    if (cap) buf[(o < cap) ? o : cap - 1] = '\0';
    return o;
}

bool extract_u64(const char* v, const char* e, std::uint64_t* out) noexcept {
    if (!v || v >= e) return false;
    bool any = false;
    std::uint64_t val = 0;
    while (v < e && *v >= '0' && *v <= '9') { val = val * 10 + static_cast<std::uint64_t>(*v - '0'); ++v; any = true; }
    if (any && out) *out = val;
    return any;
}

// Find the matching close bracket for the opener at *open ('[' or '{') within open..e.
const char* find_close(const char* open, const char* e) noexcept {
    if (open >= e) return e;
    const char oc = *open;
    const char cc = (oc == '[') ? ']' : '}';
    int depth = 0;
    const char* p = open;
    while (p < e) {
        if (*p == '"') {
            ++p;
            while (p < e && *p != '"') { if (*p == '\\') ++p; if (p < e) ++p; }
            if (p < e) ++p;
            continue;
        }
        if (*p == oc) ++depth;
        else if (*p == cc) { --depth; if (depth == 0) return p; }
        ++p;
    }
    return e;
}

// Parse one JSONL line into `out`. Returns false on malformed/missing-required-field input
// (ctx or a recognised verdict absent) OR when the honesty gate trips (evidence_count == 0) —
// both are "rejected" from the caller's point of view (load() counts them the same way).
bool parse_row(const char* line, std::size_t len, LessonRow* out) noexcept {
    const char* s = line;
    const char* e = line + len;
    std::memset(out, 0, sizeof(*out));

    const char* v = find_key(s, e, "ctx");
    if (extract_str(v, e, out->ctx, sizeof(out->ctx)) == 0) return false;   // ctx required, non-empty

    char vbuf[16] = {};
    v = find_key(s, e, "verdict");
    if (extract_str(v, e, vbuf, sizeof(vbuf)) == 0) return false;
    if (!verdict_from_str(vbuf, &out->verdict)) return false;

    v = find_key(s, e, "text");
    if (v) extract_str(v, e, out->text, sizeof(out->text));   // optional; "" if absent/malformed

    // author / status: unrecognised or absent falls back to the LOWER-trust category
    // (tier2 / proposed) — never assume a stronger claim than the row actually states.
    char abuf[16] = {};
    v = find_key(s, e, "author");
    if (v) extract_str(v, e, abuf, sizeof(abuf));
    out->author = (std::strcmp(abuf, "measured") == 0) ? LessonAuthor::Measured : LessonAuthor::Tier2;

    char sbuf[16] = {};
    v = find_key(s, e, "status");
    if (v) extract_str(v, e, sbuf, sizeof(sbuf));
    out->status = (std::strcmp(sbuf, "measured") == 0) ? LessonStatus::Measured : LessonStatus::Proposed;

    v = find_key(s, e, "created");
    std::uint64_t created = 0;
    if (v) extract_u64(v, e, &created);
    out->created = created;

    // evidence[] — THE HONESTY GATE. Absent/empty array => evidence_count stays 0 => rejected.
    out->evidence_count = 0;
    v = find_key(s, e, "evidence");
    if (v && *v == '[') {
        const char* arr_end = find_close(v, e);
        const char* p = v + 1;
        while (p < arr_end && out->evidence_count < LessonRow::kMaxEvidence) {
            p = skip_ws(p, arr_end);
            if (p >= arr_end || *p == ']') break;
            if (*p != '{') { ++p; continue; }
            const char* obj_end = find_close(p, arr_end);
            LessonEvidence ev{};
            const char* rv = find_key(p, obj_end, "run");
            if (rv) extract_str(rv, obj_end, ev.run, sizeof(ev.run));
            const char* tv = find_key(p, obj_end, "t");
            std::uint64_t tt = 0;
            if (tv) extract_u64(tv, obj_end, &tt);
            ev.t = tt;
            out->evidence[out->evidence_count++] = ev;
            p = (obj_end < arr_end) ? obj_end + 1 : arr_end;
            while (p < arr_end && (*p == ',' || *p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) ++p;
        }
    }
    if (out->evidence_count == 0) return false;   // a lesson without evidence is a hypothesis

    return true;
}

} // namespace

// ── Lessons methods ───────────────────────────────────────────────────────────────────────────

Lessons::LoadStats Lessons::load(const char* path) noexcept {
    LoadStats stats{};
    count_ = 0;
    if (!path) return stats;

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return stats;   // honest "nothing to load" — a missing file is not a row failure

    char line[4096];
    while (std::fgets(line, sizeof(line), f)) {
        std::size_t n = std::strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (n == 0) continue;   // blank lines: skipped, not counted either way

        LessonRow row{};
        if (!parse_row(line, n, &row)) { ++stats.rejected; continue; }
        if (count_ >= kMaxLessons) { ++stats.rejected; continue; }   // cold-load: reject overflow, never evict

        rows_[count_++] = row;
        ++stats.loaded;
    }
    std::fclose(f);
    return stats;
}

bool Lessons::add(const LessonRow& row) noexcept {
    if (row.evidence_count == 0) return false;   // the honesty gate
    if (row.ctx[0] == '\0') return false;

    if (count_ < kMaxLessons) {
        rows_[count_++] = row;
        return true;
    }

    // Full: evict the OLDEST `proposed` row (lowest index — rows_[] is insertion-ordered
    // ascending). `measured` rows never move.
    std::size_t evict_idx = kMaxLessons;
    for (std::size_t i = 0; i < count_; ++i) {
        if (rows_[i].status == LessonStatus::Proposed) { evict_idx = i; break; }
    }
    if (evict_idx == kMaxLessons) return false;   // nothing evictable — measured rows are permanent

    for (std::size_t i = evict_idx; i + 1 < count_; ++i) rows_[i] = rows_[i + 1];
    rows_[count_ - 1] = row;
    return true;
}

bool Lessons::append_to_file(const char* path, const LessonRow& row) noexcept {
    if (!path || row.evidence_count == 0) return false;   // gate applies to the persisted form too

    std::error_code ec;
    const std::filesystem::path p(path);
    if (p.has_parent_path()) std::filesystem::create_directories(p.parent_path(), ec);

    std::FILE* f = std::fopen(path, "ab");
    if (!f) return false;

    char line[2048];
    const std::size_t n = serialize_row(row, line, sizeof(line));
    const std::size_t written = std::fwrite(line, 1, n, f);
    std::fclose(f);
    return written == n;
}

std::size_t Lessons::top_k(const char* ctx_key, LessonRow* out, std::size_t k) const noexcept {
    if (!ctx_key || !out || k == 0) return 0;
    std::size_t written = 0;

    const char* bar = std::strchr(ctx_key, '|');
    const std::size_t routine_len = bar ? static_cast<std::size_t>(bar - ctx_key) : std::strlen(ctx_key);

    // Pass 1: exact ctx match, most-recently-added first (rows_[] is insertion-ordered ascending
    // -> iterate from the highest index down).
    for (std::size_t ii = count_; ii > 0 && written < k; --ii) {
        const std::size_t i = ii - 1;
        if (std::strcmp(rows_[i].ctx, ctx_key) == 0) out[written++] = rows_[i];
    }
    if (written >= k) return written;

    // Pass 2: prefix match on the routine segment (substring before the first '|'), excluding
    // rows already emitted by pass 1.
    for (std::size_t ii = count_; ii > 0 && written < k; --ii) {
        const std::size_t i = ii - 1;
        if (std::strcmp(rows_[i].ctx, ctx_key) == 0) continue;   // already covered by pass 1
        const char* row_bar = std::strchr(rows_[i].ctx, '|');
        const std::size_t row_routine_len = row_bar ? static_cast<std::size_t>(row_bar - rows_[i].ctx)
                                                     : std::strlen(rows_[i].ctx);
        if (row_routine_len == routine_len && std::memcmp(rows_[i].ctx, ctx_key, routine_len) == 0) {
            out[written++] = rows_[i];
        }
    }
    return written;
}

std::size_t Lessons::derive_measured(const LessonCounter* counters, std::size_t counter_count,
                                      LessonRow* out, std::size_t out_cap,
                                      std::uint64_t created_tick) noexcept {
    if (!counters || !out) return 0;
    std::size_t n = 0;
    for (std::size_t i = 0; i < counter_count && n < out_cap; ++i) {
        const LessonCounter& c = counters[i];
        if (c.attempts < kMeasuredMinSamples) continue;   // small-n noise guard

        const float fail_rate = static_cast<float>(c.failures) / static_cast<float>(c.attempts);

        LessonRow row{};
        if (fail_rate >= kFailRateDontThreshold) {
            row.verdict = LessonVerdict::Dont;
            std::snprintf(row.text, sizeof(row.text),
                          "fails %u/%u attempts (%.0f%% fail rate) -- avoid",
                          static_cast<unsigned>(c.failures), static_cast<unsigned>(c.attempts),
                          static_cast<double>(fail_rate * 100.0f));
        } else if (fail_rate <= (1.0f - kSuccessRateDoThreshold)) {
            row.verdict = LessonVerdict::Do;
            const unsigned successes = static_cast<unsigned>(c.attempts - c.failures);
            std::snprintf(row.text, sizeof(row.text),
                          "succeeds %u/%u attempts (%.0f%% success rate) -- reliable",
                          successes, static_cast<unsigned>(c.attempts),
                          static_cast<double>((1.0f - fail_rate) * 100.0f));
        } else {
            continue;   // ambiguous band -- no lesson emitted
        }

        std::strncpy(row.ctx, c.ctx, sizeof(row.ctx) - 1);
        row.ctx[sizeof(row.ctx) - 1] = '\0';
        std::strncpy(row.evidence[0].run, c.evidence_run, sizeof(row.evidence[0].run) - 1);
        row.evidence[0].run[sizeof(row.evidence[0].run) - 1] = '\0';
        row.evidence[0].t = c.evidence_t;
        row.evidence_count = 1;
        row.author = LessonAuthor::Measured;
        row.status = LessonStatus::Measured;
        row.created = created_tick;

        out[n++] = row;
    }
    return n;
}

// ── Digest injection helper ───────────────────────────────────────────────────────────────────
std::size_t compose_lessons_block(const Lessons& store, const char* ctx_key,
                                   char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return 0;
    out[0] = '\0';
    if (!ctx_key) return 0;

    LessonRow rows[Lessons::kDigestTopK];
    const std::size_t n = store.top_k(ctx_key, rows, Lessons::kDigestTopK);
    if (n == 0) return 0;

    const std::size_t hard_cap = Lessons::kDigestMaxChars + 1;   // +1 for the NUL
    const std::size_t cap = (out_cap < hard_cap) ? out_cap : hard_cap;

    std::size_t p = append_lit(out, 0, cap, "lessons: ");
    bool any = false;
    for (std::size_t i = 0; i < n; ++i) {
        // Compose this entry into scratch first so it can be measured WHOLE before committing —
        // "truncating whole entries, never mid-entry." append_lit() treats its source as a
        // NUL-terminated C-string, so `entry` MUST be terminated before it is read back below
        // (an un-terminated scratch buffer here previously leaked stack garbage past `ep` into
        // the composed block — caught by T5 before this fix, fixed by the explicit terminator).
        char entry[256];
        std::size_t ep = append_lit(entry, 0, sizeof(entry), lesson_verdict_to_str(rows[i].verdict));
        ep = append_lit(entry, ep, sizeof(entry), ": ");
        ep = append_lit(entry, ep, sizeof(entry), rows[i].text);
        entry[(ep < sizeof(entry)) ? ep : sizeof(entry) - 1] = '\0';

        const std::size_t sep_len = any ? 2 : 0;   // "; "
        if (p + sep_len + ep >= cap) break;         // would not fit whole -> stop (never truncate mid-entry)
        if (any) p = append_lit(out, p, cap, "; ");
        p = append_lit(out, p, cap, entry);
        any = true;
    }
    if (!any) { out[0] = '\0'; return 0; }
    if (p < cap) out[p] = '\0'; else out[cap - 1] = '\0';
    return p;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
