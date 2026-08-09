// brain/src/OperatorInbox.cpp — see the header for the contract and the why.
#include "voyager/OperatorInbox.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/MotionScript.hpp"   // inc 8: run/stop resolve routines against the MotionCatalog
#include "voyager/CompositeRunner.hpp" // §4.5: run also resolves composites (ids >= 200)

#include <cstring>
#include <cstdlib>

namespace phyriad::voyager {
namespace {

// Extract a JSON string field ("key":"value") from a line into out. Hand-rolled scanner in the
// codebase's own style (the readers here are scanners, not a JSON library). Returns false if absent.
bool json_str(const char* line, const char* key, char* out, std::size_t cap) noexcept {
    char pat[48];
    std::snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = std::strstr(line, pat);
    if (!p) return false;
    p = std::strchr(p + std::strlen(pat), ':');
    if (!p) return false;
    p = std::strchr(p, '"');
    if (!p) return false;
    ++p;
    std::size_t i = 0;
    while (*p && *p != '"' && i + 1 < cap) out[i++] = *p++;
    out[i] = '\0';
    return *p == '"';
}

// Extract a JSON integer field ("key":N). Returns fallback if absent.
long json_int(const char* line, const char* key, long fallback) noexcept {
    char pat[48];
    std::snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = std::strstr(line, pat);
    if (!p) return fallback;
    p = std::strchr(p + std::strlen(pat), ':');
    if (!p) return fallback;
    return std::strtol(p + 1, nullptr, 10);
}

// Extract a JSON float array ("key":[1,2.5]) into out, overwriting only the slots present.
// Returns the count parsed (0 = absent/empty/not-an-array). Bounded by cap.
int json_floats(const char* line, const char* key, float* out, int cap) noexcept {
    char pat[48];
    std::snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char* p = std::strstr(line, pat);
    if (!p) return 0;
    p = std::strchr(p + std::strlen(pat), ':');
    if (!p) return 0;
    p = std::strchr(p, '[');
    if (!p) return 0;
    ++p;
    int n = 0;
    while (n < cap) {
        char* end = nullptr;
        const double v = std::strtod(p, &end);
        if (end == p) break;   // ']' or garbage — stop parsing, keep what we have
        out[n++] = static_cast<float>(v);
        p = end;
        while (*p == ' ') ++p;
        if (*p != ',') break;
        ++p;
    }
    return n;
}

}  // namespace

void OperatorInbox::init(const char* state_dir) noexcept {
    std::snprintf(inbox_path_,  sizeof(inbox_path_),  "%s/operator_inbox.jsonl",  state_dir ? state_dir : ".");
    std::snprintf(outbox_path_, sizeof(outbox_path_), "%s/operator_outbox.jsonl", state_dir ? state_dir : ".");
    std::snprintf(toggles_path_, sizeof(toggles_path_), "%s/standing_toggles.json", state_dir ? state_dir : ".");
    load_toggles();

    // Restart-replay guard (inc 8 follow-up): the run op is an EDGE, not absolute state — a
    // restart that replays the whole inbox would re-EXECUTE every historical run (observed live
    // 2026-08-07: a restarted brain re-ran a chop_tree from an hour earlier). Seed the skip
    // watermark from the outbox (highest acked "line":N), same pattern as the mod's supervisor
    // channel seedLastIdFromResults. Unreadable/absent outbox -> watermark 0 = replay everything,
    // which is the price of losing the ack file, never a crash. Caveat (accepted, as in the mod):
    // truncating the INBOX desyncs line numbers — clear BOTH files together or neither.
    skip_until_ = 0;
    std::FILE* f = std::fopen(outbox_path_, "rb");
    if (!f) return;
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        const long n = json_int(line, "line", 0);
        if (n > skip_until_) skip_until_ = n;
    }
    std::fclose(f);
}

void OperatorInbox::save_toggles() noexcept {
    std::FILE* f = std::fopen(toggles_path_, "wb");
    if (!f) return;   // an unwritable state dir must not take the agent down with it
    std::fprintf(f, "{\"manual\":%s,\"drives_off\":%u,\"float_on\":%s,\"sneak_on\":%s,"
                    "\"goto_active\":%s,\"goto_x\":%.3f,\"goto_z\":%.3f,\"goal_mode\":%u}\n",
                 task_.manual ? "true" : "false",
                 static_cast<unsigned>(task_.drives_off),
                 task_.float_on ? "true" : "false",
                 task_.sneak_on ? "true" : "false",
                 task_.goto_active ? "true" : "false",
                 static_cast<double>(task_.goto_x), static_cast<double>(task_.goto_z),
                 static_cast<unsigned>(task_.goal_mode));
    std::fclose(f);
}

void OperatorInbox::load_toggles() noexcept {
    std::FILE* f = std::fopen(toggles_path_, "rb");
    if (!f) return;                        // first boot — compiled defaults stand
    char line[256] = {};
    const bool got = std::fgets(line, sizeof(line), f) != nullptr;
    std::fclose(f);
    if (!got) return;
    task_.manual      = std::strstr(line, "\"manual\":true")      != nullptr;
    // goal_mode persists like every other standing toggle: the source of the agent's purpose
    // must survive a brain restart, or a redeploy silently hands it back to the advancement
    // frontier. Absent key (a file written before this field existed) → Prompt, the new default.
    {
        const long gm = json_int(line, "goal_mode", static_cast<long>(GoalMode::Prompt));
        task_.goal_mode = (gm == 1) ? GoalMode::Advancement
                        : (gm == 2) ? GoalMode::Off
                                    : GoalMode::Prompt;
    }
    task_.drives_off  = static_cast<std::uint16_t>(json_int(line, "drives_off", 0));
    task_.float_on    = std::strstr(line, "\"float_on\":false")   == nullptr;   // default ON
    task_.sneak_on    = std::strstr(line, "\"sneak_on\":true")    != nullptr;   // default OFF
    task_.goto_active = std::strstr(line, "\"goto_active\":true") != nullptr;
    const char* px = std::strstr(line, "\"goto_x\":");
    const char* pz = std::strstr(line, "\"goto_z\":");
    if (px) task_.goto_x = static_cast<float>(std::strtod(px + 9, nullptr));
    if (pz) task_.goto_z = static_cast<float>(std::strtod(pz + 9, nullptr));
    if (!(px && pz)) task_.goto_active = false;    // torn file — never pursue a half-read goal
}

void OperatorInbox::ack(long line, const char* op, bool ok, const char* extra) noexcept {
    std::FILE* f = std::fopen(outbox_path_, "ab");
    if (!f) return;   // an unwritable ack must not take the agent down with it
    std::fprintf(f, "{\"line\":%ld,\"op\":\"%s\",\"ok\":%s%s%s}\n",
                 line, op ? op : "?", ok ? "true" : "false",
                 (extra && extra[0]) ? "," : "", (extra && extra[0]) ? extra : "");
    std::fclose(f);
}

int OperatorInbox::poll(const ItemTable& items, const motionscript::MotionCatalog* scripts,
                        const composite::CompositeCatalog* composites) noexcept {
    if (!inbox_path_[0]) return 0;
    std::FILE* f = std::fopen(inbox_path_, "rb");
    if (!f) return 0;                       // no inbox yet — not an error, just no operator

    if (std::fseek(f, offset_, SEEK_SET) != 0) { std::fclose(f); return 0; }

    char line[512];
    int consumed = 0;
    // Bounded per call: an operator dumping 10k lines must not stall a perception tick.
    while (consumed < 32 && std::fgets(line, sizeof(line), f)) {
        // Only consume COMPLETE lines: a torn tail (writer mid-append) is left for the next poll.
        const std::size_t len = std::strlen(line);
        if (len == 0) break;
        if (line[len - 1] != '\n') break;
        offset_ += static_cast<long>(len);
        ++line_no_;
        if (line_no_ <= skip_until_) continue;   // already acked by a previous process — no re-run, no re-ack
        ++consumed;

        char op[24] = {};
        if (!json_str(line, "op", op, sizeof(op))) { ack(line_no_, "?", false, "\"err\":\"no op field\""); continue; }

        if (std::strcmp(op, "goal") == 0) {
            char item[64] = {};
            if (!json_str(line, "item", item, sizeof(item))) {
                ack(line_no_, op, false, "\"err\":\"goal without item\""); continue;
            }
            const std::uint16_t id = items.id_of(item);
            if (id == ItemTable::kInvalidId) {
                char ex[96]; std::snprintf(ex, sizeof(ex), "\"err\":\"unknown item '%s'\"", item);
                ack(line_no_, op, false, ex); continue;
            }
            // GOALS BY PROMPT: a goal is now a QUEUED REQUEST carrying its provenance and the
            // words it was asked in, not a pair of fields overwritten in place. "consigue madera"
            // followed by "ahora piedra" must produce two goals in order, not one lost one.
            std::uint16_t want = static_cast<std::uint16_t>(json_int(line, "count", 1));
            if (want == 0u) want = 1u;
            char who[18] = {};    (void)json_str(line, "who", who, sizeof(who));
            char intent[64] = {}; (void)json_str(line, "intent", intent, sizeof(intent));
            // source: "player" only when explicitly declared; anything else is the operator
            // channel. Defaulting the OTHER way would silently grant a stranger operator trust.
            char srcs[16] = {};   (void)json_str(line, "source", srcs, sizeof(srcs));
            const GoalSource src = (std::strcmp(srcs, "player") == 0) ? GoalSource::Player
                                                                     : GoalSource::Operator;
            // "replace":true keeps the old overwrite semantics for a caller that wants exactly
            // one standing goal (the supervisor scripts rely on it).
            const bool replace = (std::strstr(line, "\"replace\":true") != nullptr);
            if (replace) clear_goals();
            const std::uint32_t gid = push_goal(id, want, src, who, intent, tick_hint_);
            if (gid == 0u) {
                ack(line_no_, op, false,
                    "\"err\":\"goal queue full (4) — clear or let one finish\""); continue;
            }
            task_.paused = false;   // a new goal implies "go"
            char ex[224]; std::snprintf(ex, sizeof(ex),
                "\"item\":\"%s\",\"id\":%u,\"count\":%u,\"goal_id\":%u,\"queued\":%d,"
                "\"source\":\"%s\",\"who\":\"%s\"",
                item, id, want, gid, task_.n_goals,
                src == GoalSource::Player ? "player" : "operator", who);
            ack(line_no_, op, true, ex);
        } else if (std::strcmp(op, "clear") == 0) {
            clear_goals();
            ack(line_no_, op, true, "\"detail\":\"goal queue emptied\"");
        } else if (std::strcmp(op, "goalmode") == 0) {
            // The restructure's switch: where PURPOSE comes from when the queue is empty.
            char m[16] = {};
            if (!json_str(line, "mode", m, sizeof(m))) {
                ack(line_no_, op, false, "\"err\":\"goalmode needs mode: prompt|advancement|off\"");
                continue;
            }
            if      (std::strcmp(m, "prompt") == 0)      task_.goal_mode = GoalMode::Prompt;
            else if (std::strcmp(m, "advancement") == 0) task_.goal_mode = GoalMode::Advancement;
            else if (std::strcmp(m, "off") == 0)         task_.goal_mode = GoalMode::Off;
            else {
                ack(line_no_, op, false, "\"err\":\"mode must be prompt|advancement|off\"");
                continue;
            }
            save_toggles();
            char ex[160]; std::snprintf(ex, sizeof(ex),
                "\"mode\":\"%s\",\"detail\":\"%s\"", m,
                task_.goal_mode == GoalMode::Prompt
                    ? "purpose comes from the prompt queue; self-sustenance still selects"
                    : task_.goal_mode == GoalMode::Advancement
                        ? "legacy demo: the advancement frontier picks when the queue is empty"
                        : "queue only — an empty queue means no objective");
            ack(line_no_, op, true, ex);
        } else if (std::strcmp(op, "pause") == 0) {
            task_.paused = true;
            ack(line_no_, op, true, "\"detail\":\"goal-level idle; survival drives stay live\"");
        } else if (std::strcmp(op, "resume") == 0) {
            task_.paused = false;
            ack(line_no_, op, true, nullptr);
        } else if (std::strcmp(op, "manual") == 0) {
            task_.manual = true;
            save_toggles();
            ack(line_no_, op, true, "\"detail\":\"autonomous layers OFF — routines only (persisted across restarts)\"");
        } else if (std::strcmp(op, "auto") == 0) {
            task_.manual = false;
            save_toggles();
            ack(line_no_, op, true, "\"detail\":\"full autonomy resumes\"");
        } else if (std::strcmp(op, "drive") == 0) {
            // Granular toggle for ONE autonomous drive (auto-mode composition; manual = all off).
            static constexpr const char* kDriveNames[8] = {
                "survival", "shelter", "homeostat", "light", "explore", "odc", "curation", "mlg"};
            char dname[16] = {};
            int bit = -1;
            if (json_str(line, "drive", dname, sizeof(dname)))
                for (int i = 0; i < 8; ++i)
                    if (std::strcmp(dname, kDriveNames[i]) == 0) { bit = i; break; }
            if (bit < 0) {
                ack(line_no_, op, false, "\"err\":\"unknown drive (names: survival shelter homeostat "
                                         "light explore odc curation mlg)\"");
            } else {
                // JSON booleans: strtol("true")==0 would invert intent — match the literal spellings.
                const bool on = !(std::strstr(line, "\"on\":false") || std::strstr(line, "\"on\":0"));
                if (on) task_.drives_off &= static_cast<std::uint16_t>(~(1u << bit));
                else    task_.drives_off |= static_cast<std::uint16_t>(1u << bit);
                save_toggles();
                char ex[96]; std::snprintf(ex, sizeof(ex), "\"drive\":\"%s\",\"on\":%s,\"mask\":%u",
                                           dname, on ? "true" : "false",
                                           static_cast<unsigned>(task_.drives_off));
                ack(line_no_, op, true, ex);
            }
        } else if (std::strcmp(op, "face") == 0) {
            const char* px2 = std::strstr(line, "\"x\":");
            const char* py2 = std::strstr(line, "\"y\":");
            const char* pz2 = std::strstr(line, "\"z\":");
            if (px2 && py2 && pz2) {
                task_.face_x = static_cast<float>(std::strtod(px2 + 4, nullptr));
                task_.face_y = static_cast<float>(std::strtod(py2 + 4, nullptr));
                task_.face_z = static_cast<float>(std::strtod(pz2 + 4, nullptr));
                task_.face_ticks = 30u;
                ack(line_no_, op, true, "\"detail\":\"facing the point for ~1.5s (live-computed look)\"");
            } else {
                ack(line_no_, op, false, "\"err\":\"face needs x,y,z\"");
            }
        } else if (std::strcmp(op, "hold") == 0) {
            // STANCE HOLD: the bridge stance on demand, with the pathfinder OUT of the loop.
            // {"op":"hold","x":X,"z":Z,"ticks":N} — N ticks of sneak+use+move-toward-(X,Z).
            const char* hx2 = std::strstr(line, "\"x\":");
            const char* hz2 = std::strstr(line, "\"z\":");
            if (hx2 && hz2) {
                task_.hold_x = static_cast<float>(std::strtod(hx2 + 4, nullptr));
                task_.hold_z = static_cast<float>(std::strtod(hz2 + 4, nullptr));
                long tk = json_int(line, "ticks", 100);
                if (tk < 1)    tk = 1;
                if (tk > 1200) tk = 1200;          // ≤60 s: a diagnostic, never a standing intent
                task_.hold_ticks = static_cast<std::uint16_t>(tk);
                char ex[128]; std::snprintf(ex, sizeof(ex),
                    "\"x\":%.2f,\"z\":%.2f,\"ticks\":%ld,\"detail\":\"stance held (sneak+use+move), no A*\"",
                    static_cast<double>(task_.hold_x), static_cast<double>(task_.hold_z), tk);
                ack(line_no_, op, true, ex);
            } else {
                ack(line_no_, op, false, "\"err\":\"hold needs x,z (ticks optional, default 100)\"");
            }
        } else if (std::strcmp(op, "sneak") == 0) {
            task_.sneak_on = !(std::strstr(line, "\"on\":false") || std::strstr(line, "\"on\":0"));
            save_toggles();
            ack(line_no_, op, true, task_.sneak_on ? "\"detail\":\"sneak ON (held on every step — bridge stance)\""
                                                   : "\"detail\":\"sneak OFF\"");
        } else if (std::strcmp(op, "float") == 0) {
            task_.float_on = !(std::strstr(line, "\"on\":false") || std::strstr(line, "\"on\":0"));
            save_toggles();
            ack(line_no_, op, true, task_.float_on ? "\"detail\":\"float ON (idle-in-water holds jump)\""
                                                   : "\"detail\":\"float OFF\"");
        } else if (std::strcmp(op, "goto") == 0) {
            // Standing nav goal: {"op":"goto","x":X,"z":Z} sets it; {"op":"goto"} clears it.
            const char* px = std::strstr(line, "\"x\":");
            const char* pz = std::strstr(line, "\"z\":");
            if (px && pz) {
                task_.goto_x = static_cast<float>(std::strtod(px + 4, nullptr));
                task_.goto_z = static_cast<float>(std::strtod(pz + 4, nullptr));
                task_.goto_active = true;
                save_toggles();
                char ex[96]; std::snprintf(ex, sizeof(ex), "\"detail\":\"standing goto (%.1f, %.1f)\"",
                                           static_cast<double>(task_.goto_x),
                                           static_cast<double>(task_.goto_z));
                ack(line_no_, op, true, ex);
            } else {
                task_.goto_active = false;
                save_toggles();
                ack(line_no_, op, true, "\"detail\":\"standing goto cleared\"");
            }
        } else if (std::strcmp(op, "say") == 0) {
            // "public":true → SPEAK to the server (the mouth); otherwise narrate locally.
            const bool pub = (std::strstr(line, "\"public\":true") != nullptr);
            if (pub) {
                if (json_str(line, "text", task_.say_public, sizeof(task_.say_public))) {
                    // Refuse a slash HERE too, not only in the mod: defence in depth, and the
                    // refusal is visible in the ack where the caller (an LLM) can read it.
                    if (task_.say_public[0] == '/') {
                        task_.say_public[0] = '\0';
                        ack(line_no_, op, false,
                            "\"err\":\"a public line may not start with '/' — the agent never types commands\"");
                    } else {
                        task_.say_public_pending = true;
                        ack(line_no_, op, true, "\"detail\":\"queued for public chat\"");
                    }
                } else {
                    ack(line_no_, op, false, "\"err\":\"say without text\"");
                }
            } else if (json_str(line, "text", task_.say, sizeof(task_.say))) {
                task_.say_pending = true;
                ack(line_no_, op, true, nullptr);
            } else {
                ack(line_no_, op, false, "\"err\":\"say without text\"");
            }
        } else if (std::strcmp(op, "run") == 0) {
            // inc 8 (COCKPIT): run a catalog routine by name or numeric id. ok:true means the
            // request is QUEUED — completion feedback closes via telemetry (prim_s/prim_e) and
            // the view, never by trusting this ack.
            if (!scripts) { ack(line_no_, op, false, "\"err\":\"no script catalog\""); continue; }
            const motionscript::MotionScriptDef* def = nullptr;
            char rname[24] = {};
            if (json_str(line, "routine", rname, sizeof(rname))) {
                def = scripts->find_by_name(rname);
            } else {
                const long rid = json_int(line, "routine", -1);
                if (rid > 0 && rid <= 0xFFFF) def = scripts->find(static_cast<std::uint16_t>(rid));
            }
            if (!def && composites) {
                // §4.5: not a leaf routine — try the composite catalog (by name, then numeric id).
                const composite::CompositeDef* comp = rname[0] ? composites->find_by_name(rname) : nullptr;
                if (!comp && !rname[0]) {
                    const long rid = json_int(line, "routine", -1);
                    if (rid >= 200 && rid <= 0xFFFF) comp = composites->find(static_cast<std::uint16_t>(rid));
                }
                if (comp) {
                    task_.run_script = comp->id;
                    task_.run_p0 = task_.run_p1 = task_.run_p2 = 0.0f;   // composites carry per-state params
                    task_.run_pending = true;
                    char ex[160]; std::snprintf(ex, sizeof(ex),
                                                "\"routine\":\"%s\",\"id\":%u,\"kind\":\"composite\"",
                                                comp->name, comp->id);
                    ack(line_no_, op, true, ex); continue;
                }
            }
            if (!def) {
                char ex[96]; std::snprintf(ex, sizeof(ex), "\"err\":\"unknown routine '%s'\"",
                                           rname[0] ? rname : "?");
                ack(line_no_, op, false, ex); continue;
            }
            float pv[3] = { def->p0, def->p1, def->p2 };   // declared defaults; given params overwrite
            json_floats(line, "params", pv, 3);
            task_.run_script = def->id;
            task_.run_p0 = pv[0]; task_.run_p1 = pv[1]; task_.run_p2 = pv[2];
            task_.run_pending = true;
            char ex[160]; std::snprintf(ex, sizeof(ex),
                                        "\"routine\":\"%s\",\"id\":%u,\"p\":[%g,%g,%g]",
                                        def->name, def->id,
                                        static_cast<double>(pv[0]), static_cast<double>(pv[1]),
                                        static_cast<double>(pv[2]));
            ack(line_no_, op, true, ex);
        } else if (std::strcmp(op, "stop") == 0) {
            task_.stop_pending = true;
            task_.run_pending  = false;   // "stop" also cancels a queued run — stop means stop
            ack(line_no_, op, true, "\"detail\":\"abort active routine; queued run cleared\"");
        } else {
            char ex[64]; std::snprintf(ex, sizeof(ex), "\"err\":\"unknown op '%s'\"", op);
            ack(line_no_, op, false, ex);
        }
    }
    std::fclose(f);
    return consumed;
}

bool OperatorInbox::consume_say(char* dst, std::size_t cap) noexcept {
    if (!task_.say_pending || !dst || cap == 0) return false;
    std::snprintf(dst, cap, "%s", task_.say);
    task_.say_pending = false;
    return true;
}

bool OperatorInbox::consume_run(std::uint16_t& id, float& p0, float& p1, float& p2) noexcept {
    if (!task_.run_pending) return false;
    id = task_.run_script;
    p0 = task_.run_p0; p1 = task_.run_p1; p2 = task_.run_p2;
    task_.run_pending = false;
    return true;
}

// ── prompt-goal queue ────────────────────────────────────────────────────────────────────
// FIFO, depth 4, no eviction. A full queue REFUSES the new request instead of dropping the
// oldest: an agent that accepts "consigue madera" and then forgets it is worse than one that
// says it is busy, and the caller (an LLM speaking for a person) can relay the refusal.

std::uint32_t OperatorInbox::push_goal(std::uint16_t item, std::uint16_t count, GoalSource src,
                                       const char* who, const char* intent,
                                       std::uint64_t tick) noexcept {
    if (item == 0u) return 0u;
    if (task_.n_goals >= OperatorTask::kGoalQueueMax) return 0u;
    GoalRequest& g = task_.goals[task_.n_goals];
    g = GoalRequest{};
    g.item    = item;
    g.count   = (count == 0u) ? 1u : count;
    g.id      = task_.next_goal_id++;
    g.created = tick;
    g.source  = src;
    if (who && who[0])       { std::strncpy(g.who, who, sizeof(g.who) - 1u); }
    if (intent && intent[0]) { std::strncpy(g.intent, intent, sizeof(g.intent) - 1u); }
    ++task_.n_goals;
    // Mirror the head onto the legacy fields so every existing consumer keeps working
    // unchanged (the brain's cascade, the HUD, the telemetry).
    task_.goal_item  = task_.goals[0].item;
    task_.goal_count = task_.goals[0].count;
    task_.active     = true;
    return g.id;
}

bool OperatorInbox::pop_goal(const char* why) noexcept {
    if (task_.n_goals <= 0) return false;
    const GoalRequest done = task_.goals[0];
    for (int i = 1; i < task_.n_goals; ++i) task_.goals[i - 1] = task_.goals[i];
    --task_.n_goals;
    task_.goals[task_.n_goals] = GoalRequest{};
    if (task_.n_goals > 0) {
        task_.goal_item  = task_.goals[0].item;
        task_.goal_count = task_.goals[0].count;
        task_.active     = true;
    } else {
        task_.goal_item = 0u; task_.goal_count = 1u; task_.active = false;
    }
    // The typed result the requester replans on — same shape the routine completions use.
    complete(done.id, "prompt_goal", done.item, std::strcmp(why ? why : "", "satisfied") == 0,
             why ? why : "retired", 0u, "goal_count",
             static_cast<float>(done.count), 0.0f, done.item);
    return true;
}

void OperatorInbox::clear_goals() noexcept {
    for (int i = 0; i < OperatorTask::kGoalQueueMax; ++i) task_.goals[i] = GoalRequest{};
    task_.n_goals = 0;
    task_.goal_item = 0u; task_.goal_count = 1u; task_.active = false;
}

bool OperatorInbox::consume_stop() noexcept {
    if (!task_.stop_pending) return false;
    task_.stop_pending = false;
    return true;
}

void OperatorInbox::complete(std::uint32_t run, const char* routine, std::uint16_t id, bool ok,
                             const char* why, std::uint8_t step, const char* gate,
                             float need, float have, std::uint16_t item) noexcept {
    std::FILE* f = std::fopen(outbox_path_, "ab");
    if (!f) return;   // an unwritable record must not take the agent down (same rule as ack)
    std::fprintf(f, "{\"run\":%u,\"routine\":\"%s\",\"id\":%u,\"ok\":%s,\"why\":\"%s\",\"step\":%u,"
                 "\"detail\":{\"gate\":\"%s\",\"need\":%.3f,\"have\":%.3f,\"item\":%u}}\n",
                 static_cast<unsigned>(run), routine ? routine : "?", static_cast<unsigned>(id),
                 ok ? "true" : "false", why ? why : "", static_cast<unsigned>(step),
                 gate ? gate : "", static_cast<double>(need), static_cast<double>(have),
                 static_cast<unsigned>(item));
    std::fclose(f);
}

}  // namespace phyriad::voyager

// Made with my soul - Swately <3
