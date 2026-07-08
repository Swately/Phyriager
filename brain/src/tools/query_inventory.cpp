// apps/voyager_agent/src/tools/query_inventory.cpp
// Tool: query_inventory — return all non-empty inventory slots as JSON.
//
// JSON args:   {} (no parameters)
// JSON result: {"ok":true,"slot_count":<int>,
//               "slots":[{"slot":<int>,"item_id":<int>,"count":<int>},...]}
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>

namespace phyriad::voyager::tools {

bool tool_query_inventory(void* ctx, const char* /*args_json*/,
                          char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx) {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"query_inventory: null ctx\"}");
        return false;
    }
    const auto* world = static_cast<const MockWorld*>(ctx);

    // Build slots array into a static buffer (single-threaded game loop).
    static char arr[4096];
    std::size_t arr_len = 0;
    arr[0] = '\0';
    int slot_count = 0;

    for (int32_t i = 0; i < MockWorld::kInventorySize; ++i) {
        const ItemSlot& s = world->inventory[i];
        if (s.item_id == 0 || s.count == 0) continue;
        char entry[128];
        const int n = std::snprintf(entry, sizeof(entry),
            "%s{\"slot\":%d,\"item_id\":%d,\"count\":%d}",
            (slot_count > 0 ? "," : ""),
            static_cast<int>(i),
            static_cast<int>(s.item_id),
            static_cast<int>(s.count));
        if (n > 0 && arr_len + static_cast<std::size_t>(n) < sizeof(arr) - 1u) {
            std::memcpy(arr + arr_len, entry, static_cast<std::size_t>(n));
            arr_len += static_cast<std::size_t>(n);
            arr[arr_len] = '\0';
        }
        ++slot_count;
    }

    std::snprintf(out, out_cap,
        "{\"ok\":true,\"slot_count\":%d,\"slots\":[%s]}",
        slot_count, arr);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
