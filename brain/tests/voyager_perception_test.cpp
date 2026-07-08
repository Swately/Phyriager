// apps/voyager_agent/tests/voyager_perception_test.cpp
// voyager_perception_test — proves VoyagerPlannerLogic perceives through the DataTap
// seam and is backend-swappable (VOYAGER_AGENT_DESIGN §6, Phase 1b). NO Ollama, NO
// Minecraft, NO worker thread: only the perception read path is exercised (init() is
// never called, so no async worker starts).
//
// The same planner.read_player() call returns the right PlayerState whether the
// wired backend is MockWorld (make_mock_datatap) or the bridge rings
// (make_bridge_datatap) — that swap, with NO change to the agent code, is the whole
// point of the seam.
#include "voyager/VoyagerPlannerLogic.hpp"
#include "voyager/MockWorld.hpp"
#include "voyager/MockDataTap.hpp"
#include "voyager/BridgeDataTap.hpp"
#include "voyager/pods/GameStatePods.hpp"

#include <cstdio>
#include <cstring>

using namespace phyriad;
using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else       { std::fprintf(stdout, "PASS: %s\n", what); }
}
} // namespace

int main() {
    std::puts("=== voyager_perception_test (Phase 1b) ===");

    // ── Mock backend: ctor wires make_mock_datatap(world) ──────────────────────
    MockWorld w;
    w.reset();                       // biome "plains", player at (4,1,4)
    w.player_x = 12.5f; w.player_y = 64.0f; w.player_z = -7.0f;
    w.player_health = 15.0f; w.player_food = 11u; w.game_tick = 123u;
    w.add_item(3u, 5u);              // 5 LOG (item_id 3) in slot 0

    VoyagerPlannerLogic planner{w};  // ctor → tap_ = make_mock_datatap(w)

    PlayerState ps{};
    check(planner.read_player(&ps), "mock: read_player returns true");
    check(ps.pos_x == 12.5f && ps.pos_z == -7.0f, "mock: position via seam");
    check(ps.health == 15.0f && ps.game_tick == 123u, "mock: health/game_tick via seam");
    check(ps.hunger == 11.0f, "mock: player_food → hunger via seam");
    check(ps.biome_id == 1u, "mock: biome \"plains\" → biome_id 1");
    check(std::strstr(ps.inventory_summary, "3:5") != nullptr,
          "mock: inventory_summary contains 3:5 (5 LOG)");

    // ── Bridge backend: SAME planner, swapped backend — agent code unchanged ───
    BridgeChannels ch;
    check(bridge_channels_init(ch), "bridge: channels init");

    PlayerState pub{};
    pub.pos_x = 99.0f; pub.pos_z = 1.0f;
    pub.health = 7.0f; pub.hunger = 3.0f;
    pub.biome_id = 42u; pub.game_tick = 777u;
    std::strncpy(pub.inventory_summary, "6:64", sizeof(pub.inventory_summary) - 1u);
    check(bridge_publish_player(ch, pub), "bridge: fake writer publishes PlayerState");

    planner.set_datatap(make_bridge_datatap(ch));   // ← THE SWAP

    PlayerState ps2{};
    check(planner.read_player(&ps2), "bridge: read_player true after backend swap");
    check(ps2.pos_x == 99.0f && ps2.game_tick == 777u, "bridge: perception via swapped backend");
    check(ps2.biome_id == 42u, "bridge: biome_id round-trips");
    check(std::strcmp(ps2.inventory_summary, "6:64") == 0, "bridge: inventory_summary round-trips");

    // ── Swap back to mock — confirms the backend is truly interchangeable ──────
    planner.set_world(&w);           // re-wires make_mock_datatap(w)
    PlayerState ps3{};
    check(planner.read_player(&ps3), "re-swap to mock: read_player true");
    check(ps3.game_tick == 123u, "re-swap: mock perception again (game_tick 123)");

    // ── make_mock_datatap completeness: assemble_inventory maps MockWorld ──────
    DataTap mt = make_mock_datatap(w);
    InventoryChunk inv[3]{};
    check(mt.assemble_inventory(mt.ctx, inv), "mock: assemble_inventory true");
    check(inv[0].chunk_count == 3u && inv[1].chunk_index == 1u && inv[2].chunk_index == 2u,
          "mock: 3 chunks, indices 0/1/2");
    check(inv[0].item_id[0] == 3u && inv[0].count[0] == 5u,
          "mock: inventory slot 0 = LOG(3) × 5");

    if (failures == 0) {
        std::puts("\nvoyager_perception_test: all checks PASS — agent perceives through the seam.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_perception_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
