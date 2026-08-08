// brain/src/EventLog.cpp
// EventLog — append-only JSONL telemetry logger (ADVANCEMENT_GRAPH P4 / S5). See EventLog.hpp for
// the PINNED schema + the D-2 discipline (no threads, zero per-event alloc, buffered fwrite +
// slow-cadence flush off the decision path).
//
// Telemetry-expansion wave 1 (emission surface only — call-site wiring lands in a later wave): the
// new kinds run/inv/act/env/sense/cmd/goal/combat/recov/nav/ent/sfx, plus `plan` DEDUPE (identical
// consecutive plans no longer re-emit) and an OPTIONAL extended-context form of `death`. Every new
// method holds the same invariants as the originals: noexcept, no-op when closed, zero heap on the
// emit path (fixed buffers + snprintf), free text escaped and bounded, controlled names verbatim.
#include "voyager/EventLog.hpp"
#include "voyager/ProjectPaths.hpp"   // paths::telemetry_dir() — derived, not a drive letter

#include <chrono>
#include <cstdlib>    // std::getenv, std::malloc, std::free
#include <cstring>
#include <ctime>
#include <filesystem>

namespace phyriad::voyager {

namespace {

// Wall-clock Unix epoch milliseconds (system_clock — correlates across processes; the `w` field).
[[nodiscard]] std::uint64_t now_epoch_ms() noexcept {
    const auto d = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::milliseconds>(d).count());
}

// Clamp an snprintf return into a valid cursor within [0, cap-1] (snprintf returns the count it
// WOULD have written; a negative or over-cap result means truncation).
[[nodiscard]] std::size_t clamp_written(int n, std::size_t cap) noexcept {
    if (n < 0) return 0u;
    const std::size_t un = static_cast<std::size_t>(n);
    return (un >= cap) ? (cap - 1u) : un;
}

// Append a NUL-terminated literal into dst[pos..cap), truncation-safe. Returns the new cursor.
[[nodiscard]] std::size_t append_lit(char* dst, std::size_t pos, std::size_t cap,
                                     const char* s) noexcept {
    if (!s) return pos;
    while (*s && pos + 1u < cap) dst[pos++] = *s++;
    return pos;
}

// Append src (up to max_src source chars) into dst[pos..cap), JSON-escaping per RFC 8259: the two
// mandatory escapes (" and \), the short forms for the common control chars, and \u00XX for the
// rest below 0x20. Bytes >=0x20 (incl. UTF-8 continuation bytes) pass through verbatim. Never
// overflows dst — stops when the next escape would not fit. Returns the new cursor.
[[nodiscard]] std::size_t append_escaped(char* dst, std::size_t pos, std::size_t cap,
                                         const char* src, std::size_t max_src) noexcept {
    if (!src) return pos;
    static const char kHex[] = "0123456789abcdef";
    for (std::size_t i = 0; i < max_src && src[i] != '\0'; ++i) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        char        esc[8];
        std::size_t elen;
        switch (c) {
            case '"':  esc[0] = '\\'; esc[1] = '"';  elen = 2u; break;
            case '\\': esc[0] = '\\'; esc[1] = '\\'; elen = 2u; break;
            case '\n': esc[0] = '\\'; esc[1] = 'n';  elen = 2u; break;
            case '\r': esc[0] = '\\'; esc[1] = 'r';  elen = 2u; break;
            case '\t': esc[0] = '\\'; esc[1] = 't';  elen = 2u; break;
            case '\b': esc[0] = '\\'; esc[1] = 'b';  elen = 2u; break;
            case '\f': esc[0] = '\\'; esc[1] = 'f';  elen = 2u; break;
            default:
                if (c < 0x20u) {
                    esc[0] = '\\'; esc[1] = 'u'; esc[2] = '0'; esc[3] = '0';
                    esc[4] = kHex[(c >> 4) & 0xFu]; esc[5] = kHex[c & 0xFu]; elen = 6u;
                } else {
                    esc[0] = static_cast<char>(c); elen = 1u;
                }
                break;
        }
        if (pos + elen + 1u >= cap) break;   // leave room for the terminator; drop the tail
        std::memcpy(dst + pos, esc, elen);
        pos += elen;
    }
    return pos;
}

} // namespace

EventLog::~EventLog() noexcept { close(); }

bool EventLog::open() noexcept {
    if (f_) return true;

    // $PHYRIAGER_TELEMETRY_DIR, else <project root>/telemetry — the root is derived from the
    // running executable, never a hardcoded drive letter (ProjectPaths.hpp).
    char dir[400];
    std::snprintf(dir, sizeof(dir), "%s", paths::telemetry_dir());

    // Cold: create the directory tree (ignore the error — fopen below reports the real failure).
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    // runstamp = local wall clock at brain start, to the second (collision-safe across restarts).
    const std::time_t t = std::time(nullptr);
    char stamp[32] = "00000000_000000";
    if (const std::tm* lt = std::localtime(&t))
        std::strftime(stamp, sizeof(stamp), "%Y%m%d_%H%M%S", lt);

    std::snprintf(path_, sizeof(path_), "%s/events_%s.jsonl", dir, stamp);
    f_ = std::fopen(path_, "wb");
    if (!f_) { path_[0] = '\0'; return false; }

    // Big fully-buffered stream so the per-event fwrite never touches the disk on the decision path.
    vbuf_ = static_cast<char*>(std::malloc(kVBuf));
    std::setvbuf(f_, vbuf_, vbuf_ ? _IOFBF : _IONBF, vbuf_ ? kVBuf : 0u);

    since_flush_   = 0u;
    last_flush_ms_ = now_epoch_ms();
    plan_seen_     = false;   // fresh file → the first plan of this run always emits
    return true;
}

void EventLog::flush() noexcept {
    if (f_) { std::fflush(f_); since_flush_ = 0u; last_flush_ms_ = now_epoch_ms(); }
}

void EventLog::close() noexcept {
    if (f_) { std::fflush(f_); std::fclose(f_); f_ = nullptr; }
    if (vbuf_) { std::free(vbuf_); vbuf_ = nullptr; }
}

void EventLog::commit_(std::size_t len, std::uint64_t now_ms) noexcept {
    if (!f_ || len == 0u) return;
    std::fwrite(line_, 1u, len, f_);                 // ONE buffered fwrite per event
    ++since_flush_;
    if (since_flush_ >= kFlushEvery || (now_ms - last_flush_ms_) >= kFlushMs) {
        std::fflush(f_);
        since_flush_   = 0u;
        last_flush_ms_ = now_ms;
    }
}

// ── Emit points ──────────────────────────────────────────────────────────────────────────────
// plan — CONTRACT (dedupe): re-emits ONLY when the plan changed. If (goal,prim,item,need,have,digest)
// is byte-identical to the last emitted plan, this call is a no-op (the planner runs this every tick;
// the log used to fill with verbatim repeats). `method` is intentionally OUTSIDE the dedupe key. The
// truncated comparison (prim/digest capped to their emitted span) is conservative: when a digest is
// longer than kDigestMax its emitted span is what matters, and two plans emitting the same line ARE
// deduped; a genuine change inside the compared span always re-emits.
void EventLog::plan(std::uint64_t tick, std::uint16_t goal, const char* prim, std::uint16_t item,
                    const char* method, std::uint32_t need, std::uint32_t have,
                    const char* digest) noexcept {
    if (!f_) return;
    const char* prim_s = prim ? prim : "";
    const char* dig_s  = digest ? digest : "";
    if (plan_seen_ && goal == last_goal_ && item == last_item_ &&
        need == last_need_ && have == last_have_ &&
        std::strncmp(prim_s, last_prim_,   sizeof(last_prim_))   == 0 &&
        std::strncmp(dig_s,  last_digest_, sizeof(last_digest_)) == 0) {
        return;   // identical consecutive plan — do not re-emit
    }
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"plan\",\"d\":{"
        "\"goal\":%u,\"prim\":\"%s\",\"item\":%u,\"method\":\"%s\",\"need\":%u,\"have\":%u,\"digest\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(goal), prim_s, static_cast<unsigned>(item),
        method ? method : "", static_cast<unsigned>(need), static_cast<unsigned>(have)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, digest, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\"}}\n");
    commit_(p, w);

    // Remember this plan as the dedupe baseline (fixed-buffer copies; no heap on the plan path).
    plan_seen_ = true;
    last_goal_ = goal; last_item_ = item; last_need_ = need; last_have_ = have;
    std::snprintf(last_prim_,   sizeof(last_prim_),   "%s", prim_s);
    std::snprintf(last_digest_, sizeof(last_digest_), "%s", dig_s);
}

void EventLog::prim_start(std::uint64_t tick, const char* prim, std::uint16_t target) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"prim_s\",\"d\":{\"prim\":\"%s\",\"target\":%u}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        prim ? prim : "", static_cast<unsigned>(target)), kMaxLine);
    commit_(p, w);
}

void EventLog::prim_end(std::uint64_t tick, const char* prim, bool ok, const char* why) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"prim_e\",\"d\":{\"prim\":\"%s\",\"ok\":%d,\"why\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        prim ? prim : "", ok ? 1 : 0), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, why, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\"}}\n");
    commit_(p, w);
}

void EventLog::routine(std::uint64_t tick, std::uint32_t inv, std::uint16_t script,
                       const char* name, const char* src) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"routine\",\"d\":{\"id\":%u,\"script\":%u,\"name\":\"%s\",\"src\":\"%s\"}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(inv), static_cast<unsigned>(script),
        name ? name : "", src ? src : "drive"), kMaxLine);
    commit_(p, w);
}

void EventLog::routine_end(std::uint64_t tick, std::uint32_t inv, std::uint16_t script, bool ok,
                           const char* why, std::uint8_t step, const char* gate,
                           float need, float have, std::uint16_t item) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"routine_e\",\"d\":{\"id\":%u,\"script\":%u,\"ok\":%d,"
        "\"why\":\"%s\",\"step\":%u,\"gate\":\"%s\",\"need\":%.3f,\"have\":%.3f,\"item\":%u}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(inv), static_cast<unsigned>(script), ok ? 1 : 0,
        why ? why : "", static_cast<unsigned>(step), gate ? gate : "",
        static_cast<double>(need), static_cast<double>(have),
        static_cast<unsigned>(item)), kMaxLine);
    commit_(p, w);
}

void EventLog::stuck(std::uint64_t tick, std::uint8_t level, const char* reason, float urg) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"stuck\",\"d\":{\"level\":%u,\"reason\":\"%s\",\"urg\":%.1f}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(level), reason ? reason : "", static_cast<double>(urg)), kMaxLine);
    commit_(p, w);
}

void EventLog::llm(std::uint64_t tick, const char* tier, const char* in, const char* out,
                   std::uint32_t ms) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"llm\",\"d\":{\"tier\":\"%s\",\"in\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        tier ? tier : ""), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, in, kFreeMax);
    p = append_lit(line_, p, kMaxLine, "\",\"out\":\"");
    p = append_escaped(line_, p, kMaxLine, out, kFreeMax);
    p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, "\",\"ms\":%u}}\n",
                                     static_cast<unsigned>(ms)), kMaxLine - p);
    commit_(p, w);
}

void EventLog::motion(std::uint64_t tick, const MotionRegion* regions, std::uint32_t n) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    // Envelope + n (the FULL region count, even if we truncate the array below to kMotionMax).
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"motion\",\"d\":{\"n\":%u,\"regions\":[",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(n)), kMaxLine);
    const std::uint32_t emit = (n < kMotionMax) ? n : kMotionMax;
    for (std::uint32_t i = 0u; regions && i < emit; ++i) {
        const MotionRegion& r = regions[i];
        // Each region composes into a bounded remainder; clamp_written stops it overrunning kMaxLine.
        p += clamp_written(std::snprintf(line_ + p, kMaxLine - p,
            "%s{\"cx\":%.1f,\"cy\":%.1f,\"size\":%d,\"mag\":%.1f,\"dir\":%.3f,\"conf\":%.3f}",
            (i ? "," : ""), static_cast<double>(r.cx), static_cast<double>(r.cy), r.size,
            static_cast<double>(r.mag), static_cast<double>(r.dir), static_cast<double>(r.conf)),
            kMaxLine - p);
    }
    p = append_lit(line_, p, kMaxLine, "]}}\n");
    commit_(p, w);
}

void EventLog::death(std::uint64_t tick, const char* cause, float prev_hp, std::uint32_t src,
                     std::int32_t dim, std::uint32_t tod, std::int32_t food) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"death\",\"d\":{\"cause\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, cause, kDigestMax);
    if (prev_hp >= 0.0f) {
        // Extended context (the pinned base d={cause} stays byte-identical when prev_hp < 0).
        p += clamp_written(std::snprintf(line_ + p, kMaxLine - p,
            "\",\"hp\":%.1f,\"src\":%u,\"dim\":%d,\"tod\":%u,\"food\":%d}}\n",
            static_cast<double>(prev_hp), static_cast<unsigned>(src), dim,
            static_cast<unsigned>(tod), food), kMaxLine - p);
    } else {
        p = append_lit(line_, p, kMaxLine, "\"}}\n");
    }
    commit_(p, w);
}

void EventLog::adv(std::uint64_t tick, std::uint32_t id) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"adv\",\"d\":{\"id\":%u}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(id)), kMaxLine);
    commit_(p, w);
}

void EventLog::pos(std::uint64_t tick, float x, float y, float z, std::uint8_t dim) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"pos\",\"d\":{\"x\":%.2f,\"y\":%.2f,\"z\":%.2f,\"dim\":%u}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<double>(x), static_cast<double>(y), static_cast<double>(z),
        static_cast<unsigned>(dim)), kMaxLine);
    commit_(p, w);
}

// ── Wave-1 telemetry surface ───────────────────────────────────────────────────────────────────
void EventLog::run(std::uint64_t tick, const char* commit, const char* ep, const char* vlm,
                   const char* world, const char* note) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"run\",\"d\":{\"commit\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, commit, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\",\"ep\":\"");
    p = append_escaped(line_, p, kMaxLine, ep, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\",\"vlm\":\"");
    p = append_escaped(line_, p, kMaxLine, vlm, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\",\"world\":\"");
    p = append_escaped(line_, p, kMaxLine, world, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\",\"note\":\"");
    p = append_escaped(line_, p, kMaxLine, note, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\"}}\n");
    commit_(p, w);
}

void EventLog::inv_delta(std::uint64_t tick, std::uint32_t item, std::int32_t d,
                         std::int32_t n) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"inv\",\"d\":{\"item\":%u,\"d\":%d,\"n\":%d}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(item), d, n), kMaxLine);
    commit_(p, w);
}

void EventLog::inv_snapshot(std::uint64_t tick, const InvPair* pairs, std::uint32_t n) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    // Envelope + snap flag; emit at most kInvSnapMax pairs (a longer array is truncated defensively).
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"inv\",\"d\":{\"snap\":1,\"items\":[",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w)), kMaxLine);
    const std::uint32_t emit = (n < kInvSnapMax) ? n : kInvSnapMax;
    for (std::uint32_t i = 0u; pairs && i < emit; ++i) {
        p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, "%s[%u,%d]",
            (i ? "," : ""), static_cast<unsigned>(pairs[i].item), pairs[i].n), kMaxLine - p);
    }
    p = append_lit(line_, p, kMaxLine, "]}}\n");
    commit_(p, w);
}

void EventLog::act(std::uint64_t tick, const char* act, std::uint32_t item, bool ok,
                   const char* why, std::uint32_t tries) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"act\",\"d\":{\"act\":\"%s\",\"item\":%u,\"ok\":%d,\"why\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        act ? act : "", static_cast<unsigned>(item), ok ? 1 : 0), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, why, kDigestMax);
    p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, "\",\"tries\":%u}}\n",
                                     static_cast<unsigned>(tries)), kMaxLine - p);
    commit_(p, w);
}

void EventLog::env(std::uint64_t tick, std::uint32_t tod, std::uint8_t sky, std::uint8_t bl,
                   std::uint8_t wx, bool sees, std::int32_t dim, float hp, std::int32_t food,
                   std::uint32_t biome) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"env\",\"d\":{\"tod\":%u,\"sky\":%u,\"bl\":%u,\"wx\":%u,"
        "\"sees\":%d,\"dim\":%d,\"hp\":%.1f,\"food\":%d",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(tod), static_cast<unsigned>(sky), static_cast<unsigned>(bl),
        static_cast<unsigned>(wx), sees ? 1 : 0, dim, static_cast<double>(hp), food), kMaxLine);
    if (biome != kNoBiome)   // OPTIONAL biome — omitted at the sentinel
        p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, ",\"biome\":%u",
                                         static_cast<unsigned>(biome)), kMaxLine - p);
    p = append_lit(line_, p, kMaxLine, "}}\n");
    commit_(p, w);
}

void EventLog::sense(std::uint64_t tick, float fan, std::uint32_t walk, std::uint32_t seen,
                     std::uint32_t fage, std::uint32_t lage) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"sense\",\"d\":{\"fan\":%.3f,\"walk\":%u,\"seen\":%u,"
        "\"fage\":%u,\"lage\":%u}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<double>(fan), static_cast<unsigned>(walk), static_cast<unsigned>(seen),
        static_cast<unsigned>(fage), static_cast<unsigned>(lage)), kMaxLine);
    commit_(p, w);
}

void EventLog::cmd(std::uint64_t tick, float aps, float ups, bool mv, float yvar, float cps,
                   std::uint32_t pd, const char* say) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"cmd\",\"d\":{\"aps\":%.3f,\"ups\":%.3f,\"mv\":%d,"
        "\"yvar\":%.3f,\"cps\":%.3f,\"pd\":%u,\"say\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<double>(aps), static_cast<double>(ups), mv ? 1 : 0,
        static_cast<double>(yvar), static_cast<double>(cps), static_cast<unsigned>(pd)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, say, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\"}}\n");
    commit_(p, w);
}

void EventLog::goal(std::uint64_t tick, std::uint32_t goal, const char* why, std::uint32_t stag,
                    const GoalAlt* alt, std::uint32_t n) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"goal\",\"d\":{\"goal\":%u,\"why\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(goal)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, why, kDigestMax);
    p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, "\",\"stag\":%u,\"alt\":[",
                                     static_cast<unsigned>(stag)), kMaxLine - p);
    const std::uint32_t emit = (n < kGoalAltMax) ? n : kGoalAltMax;
    for (std::uint32_t i = 0u; alt && i < emit; ++i) {
        p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, "%s[%u,%.1f]",
            (i ? "," : ""), static_cast<unsigned>(alt[i].goal),
            static_cast<double>(alt[i].cost)), kMaxLine - p);
    }
    p = append_lit(line_, p, kMaxLine, "]}}\n");
    commit_(p, w);
}

void EventLog::combat(std::uint64_t tick, const char* ev, std::uint32_t src, std::uint32_t tgt,
                      float amt) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"combat\",\"d\":{\"ev\":\"%s\",\"src\":%u,\"tgt\":%u,"
        "\"amt\":%.1f}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        ev ? ev : "", static_cast<unsigned>(src), static_cast<unsigned>(tgt),
        static_cast<double>(amt)), kMaxLine);
    commit_(p, w);
}

void EventLog::recov(std::uint64_t tick, const char* man, std::uint32_t esc, bool ok) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"recov\",\"d\":{\"man\":\"%s\",\"esc\":%u,\"ok\":%d}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        man ? man : "", static_cast<unsigned>(esc), ok ? 1 : 0), kMaxLine);
    commit_(p, w);
}

void EventLog::nav(std::uint64_t tick, std::uint32_t pl, std::uint32_t obs, bool dig,
                   bool ok) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"nav\",\"d\":{\"pl\":%u,\"obs\":%u,\"dig\":%d,\"ok\":%d}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(pl), static_cast<unsigned>(obs), dig ? 1 : 0, ok ? 1 : 0), kMaxLine);
    commit_(p, w);
}

void EventLog::ent(std::uint64_t tick, std::uint32_t cat, std::uint32_t id, float x, float y,
                   float z) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"ent\",\"d\":{\"cat\":%u,\"id\":%u,\"x\":%.2f,\"y\":%.2f,"
        "\"z\":%.2f}}\n",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(cat), static_cast<unsigned>(id), static_cast<double>(x),
        static_cast<double>(y), static_cast<double>(z)), kMaxLine);
    commit_(p, w);
}

void EventLog::sfx(std::uint64_t tick, const char* sub, bool has_pos, float x, float z) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"sfx\",\"d\":{\"sub\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, sub, kDigestMax);
    if (has_pos)   // OPTIONAL world position (sound source)
        p += clamp_written(std::snprintf(line_ + p, kMaxLine - p, "\",\"x\":%.2f,\"z\":%.2f}}\n",
                                         static_cast<double>(x), static_cast<double>(z)), kMaxLine - p);
    else
        p = append_lit(line_, p, kMaxLine, "\"}}\n");
    commit_(p, w);
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
