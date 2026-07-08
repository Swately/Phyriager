// apps/voyager_agent/src/tools/checkpoint_skill.cpp
// Tool: checkpoint_skill — persist a successful skill pattern to the world.
//
// JSON args:   {"name":<string>,"description":<string>,"success":<bool optional,default true>}
// JSON result: {"ok":true,"name":<string>,"total_success":<int>,"total_fail":<int>}
//              {"ok":false,"error":<string>}
// Records the skill name + description in world->skill_* fields and increments
// the matching counter.  In bridge mode this maps to Category<SkillFact,256>::put.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>

namespace phyriad::voyager::tools {

bool tool_checkpoint_skill(void* ctx, const char* args_json,
                           char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"checkpoint_skill: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    char name[60];
    char desc[120];  // skill_description is 128; reserve 8 for NUL + safety
    if (!json_str(args_json, "name", name, sizeof(name)) || name[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"checkpoint_skill: missing or empty name\"}");
        return false;
    }
    if (!json_str(args_json, "description", desc, sizeof(desc)))
        desc[0] = '\0';

    bool success = true;
    json_bool(args_json, "success", &success);

    // Update skill record.
    std::strncpy(world->skill_name, name, sizeof(world->skill_name) - 1u);
    world->skill_name[sizeof(world->skill_name) - 1u] = '\0';
    if (desc[0] != '\0') {
        std::strncpy(world->skill_description, desc,
                     sizeof(world->skill_description) - 1u);
        world->skill_description[sizeof(world->skill_description) - 1u] = '\0';
    }
    if (success) ++world->skill_success;
    else         ++world->skill_fail;

    char name_esc[128];
    detail::json_escape(name, name_esc, sizeof(name_esc));
    std::snprintf(out, out_cap,
        "{\"ok\":true,\"name\":\"%s\",\"total_success\":%u,\"total_fail\":%u}",
        name_esc,
        world->skill_success,
        world->skill_fail);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
