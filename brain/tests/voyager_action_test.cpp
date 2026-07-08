// apps/voyager_agent/tests/voyager_action_test.cpp
// voyager_action_test — verifies tool_call → GameAction translation and the emit
// path through the DataTap seam (VOYAGER_AGENT_DESIGN §4/§5, Phase 1c). NO Ollama,
// NO Minecraft — pure translation + a bridge-ring round-trip.
#include "voyager/ActionTranslator.hpp"
#include "voyager/BridgeDataTap.hpp"
#include "voyager/pods/ActionPods.hpp"

#include <cstdio>
#include <cmath>

using namespace phyriad;
using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else       { std::fprintf(stdout, "PASS: %s\n", what); }
}
bool feq(float a, float b) { return std::fabs(a - b) < 0.001f; }
} // namespace

int main() {
    std::puts("=== voyager_action_test (Phase 1c) ===");

    GameAction a{};

    // ── ACTION tools translate to the right GameAction ─────────────────────────
    check(action_from_tool_call("place_block", R"({"x":5,"y":1,"z":5,"block_type":3})", &a, 1u),
          "place_block translates");
    check(a.action_kind == kActionPlaceBlock && a.arg_i == 3, "place_block: kind + block_type");
    check(feq(a.arg_f[0], 5) && feq(a.arg_f[1], 1) && feq(a.arg_f[2], 5), "place_block: coords");
    check(a.request_id == 1u, "place_block: request_id threaded");

    check(action_from_tool_call("break_block", R"({"x":2,"y":3,"z":4})", &a, 2u),
          "break_block translates");
    check(a.action_kind == kActionBreakBlock && feq(a.arg_f[0], 2) && feq(a.arg_f[2], 4),
          "break_block: kind + coords");

    check(action_from_tool_call("move_to", R"({"x":8.5,"y":1.0,"z":3.25})", &a, 3u),
          "move_to translates");
    check(a.action_kind == kActionMoveTo && feq(a.arg_f[0], 8.5f) && feq(a.arg_f[2], 3.25f),
          "move_to: kind + float coords");

    check(action_from_tool_call("look_at", R"({"yaw":90.0,"pitch":-45.0})", &a, 4u),
          "look_at translates");
    check(a.action_kind == kActionLookAt && feq(a.arg_f[0], -45.0f) && feq(a.arg_f[1], 90.0f),
          "look_at: kind + {pitch,yaw}");

    check(action_from_tool_call("attack_entity", R"({"entity_id":7})", &a, 5u),
          "attack_entity translates");
    check(a.action_kind == kActionAttack && a.arg_i == 7, "attack_entity: kind + entity_id");

    check(action_from_tool_call("craft_item", R"({"recipe_id":2,"count":3})", &a, 6u),
          "craft_item translates");
    check(a.action_kind == kActionCraft && a.arg_i == 2 && feq(a.arg_f[0], 3.0f),
          "craft_item: kind + recipe_id + count");

    check(action_from_tool_call("send_chat", R"({"message":"hi"})", &a, 7u),
          "send_chat translates");
    check(a.action_kind == kActionChat, "send_chat: kActionChat");

    check(action_from_tool_call("sleep_in_bed", R"({})", &a, 8u), "sleep_in_bed translates");
    check(a.action_kind == kActionSleep, "sleep_in_bed: kActionSleep");

    // ── Perception + META tools are NOT actions → false ────────────────────────
    check(!action_from_tool_call("query_position",  R"({})", &a, 9u),  "query_position not an action");
    check(!action_from_tool_call("query_inventory", R"({})", &a, 9u),  "query_inventory not an action");
    check(!action_from_tool_call("start_mission",   R"({"goal":"x"})", &a, 9u), "start_mission not an action");
    check(!action_from_tool_call("checkpoint_skill",R"({})", &a, 9u),  "checkpoint_skill not an action");
    check(!action_from_tool_call("nonexistent_tool",R"({})", &a, 9u),  "unknown tool not an action");

    // ── Integration: translate → emit through bridge ring → drain ──────────────
    // This is exactly the planner's dispatch_tool_calls_ emit path, minus Ollama.
    {
        BridgeChannels ch;
        check(bridge_channels_init(ch), "bridge: channels init");
        DataTap tap = make_bridge_datatap(ch);

        GameAction decided{};
        check(action_from_tool_call("break_block", R"({"x":9,"y":2,"z":1})", &decided, 0xCAFEu),
              "integration: translate break_block");
        check(tap.emit_action(tap.ctx, &decided), "integration: emit_action publishes");

        GameAction drained[4]{};
        const std::uint32_t n = bridge_drain_actions(ch, drained, 4u);
        check(n == 1u, "integration: game side drains 1 action");
        check(drained[0].action_kind == kActionBreakBlock, "integration: drained kind");
        check(feq(drained[0].arg_f[0], 9) && feq(drained[0].arg_f[2], 1), "integration: drained coords");
        check(drained[0].request_id == 0xCAFEu, "integration: drained request_id");
    }

    if (failures == 0) {
        std::puts("\nvoyager_action_test: all checks PASS — agent acts through the seam.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_action_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
