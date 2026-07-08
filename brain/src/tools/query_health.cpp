// apps/voyager_agent/src/tools/query_health.cpp
// Tool: query_health — return player health and food level.
//
// JSON args:   {} (no parameters)
// JSON result: {"ok":true,"health":<float 0-20>,"food":<int 0-20>}
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_query_health(void* ctx, const char* /*args_json*/,
                       char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"query_health: null ctx\"}");
        return false;
    }
    const auto* world = static_cast<const MockWorld*>(ctx);
    std::snprintf(out, out_cap,
        "{\"ok\":true,\"health\":%.1f,\"food\":%d}",
        static_cast<double>(world->player_health),
        static_cast<int>(world->player_food));
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
