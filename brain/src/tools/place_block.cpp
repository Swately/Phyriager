// apps/voyager_agent/src/tools/place_block.cpp
// Tool: place_block — place a block at (x,y,z) in the MockWorld grid.
//
// JSON args:   {"x":<int>,"y":<int>,"z":<int>,"block_type":<int 0-8>}
// JSON result: {"ok":true,"x":<int>,"y":<int>,"z":<int>,"block_type":<int>}
//              {"ok":false,"error":<string>}
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_place_block(void* ctx, const char* args_json,
                      char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap, "{\"ok\":false,\"error\":\"place_block: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    int x = 0, y = 0, z = 0, bt = 0;
    if (!json_int(args_json, "x", &x) ||
        !json_int(args_json, "y", &y) ||
        !json_int(args_json, "z", &z)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"place_block: missing required x/y/z\"}");
        return false;
    }
    json_int(args_json, "block_type", &bt);

    if (!MockWorld::in_bounds(x, y, z)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"place_block: coords out of bounds [0..15]\"}");
        return false;
    }
    if (bt < 0 || bt >= static_cast<int>(BlockType::COUNT)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"place_block: block_type out of range\"}");
        return false;
    }

    world->set_block(x, y, z, static_cast<BlockType>(bt));
    std::snprintf(out, out_cap,
        "{\"ok\":true,\"x\":%d,\"y\":%d,\"z\":%d,\"block_type\":%d}",
        x, y, z, bt);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
