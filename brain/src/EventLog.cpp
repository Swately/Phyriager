// brain/src/EventLog.cpp
// EventLog — append-only JSONL telemetry logger (ADVANCEMENT_GRAPH P4 / S5). See EventLog.hpp for
// the PINNED schema + the D-2 discipline (no threads, zero per-event alloc, buffered fwrite +
// slow-cadence flush off the decision path).
#include "voyager/EventLog.hpp"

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

    const char* env = std::getenv("PHYRIAGER_TELEMETRY_DIR");
    char dir[400];
    std::snprintf(dir, sizeof(dir), "%s",
                  (env && env[0]) ? env : "G:/Phyriager/telemetry");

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
void EventLog::plan(std::uint64_t tick, std::uint16_t goal, const char* prim, std::uint16_t item,
                    const char* method, std::uint32_t need, std::uint32_t have,
                    const char* digest) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"plan\",\"d\":{"
        "\"goal\":%u,\"prim\":\"%s\",\"item\":%u,\"method\":\"%s\",\"need\":%u,\"have\":%u,\"digest\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w),
        static_cast<unsigned>(goal), prim ? prim : "", static_cast<unsigned>(item),
        method ? method : "", static_cast<unsigned>(need), static_cast<unsigned>(have)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, digest, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\"}}\n");
    commit_(p, w);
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

void EventLog::death(std::uint64_t tick, const char* cause) noexcept {
    if (!f_) return;
    const std::uint64_t w = now_epoch_ms();
    std::size_t p = clamp_written(std::snprintf(line_, kMaxLine,
        "{\"t\":%llu,\"w\":%llu,\"k\":\"death\",\"d\":{\"cause\":\"",
        static_cast<unsigned long long>(tick), static_cast<unsigned long long>(w)), kMaxLine);
    p = append_escaped(line_, p, kMaxLine, cause, kDigestMax);
    p = append_lit(line_, p, kMaxLine, "\"}}\n");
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

} // namespace phyriad::voyager
// Made with my soul - Swately <3
