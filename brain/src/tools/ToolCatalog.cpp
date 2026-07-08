// apps/voyager_agent/src/tools/ToolCatalog.cpp
// register_voyager_tools() — wires all 17 voyager DispatchFns into a ToolRegistry.
//
// Each tool is registered with: name, CapabilityTag, SideEffects bitmask, a JSON
// function-calling schema string (static lifetime — string literals), latency class,
// docstring, and the world_ctx pointer (stored per-slot in the registry; forwarded
// as ctx to each DispatchFn at dispatch time).  No heap, no captures (dogma 1 + 9).
#include <voyager/ToolCatalog.hpp>
#include <phyriad/catalog/CapabilityTag.hpp>
#include <phyriad/catalog/ToolDescriptor.hpp>
#include "voyager_tool_fns.hpp"

#include <cstring>

namespace phyriad::voyager {

// Pillar alias: inside phyriad::voyager, bare `tools::` resolves to the inner
// phyriad::voyager::tools (the game tool fns), NOT the phyriad::catalog pillar.
// Use `pt::` for pillar types (ToolRegistry/CapabilityTag/DispatchFn/...).
namespace pt = ::phyriad::catalog;

// ── JSON function-calling schemas (static, process-lifetime) ──────────────────

static constexpr const char* kSchemaPlaceBlock =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"place_block\","
    "\"description\":\"Place a block at grid position (x,y,z). Coords in [0..15].\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"x\":{\"type\":\"integer\"},"
    "\"y\":{\"type\":\"integer\"},"
    "\"z\":{\"type\":\"integer\"},"
    "\"block_type\":{\"type\":\"integer\",\"description\":\"0=AIR 1=STONE 2=DIRT 3=LOG 4=SAND 5=GRAVEL 6=PLANKS 7=CRAFTING_TABLE 8=BED\"}"
    "},\"required\":[\"x\",\"y\",\"z\"]}}}";

static constexpr const char* kSchemaBreakBlock =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"break_block\","
    "\"description\":\"Break the block at (x,y,z) and drop it into inventory.\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"x\":{\"type\":\"integer\"},"
    "\"y\":{\"type\":\"integer\"},"
    "\"z\":{\"type\":\"integer\"}"
    "},\"required\":[\"x\",\"y\",\"z\"]}}}";

static constexpr const char* kSchemaMoveTo =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"move_to\","
    "\"description\":\"Move player to world-space position (x,y,z).\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"x\":{\"type\":\"number\"},"
    "\"y\":{\"type\":\"number\"},"
    "\"z\":{\"type\":\"number\"}"
    "},\"required\":[\"x\",\"y\",\"z\"]}}}";

static constexpr const char* kSchemaLookAt =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"look_at\","
    "\"description\":\"Set player camera orientation (yaw 0-360, pitch -90 to 90).\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"yaw\":{\"type\":\"number\"},"
    "\"pitch\":{\"type\":\"number\"}"
    "},\"required\":[\"yaw\",\"pitch\"]}}}";

static constexpr const char* kSchemaAttackEntity =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"attack_entity\","
    "\"description\":\"Attack entity with the given id (one hit = kill in mock).\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"entity_id\":{\"type\":\"integer\"}"
    "},\"required\":[\"entity_id\"]}}}";

static constexpr const char* kSchemaCraftItem =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"craft_item\","
    "\"description\":\"Craft items using recipe_id. Recipes: 0=planks,1=crafting_table,2=stick,3=wooden_pickaxe.\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"recipe_id\":{\"type\":\"integer\"},"
    "\"count\":{\"type\":\"integer\",\"description\":\"Multiplier; default 1\"}"
    "},\"required\":[\"recipe_id\"]}}}";

static constexpr const char* kSchemaSendChat =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"send_chat\","
    "\"description\":\"Broadcast a chat message to the game world.\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"message\":{\"type\":\"string\"}"
    "},\"required\":[\"message\"]}}}";

static constexpr const char* kSchemaSleepInBed =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"sleep_in_bed\","
    "\"description\":\"Sleep until dawn (requires BED within 3 blocks). Advances game_tick by 24000.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";

static constexpr const char* kSchemaQueryInventory =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"query_inventory\","
    "\"description\":\"Return all non-empty inventory slots.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";

static constexpr const char* kSchemaQueryPosition =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"query_position\","
    "\"description\":\"Return player world-space position, orientation, and game_tick.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";

static constexpr const char* kSchemaQueryNearbyBlocks =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"query_nearby_blocks\","
    "\"description\":\"List non-AIR blocks within Manhattan radius of player (max 128).\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"radius\":{\"type\":\"integer\",\"description\":\"Manhattan radius in grid units; default 4\"}"
    "}}}}";

static constexpr const char* kSchemaQueryNearbyEntities =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"query_nearby_entities\","
    "\"description\":\"List entities within Euclidean radius of player.\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"radius\":{\"type\":\"number\",\"description\":\"Euclidean radius; default 16.0\"},"
    "\"include_dead\":{\"type\":\"boolean\",\"description\":\"Include dead entities; default false\"}"
    "}}}}";

static constexpr const char* kSchemaQueryHealth =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"query_health\","
    "\"description\":\"Return player health (0-20) and food (0-20).\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";

static constexpr const char* kSchemaQueryBiome =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"query_biome\","
    "\"description\":\"Return current biome name and game_tick.\","
    "\"parameters\":{\"type\":\"object\",\"properties\":{}}}}";

static constexpr const char* kSchemaStartMission =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"start_mission\","
    "\"description\":\"Register a new active mission goal (overwrites previous if any).\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"goal\":{\"type\":\"string\",\"description\":\"Natural-language mission goal\"}"
    "},\"required\":[\"goal\"]}}}";

static constexpr const char* kSchemaCompleteMission =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"complete_mission\","
    "\"description\":\"Mark the active mission as finished (success or failure).\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"success\":{\"type\":\"boolean\",\"description\":\"true=succeeded, false=failed; default true\"}"
    "}}}}";

static constexpr const char* kSchemaCheckpointSkill =
    "{\"type\":\"function\",\"function\":{"
    "\"name\":\"checkpoint_skill\","
    "\"description\":\"Persist a reusable skill pattern with name and description.\","
    "\"parameters\":{\"type\":\"object\","
    "\"properties\":{"
    "\"name\":{\"type\":\"string\"},"
    "\"description\":{\"type\":\"string\"},"
    "\"success\":{\"type\":\"boolean\",\"description\":\"Increments success (true) or fail (false) counter; default true\"}"
    "},\"required\":[\"name\",\"description\"]}}}";

// ── Helper: fill a ToolDescriptor and register it ────────────────────────────
namespace {

void reg_tool(pt::ToolRegistry&   reg,
              const char*         name,
              pt::CapabilityTag   tag,
              uint32_t            side_effects,
              pt::DispatchFn      fn,
              pt::LatencyClass    lat,
              const char*         doc,
              const char*         schema,
              void*               ctx) noexcept {
    pt::ToolDescriptor d{};
    std::strncpy(d.name, name, sizeof(d.name) - 1u);
    d.capability_tag = static_cast<uint32_t>(tag);
    d.side_effects   = side_effects;
    d.dispatch_fn    = fn;
    d.latency_class  = static_cast<uint8_t>(lat);
    std::strncpy(d.docstring, doc, sizeof(d.docstring) - 1u);
    // args_schema_hash / result_schema_hash left zeroed (unchecked in v0).
    (void)reg.register_tool(d, schema, ctx);
}

} // anonymous namespace

// ── Public entry point ────────────────────────────────────────────────────────
void register_voyager_tools(pt::ToolRegistry& reg, void* world_ctx) noexcept {
    using namespace pt;
    namespace SE = pt::SideEffects;   // SideEffects is a namespace, not a type

    // Action tools
    reg_tool(reg, "place_block",   CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_place_block, LatencyClass::FAST,
             "Place a block at (x,y,z).",
             kSchemaPlaceBlock, world_ctx);

    reg_tool(reg, "break_block",   CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_break_block, LatencyClass::FAST,
             "Break block at (x,y,z) and add drop to inventory.",
             kSchemaBreakBlock, world_ctx);

    reg_tool(reg, "move_to",       CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_move_to, LatencyClass::MEDIUM,
             "Move player to (x,y,z) world-space position.",
             kSchemaMoveTo, world_ctx);

    reg_tool(reg, "look_at",       CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_look_at, LatencyClass::FAST,
             "Set player camera yaw and pitch (degrees).",
             kSchemaLookAt, world_ctx);

    reg_tool(reg, "attack_entity", CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_attack_entity, LatencyClass::FAST,
             "Attack entity by id (one-hit kill in mock).",
             kSchemaAttackEntity, world_ctx);

    reg_tool(reg, "craft_item",    CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_craft_item, LatencyClass::FAST,
             "Craft items using a recipe_id from the hardcoded table.",
             kSchemaCraftItem, world_ctx);

    reg_tool(reg, "send_chat",     CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_send_chat, LatencyClass::FAST,
             "Broadcast a chat message to the game world.",
             kSchemaSendChat, world_ctx);

    reg_tool(reg, "sleep_in_bed",  CapabilityTag::GAME_ACTION,
             SE::WRITES_GAME_STATE,
             &tools::tool_sleep_in_bed, LatencyClass::MEDIUM,
             "Sleep in nearby bed, advancing game_tick by one day.",
             kSchemaSleepInBed, world_ctx);

    // Perception tools
    reg_tool(reg, "query_inventory",       CapabilityTag::GAME_PERCEPTION,
             SE::READS_GAME_STATE,
             &tools::tool_query_inventory, LatencyClass::FAST,
             "Return all non-empty inventory slots.",
             kSchemaQueryInventory, world_ctx);

    reg_tool(reg, "query_position",        CapabilityTag::GAME_PERCEPTION,
             SE::READS_GAME_STATE,
             &tools::tool_query_position, LatencyClass::FAST,
             "Return player position, orientation, and game_tick.",
             kSchemaQueryPosition, world_ctx);

    reg_tool(reg, "query_nearby_blocks",   CapabilityTag::GAME_PERCEPTION,
             SE::READS_GAME_STATE,
             &tools::tool_query_nearby_blocks, LatencyClass::FAST,
             "List non-AIR blocks within Manhattan radius.",
             kSchemaQueryNearbyBlocks, world_ctx);

    reg_tool(reg, "query_nearby_entities", CapabilityTag::GAME_PERCEPTION,
             SE::READS_GAME_STATE,
             &tools::tool_query_nearby_entities, LatencyClass::FAST,
             "List entities within Euclidean radius.",
             kSchemaQueryNearbyEntities, world_ctx);

    reg_tool(reg, "query_health",          CapabilityTag::GAME_PERCEPTION,
             SE::READS_GAME_STATE,
             &tools::tool_query_health, LatencyClass::FAST,
             "Return player health and food level.",
             kSchemaQueryHealth, world_ctx);

    reg_tool(reg, "query_biome",           CapabilityTag::GAME_PERCEPTION,
             SE::READS_GAME_STATE,
             &tools::tool_query_biome, LatencyClass::FAST,
             "Return current biome name and game_tick.",
             kSchemaQueryBiome, world_ctx);

    // Mission (META) tools
    reg_tool(reg, "start_mission",    CapabilityTag::META,
             SE::WRITES_GAME_STATE,
             &tools::tool_start_mission, LatencyClass::FAST,
             "Register a new active mission goal.",
             kSchemaStartMission, world_ctx);

    reg_tool(reg, "complete_mission", CapabilityTag::META,
             SE::WRITES_GAME_STATE,
             &tools::tool_complete_mission, LatencyClass::FAST,
             "Mark active mission as finished (success or failure).",
             kSchemaCompleteMission, world_ctx);

    reg_tool(reg, "checkpoint_skill", CapabilityTag::META,
             SE::WRITES_GAME_STATE,
             &tools::tool_checkpoint_skill, LatencyClass::FAST,
             "Persist a reusable skill pattern (name + description).",
             kSchemaCheckpointSkill, world_ctx);
}

// ── Action-only entry point (perception-first bridge mode) ────────────────────
// Registers ONLY the 8 GAME_ACTION tools. Perception is given to the agent inline
// (PlayerState + inventory_summary in the prompt), so its tools are pure actuation:
// every tool_call maps to a GameAction via the seam (no query tools to loop on).
void register_voyager_action_tools(pt::ToolRegistry& reg, void* world_ctx) noexcept {
    using namespace pt;
    namespace SE = pt::SideEffects;

    reg_tool(reg, "place_block",   CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_place_block, LatencyClass::FAST,
             "Place a block at (x,y,z).", kSchemaPlaceBlock, world_ctx);
    reg_tool(reg, "break_block",   CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_break_block, LatencyClass::FAST,
             "Break block at (x,y,z) and add drop to inventory.", kSchemaBreakBlock, world_ctx);
    reg_tool(reg, "move_to",       CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_move_to, LatencyClass::MEDIUM,
             "Move player to (x,y,z) world-space position.", kSchemaMoveTo, world_ctx);
    reg_tool(reg, "look_at",       CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_look_at, LatencyClass::FAST,
             "Set player camera yaw and pitch (degrees).", kSchemaLookAt, world_ctx);
    reg_tool(reg, "attack_entity", CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_attack_entity, LatencyClass::FAST,
             "Attack entity by id (one-hit kill in mock).", kSchemaAttackEntity, world_ctx);
    reg_tool(reg, "craft_item",    CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_craft_item, LatencyClass::FAST,
             "Craft items using a recipe_id from the hardcoded table.", kSchemaCraftItem, world_ctx);
    reg_tool(reg, "send_chat",     CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_send_chat, LatencyClass::FAST,
             "Broadcast a chat message to the game world.", kSchemaSendChat, world_ctx);
    reg_tool(reg, "sleep_in_bed",  CapabilityTag::GAME_ACTION, SE::WRITES_GAME_STATE,
             &tools::tool_sleep_in_bed, LatencyClass::MEDIUM,
             "Sleep in nearby bed, advancing game_tick by one day.", kSchemaSleepInBed, world_ctx);
}

} // namespace phyriad::voyager

// Made with my soul - Swately <3
