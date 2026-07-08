// apps/voyager_agent/src/tools/sleep_in_bed.cpp
// Tool: sleep_in_bed — skip to day by advancing game_tick by one full day.
//
// JSON args:   {} (no required fields)
// JSON result: {"ok":true,"ticks_advanced":24000,"game_tick":<uint64>}
//              {"ok":false,"error":<string>}
// Requires a BED block within 3 blocks of the player (Manhattan distance on xz).
// In mock mode, looks for BED in the grid within the constraint.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cmath>

namespace phyriad::voyager::tools {

bool tool_sleep_in_bed(void* ctx, const char* args_json,
                       char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"sleep_in_bed: null ctx\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);
    (void)args_json;

    // Check for a BED within Manhattan radius 3 on xz from player.
    const int32_t px = static_cast<int32_t>(world->player_x);
    const int32_t py = static_cast<int32_t>(world->player_y);
    const int32_t pz = static_cast<int32_t>(world->player_z);

    bool found_bed = false;
    for (int32_t dx = -3; dx <= 3 && !found_bed; ++dx)
    for (int32_t dz = -3; dz <= 3 && !found_bed; ++dz)
    for (int32_t dy = -1; dy <= 1 && !found_bed; ++dy) {
        const int32_t bx = px + dx, by = py + dy, bz = pz + dz;
        if (MockWorld::in_bounds(bx, by, bz) &&
            world->get_block(bx, by, bz) == BlockType::BED) {
            found_bed = true;
        }
    }

    if (!found_bed) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"sleep_in_bed: no BED within 3 blocks of player\"}");
        return false;
    }

    constexpr uint64_t kDayTicks = 24000u;
    world->game_tick += kDayTicks;

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"ticks_advanced\":24000,\"game_tick\":%llu}",
        static_cast<unsigned long long>(world->game_tick));
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
