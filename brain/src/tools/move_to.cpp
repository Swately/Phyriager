// apps/voyager_agent/src/tools/move_to.cpp
// Tool: move_to — teleport player to world-space position (x, y, z).
//
// JSON args:   {"x":<float>,"y":<float>,"z":<float>}
// JSON result: {"ok":true,"x":<float>,"y":<float>,"z":<float>}
//              {"ok":false,"error":<string>}
// In MockWorld there are no physics or pathfinding — position is set instantly.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_move_to(void* ctx, const char* args_json,
                  char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap, "{\"ok\":false,\"error\":\"move_to: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    float x = 0.0f, y = 0.0f, z = 0.0f;
    if (!json_float(args_json, "x", &x) ||
        !json_float(args_json, "y", &y) ||
        !json_float(args_json, "z", &z)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"move_to: missing required x/y/z\"}");
        return false;
    }

    world->player_x = x;
    world->player_y = y;
    world->player_z = z;
    world->game_tick += 20u;  // approximate travel cost (~1 s)

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"x\":%.3f,\"y\":%.3f,\"z\":%.3f}",
        static_cast<double>(x),
        static_cast<double>(y),
        static_cast<double>(z));
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
