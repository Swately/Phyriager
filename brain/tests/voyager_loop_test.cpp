// apps/voyager_agent/tests/voyager_loop_test.cpp
// voyager_loop_test — stubbed-LLM dispatch loop test (S4, VOYAGER_AGENT_DESIGN §6+§7).
//
// Exercises the full dispatch pipeline that VoyagerPlannerLogic::tick() runs after
// the LLM responds, but with a HARDCODED tool_calls sequence instead of real Ollama.
// No network, no Minecraft, no Ollama — only MockWorld + ToolRegistry.
//
// Contract (VOYAGER_AGENT_DESIGN §6):
//   "voyager_loop_test: a stubbed LLM returns a fixed tool_calls JSON → the loop must
//    dispatch them + emit the expected GameAction on the MockWorld."
//
// Each test creates a fresh MockWorld, registers all voyager tools, feeds in the
// stubbed args, dispatches via ToolRegistry, and asserts the resulting world-state
// change. Six tests covering the three CapabilityTag families + error paths.

#include "voyager/MockWorld.hpp"
#include "voyager/ToolCatalog.hpp"
#include "voyager/pods/ActionPods.hpp"
#include "voyager/pods/GameStatePods.hpp"

#include <phyriad/catalog/ToolRegistry.hpp>
#include <phyriad/catalog/ToolIO.hpp>
#include <phyriad/schema/Error.hpp>

#include <cassert>
#include <cstdio>
#include <cstring>

// ── Dispatch helper ────────────────────────────────────────────────────────────
// Wraps the ToolRegistry call so each test stays one-line readable.
static bool dispatch(phyriad::catalog::ToolRegistry& reg,
                     const char* tool_name,
                     const char* args_json,
                     char*       out_buf,
                     std::size_t out_cap) noexcept {
    phyriad::catalog::ToolArgs args{};
    args.json_bytes = args_json;

    phyriad::catalog::ToolResult result{};
    result.buf     = out_buf;
    result.buf_cap = static_cast<uint32_t>(out_cap);
    out_buf[0] = '\0';

    const phyriad::ErrorCode ec = reg.dispatch_by_name(tool_name, args, result);
    if (ec != phyriad::ErrorCode::None) {
        std::fprintf(stderr, "  dispatch_by_name(\"%s\") returned ec=%u\n",
                     tool_name, static_cast<unsigned>(ec));
        return false;
    }
    return result.ok;
}

// ── Test 1 — GAME_ACTION: move_to updates player coordinates ──────────────────
static void test_move_to(phyriad::catalog::ToolRegistry& reg,
                          phyriad::voyager::MockWorld&  world) {
    world.reset();
    // Stubbed LLM chose: move_to {"x":10,"y":64,"z":10}
    char buf[512];
    const bool ok = dispatch(reg, "move_to", R"({"x":10,"y":64,"z":10})",
                             buf, sizeof(buf));
    assert(ok && "Test 1: move_to tool returned error");
    assert(world.player_x > 9.5f && world.player_x < 10.5f &&
           "Test 1: player_x not updated to ~10");
    assert(world.player_y > 63.5f && world.player_y < 64.5f &&
           "Test 1: player_y not updated to ~64");
    assert(world.player_z > 9.5f && world.player_z < 10.5f &&
           "Test 1: player_z not updated to ~10");
    std::puts("PASS  test_move_to: player_x/y/z updated after dispatch");
}

// ── Test 2 — GAME_ACTION: place_block + verify grid mutation ─────────────────
static void test_place_block(phyriad::catalog::ToolRegistry& reg,
                              phyriad::voyager::MockWorld&  world) {
    world.reset();
    // Stubbed LLM chose: place_block {"x":5,"y":1,"z":5,"block_type":1}  (1=STONE)
    char buf[512];
    const bool ok = dispatch(reg, "place_block",
                             R"({"x":5,"y":1,"z":5,"block_type":1})",
                             buf, sizeof(buf));
    assert(ok && "Test 2: place_block tool returned error");
    const phyriad::voyager::BlockType bt = world.get_block(5, 1, 5);
    assert(bt == phyriad::voyager::BlockType::STONE &&
           "Test 2: block at (5,1,5) should be STONE after place_block");
    std::puts("PASS  test_place_block: grid contains STONE after dispatch");
}

// ── Test 3 — GAME_ACTION: break_block clears a placed block ──────────────────
static void test_break_block(phyriad::catalog::ToolRegistry& reg,
                              phyriad::voyager::MockWorld&  world) {
    world.reset();
    // First place a log at (3,1,3), then break it.
    char buf[512];
    bool ok = dispatch(reg, "place_block",
                       R"({"x":3,"y":1,"z":3,"block_type":3})", buf, sizeof(buf));  // 3=LOG
    assert(ok && "Test 3 setup: place_block failed");
    assert(world.get_block(3, 1, 3) == phyriad::voyager::BlockType::LOG &&
           "Test 3 setup: LOG not placed");

    // Stubbed LLM chose: break_block {"x":3,"y":1,"z":3}
    ok = dispatch(reg, "break_block", R"({"x":3,"y":1,"z":3})", buf, sizeof(buf));
    assert(ok && "Test 3: break_block returned error");
    assert(world.get_block(3, 1, 3) == phyriad::voyager::BlockType::AIR &&
           "Test 3: block at (3,1,3) should be AIR after break_block");
    std::puts("PASS  test_break_block: block reverts to AIR after dispatch");
}

// ── Test 4 — GAME_PERCEPTION: query_position returns current coords ───────────
static void test_query_position(phyriad::catalog::ToolRegistry& reg,
                                 phyriad::voyager::MockWorld&  world) {
    world.reset();
    // Stubbed LLM chose: query_position {} (no args needed)
    char buf[512];
    const bool ok = dispatch(reg, "query_position", R"({})", buf, sizeof(buf));
    assert(ok && "Test 4: query_position returned error");
    // Result JSON must contain "ok":true and an x/y/z payload.
    assert(std::strstr(buf, "\"ok\":true") != nullptr &&
           "Test 4: result missing \"ok\":true");
    assert((std::strstr(buf, "\"x\"") != nullptr ||
            std::strstr(buf, "\"pos_x\"") != nullptr) &&
           "Test 4: result missing position field");
    std::puts("PASS  test_query_position: result contains ok:true + position field");
}

// ── Test 5 — META: start_mission records the mission goal ─────────────────────
static void test_start_mission(phyriad::catalog::ToolRegistry& reg,
                                phyriad::voyager::MockWorld&  world) {
    world.reset();
    assert(!world.mission_active && "Test 5 pre: no mission should be active");
    // Stubbed LLM chose: start_mission {"goal":"collect 8 logs"}
    char buf[512];
    const bool ok = dispatch(reg, "start_mission",
                             R"({"goal":"collect 8 logs"})", buf, sizeof(buf));
    assert(ok && "Test 5: start_mission returned error");
    assert(world.mission_active != 0 && "Test 5: mission not marked active");
    assert(std::strstr(world.current_mission, "log") != nullptr &&
           "Test 5: mission goal not stored");
    std::puts("PASS  test_start_mission: mission active + goal stored");
}

// ── Test 6 — error path: unknown tool → Unavailable ──────────────────────────
static void test_unknown_tool(phyriad::catalog::ToolRegistry& reg) {
    phyriad::catalog::ToolArgs args{};
    args.json_bytes = R"({})";

    char buf[256];
    buf[0] = '\0';
    phyriad::catalog::ToolResult result{};
    result.buf     = buf;
    result.buf_cap = sizeof(buf);

    const phyriad::ErrorCode ec =
        reg.dispatch_by_name("does_not_exist_tool", args, result);
    assert(ec == phyriad::ErrorCode::Unavailable &&
           "Test 6: expected Unavailable for unknown tool");
    std::puts("PASS  test_unknown_tool: Unavailable returned for missing tool");
}

// ── main ───────────────────────────────────────────────────────────────────────
int main() {
    using namespace phyriad;

    // Use an isolated ToolRegistry per test run to avoid cross-test pollution.
    // ToolRegistry is constructible (see ToolRegistry.hpp); instance() is the
    // process-wide singleton, but for tests we construct a fresh one.
    catalog::ToolRegistry reg{};
    voyager::MockWorld   world{};
    world.reset();

    // Register all voyager tools with this world as ctx (cold path, call once).
    phyriad::voyager::register_voyager_tools(reg, &world);
    const uint32_t tool_count = reg.registered_count();
    assert(tool_count >= 10u && "Expected at least 10 voyager tools registered");
    std::printf("voyager_loop_test: %u tool(s) registered\n\n", tool_count);

    // Run the stubbed-LLM loop tests.
    test_move_to       (reg, world);
    test_place_block   (reg, world);
    test_break_block   (reg, world);
    test_query_position(reg, world);
    test_start_mission (reg, world);
    test_unknown_tool  (reg);

    std::puts("\nvoyager_loop_test: 6/6 PASS");
    return 0;
}
// Made with my soul - Swately <3
