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
//   "death"  d={cause} | d={cause,hp,src,dim,tod,food}    — the agent died (2nd form carries context)
//   "adv"    d={id}                                       — an advancement fired
//   "pos"    d={x,y,z,dim}                                — periodic position (route reconstruction feed)
//   "motion" d={n,regions:[{cx,cy,size,mag,dir,conf}]}    — S10 MotionSense residual-motion regions
//            (cx,cy = frame px; size = 8×8 blocks; mag = mean edge-diff; dir = radians; conf = 0..1,
//             scaled DOWN by self-motion speed). n = the number of regions (== regions.length).
//   "run"    d={commit,ep,vlm,world,note}                 — run header (emit ONCE right after open())
//   "inv"    d={item,d,n} | d={snap:1,items:[[item,n],...]}— inventory delta OR bounded snapshot (<=40)
//   "act"    d={act,item,ok,why,tries}                     — an action's result vs its expectation
//   "env"    d={tod,sky,bl,wx,sees,dim,hp,food[,biome]}    — environment/vitals at a change (biome opt.)
//   "sense"  d={fan,walk,seen,fage,lage}                   — perception health (fan 0..1; ages in ms)
//   "cmd"    d={aps,ups,mv,yvar,cps,pd,say}                — 1 Hz command-stream aggregate
//   "goal"   d={goal,why,stag,alt:[[goal,cost],...]}       — goal selection/rotation (alt <=3)
//   "combat" d={ev,src,tgt,amt}                            — a combat event (ev=dmg|melee|kill)
//   "recov"  d={man,esc,ok}                                — a recovery maneuver ran
//   "nav"    d={pl,obs,dig,ok}                             — A* nav health (path len; obstruction enum)
//   "ent"    d={cat,id,x,y,z}                              — an entity sighting (first per window)
//   "sfx"    d={sub[,x,z]}                                 — a subtitle/sound (x,z world pos optional)
//
// Types: ids/counts/level/id are JSON numbers; prim/method/reason/tier/cause/why/digest/in/out are
// JSON strings. `prim`, `method`, `reason`, `tier` are caller-supplied CONTROLLED name strings (from
// the brain's fixed enum-name tables) — passed through verbatim; `digest`, `why`, `in`, `out`, `cause`
// are FREE TEXT (game strings can contain quotes/backslashes) and are JSON-escaped here. The new kinds
// keep the same rule: `act` (act verb), `combat` (ev), `recov` (man) are CONTROLLED names (verbatim);
// `why` (act), `say` (cmd), `sub` (sfx) and EVERY `run` field are FREE TEXT (escaped). `plan` is now
// DEDUPED — an identical consecutive plan (same goal,prim,item,need,have,digest) is NOT re-emitted (it
// used to repeat verbatim every tick — dozens of copies in minutes); last-plan state resets on open().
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

    // Inventory snapshot pair as the telemetry consumes it (item id + signed net count). Domain POD —
    // the brain fills it; EventLog keeps no dependency on the item tables.
    struct InvPair { std::uint32_t item; std::int32_t n; };
    static constexpr std::uint32_t kInvSnapMax = 40u;   // pairs per "inv" snapshot line (D-4 cap)

    // One goal alternate (candidate goal + its arbitration cost) for the "goal" rationale array.
    struct GoalAlt { std::uint32_t goal; float cost; };
    static constexpr std::uint32_t kGoalAltMax = 3u;    // alternates per "goal" line (D-4 cap)

    // env(): sentinel for the OPTIONAL biome field — when biome == kNoBiome the field is omitted.
    static constexpr std::uint32_t kNoBiome = 0xFFFFFFFFu;

    EventLog() noexcept = default;
    ~EventLog() noexcept;
    EventLog(const EventLog&)            = delete;   // owns a FILE* + heap buffer
    EventLog& operator=(const EventLog&) = delete;

    // Cold: open telemetry/events_<runstamp>.jsonl (runstamp = local wall clock at this call,
    // YYYYMMDD_HHMMSS). Directory = env PHYRIAGER_TELEMETRY_DIR, else <project root>/telemetry (ProjectPaths.hpp)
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
    // COCKPIT P2 (additive kind): a routine INVOCATION — the control-bus dispatch edge, who asked
    // for what. k:"routine", d:{id (monotonic per process), script, name, src:"drive|human|llm"}.
    // prim_s/prim_e remain the EXECUTION ground truth; this marks the request that led to them.
    void routine(std::uint64_t tick, std::uint32_t inv, std::uint16_t script,
                 const char* name, const char* src) noexcept;
    // R2 (ROUTINE_LIBRARY): the routine COMPLETION record — k:"routine_e", d:{id (the same inv as
    // the dispatch edge), script, ok, why, step, gate, need, have, item}. The semantic detail is
    // MECHANICAL: the ended step's success-gate spec (what it was waiting for) + the measured
    // value at end time. This is the typed alphabet the composite automaton transitions on.
    void routine_end(std::uint64_t tick, std::uint32_t inv, std::uint16_t script, bool ok,
                     const char* why, std::uint8_t step, const char* gate,
                     float need, float have, std::uint16_t item) noexcept;
    void stuck(std::uint64_t tick, std::uint8_t level, const char* reason, float urg) noexcept;
    void llm(std::uint64_t tick, const char* tier, const char* in, const char* out,
             std::uint32_t ms) noexcept;
    // death: the base form emits d={cause} byte-for-byte as before (prev_hp < 0 = "no context",
    // the default → the EXISTING call sites keep compiling AND emitting the pinned base shape). Pass
    // a non-negative prev_hp to emit the EXTENDED form d={cause,hp,src,dim,tod,food} (hp = the health
    // just before the death; src = damage-source entity id or 0; the rest a compact env snapshot).
    void death(std::uint64_t tick, const char* cause, float prev_hp = -1.0f, std::uint32_t src = 0u,
               std::int32_t dim = 0, std::uint32_t tod = 0u, std::int32_t food = -1) noexcept;
    void adv(std::uint64_t tick, std::uint32_t id) noexcept;
    void pos(std::uint64_t tick, float x, float y, float z, std::uint8_t dim) noexcept;
    // S10: residual-motion regions (emit only when n>0, gated ≤~5 Hz by the caller). Emits at most
    // kMotionMax regions; `n` is written as the full count even if the array is longer (defensive).
    void motion(std::uint64_t tick, const MotionRegion* regions, std::uint32_t n) noexcept;

    // ── Wave-1 telemetry surface (call-site wiring lands in a later wave) ──────────────────────
    // run: the one-shot run header. All fields FREE TEXT (config strings) → escaped, bounded.
    void run(std::uint64_t tick, const char* commit, const char* ep, const char* vlm,
             const char* world, const char* note) noexcept;
    // inv: a single inventory delta (item id; d = the signed change; n = the resulting count).
    void inv_delta(std::uint64_t tick, std::uint32_t item, std::int32_t d, std::int32_t n) noexcept;
    // inv: a bounded snapshot of held items ({snap:1,items:[[item,n],…]}); emits at most kInvSnapMax
    // pairs (defensive — a longer array is truncated, never overruns the line).
    void inv_snapshot(std::uint64_t tick, const InvPair* pairs, std::uint32_t n) noexcept;
    // act: an action's outcome vs its expectation (act verb CONTROLLED; why FREE TEXT → escaped).
    void act(std::uint64_t tick, const char* act, std::uint32_t item, bool ok, const char* why,
             std::uint32_t tries) noexcept;
    // env: environment/vitals at a change. biome is OPTIONAL — pass kNoBiome (the default) to omit it.
    void env(std::uint64_t tick, std::uint32_t tod, std::uint8_t sky, std::uint8_t bl, std::uint8_t wx,
             bool sees, std::int32_t dim, float hp, std::int32_t food,
             std::uint32_t biome = kNoBiome) noexcept;
    // sense: perception-health aggregate (fan util 0..1; walk/seen counts; fage/lage = ages in ms).
    void sense(std::uint64_t tick, float fan, std::uint32_t walk, std::uint32_t seen,
               std::uint32_t fage, std::uint32_t lage) noexcept;
    // cmd: 1 Hz command-stream aggregate (say FREE TEXT → escaped; mv = any-movement bit).
    void cmd(std::uint64_t tick, float aps, float ups, bool mv, float yvar, float cps,
             std::uint32_t pd, const char* say) noexcept;
    // goal: goal selection/rotation with rationale (why FREE TEXT → escaped; alt array ≤ kGoalAltMax).
    void goal(std::uint64_t tick, std::uint32_t goal, const char* why, std::uint32_t stag,
              const GoalAlt* alt, std::uint32_t n) noexcept;
    // combat: one combat event (ev CONTROLLED = dmg|melee|kill; src/tgt entity ids or 0).
    void combat(std::uint64_t tick, const char* ev, std::uint32_t src, std::uint32_t tgt,
                float amt) noexcept;
    // recov: a recovery maneuver ran (man CONTROLLED maneuver name; esc = escalation level).
    void recov(std::uint64_t tick, const char* man, std::uint32_t esc, bool ok) noexcept;
    // nav: A* nav health (path length; obstruction enum; dig/ok bits).
    void nav(std::uint64_t tick, std::uint32_t pl, std::uint32_t obs, bool dig, bool ok) noexcept;
    // ent: an entity sighting (cat = category; id = entity id; x,y,z = world pos).
    void ent(std::uint64_t tick, std::uint32_t cat, std::uint32_t id, float x, float y,
             float z) noexcept;
    // sfx: a subtitle/sound. The world position is OPTIONAL — pass has_pos=false (the default) to omit.
    void sfx(std::uint64_t tick, const char* sub, bool has_pos = false, float x = 0.0f,
             float z = 0.0f) noexcept;

private:
    void commit_(std::size_t len, std::uint64_t now_ms) noexcept;   // fwrite one line + flush cadence

    std::FILE*    f_             = nullptr;
    char*         vbuf_          = nullptr;   // setvbuf buffer (heap, malloc'd once in open())
    std::uint32_t since_flush_   = 0u;        // events since the last flush
    std::uint64_t last_flush_ms_ = 0u;        // wall ms of the last flush
    char          path_[512]     = {};
    char          line_[kMaxLine] = {};       // per-event compose scratch (fixed; no per-event alloc)

    // plan() dedupe state (contract: an identical consecutive plan is NOT re-emitted). The key is the
    // 6-tuple (goal,prim,item,need,have,digest) — `method` is deliberately NOT part of the key, per
    // the pinned dedupe contract. Fixed buffers → zero heap on the plan path; reset in open().
    bool          plan_seen_    = false;
    std::uint16_t last_goal_    = 0u;
    std::uint16_t last_item_    = 0u;
    std::uint32_t last_need_    = 0u;
    std::uint32_t last_have_    = 0u;
    char          last_prim_[96]              = {};   // truncated prim (controlled short token)
    char          last_digest_[kDigestMax + 1] = {};  // truncated digest (== the emitted source span)
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
