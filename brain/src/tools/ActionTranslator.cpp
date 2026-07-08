// apps/voyager_agent/src/tools/ActionTranslator.cpp
// tool_call → GameAction translation implementation (VOYAGER_AGENT_DESIGN §4/§5).
//
// Pure mapping: parse the tool's JSON args (via the shared voyager_tool_utils JSON
// helpers) and fill a GameAction. No allocation, no I/O, noexcept.
#include "voyager/ActionTranslator.hpp"
#include "voyager_tool_utils.hpp"   // json_int / json_float (src/tools/, private)

#include <cstring>

namespace phyriad::voyager {

namespace {

// GameAction::flags bits (ActionPods.hpp): IMMEDIATE=0x1 (no animation),
// QUEUED=0x2 (1–3 tick animation).
constexpr std::uint8_t kFlagImmediate = 0x1u;
constexpr std::uint8_t kFlagQueued    = 0x2u;

// Read an integer coord (place_block/break_block use integer grid coords).
float int_coord(const char* args, const char* key) noexcept {
    int v = 0;
    return tools::json_int(args, key, &v) ? static_cast<float>(v) : 0.0f;
}

// Read a float coord (move_to uses world-space floats).
float flt_coord(const char* args, const char* key) noexcept {
    float v = 0.0f;
    tools::json_float(args, key, &v);
    return v;
}

} // namespace

bool action_from_tool_call(const char*   tool_name,
                           const char*   args_json,
                           GameAction*   out,
                           std::uint64_t request_id) noexcept {
    if (tool_name == nullptr || out == nullptr) return false;
    const char* a = (args_json != nullptr) ? args_json : "{}";

    GameAction act{};
    act.request_id = request_id;

    if (std::strcmp(tool_name, "place_block") == 0) {
        act.action_kind = kActionPlaceBlock;
        act.flags       = kFlagQueued;
        int bt = 1;  // default STONE
        tools::json_int(a, "block_type", &bt);
        act.arg_i    = bt;
        act.arg_f[0] = int_coord(a, "x");
        act.arg_f[1] = int_coord(a, "y");
        act.arg_f[2] = int_coord(a, "z");
    } else if (std::strcmp(tool_name, "break_block") == 0) {
        act.action_kind = kActionBreakBlock;
        act.flags       = kFlagQueued;
        act.arg_f[0] = int_coord(a, "x");
        act.arg_f[1] = int_coord(a, "y");
        act.arg_f[2] = int_coord(a, "z");
    } else if (std::strcmp(tool_name, "move_to") == 0) {
        act.action_kind = kActionMoveTo;
        act.flags       = kFlagQueued;
        act.arg_f[0] = flt_coord(a, "x");
        act.arg_f[1] = flt_coord(a, "y");
        act.arg_f[2] = flt_coord(a, "z");
    } else if (std::strcmp(tool_name, "look_at") == 0) {
        act.action_kind = kActionLookAt;
        act.flags       = kFlagImmediate;
        act.arg_f[0] = flt_coord(a, "pitch");
        act.arg_f[1] = flt_coord(a, "yaw");
        act.arg_f[2] = 0.0f;
    } else if (std::strcmp(tool_name, "attack_entity") == 0) {
        act.action_kind = kActionAttack;
        act.flags       = kFlagImmediate;
        int id = 0;
        tools::json_int(a, "entity_id", &id);
        act.arg_i = id;
    } else if (std::strcmp(tool_name, "craft_item") == 0) {
        act.action_kind = kActionCraft;
        act.flags       = kFlagQueued;
        int recipe = 0, count = 1;
        tools::json_int(a, "recipe_id", &recipe);
        tools::json_int(a, "count", &count);
        if (count <= 0) count = 1;
        act.arg_i    = recipe;
        act.arg_f[0] = static_cast<float>(count);
    } else if (std::strcmp(tool_name, "send_chat") == 0) {
        // Message text exceeds GameAction's 32 B; it is carried out-of-band
        // (a ChatRingEvent / separate mechanism). The action only signals intent.
        act.action_kind = kActionChat;
        act.flags       = kFlagImmediate;
    } else if (std::strcmp(tool_name, "sleep_in_bed") == 0) {
        act.action_kind = kActionSleep;
        act.flags       = kFlagQueued;
    } else {
        // Perception (query_*) and META (start_mission / complete_mission /
        // checkpoint_skill) tools are not game actions.
        return false;
    }

    *out = act;
    return true;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
