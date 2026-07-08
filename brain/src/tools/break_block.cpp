// apps/voyager_agent/src/tools/break_block.cpp
// Tool: break_block — break the block at (x,y,z), drop it into inventory.
//
// JSON args:   {"x":<int>,"y":<int>,"z":<int>}
// JSON result: {"ok":true,"x":<int>,"y":<int>,"z":<int>,
//               "dropped_item_id":<int>,"dropped_count":1}
//              {"ok":false,"error":<string>}
// Breaking AIR returns ok:false (nothing to break).
// If inventory is full the block is broken but the drop is lost (ok:true, dropped_count:0).
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_break_block(void* ctx, const char* args_json,
                      char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap, "{\"ok\":false,\"error\":\"break_block: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    int x = 0, y = 0, z = 0;
    if (!json_int(args_json, "x", &x) ||
        !json_int(args_json, "y", &y) ||
        !json_int(args_json, "z", &z)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"break_block: missing required x/y/z\"}");
        return false;
    }
    if (!MockWorld::in_bounds(x, y, z)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"break_block: coords out of bounds [0..15]\"}");
        return false;
    }

    BlockType bt = world->get_block(x, y, z);
    if (bt == BlockType::AIR) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"break_block: block at (%d,%d,%d) is AIR\"}",
            x, y, z);
        return false;
    }

    world->set_block(x, y, z, BlockType::AIR);
    // Item ID = same numeric value as BlockType (by design in MockWorld).
    const uint16_t item_id = static_cast<uint16_t>(bt);
    const bool added = world->add_item(item_id, 1u);
    std::snprintf(out, out_cap,
        "{\"ok\":true,\"x\":%d,\"y\":%d,\"z\":%d,"
        "\"dropped_item_id\":%d,\"dropped_count\":%d}",
        x, y, z,
        static_cast<int>(item_id),
        added ? 1 : 0);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
