// brain/include/voyager/EventLog.hpp
// EventLog — append-only JSONL telemetry logger (ADVANCEMENT_GRAPH P4 / S5, the telemetry FR).
//
// The single source of durable ground truth the downstream P5–P8 subsystems are built against:
// the measured-cost table (P5), the route graph (P6), the lessons store (P7) and the supervisor
// daemon (P8) all READ this log. The schema below is therefore PINNED — the field names + event
// kinds do not drift once a consumer exists.
//
// One JSON object per line. Envelope (every line):
//     {"t":<uint64 game_tick>,"w":<uint64 wall_ms>,"k":"<kind>","d":{...}}
//   t  = the Minecraft game tick the event describes (0 when unknown)
//   w  = wall-clock Unix epoch milliseconds at write time (correlates across processes)
//   k  = the event kind (below)
//   d  = the kind-specific payload
//
// Kinds + payload (PINNED):
//   "plan"   d={goal,prim,item,method,need,have,digest}   — a WorldGraph plan consumed this tick
//   "prim_s" d={prim,target}                              — a primitive started
//   "prim_e" d={prim,ok,why}                              — a primitive ended (ok = 0/1)
//   "stuck"  d={level,reason,urg}                         — ProgressWatchdog stall escalation changed
//   "llm"    d={tier,in,out,ms}                           — one LLM round-trip (in/out ≤256 src chars)
//   "death"  d={cause}                                    — the agent died
//   "adv"    d={id}                                       — an advancement fired
//   "pos"    d={x,y,z,dim}                                — periodic position (route reconstruction feed)
//   "motion" d={n,regions:[{cx,cy,size,mag,dir,conf}]}    — S10 MotionSense residual-motion regions
//            (cx,cy = frame px; size = 8×8 blocks; mag = mean edge-diff; dir = radians; conf = 0..1,
//             scaled DOWN by self-motion speed). n = the number of regions (== regions.length).
//
// Types: ids/counts/level/id are JSON numbers; prim/method/reason/tier/cause/why/digest/in/out are
// JSON strings. `prim`, `method`, `reason`, `tier` are caller-supplied CONTROLLED name strings (from
// the brain's fixed enum-name tables) — passed through verbatim; `digest`, `why`, `in`, `out`, `cause`
// are FREE TEXT (game strings can contain quotes/backslashes) and are JSON-escaped here.
//
// Dogmas (ADVANCEMENT_GRAPH §5 D-2): NO new threads (this keeps the change Tier-1). A single buffered
// FILE* with a ≥256 KB setvbuf; one fwrite per event; fflush every 64 events OR ~2 s, whichever first —
// the decision path never blocks on disk beyond the buffered fwrite. Zero allocation on the per-event
// path: every buffer is fixed (kMax*), composed with snprintf; NO std::string on the hot path. The only
// heap touch is the setvbuf buffer, malloc'd ONCE in open() (cold). Public API is noexcept.
//
// Ownership: holds a ~256 KB heap buffer (freed in close()/dtor); sizeof(EventLog) itself is small.
// A degraded open() (dir uncreatable / fopen fails) leaves the log CLOSED and every emit_* a no-op —
// an honest silent degrade, never a crash on the decision path.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>

namespace phyriad::voyager {

class EventLog {
public:
    // Fixed caps (D-4). kMaxLine bounds one composed JSONL line; the escaped worst case of two
    // 256-char free-text fields (llm in/out) plus the envelope fits comfortably.
    static constexpr std::size_t kMaxLine   = 4096u;
    static constexpr std::size_t kVBuf      = 256u * 1024u;   // setvbuf buffer (≥256 KB, per S5)
    static constexpr std::size_t kFreeMax   = 256u;           // free-text source-char cap (in/out)
    static constexpr std::size_t kDigestMax = 200u;           // digest/why/cause source-char cap
    static constexpr std::uint32_t kFlushEvery = 64u;         // events between forced flushes
    static constexpr std::uint64_t kFlushMs    = 2000u;       // OR ms between forced flushes

    // S10: one MotionSense region as the telemetry consumes it (domain-agnostic POD — the brain
    // fills it from MotionSense::Region so EventLog keeps NO dependency on the perception module).
    struct MotionRegion {
        float cx, cy;   // centroid in frame pixels
        int   size;     // active 8×8 block count
        float mag;      // mean per-pixel edge-diff magnitude
        float dir;      // motion direction (radians); 0 when not trackable
        float conf;     // 0..1 confidence (down-scaled by self-motion speed)
    };
    static constexpr std::uint32_t kMotionMax = 16u;   // regions emitted per line (matches D-4 cap)

    EventLog() noexcept = default;
    ~EventLog() noexcept;
    EventLog(const EventLog&)            = delete;   // owns a FILE* + heap buffer
    EventLog& operator=(const EventLog&) = delete;

    // Cold: open telemetry/events_<runstamp>.jsonl (runstamp = local wall clock at this call,
    // YYYYMMDD_HHMMSS). Directory = env PHYRIAGER_TELEMETRY_DIR, else "G:/Phyriager/telemetry"
    // (created if missing). Returns false on failure → the log stays closed (emits are no-ops).
    [[nodiscard]] bool open() noexcept;
    [[nodiscard]] bool is_open() const noexcept { return f_ != nullptr; }
    const char*        path() const noexcept { return path_; }
    void               flush() noexcept;
    void               close() noexcept;   // flush + fclose + free the buffer

    // ── Emit points (noexcept, zero-alloc, no-op when closed) ────────────────────────────────
    void plan(std::uint64_t tick, std::uint16_t goal, const char* prim, std::uint16_t item,
              const char* method, std::uint32_t need, std::uint32_t have,
              const char* digest) noexcept;
    void prim_start(std::uint64_t tick, const char* prim, std::uint16_t target) noexcept;
    void prim_end(std::uint64_t tick, const char* prim, bool ok, const char* why) noexcept;
    void stuck(std::uint64_t tick, std::uint8_t level, const char* reason, float urg) noexcept;
    void llm(std::uint64_t tick, const char* tier, const char* in, const char* out,
             std::uint32_t ms) noexcept;
    void death(std::uint64_t tick, const char* cause) noexcept;
    void adv(std::uint64_t tick, std::uint32_t id) noexcept;
    void pos(std::uint64_t tick, float x, float y, float z, std::uint8_t dim) noexcept;
    // S10: residual-motion regions (emit only when n>0, gated ≤~5 Hz by the caller). Emits at most
    // kMotionMax regions; `n` is written as the full count even if the array is longer (defensive).
    void motion(std::uint64_t tick, const MotionRegion* regions, std::uint32_t n) noexcept;

private:
    void commit_(std::size_t len, std::uint64_t now_ms) noexcept;   // fwrite one line + flush cadence

    std::FILE*    f_             = nullptr;
    char*         vbuf_          = nullptr;   // setvbuf buffer (heap, malloc'd once in open())
    std::uint32_t since_flush_   = 0u;        // events since the last flush
    std::uint64_t last_flush_ms_ = 0u;        // wall ms of the last flush
    char          path_[512]     = {};
    char          line_[kMaxLine] = {};       // per-event compose scratch (fixed; no per-event alloc)
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
