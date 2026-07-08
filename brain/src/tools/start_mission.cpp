// apps/voyager_agent/src/tools/start_mission.cpp
// Tool: start_mission — register a new active mission goal.
//
// JSON args:   {"goal":<string>}
// JSON result: {"ok":true,"goal":<string>}
//              {"ok":false,"error":<string>}
// If a mission is already active the old goal is overwritten (the new mission
// supersedes it). The goal string is persisted to world->current_mission.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>

namespace phyriad::voyager::tools {

bool tool_start_mission(void* ctx, const char* args_json,
                        char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"start_mission: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    char goal[60];  // current_mission is 64 bytes; reserve 4 for NUL + safety
    if (!json_str(args_json, "goal", goal, sizeof(goal)) || goal[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"start_mission: missing or empty goal\"}");
        return false;
    }

    std::strncpy(world->current_mission, goal, sizeof(world->current_mission) - 1u);
    world->current_mission[sizeof(world->current_mission) - 1u] = '\0';
    world->mission_active = 1u;

    char goal_esc[256];
    detail::json_escape(goal, goal_esc, sizeof(goal_esc));
    std::snprintf(out, out_cap, "{\"ok\":true,\"goal\":\"%s\"}", goal_esc);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
