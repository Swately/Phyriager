// apps/voyager_agent/src/tools/send_chat.cpp
// Tool: send_chat — broadcast a chat message (stored in MockWorld.last_chat).
//
// JSON args:   {"message":<string>}
// JSON result: {"ok":true,"message":<string>}
//              {"ok":false,"error":<string>}
// In bridge mode this would be forwarded to the Minecraft chat channel.
// In mock mode it is recorded in world->last_chat for assertion in tests.
#include <voyager/MockWorld.hpp>
#include "voyager_tool_utils.hpp"
#include <cstdio>
#include <cstring>

namespace phyriad::voyager::tools {

bool tool_send_chat(void* ctx, const char* args_json,
                    char* out, std::size_t out_cap) noexcept {
    if (!out || out_cap == 0) return false;
    out[0] = '\0';
    if (!ctx || !args_json || args_json[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"send_chat: null ctx or args\"}");
        return false;
    }
    auto* world = static_cast<MockWorld*>(ctx);

    char message[248];  // last_chat is 256; reserve 8 for NUL + safety
    if (!json_str(args_json, "message", message, sizeof(message)) ||
        message[0] == '\0') {
        std::snprintf(out, out_cap,
            "{\"ok\":false,\"error\":\"send_chat: missing or empty message\"}");
        return false;
    }

    std::strncpy(world->last_chat, message, sizeof(world->last_chat) - 1u);
    world->last_chat[sizeof(world->last_chat) - 1u] = '\0';

    char msg_esc[512];
    detail::json_escape(message, msg_esc, sizeof(msg_esc));
    std::snprintf(out, out_cap, "{\"ok\":true,\"message\":\"%s\"}", msg_esc);
    return true;
}

} // namespace phyriad::voyager::tools

// Made with my soul - Swately <3
