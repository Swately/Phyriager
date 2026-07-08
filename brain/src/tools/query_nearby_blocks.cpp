// apps/voyager_agent/src/tools/query_nearby_blocks.cpp
// Tool: query_nearby_blocks — list non-AIR blocks within radius of player.
//
// JSON args:   {"radius":<int optional, default 4>}
// JSON result: {"ok":true,"block_count":<int>,
//               "blocks":[{"x":<int>,"y":<int>,"z":<int>,"block_type":<int>},...]}
// Radius is measured in grid units (Manhattan distance in 3D). Max 128 results.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>

namespace phyriad::voyager::tools {

bool tool_query_nearby_blocks(void* ctx, const char* args_json,
                              char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"query_nearby_blocks: null ctx\"}");
        return false;
    }
    const auto* world = static_cast<const MockWorld*>(ctx);

    int radius = 4;
    if (args_json && args_json[0] != '\0')
        json_int(args_json, "radius", &radius);
    if (radius < 1) radius = 1;
    if (radius > 15) radius = 15;  // clamp to grid size

    // Player grid position.
    const int32_t px = static_cast<int32_t>(world->player_x);
    const int32_t py = static_cast<int32_t>(world->player_y);
    const int32_t pz = static_cast<int32_t>(world->player_z);

    static char arr[8192];
    std::size_t arr_len = 0;
    arr[0] = '\0';
    int block_count = 0;
    constexpr int kMaxBlocks = 128;

    for (int32_t x = 0; x < MockWorld::kGridSize && block_count < kMaxBlocks; ++x)
    for (int32_t y = 0; y < MockWorld::kGridSize && block_count < kMaxBlocks; ++y)
    for (int32_t z = 0; z < MockWorld::kGridSize && block_count < kMaxBlocks; ++z) {
        const int32_t dx = x - px, dy = y - py, dz = z - pz;
        const int32_t manhattan = (dx < 0 ? -dx : dx) +
                                  (dy < 0 ? -dy : dy) +
                                  (dz < 0 ? -dz : dz);
        if (manhattan > radius) continue;
        const BlockType bt = world->get_block(x, y, z);
        if (bt == BlockType::AIR) continue;

        char entry[128];
        const int n = std::snprintf(entry, sizeof(entry),
            "%s{\"x\":%d,\"y\":%d,\"z\":%d,\"block_type\":%d}",
            (block_count > 0 ? "," : ""),
            x, y, z, static_cast<int>(bt));
        if (n > 0 && arr_len + static_cast<std::size_t>(n) < sizeof(arr) - 1u) {
            std::memcpy(arr + arr_len, entry, static_cast<std::size_t>(n));
            arr_len += static_cast<std::size_t>(n);
            arr[arr_len] = '\0';
        }
        ++block_count;
    }

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"block_count\":%d,\"blocks\":[%s]}",
        block_count, arr);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
