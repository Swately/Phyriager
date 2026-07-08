// apps/voyager_agent/src/tools/query_position.cpp
// Tool: query_position — return player world-space position + orientation.
//
// JSON args:   {} (no parameters)
// JSON result: {"ok":true,"x":<float>,"y":<float>,"z":<float>,
//               "yaw":<float>,"pitch":<float>,"game_tick":<uint64>}
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_query_position(void* ctx, const char* /*args_json*/,
                         char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"query_position: null ctx\"}");
        return false;
    }
    const auto* world = static_cast<const MockWorld*>(ctx);

    std::snprintf(out, out_cap,
        "{\"ok\":true"
        ",\"x\":%.3f,\"y\":%.3f,\"z\":%.3f"
        ",\"yaw\":%.3f,\"pitch\":%.3f"
        ",\"game_tick\":%llu}",
        static_cast<double>(world->player_x),
        static_cast<double>(world->player_y),
        static_cast<double>(world->player_z),
        static_cast<double>(world->player_yaw),
        static_cast<double>(world->player_pitch),
        static_cast<unsigned long long>(world->game_tick));
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
