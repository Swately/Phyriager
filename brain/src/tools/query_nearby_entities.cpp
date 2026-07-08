// apps/voyager_agent/src/tools/query_nearby_entities.cpp
// Tool: query_nearby_entities — list entities within radius of player.
//
// JSON args:   {"radius":<float optional, default 16.0>}
// JSON result: {"ok":true,"entity_count":<int>,
//               "entities":[{"id":<int>,"type":<string>,"x":<float>,"y":<float>,
//                             "z":<float>,"alive":<bool>,"dist":<float>},...]}
// Euclidean distance in world-space. Only alive entities by default;
// pass {"include_dead":true} to include dead ones too.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>
#include <cmath>

namespace phyriad::voyager::tools {

bool tool_query_nearby_entities(void* ctx, const char* args_json,
                                char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"query_nearby_entities: null ctx\"}");
        return false;
    }
    const auto* world = static_cast<const MockWorld*>(ctx);

    float radius = 16.0f;
    bool include_dead = false;
    if (args_json && args_json[0] != '\0') {
        json_float(args_json, "radius", &radius);
        json_bool(args_json, "include_dead", &include_dead);
    }
    if (radius <= 0.0f) radius = 16.0f;

    static char arr[4096];
    std::size_t arr_len = 0;
    arr[0] = '\0';
    int ent_count = 0;

    for (uint32_t i = 0; i < world->entity_count; ++i) {
        const MockEntity& e = world->entities[i];
        if (!e.alive && !include_dead) continue;
        const float dx = e.x - world->player_x;
        const float dy = e.y - world->player_y;
        const float dz = e.z - world->player_z;
        const float dist = std::sqrtf(dx*dx + dy*dy + dz*dz);
        if (dist > radius) continue;

        char type_esc[64];
        detail::json_escape(e.type, type_esc, sizeof(type_esc));
        char entry[256];
        const int n = std::snprintf(entry, sizeof(entry),
            "%s{\"id\":%d,\"type\":\"%s\","
            "\"x\":%.2f,\"y\":%.2f,\"z\":%.2f,"
            "\"alive\":%s,\"dist\":%.2f}",
            (ent_count > 0 ? "," : ""),
            e.id, type_esc,
            static_cast<double>(e.x),
            static_cast<double>(e.y),
            static_cast<double>(e.z),
            e.alive ? "true" : "false",
            static_cast<double>(dist));
        if (n > 0 && arr_len + static_cast<std::size_t>(n) < sizeof(arr) - 1u) {
            std::memcpy(arr + arr_len, entry, static_cast<std::size_t>(n));
            arr_len += static_cast<std::size_t>(n);
            arr[arr_len] = '\0';
        }
        ++ent_count;
    }

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"entity_count\":%d,\"entities\":[%s]}",
        ent_count, arr);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
