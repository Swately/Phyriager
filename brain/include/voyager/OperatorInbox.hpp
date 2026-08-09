// brain/include/voyager/OperatorInbox.hpp
// The LLM-operator command channel — routine-level actuation over a FILE, no ABI change.
//
// WHY (2026-08-06): the Phyriager premise is that an LLM occupies the role (role/PHYRIAGER_ROLE.md).
// It already had eyes — the view bridge's /status.json, telemetry, screen_peek — but no HANDS at the
// right altitude: the brain ran fully autonomous (maintenance goals + advancement curriculum) with no
// way for an operator LLM to say "pursue THIS now" short of recompiling. Chat task-intake (VISION §3)
// is the eventual channel; this file is the same seam delivered TODAY, without the chat capture, the
// tier ladder enforcement, or an ABI bump: a JSONL inbox the brain polls at slow cadence.
//
// CONTRACT
//   inbox : <state_dir>/operator_inbox.jsonl  — append-only; one JSON object per line:
//       {"op":"goal","item":"iron_pickaxe","count":1}   pursue item (name, not id — ids shift, names don't)
//       {"op":"clear"}                                   drop the operator goal → autonomy resumes
//       {"op":"pause"}                                   goal-level idle (survival drives STAY live)
//       {"op":"resume"}
//       {"op":"say","text":"hola"}                       one-shot chat narration (≤63 bytes, the ABI field)
//       {"op":"manual"}                                  COCKPIT manual mode: every autonomous layer
//                                                        stands down (survival included) — routines
//                                                        only. Per-process; re-send after a restart.
//       {"op":"auto"}                                    back to full autonomy (the default)
//       {"op":"drive","drive":"light","on":false}        toggle ONE autonomous drive (auto mode).
//                                                        names: survival shelter homeostat light
//                                                        explore odc curation mlg. manual = all off.
//       {"op":"run","routine":"chop_tree","params":[6]}  run a catalog routine (name or numeric id).
//                                                        params (≤3 floats) override the routine's declared
//                                                        defaults. Queue of one — latest run wins; it posts
//                                                        to the brain's ScriptRequest slot at the operator
//                                                        tier (urgency 60) when the executor is idle.
//       {"op":"stop"}                                    abort the active routine + drop any queued run
//   outbox: <state_dir>/operator_outbox.jsonl — one ack per consumed line:
//       {"line":N,"op":"goal","ok":true,"item":"iron_pickaxe","id":670}
//       {"line":N,"op":"goal","ok":false,"err":"unknown item 'iron_pickaxe2'"}
//   The brain NEVER truncates the inbox — it remembers its read offset. Feedback loops close by the
//   operator reading the outbox + /status.json, not by trusting the write went through.
//
// WHAT THIS IS NOT: not the trust boundary. Whoever can write the file IS the operator (filesystem
// access on the bot's machine = T4 by possession). The chat ladder (VISION §5.1) governs in-game
// strangers and is unaffected. And it is NOT tick-level control — ops set the standing GOAL; the
// body still decides how, and survival still preempts (§3 of the role file: preemption is correct).
//
// Dogmas: cold path only (slow cadence), fixed buffers, noexcept; the hot loop never touches disk.
#pragma once
#include <cstdint>
#include <cstdio>

namespace phyriad::voyager {

class ItemTable;   // fwd — poll() resolves item names against the brain's loaded table
namespace motionscript { struct MotionCatalog; }   // fwd — poll() resolves routine names/ids (inc 8)
namespace composite { struct CompositeCatalog; }   // fwd — poll() resolves composite names/ids (§4.5)

// ── GOALS BY PROMPT (operator directive 2026-08-08) ──────────────────────────────────────
// "phyriager esta atado al modo de metas de los logros, esto lo dejaremos como opcional o
// demo, e implementaremos un sistema de metas por prompts."
//
// The advancement frontier used to be the agent's default source of purpose: whenever no
// operator goal stood, world_graph.next_goal() cost-picked the cheapest reachable
// advancement. That is now ONE selectable mode, not the floor.
//
//   prompt      (default) — purpose comes from the request queue below. Self-sustenance
//                           (bootstrap tools, maintenance) still selects, because an agent
//                           that cannot keep a pickaxe cannot honour any prompt either.
//   advancement (demo)    — the legacy full cascade, frontier + backstop included.
//   off                   — the queue and nothing else; empty queue = no objective.
enum class GoalMode : std::uint8_t { Prompt = 0u, Advancement = 1u, Off = 2u };

// Where a goal came from. The chat layer will make this load-bearing: a request typed by a
// stranger in public chat must be distinguishable from one the operator authorised, and the
// only way to keep that distinction is to carry it on the goal itself, from the moment of
// intake. Recording it now costs nothing and makes the guard possible later.
enum class GoalSource : std::uint8_t { Operator = 0u, Player = 1u, Autonomous = 2u };

struct GoalRequest {
    std::uint16_t item     = 0u;        // resolved item id (0 = empty slot)
    std::uint16_t count    = 1u;
    std::uint32_t id       = 0u;        // monotonic per process — the handle for a completion record
    std::uint64_t created  = 0u;        // game tick at intake (0 = unknown)
    GoalSource    source   = GoalSource::Operator;
    char          who[18]  = {};        // requester name (a MC name is <=16 chars) — "" = the operator
    char          intent[64] = {};      // the words as asked, kept verbatim for narration and audit
};

struct OperatorTask {
    bool          active     = false;   // an operator goal is standing
    bool          paused     = false;   // goal-level idle (drives unaffected)
    std::uint16_t goal_item  = 0u;      // resolved item id (0 = none) — mirrors queue head
    std::uint16_t goal_count = 1u;
    // The prompt queue. Depth 4 because requests arrive in conversation ("consigue madera",
    // "ahora piedra") and silently dropping the second is the behaviour a person notices.
    static constexpr int kGoalQueueMax = 4;
    GoalRequest   goals[kGoalQueueMax]{};
    int           n_goals    = 0;       // queue length; goals[0] is the one being pursued
    std::uint32_t next_goal_id = 1u;
    GoalMode      goal_mode  = GoalMode::Prompt;
    char          say[64]    = {};      // one-shot narration; consumed by consume_say()
    // PUBLIC SPEECH (v6): {"op":"say","text":"...","public":true} sends the line to the SERVER
    // instead of the bot's own client log. Separate buffer because the public line is longer and
    // because narration must never become speech by sharing a field.
    char          say_public[236] = {};
    bool          say_public_pending = false;
    bool          say_pending = false;
    bool          manual     = false;   // COCKPIT manual mode: autonomous layers stand down, routines only
    // Granular drive mask (operator 2026-08-08: "Seeking light causa un ruido extremo") — the
    // autonomous drives are the built-in TOGGLEABLES. A set bit DISABLES that drive in auto mode;
    // manual remains the master (everything off). Ops: {"op":"drive","drive":"light","on":false}.
    std::uint16_t drives_off = 0u;
    // STANDING TOGGLES (operator 2026-08-09: "toggles que mantengan algo activo") — persistent
    // intents that fill otherwise-idle ticks in BOTH modes; never fight an active routine/drive.
    bool  float_on   = true;    // in water + idle tick → hold jump (stay afloat). Default ON.
    bool  sneak_on   = false;   // BRIDGE (obstacle course 6): hold sneak on every emitted step —
                                // the operator's teachable "toggle de agacharse". {"op":"sneak","on":b}.
    // FACE-POINT (obstacle course 6): {"op":"face","x":X,"y":Y,"z":Z} — for ~1.5 s the brain
    // computes yaw/pitch from the LIVE body position toward the point and emits the look. Robust
    // to any parking spot (a fixed-bearing routine misses when the goto parks one cell off).
    std::uint16_t face_ticks = 0u;
    float face_x = 0.0f, face_y = 0.0f, face_z = 0.0f;
    // STANCE HOLD ({"op":"hold","x":X,"z":Z,"ticks":N}) — emit the bridge stance command VERBATIM
    // (sneak + use + a move target, placeable equipped) for N ticks with NO pathfinding. It isolates
    // the CLIENT's ability to hold inputs from the A* layer that normally produces the stance: when
    // the maneuver fails, this says whether the three inputs were even held. General diagnostic, not
    // course-specific — any "the body will not sustain X" question is answered the same way.
    std::uint16_t hold_ticks = 0u;
    float hold_x = 0.0f, hold_z = 0.0f;
    bool  goto_active = false;  // standing nav goal: pursue (goto_x,goto_z) every idle tick via
    float goto_x = 0.0f;        // the pathfinder until arrival (auto-clears + outbox record) or
    float goto_z = 0.0f;        // {"op":"goto"} with no coords clears it.
    // inc 8 (COCKPIT control bus) — routine-level run/stop, resolved against the MotionCatalog:
    bool          run_pending = false;  // a run request is standing (queue of one; latest wins)
    std::uint16_t run_script  = 0u;     // resolved script id
    float         run_p0 = 0.0f, run_p1 = 0.0f, run_p2 = 0.0f;  // given params over the def's defaults
    bool          stop_pending = false; // abort the active script (one-shot)
};

class OperatorInbox {
public:
    // Remember paths; create neither file. Missing inbox = no commands, silently fine.
    void init(const char* state_dir) noexcept;

    // Read any NEW inbox lines, apply them, ack each to the outbox. Call at slow cadence
    // (~1 Hz); returns the number of lines consumed. Never throws, never blocks the loop
    // meaningfully (bounded lines per call). `scripts` enables the run/stop ops (inc 8);
    // nullptr keeps the goal/say subset working and acks run with an error.
    int poll(const ItemTable& items, const motionscript::MotionCatalog* scripts = nullptr,
             const composite::CompositeCatalog* composites = nullptr) noexcept;

    [[nodiscard]] const OperatorTask& task() const noexcept { return task_; }

    // If a say is pending, copy it into `dst` (the RawCommand.say field) and clear the
    // pending flag. Returns true exactly once per say op.
    bool consume_say(char* dst, std::size_t cap) noexcept;

    // PUBLIC SPEECH: fills the command's say_public and returns true exactly once per queued line.
    bool consume_say_public(char* dst, std::size_t cap) noexcept {
        if (!task_.say_public_pending || !dst || cap == 0) return false;
        std::snprintf(dst, cap, "%s", task_.say_public);
        task_.say_public_pending = false;
        return true;
    }

    // If a run is pending, copy the resolved script id + params out and clear the flag.
    // Returns true exactly once per run op (the brain posts it to its ScriptRequest slot).
    bool consume_run(std::uint16_t& id, float& p0, float& p1, float& p2) noexcept;

    // True exactly once per stop op. Firing with no active script is fine — abort is idempotent.
    bool consume_stop() noexcept;

    // Standing-goto arrival: the brain clears the goal when the bot gets there.
    void clear_goto() noexcept { task_.goto_active = false; save_toggles(); }

    // ── prompt-goal queue ────────────────────────────────────────────────────────────────
    // Enqueue a request. Returns the assigned id, or 0 if the queue is full (a full queue is
    // REFUSED loudly rather than silently dropping the oldest — a request the agent accepted
    // and then forgot is worse than one it declined).
    std::uint32_t push_goal(std::uint16_t item, std::uint16_t count, GoalSource src,
                            const char* who, const char* intent, std::uint64_t tick) noexcept;

    // Retire the head (satisfied or abandoned) and promote the next. Returns true if a goal
    // was actually retired. `why` lands in the outbox record so the LLM can replan on it.
    bool pop_goal(const char* why) noexcept;

    // The goal being pursued, or nullptr when the queue is empty.
    [[nodiscard]] const GoalRequest* head_goal() const noexcept {
        return task_.n_goals > 0 ? &task_.goals[0] : nullptr;
    }
    void clear_goals() noexcept;

    // The brain stamps the current game tick before polling, so an intake can record WHEN it
    // was asked without the inbox reaching for a clock it does not own.
    void set_tick_hint(std::uint64_t t) noexcept { tick_hint_ = t; }

    // FACE-POINT: consume one facing tick; fills the target while active. Transient (no persist).
    bool face_tick(float& fx, float& fy, float& fz) noexcept {
        if (task_.face_ticks == 0u) return false;
        --task_.face_ticks; fx = task_.face_x; fy = task_.face_y; fz = task_.face_z; return true;
    }

    // STANCE HOLD: consume one hold tick; fills the move target while active. Transient (no persist).
    bool hold_tick(float& hx, float& hz) noexcept {
        if (task_.hold_ticks == 0u) return false;
        --task_.hold_ticks; hx = task_.hold_x; hz = task_.hold_z; return true;
    }

    // R2 (ROUTINE_LIBRARY): append a routine COMPLETION record to the outbox — the typed result
    // the LLM replans on: {"run":N,"routine":...,"id":...,"ok":...,"why":...,"step":...,
    // "detail":{"gate":...,"need":...,"have":...,"item":...}}. ok:false carries WHAT was being
    // waited for (the ended step's success gate) + the MEASURED value — "craft failed: inv_has
    // item 8 need 1 have 0" is exactly the operator's craft-without-wood example, produced
    // mechanically from the gate + perception, never invented. No "line" field → the restart
    // replay guard's watermark scan is unaffected.
    void complete(std::uint32_t run, const char* routine, std::uint16_t id, bool ok,
                  const char* why, std::uint8_t step, const char* gate,
                  float need, float have, std::uint16_t item) noexcept;

private:
    void ack(long line, const char* op, bool ok, const char* extra) noexcept;
    // STANDING-TOGGLE PERSISTENCE (2026-08-08, the "boxed-in spin after redeploy" regression):
    // manual/drives_off/float/goto are ABSOLUTE STATE, not edges — they survive a brain restart
    // via state/standing_toggles.json (rewritten on every change, reloaded by init()). Without
    // this, every redeploy woke the drives and the boxed-in reflex spun the agent in place.
    void save_toggles() noexcept;
    void load_toggles() noexcept;

    OperatorTask task_{};
    char inbox_path_[512]  = {};
    char outbox_path_[512] = {};
    char toggles_path_[512] = {};
    std::uint64_t tick_hint_ = 0u;   // last game tick the brain saw (stamped onto intakes)
    long offset_ = 0;     // byte offset consumed so far (process lifetime only; on restart the
                          // file is re-read from 0 and lines <= skip_until_ are skipped)
    long line_no_ = 0;
    long skip_until_ = 0; // restart-replay guard: highest line already ACKED in the outbox,
                          // seeded by init(). The goal/say ops were replay-safe (absolute state);
                          // the run op is an EDGE — replaying it re-executes the routine.
};

}  // namespace phyriad::voyager

// Made with my soul - Swately <3
