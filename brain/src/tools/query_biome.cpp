// apps/voyager_agent/src/tools/query_biome.cpp
// Tool: query_biome — return the current biome and game_tick.
//
// JSON args:   {} (no parameters)
// JSON result: {"ok":true,"biome":<string>,"game_tick":<uint64>}
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_query_biome(void* ctx, const char* /*args_json*/,
                      char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"query_biome: null ctx\"}");
        return false;
    }
    const auto* world = static_cast<const MockWorld*>(ctx);
    char biome_esc[64];
    detail::json_escape(world->biome, biome_esc, sizeof(biome_esc));
    std::snprintf(out, out_cap,
        "{\"ok\":true,\"biome\":\"%s\",\"game_tick\":%llu}",
        biome_esc,
        static_cast<unsigned long long>(world->game_tick));
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
