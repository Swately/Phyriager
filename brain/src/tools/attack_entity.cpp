// apps/voyager_agent/src/tools/attack_entity.cpp
// Tool: attack_entity — deal one hit to entity with the given id.
//
// JSON args:   {"entity_id":<int>}
// JSON result: {"ok":true,"entity_id":<int>,"type":<string>,"alive":false}
//              {"ok":false,"error":<string>}
// In MockWorld a single hit kills the entity (alive=false). Drops are not
// simulated — the intent is to test the mechanic, not full loot tables.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>

namespace phyriad::voyager::tools {

bool tool_attack_entity(void* ctx, const char* args_json,
                        char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"attack_entity: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    int entity_id = 0;
    if (!json_int(args_json, "entity_id", &entity_id)) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"attack_entity: missing required entity_id\"}");
        return false;
    }

    const int32_t idx = world->find_entity_index(entity_id);
    if (idx < 0) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"attack_entity: entity_id %d not found\"}",
            entity_id);
        return false;
    }
    MockEntity& e = world->entities[idx];
    if (!e.alive) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"attack_entity: entity_id %d already dead\"}",
            entity_id);
        return false;
    }

    e.alive = false;  // one-hit kill in mock
    char type_esc[64];
    detail::json_escape(e.type, type_esc, sizeof(type_esc));

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"entity_id\":%d,\"type\":\"%s\",\"alive\":false}",
        entity_id, type_esc);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
