// apps/voyager_agent/tests/voyager_tools_test.cpp
// voyager_tools_test — per-tool round-trip test via ToolRegistry on MockWorld.
//
// Strategy (S2 gate): create a LOCAL ToolRegistry (not the global singleton) +
// a MockWorld, register all voyager tools, then dispatch each one by name with
// canned JSON args and assert (a) ErrorCode::None, (b) result.ok, and (c)
// MockWorld mutation matches the expected state.
// No Minecraft, no Ollama, no network required — pure in-process test.
#include <voyager/MockWorld.hpp>
#include <voyager/ToolCatalog.hpp>

#include <phyriad/catalog/ToolRegistry.hpp>
#include <phyriad/catalog/ToolIO.hpp>
#include <phyriad/schema/Error.hpp>

#include <cassert>
#include <cstdio>
#include <cstring>

using namespace phyriad::voyager;
using namespace phyriad;

// ── Test helpers ──────────────────────────────────────────────────────────────

static char s_out[2048];

static catalog::ToolArgs make_args(const char* json) noexcept {
    catalog::ToolArgs a{};
    a.json_bytes = json;
    // schema_hash left zeroed (unchecked in v0)
    return a;
}

static catalog::ToolResult make_result() noexcept {
    catalog::ToolResult r{};
    r.buf     = s_out;
    r.buf_cap = sizeof(s_out);
    s_out[0]  = '\0';
    return r;
}

#define CHECK(expr) \
    do { \
        if (!(expr)) { \
            std::fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #expr); \
            return false; \
        } \
    } while (false)

// ── Individual test cases ─────────────────────────────────────────────────────

static bool test_place_block(catalog::ToolRegistry& reg, MockWorld& w) {
    auto a = make_args(R"({"x":2,"y":3,"z":4,"block_type":1})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("place_block", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.get_block(2, 3, 4) == BlockType::STONE);
    std::printf("  [ok] place_block\n");
    return true;
}

static bool test_place_block_oob(catalog::ToolRegistry& reg, MockWorld&) {
    auto a = make_args(R"({"x":99,"y":0,"z":0,"block_type":1})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("place_block", a, r);
    CHECK(ec == ErrorCode::None);  // tool was found + dispatched
    CHECK(!r.ok);                  // tool itself rejected out-of-bounds
    std::printf("  [ok] place_block out-of-bounds rejection\n");
    return true;
}

static bool test_break_block(catalog::ToolRegistry& reg, MockWorld& w) {
    // Place a LOG at (5,1,5) then break it.
    w.set_block(5, 1, 5, BlockType::LOG);
    auto a = make_args(R"({"x":5,"y":1,"z":5})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("break_block", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.get_block(5, 1, 5) == BlockType::AIR);
    // item_id 3 (LOG) should be in inventory
    CHECK(w.has_item(3u, 1u));
    std::printf("  [ok] break_block\n");
    return true;
}

static bool test_break_air(catalog::ToolRegistry& reg, MockWorld& w) {
    // (6,6,6) is AIR in the fresh mock; should fail gracefully.
    CHECK(w.get_block(6, 6, 6) == BlockType::AIR);
    auto a = make_args(R"({"x":6,"y":6,"z":6})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("break_block", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(!r.ok);
    std::printf("  [ok] break_block AIR rejection\n");
    return true;
}

static bool test_move_to(catalog::ToolRegistry& reg, MockWorld& w) {
    auto a = make_args(R"({"x":8.5,"y":1.0,"z":3.25})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("move_to", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    // Allow small float tolerance.
    CHECK(w.player_x > 8.4f && w.player_x < 8.6f);
    CHECK(w.player_z > 3.2f && w.player_z < 3.3f);
    std::printf("  [ok] move_to\n");
    return true;
}

static bool test_look_at(catalog::ToolRegistry& reg, MockWorld& w) {
    auto a = make_args(R"({"yaw":90.0,"pitch":-45.0})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("look_at", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.player_yaw   > 89.9f && w.player_yaw   < 90.1f);
    CHECK(w.player_pitch < -44.9f && w.player_pitch > -45.1f);
    std::printf("  [ok] look_at\n");
    return true;
}

static bool test_attack_entity(catalog::ToolRegistry& reg, MockWorld& w) {
    // Entity id=1 (zombie) was added by reset().
    const int32_t idx = w.find_entity_index(1);
    CHECK(idx >= 0);
    CHECK(w.entities[idx].alive);

    auto a = make_args(R"({"entity_id":1})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("attack_entity", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(!w.entities[idx].alive);
    std::printf("  [ok] attack_entity\n");
    return true;
}

static bool test_attack_missing(catalog::ToolRegistry& reg, MockWorld&) {
    auto a = make_args(R"({"entity_id":999})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("attack_entity", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(!r.ok);
    std::printf("  [ok] attack_entity missing-id rejection\n");
    return true;
}

static bool test_craft_item(catalog::ToolRegistry& reg, MockWorld& w) {
    // Tests share one MockWorld (no per-test reset), and test_break_block leaves
    // 1 LOG in inventory. Clear any carryover LOG first so the consume math is
    // deterministic (same "clear before seed" pattern as test_craft_missing_ingredients).
    while (w.has_item(3u, 1u)) w.consume_item(3u, 1u);
    // Seed exactly 4 LOG blocks in inventory then craft planks (recipe 0).
    w.add_item(3u, 4u);  // item_id 3 = LOG, count 4
    auto a = make_args(R"({"recipe_id":0,"count":2})");  // 2× planks recipe
    auto r = make_result();
    auto ec = reg.dispatch_by_name("craft_item", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    // 2 LOGs consumed, 8 PLANKS produced.
    CHECK(!w.has_item(3u, 3u));          // only 2 LOGs left from 4
    CHECK(w.has_item(6u, 8u));           // 8 PLANKS added
    std::printf("  [ok] craft_item (planks ×2)\n");
    return true;
}

static bool test_craft_missing_ingredients(catalog::ToolRegistry& reg, MockWorld& w) {
    // Crafting table needs 4 PLANKS; add only 1.
    while (w.has_item(6u, 1u)) w.consume_item(6u, 1u);  // clear planks
    w.add_item(6u, 1u);                                   // only 1 plank
    auto a = make_args(R"({"recipe_id":1})");              // crafting_table
    auto r = make_result();
    auto ec = reg.dispatch_by_name("craft_item", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(!r.ok);
    std::printf("  [ok] craft_item missing-ingredients rejection\n");
    return true;
}

static bool test_send_chat(catalog::ToolRegistry& reg, MockWorld& w) {
    auto a = make_args(R"({"message":"Hello from the agent!"})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("send_chat", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strcmp(w.last_chat, "Hello from the agent!") == 0);
    std::printf("  [ok] send_chat\n");
    return true;
}

static bool test_sleep_in_bed(catalog::ToolRegistry& reg, MockWorld& w) {
    // Place a BED within 3 blocks of player (player is at ~8.5, 1, 3.25 after move_to test).
    w.set_block(8, 1, 4, BlockType::BED);
    const uint64_t tick_before = w.game_tick;
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("sleep_in_bed", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.game_tick == tick_before + 24000u);
    std::printf("  [ok] sleep_in_bed\n");
    return true;
}

static bool test_sleep_no_bed(catalog::ToolRegistry& reg, MockWorld& w) {
    // Player is far from any BED; place player away from existing BED.
    w.player_x = 0.0f; w.player_y = 1.0f; w.player_z = 0.0f;
    // Ensure no BED near (0,1,0).
    for (int32_t dx = -3; dx <= 3; ++dx)
    for (int32_t dz = -3; dz <= 3; ++dz)
    for (int32_t dy = -1; dy <= 1; ++dy) {
        const int32_t bx = dx, by = 1 + dy, bz = dz;
        if (MockWorld::in_bounds(bx, by, bz) &&
            w.get_block(bx, by, bz) == BlockType::BED)
            w.set_block(bx, by, bz, BlockType::AIR);
    }
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("sleep_in_bed", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(!r.ok);
    std::printf("  [ok] sleep_in_bed no-bed rejection\n");
    return true;
}

static bool test_query_inventory(catalog::ToolRegistry& reg, MockWorld& w) {
    // Ensure at least one item is in inventory from earlier tests.
    CHECK(w.has_item(3u, 2u) || w.has_item(6u, 1u) ||
          w.has_item(3u, 1u) || w.has_item(6u, 8u) ||
          w.add_item(1u, 5u));  // fallback: add 5 STONE
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("query_inventory", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    // Output should contain "slot_count" key.
    CHECK(std::strstr(s_out, "slot_count") != nullptr);
    std::printf("  [ok] query_inventory\n");
    return true;
}

static bool test_query_position(catalog::ToolRegistry& reg, MockWorld& w) {
    w.player_x = 1.0f; w.player_y = 2.0f; w.player_z = 3.0f;
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("query_position", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strstr(s_out, "\"x\"") != nullptr);
    CHECK(std::strstr(s_out, "\"y\"") != nullptr);
    CHECK(std::strstr(s_out, "\"z\"") != nullptr);
    std::printf("  [ok] query_position\n");
    return true;
}

static bool test_query_nearby_blocks(catalog::ToolRegistry& reg, MockWorld& w) {
    // Player at (1,2,3); stone floor at y=0 is in radius 6.
    w.player_x = 1.0f; w.player_y = 2.0f; w.player_z = 3.0f;
    auto a = make_args(R"({"radius":6})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("query_nearby_blocks", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strstr(s_out, "block_count") != nullptr);
    CHECK(std::strstr(s_out, "\"block_type\"") != nullptr);
    std::printf("  [ok] query_nearby_blocks\n");
    return true;
}

static bool test_query_nearby_entities(catalog::ToolRegistry& reg, MockWorld& w) {
    // Zombie (id=1) was killed but cow (id=2) is alive at (7,1,3).
    w.player_x = 5.0f; w.player_y = 1.0f; w.player_z = 3.0f;
    auto a = make_args(R"({"radius":5.0})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("query_nearby_entities", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strstr(s_out, "entity_count") != nullptr);
    std::printf("  [ok] query_nearby_entities\n");
    return true;
}

static bool test_query_health(catalog::ToolRegistry& reg, MockWorld& w) {
    w.player_health = 18.0f;
    w.player_food   = 15u;
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("query_health", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strstr(s_out, "18.0") != nullptr);
    CHECK(std::strstr(s_out, "15")   != nullptr);
    std::printf("  [ok] query_health\n");
    return true;
}

static bool test_query_biome(catalog::ToolRegistry& reg, MockWorld& w) {
    (void)w;
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("query_biome", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strstr(s_out, "plains") != nullptr);
    std::printf("  [ok] query_biome\n");
    return true;
}

static bool test_start_mission(catalog::ToolRegistry& reg, MockWorld& w) {
    auto a = make_args(R"({"goal":"gather wood and craft a pickaxe"})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("start_mission", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.mission_active == 1u);
    CHECK(std::strncmp(w.current_mission, "gather wood", 11) == 0);
    std::printf("  [ok] start_mission\n");
    return true;
}

static bool test_complete_mission(catalog::ToolRegistry& reg, MockWorld& w) {
    // Mission must be active from test_start_mission.
    CHECK(w.mission_active == 1u);
    auto a = make_args(R"({"success":true})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("complete_mission", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.mission_active == 0u);
    std::printf("  [ok] complete_mission\n");
    return true;
}

static bool test_complete_no_mission(catalog::ToolRegistry& reg, MockWorld& w) {
    CHECK(w.mission_active == 0u);  // cleared by previous test
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("complete_mission", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(!r.ok);
    std::printf("  [ok] complete_mission no-active-mission rejection\n");
    return true;
}

static bool test_checkpoint_skill(catalog::ToolRegistry& reg, MockWorld& w) {
    auto a = make_args(
        R"({"name":"chop_log","description":"Move to tree, break LOG block, pick up drop.","success":true})");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("checkpoint_skill", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(std::strcmp(w.skill_name, "chop_log") == 0);
    CHECK(w.skill_success == 1u);
    CHECK(w.skill_fail    == 0u);

    // Second call with success=false.
    a = make_args(R"({"name":"chop_log","description":"attempt failed","success":false})");
    r = make_result();
    ec = reg.dispatch_by_name("checkpoint_skill", a, r);
    CHECK(ec == ErrorCode::None);
    CHECK(r.ok);
    CHECK(w.skill_success == 1u);
    CHECK(w.skill_fail    == 1u);
    std::printf("  [ok] checkpoint_skill\n");
    return true;
}

static bool test_dispatch_unknown(catalog::ToolRegistry& reg, MockWorld&) {
    auto a = make_args("{}");
    auto r = make_result();
    auto ec = reg.dispatch_by_name("does_not_exist", a, r);
    CHECK(ec == ErrorCode::Unavailable);
    std::printf("  [ok] dispatch unknown tool → Unavailable\n");
    return true;
}

// ── Main ──────────────────────────────────────────────────────────────────────

int main() {
    std::printf("voyager_tools_test: registering %d voyager tools...\n", 17);

    // Local registry (not the global singleton) — avoids cross-test pollution.
    catalog::ToolRegistry reg;
    MockWorld world;
    world.reset();

    register_voyager_tools(reg, &world);
    std::printf("  registered: %u tools\n\n", reg.registered_count());

    int passed = 0, failed = 0;

#define RUN(fn) \
    do { \
        if (fn(reg, world)) { ++passed; } \
        else { ++failed; std::fprintf(stderr, "  FAILED: " #fn "\n"); } \
    } while (false)

    RUN(test_place_block);
    RUN(test_place_block_oob);
    RUN(test_break_block);
    RUN(test_break_air);
    RUN(test_move_to);
    RUN(test_look_at);
    RUN(test_attack_entity);
    RUN(test_attack_missing);
    RUN(test_craft_item);
    RUN(test_craft_missing_ingredients);
    RUN(test_send_chat);
    RUN(test_sleep_in_bed);
    RUN(test_sleep_no_bed);
    RUN(test_query_inventory);
    RUN(test_query_position);
    RUN(test_query_nearby_blocks);
    RUN(test_query_nearby_entities);
    RUN(test_query_health);
    RUN(test_query_biome);
    RUN(test_start_mission);
    RUN(test_complete_mission);
    RUN(test_complete_no_mission);
    RUN(test_checkpoint_skill);
    RUN(test_dispatch_unknown);

    std::printf("\nvoyager_tools_test: %d/%d passed.\n", passed, passed + failed);
    return (failed == 0) ? 0 : 1;
}

// Made with my soul - Swately <3
