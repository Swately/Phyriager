// brain/src/OperatorInbox.cpp — see the header for the contract and the why.
#include "voyager/OperatorInbox.hpp"
#include "voyager/ItemTable.hpp"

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

}  // namespace

void OperatorInbox::init(const char* state_dir) noexcept {
    std::snprintf(inbox_path_,  sizeof(inbox_path_),  "%s/operator_inbox.jsonl",  state_dir ? state_dir : ".");
    std::snprintf(outbox_path_, sizeof(outbox_path_), "%s/operator_outbox.jsonl", state_dir ? state_dir : ".");
}

void OperatorInbox::ack(long line, const char* op, bool ok, const char* extra) noexcept {
    std::FILE* f = std::fopen(outbox_path_, "ab");
    if (!f) return;   // an unwritable ack must not take the agent down with it
    std::fprintf(f, "{\"line\":%ld,\"op\":\"%s\",\"ok\":%s%s%s}\n",
                 line, op ? op : "?", ok ? "true" : "false",
                 (extra && extra[0]) ? "," : "", (extra && extra[0]) ? extra : "");
    std::fclose(f);
}

int OperatorInbox::poll(const ItemTable& items) noexcept {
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
            task_.goal_item  = id;
            task_.goal_count = static_cast<std::uint16_t>(json_int(line, "count", 1));
            if (task_.goal_count == 0u) task_.goal_count = 1u;
            task_.active = true;
            task_.paused = false;   // a new goal implies "go"
            char ex[128]; std::snprintf(ex, sizeof(ex), "\"item\":\"%s\",\"id\":%u,\"count\":%u",
                                        item, id, task_.goal_count);
            ack(line_no_, op, true, ex);
        } else if (std::strcmp(op, "clear") == 0) {
            task_.active = false; task_.goal_item = 0u; task_.goal_count = 1u;
            ack(line_no_, op, true, "\"detail\":\"autonomy resumes\"");
        } else if (std::strcmp(op, "pause") == 0) {
            task_.paused = true;
            ack(line_no_, op, true, "\"detail\":\"goal-level idle; survival drives stay live\"");
        } else if (std::strcmp(op, "resume") == 0) {
            task_.paused = false;
            ack(line_no_, op, true, nullptr);
        } else if (std::strcmp(op, "say") == 0) {
            if (json_str(line, "text", task_.say, sizeof(task_.say))) {
                task_.say_pending = true;
                ack(line_no_, op, true, nullptr);
            } else {
                ack(line_no_, op, false, "\"err\":\"say without text\"");
            }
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

}  // namespace phyriad::voyager

// Made with my soul - Swately <3
