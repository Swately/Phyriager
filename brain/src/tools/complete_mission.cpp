// apps/voyager_agent/src/tools/complete_mission.cpp
// Tool: complete_mission — mark the active mission as finished.
//
// JSON args:   {"success":<bool>}
// JSON result: {"ok":true,"goal":<string>,"success":<bool>}
//              {"ok":false,"error":<string>}
// Clears world->mission_active. The goal string is returned so the caller can
// log it. skill_success / skill_fail are not updated here — use
// checkpoint_skill explicitly after complete_mission.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>

namespace phyriad::voyager::tools {

bool tool_complete_mission(void* ctx, const char* args_json,
                           char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"complete_mission: null ctx\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    if (!world->mission_active) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"complete_mission: no active mission\"}");
        return false;
    }

    bool success = true;
    if (args_json && args_json[0] != '\0')
        json_bool(args_json, "success", &success);

    char goal_copy[64];
    std::strncpy(goal_copy, world->current_mission, sizeof(goal_copy) - 1u);
    goal_copy[sizeof(goal_copy) - 1u] = '\0';

    world->mission_active = 0u;
    world->current_mission[0] = '\0';

    char goal_esc[256];
    detail::json_escape(goal_copy, goal_esc, sizeof(goal_esc));
    std::snprintf(out, out_cap,
        "{\"ok\":true,\"goal\":\"%s\",\"success\":%s}",
        goal_esc,
        success ? "true" : "false");
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
