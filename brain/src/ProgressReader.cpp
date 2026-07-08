// brain/src/ProgressReader.cpp
// S2 save read-back implementation — see ProgressReader.hpp for the design/honesty notes.
//
// JSON navigation mirrors WorldGraph.cpp / ItemTable.cpp's style (D-12): strstr/strchr to locate
// keys, a brace-depth match_close() to bound objects, fixed-cap BSS scratch buffers — no new JSON
// library. Two distinct scratch buffers (one per file) so both files' raw bytes are available
// simultaneously for the DataVersion cross-check (D-16) before anything is committed.
#include "voyager/ProgressReader.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace phyriad::voyager {

namespace {

// Cold-path read scratch (D-2/D-4: fixed BSS, no heap). Real fixtures are 18 KB (advancements) /
// 3 KB (stats); 256 KB leaves generous headroom as the save's advancement + recipe-unlock count
// grows over a longer playthrough.
constexpr std::size_t kBufSize = 256u * 1024u;
char s_adv_buf[kBufSize];
char s_stats_buf[kBufSize];

// path -> dst (NUL-terminated). Returns byte count (0 on any failure: missing/unopenable/empty).
std::size_t read_file_into(const char* path, char* dst, std::size_t cap) noexcept {
    if (!path || !path[0]) return 0u;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return 0u;
    const std::size_t n = std::fread(dst, 1u, cap - 1u, f);
    std::fclose(f);
    dst[n] = '\0';
    return n;
}

// Cheap brace/string-balance completeness check (D-12: no full parser needed to catch a save that
// was read mid-write — a truncated write leaves either an open string, unbalanced braces, or the
// file simply doesn't end on the top-level '}'). Any prefix of a valid file (short of the whole
// file) is guaranteed to fail this, since the top-level '{' never gets its matching '}'.
bool json_looks_complete(const char* s, std::size_t n) noexcept {
    if (n == 0u) return false;
    int depth = 0; bool in_str = false, esc = false;
    for (std::size_t i = 0u; i < n; ++i) {
        const char c = s[i];
        if (in_str) {
            if (esc)            esc = false;
            else if (c == '\\') esc = true;
            else if (c == '"')  in_str = false;
            continue;
        }
        if (c == '"') { in_str = true; continue; }
        if (c == '{' || c == '[') ++depth;
        else if (c == '}' || c == ']') { if (--depth < 0) return false; }
    }
    if (in_str || depth != 0) return false;
    std::size_t i = n;
    while (i > 0u && (s[i - 1] == ' ' || s[i - 1] == '\t' || s[i - 1] == '\n' || s[i - 1] == '\r')) --i;
    return i > 0u && s[i - 1] == '}';
}

const char* match_close(const char* from, char open, char close) noexcept {
    int depth = 0;
    for (const char* p = from; *p; ++p) {
        if (*p == open) ++depth;
        else if (*p == close) { if (--depth == 0) return p; }
    }
    return nullptr;
}

// strstr bounded to [from,end) — never reports a match that starts at/after `end`.
const char* find_bounded(const char* from, const char* end, const char* needle) noexcept {
    const char* r = std::strstr(from, needle);
    return (r && r < end) ? r : nullptr;
}

void skip_ws(const char*& p) noexcept {
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') ++p;
}

void copy_span(const char* s, const char* e, char* out, std::size_t cap) noexcept {
    std::size_t len = static_cast<std::size_t>(e - s);
    if (len >= cap) len = cap - 1u;
    std::memcpy(out, s, len);
    out[len] = '\0';
}

bool starts_with(const char* s, const char* prefix) noexcept {
    return std::strncmp(s, prefix, std::strlen(prefix)) == 0;
}

// Count "key": "value" entries in a FLAT string->string object [open,close] — the criteria maps
// (verified 100% flat by SAVE_READBACK_SCHEMA.md §3: every criteria value is a timestamp string,
// no nesting). Malformed content just truncates the count early (caller already validated
// json_looks_complete() before calling in, so this is a defensive floor, not the primary gate).
std::uint16_t count_flat_str_object(const char* open, const char* close) noexcept {
    std::uint16_t n = 0u;
    const char* p = open + 1;
    while (p < close) {
        while (p < close && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')) ++p;
        if (p >= close || *p == '}') break;
        if (*p != '"') break;
        const char* ks = p + 1;
        const char* ke = std::strchr(ks, '"');
        if (!ke || ke >= close) break;
        p = ke + 1;
        while (p < close && (*p == ' ' || *p == '\t' || *p == ':')) ++p;
        if (p >= close || *p != '"') break;
        const char* vs = p + 1;
        const char* ve = std::strchr(vs, '"');
        if (!ve || ve > close) break;
        p = ve + 1;
        ++n;
    }
    return n;
}

// Parse a FLAT string->uint object ("minecraft:killed_by": {"minecraft:husk": 1, ...}) into
// out[0..cap). Values here are bare JSON numbers (unlike criteria's string timestamps).
void parse_flat_str_uint_object(const char* open, const char* close,
                                 KilledByEntry* out, std::uint16_t& n, std::uint16_t cap) noexcept {
    const char* p = open + 1;
    while (p < close && n < cap) {
        while (p < close && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ',')) ++p;
        if (p >= close || *p == '}') break;
        if (*p != '"') break;
        const char* ks = p + 1;
        const char* ke = std::strchr(ks, '"');
        if (!ke || ke >= close) break;
        copy_span(ks, ke, out[n].mob, KilledByEntry::kMaxMobLen);
        p = ke + 1;
        while (p < close && (*p == ' ' || *p == '\t' || *p == ':')) ++p;
        char* endp = nullptr;
        const long v = std::strtol(p, &endp, 10);
        if (endp == p) break;
        out[n].count = static_cast<std::uint32_t>(v < 0 ? 0 : v);
        p = endp;
        ++n;
    }
}

// Find "key": <int> in [from,end) — returns false (out left untouched) if the key isn't present.
bool find_uint_after(const char* key, const char* from, const char* end, std::uint32_t* out) noexcept {
    const char* k = find_bounded(from, end, key);
    if (!k) return false;
    const char* v = k + std::strlen(key);
    skip_ws(v);
    char* endp = nullptr;
    const long val = std::strtol(v, &endp, 10);
    if (endp == v) return false;
    *out = static_cast<std::uint32_t>(val < 0 ? 0 : val);
    return true;
}

// ── parse_advancements: the per-player advancements JSON — a flat object of
// {id: {"criteria":{...},"done":bool}, ..., "DataVersion": N} (SAVE_READBACK_SCHEMA.md §3).
// Fills out.done_ids / out.partials / out.advancements_data_version. Returns false on any
// structural surprise relative to the verified schema — the caller treats that as torn content
// (a safe default: never half-commit a snapshot we don't trust). ─────────────────────────────
bool parse_advancements(const char* buf, ProgressSnapshot& out) noexcept {
    const char* top = std::strchr(buf, '{');
    if (!top) return false;
    const char* p = top + 1;
    skip_ws(p);

    out.done_count = 0u;
    out.n_partial  = 0u;
    out.advancements_data_version = 0u;

    while (*p && *p != '}') {
        if (*p != '"') return false;
        const char* ks = p + 1;
        const char* ke = std::strchr(ks, '"');
        if (!ke) return false;
        char id[192];
        copy_span(ks, ke, id, sizeof(id));
        p = ke + 1;
        skip_ws(p);
        if (*p != ':') return false;
        ++p; skip_ws(p);

        if (*p == '{') {
            const char* obj_open = p;
            const char* obj_close = match_close(obj_open, '{', '}');
            if (!obj_close) return false;

            bool done = false;
            const char* dk = find_bounded(obj_open, obj_close, "\"done\":");
            if (dk) {
                const char* v = dk + 7; skip_ws(v);
                done = starts_with(v, "true");
            }

            std::uint16_t crit_n = 0u;
            const char* cb = find_bounded(obj_open, obj_close, "\"criteria\":");
            if (cb) {
                const char* cob = std::strchr(cb, '{');
                if (cob && cob < obj_close) {
                    const char* coe = match_close(cob, '{', '}');
                    if (coe && coe <= obj_close) crit_n = count_flat_str_object(cob, coe);
                }
            }

            // SAVE_READBACK_SCHEMA.md §3 filter rule: minecraft:recipes/* are recipe-book unlock
            // records, not mission advancements — excluded from both surfaces below.
            const bool is_recipe = starts_with(id, "minecraft:recipes/");
            if (!is_recipe) {
                if (done && out.done_count < ProgressSnapshot::kMaxDone) {
                    copy_span(id, id + std::strlen(id), out.done_ids[out.done_count],
                              AdvancementCriteriaProgress::kMaxIdLen);
                    ++out.done_count;
                }
                if (crit_n > 1u && out.n_partial < ProgressSnapshot::kMaxPartial) {
                    AdvancementCriteriaProgress& a = out.partials[out.n_partial];
                    copy_span(id, id + std::strlen(id), a.id, AdvancementCriteriaProgress::kMaxIdLen);
                    a.done_criteria_count  = crit_n;
                    a.total_criteria_known = crit_n;  // honest cap — see ProgressReader.hpp note
                    a.done = done;
                    ++out.n_partial;
                }
            }
            p = obj_close + 1;
        } else if (std::strcmp(id, "DataVersion") == 0 && (*p == '-' || (*p >= '0' && *p <= '9'))) {
            char* endp = nullptr;
            const long v = std::strtol(p, &endp, 10);
            if (endp == p) return false;
            out.advancements_data_version = static_cast<std::uint32_t>(v < 0 ? 0 : v);
            p = endp;
        } else {
            return false;   // shape not seen in the verified schema — bail honestly (torn/unknown)
        }

        skip_ws(p);
        if (*p == ',') { ++p; skip_ws(p); continue; }
        if (*p == '}') break;
        return false;
    }
    return true;
}

// ── parse_stats: {"stats": {...}, "DataVersion": N} (SAVE_READBACK_SCHEMA.md §4). Fills
// out.deaths_total / out.killed_by / out.stats_data_version. ──────────────────────────────────
bool parse_stats(const char* buf, ProgressSnapshot& out) noexcept {
    const char* stats_key = std::strstr(buf, "\"stats\":");
    if (!stats_key) return false;
    const char* sob = std::strchr(stats_key, '{');
    if (!sob) return false;
    const char* soe = match_close(sob, '{', '}');
    if (!soe) return false;

    out.deaths_total    = 0u;
    out.killed_by_count = 0u;

    // Death ground truth is COMPOSITE (SAVE_READBACK_SCHEMA.md §4): the TOTAL comes from
    // minecraft:custom.minecraft:deaths — never from killed_by, which is a partial breakdown.
    const char* custom_key = find_bounded(sob, soe, "\"minecraft:custom\":");
    if (custom_key) {
        const char* cob = std::strchr(custom_key, '{');
        if (cob && cob < soe) {
            const char* coe = match_close(cob, '{', '}');
            if (coe && coe <= soe) {
                std::uint32_t deaths = 0u;
                if (find_uint_after("\"minecraft:deaths\":", cob, coe, &deaths)) out.deaths_total = deaths;
            }
        }
    }

    const char* kb_key = find_bounded(sob, soe, "\"minecraft:killed_by\":");
    if (kb_key) {
        const char* kob = std::strchr(kb_key, '{');
        if (kob && kob < soe) {
            const char* koe = match_close(kob, '{', '}');
            if (koe && koe <= soe)
                parse_flat_str_uint_object(kob, koe, out.killed_by, out.killed_by_count,
                                           static_cast<std::uint16_t>(ProgressSnapshot::kMaxKilledBy));
        }
    }

    std::uint32_t ver = 0u;
    if (find_uint_after("\"DataVersion\":", soe, buf + std::strlen(buf), &ver))
        out.stats_data_version = ver;
    return true;
}

bool snapshots_equal(const ProgressSnapshot& a, const ProgressSnapshot& b) noexcept {
    if (a.done_count != b.done_count || a.n_partial != b.n_partial ||
        a.killed_by_count != b.killed_by_count || a.deaths_total != b.deaths_total ||
        a.advancements_data_version != b.advancements_data_version ||
        a.stats_data_version != b.stats_data_version)
        return false;
    for (std::uint16_t i = 0u; i < a.done_count; ++i)
        if (std::strcmp(a.done_ids[i], b.done_ids[i]) != 0) return false;
    for (std::uint16_t i = 0u; i < a.n_partial; ++i) {
        const auto& pa = a.partials[i]; const auto& pb = b.partials[i];
        if (std::strcmp(pa.id, pb.id) != 0 || pa.done_criteria_count != pb.done_criteria_count ||
            pa.total_criteria_known != pb.total_criteria_known || pa.done != pb.done)
            return false;
    }
    for (std::uint16_t i = 0u; i < a.killed_by_count; ++i)
        if (std::strcmp(a.killed_by[i].mob, b.killed_by[i].mob) != 0 ||
            a.killed_by[i].count != b.killed_by[i].count)
            return false;
    return true;
}

} // namespace

void ProgressReader::set_paths(const char* advancements_json_path, const char* stats_json_path) noexcept {
    adv_path_[0] = '\0'; stats_path_[0] = '\0';
    if (advancements_json_path) std::snprintf(adv_path_, sizeof(adv_path_), "%s", advancements_json_path);
    if (stats_json_path)        std::snprintf(stats_path_, sizeof(stats_path_), "%s", stats_json_path);
}

ProgressPollStatus ProgressReader::poll(std::uint64_t now_ms) noexcept {
    if (ever_polled_) {
        const std::uint64_t elapsed = (now_ms >= last_read_ms_) ? (now_ms - last_read_ms_) : 0u;
        if (elapsed < kMinPollIntervalMs) return ProgressPollStatus::Unchanged;
    }

    ever_polled_  = true;
    last_read_ms_ = now_ms;
    ++real_read_count_;

    const std::size_t an = read_file_into(adv_path_, s_adv_buf, kBufSize);
    if (an == 0u) { snap_ = ProgressSnapshot{}; return ProgressPollStatus::MissingFile; }
    const std::size_t sn = read_file_into(stats_path_, s_stats_buf, kBufSize);
    if (sn == 0u) { snap_ = ProgressSnapshot{}; return ProgressPollStatus::MissingFile; }

    if (!json_looks_complete(s_adv_buf, an) || !json_looks_complete(s_stats_buf, sn))
        return ProgressPollStatus::TornRetry;

    ProgressSnapshot staged{};
    if (!parse_advancements(s_adv_buf, staged)) return ProgressPollStatus::TornRetry;
    if (!parse_stats(s_stats_buf, staged))      return ProgressPollStatus::TornRetry;

    // D-16: the two files must agree on DataVersion — a mismatch means the pair was caught
    // mid-write (e.g. only one of the two had been rewritten by the in-progress world-save).
    if (staged.advancements_data_version != staged.stats_data_version)
        return ProgressPollStatus::TornRetry;

    const bool changed = !snapshots_equal(snap_, staged);
    snap_ = staged;
    return changed ? ProgressPollStatus::Fresh : ProgressPollStatus::Unchanged;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
