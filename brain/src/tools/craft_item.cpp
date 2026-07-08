// apps/voyager_agent/src/tools/craft_item.cpp
// Tool: craft_item — execute a crafting recipe by id, producing count outputs.
//
// JSON args:   {"recipe_id":<int>,"count":<int optional, default 1>}
// JSON result: {"ok":true,"recipe_id":<int>,"output_id":<int>,
//               "output_count":<int>,"recipe_name":<string>}
//              {"ok":false,"error":<string>}
// The recipe table is defined in MockWorld.cpp (kRecipeTable/kRecipeCount).
// Multiplied recipes (count>1) consume input × count and produce output × count.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_craft_item(void* ctx, const char* args_json,
                     char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"craft_item: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    int recipe_id = 0, count = 1;
    if (!json_int(args_json, "recipe_id", &recipe_id)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"craft_item: missing required recipe_id\"}");
        return false;
    }
    json_int(args_json, "count", &count);
    if (count <= 0) count = 1;

    if (recipe_id < 0 || static_cast<uint32_t>(recipe_id) >= kRecipeCount) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"craft_item: recipe_id %d out of range [0..%u]\"}",
            recipe_id, kRecipeCount - 1u);
        return false;
    }

    const Recipe& r = kRecipeTable[recipe_id];
    const uint16_t need1 = static_cast<uint16_t>(r.input1_count * count);
    const uint16_t need2 = static_cast<uint16_t>(r.input2_count * count);

    if (r.input1_id != 0 && !world->has_item(r.input1_id, need1)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"craft_item: need %u of item_id %u (have less)\"}",
            need1, r.input1_id);
        return false;
    }
    if (r.input2_id != 0 && !world->has_item(r.input2_id, need2)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"craft_item: need %u of item_id %u (have less)\"}",
            need2, r.input2_id);
        return false;
    }

    if (r.input1_id != 0) world->consume_item(r.input1_id, need1);
    if (r.input2_id != 0) world->consume_item(r.input2_id, need2);
    const uint16_t produced = static_cast<uint16_t>(r.output_count * count);
    world->add_item(r.output_id, produced);

    char name_esc[64];
    detail::json_escape(r.name, name_esc, sizeof(name_esc));

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"recipe_id\":%d,\"output_id\":%d,"
        "\"output_count\":%d,\"recipe_name\":\"%s\"}",
        recipe_id,
        static_cast<int>(r.output_id),
        static_cast<int>(produced),
        name_esc);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
