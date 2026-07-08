// apps/voyager_agent/src/tools/look_at.cpp
// Tool: look_at — set player camera orientation (yaw and pitch in degrees).
//
// JSON args:   {"yaw":<float>,"pitch":<float>}
// JSON result: {"ok":true,"yaw":<float>,"pitch":<float>}
//              {"ok":false,"error":<string>}
// yaw  : 0=south, 90=west, 180=north, 270=east (Minecraft convention).
// pitch: -90=straight up, 0=horizontal, 90=straight down.
// Values outside range are accepted and stored as-is.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_look_at(void* ctx, const char* args_json,
                  char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap, "{\"ok\":false,\"error\":\"look_at: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    float yaw = 0.0f, pitch = 0.0f;
    if (!json_float(args_json, "yaw", &yaw) ||
        !json_float(args_json, "pitch", &pitch)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"look_at: missing required yaw/pitch\"}");
        return false;
    }

    world->player_yaw   = yaw;
    world->player_pitch = pitch;

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"yaw\":%.3f,\"pitch\":%.3f}",
        static_cast<double>(yaw),
        static_cast<double>(pitch));
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
