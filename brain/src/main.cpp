// apps/voyager_agent/src/main.cpp
// voyager_agent standalone runner — MockWorld + agent loop demo (S4 harness).
//
// Default mode (no args): mock agent loop. Creates a MockWorld, registers all
// voyager game tools, and runs a fixed sequence of tool dispatches that
// demonstrate the perception → plan → action cycle without Minecraft or Ollama.
// Real mode (--real): instantiates VoyagerPlannerLogic and ticks the Ollama-backed
// planner loop against the same MockWorld. Requires qwen3:14b running via Ollama.
//
// See VOYAGER_AGENT_DESIGN.md §6 (mock-first contract) and §5 (planner loop).
// Build gate: PHYRIAD_BUILD_VOYAGER=ON + PHYRIAD_BUILD_TOOLS=ON.
#include "voyager/MockWorld.hpp"
#include "voyager/ToolCatalog.hpp"
#include "voyager/VoyagerPlannerLogic.hpp"  // S3 — not yet landed; build fails until it does
#include "voyager/pods/GameStatePods.hpp"
#include "voyager/pods/ActionPods.hpp"

#include <phyriad/catalog/ToolRegistry.hpp>
#include <phyriad/catalog/ToolIO.hpp>
#include <phyriad/schema/Error.hpp>

#include <cstdio>
#include <cstring>

// ── Mock-loop constants ────────────────────────────────────────────────────────
static constexpr int kMockIterations = 6;

// A fixed script of tool calls that exercises the three capability families:
// GAME_ACTION, GAME_PERCEPTION, META.
struct ScriptEntry {
    const char* tool_name;
    const char* args_json;
    const char* description;
};

static constexpr ScriptEntry kMockScript[kMockIterations] = {
    { "move_to",          R"({"x":8,"y":64,"z":8})",              "move player to centre of grid" },
    { "query_position",   R"({})",                                  "read current player position"  },
    { "place_block",      R"({"x":8,"y":65,"z":8,"block":"log"})", "place a LOG block above player" },
    { "query_nearby_blocks", R"({"radius":2})",                     "scan nearby block types"       },
    { "break_block",      R"({"x":8,"y":65,"z":8})",               "break the log block we placed" },
    { "start_mission",    R"({"goal":"collect 8 logs"})",           "declare a new mission goal"    },
};

// ── Helpers ────────────────────────────────────────────────────────────────────
static void print_world_state(const phyriad::voyager::MockWorld& w) noexcept {
    std::printf("  player @ (%.1f, %.1f, %.1f)  health=%.1f  food=%u\n",
                static_cast<double>(w.player_x),
                static_cast<double>(w.player_y),
                static_cast<double>(w.player_z),
                static_cast<double>(w.player_health),
                static_cast<unsigned>(w.player_food));
    if (w.mission_active) {
        std::printf("  mission: \"%s\"\n", w.current_mission);
    }
}

static void run_mock_loop(phyriad::voyager::MockWorld& world,
                          phyriad::catalog::ToolRegistry& reg) noexcept {
    std::puts("\n=== Mock agent loop (" __DATE__ ") ===");
    std::puts("(No Ollama. Tool calls come from a hardcoded script.)");

    char out_buf[2048];

    for (int i = 0; i < kMockIterations; ++i) {
        const ScriptEntry& s = kMockScript[i];
        std::printf("\n[turn %d] tool=%s  // %s\n", i + 1, s.tool_name, s.description);
        std::printf("  args: %s\n", s.args_json);

        phyriad::catalog::ToolArgs  args{};
        args.json_bytes = s.args_json;

        out_buf[0] = '\0';
        phyriad::catalog::ToolResult result{};
        result.buf     = out_buf;
        result.buf_cap = sizeof(out_buf);

        const phyriad::ErrorCode ec = reg.dispatch_by_name(s.tool_name, args, result);

        if (ec != phyriad::ErrorCode::None) {
            std::printf("  [ERROR] dispatch returned code=%u\n",
                        static_cast<unsigned>(ec));
        } else if (!result.ok) {
            std::printf("  [TOOL FAIL] %s\n", out_buf[0] ? out_buf : "(no error message)");
        } else {
            // Truncate long results for readability.
            if (result.bytes_written > 120) {
                out_buf[120] = '\0';
                std::printf("  result (truncated): %s...\n", out_buf);
            } else {
                std::printf("  result: %s\n", out_buf);
            }
        }

        print_world_state(world);
    }
}

static void print_catalog(phyriad::catalog::ToolRegistry& reg) noexcept {
    std::puts("\n=== Tool catalog ===");
    uint32_t n = 0;
    reg.iter_descriptors(&n,
        [](void* user, const char* name, const char* /*schema*/) noexcept {
            auto* cnt = static_cast<uint32_t*>(user);
            std::printf("  [%u] %s\n", (*cnt)++, name);
        });
    std::printf("  total: %u tool(s)\n", n);
}

// ── main ───────────────────────────────────────────────────────────────────────
int main(int argc, char** argv) {
    using namespace phyriad;

    // Determine mode.
    bool real_mode = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--real") == 0) real_mode = true;
        if (std::strcmp(argv[i], "--help") == 0 ||
            std::strcmp(argv[i], "-h") == 0) {
            std::puts("voyager_agent — Phyriad-native Voyager-class game agent");
            std::puts("  (no args)  mock mode: fixed tool-call script, no Ollama");
            std::puts("  --real     real mode: VoyagerPlannerLogic + qwen3:14b (Ollama required)");
            return 0;
        }
    }

    // Initialise the world.
    voyager::MockWorld world{};
    world.reset();
    world.player_health = 20.0f;
    world.player_food   = 20u;
    std::puts("MockWorld initialised (STONE floor at y=0, player at 4,1,4)");
    print_world_state(world);

    // Register all voyager tools with this world as ctx.
    auto& reg = catalog::ToolRegistry::instance();
    phyriad::voyager::register_voyager_tools(reg, &world);
    std::printf("Registered %u voyager tool(s).\n", reg.registered_count());

    print_catalog(reg);

    if (!real_mode) {
        run_mock_loop(world, reg);
        std::puts("\n=== Mock loop complete ===");
        return 0;
    }

    // Real mode: hand off to VoyagerPlannerLogic (S3).
    // S3 provides the tick loop, Ollama async client, and DataTap seam.
    std::puts("\n=== Real mode — starting VoyagerPlannerLogic ===");
    std::puts("(Requires qwen3:14b available via Ollama on localhost:11434)");

    voyager::VoyagerPlannerLogic planner{world};
    for (;;) {
        planner.tick();
        // tick() is non-blocking (HG#F4 async pattern); loop at ~20 Hz.
        // Press Ctrl+C to stop (planner registers SIGINT handler internally).
    }

    return 0;
}
// Made with my soul - Swately <3
