// apps/voyager_agent/include/voyager/MockWorld.hpp
// MockWorld — deterministic in-memory game backend for voyager tool testing.
//
// A self-contained grid + inventory + entity + player-state mock that lets every
// voyager game tool be exercised without Minecraft, without Ollama, and without
// any network. The ctx pointer passed to DispatchFn tool registrations is always
// a MockWorld*. In bridge mode (§8 of VOYAGER_AGENT_DESIGN) it is replaced by a
// DataTap*; the tool code does not change — only the ctx type behind the void*.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace phyriad::voyager {

// ── Block and item identifiers ─────────────────────────────────────────────────
// Block IDs double as item IDs when a block is broken (drop = same numeric value).
enum class BlockType : uint8_t {
    AIR            = 0,
    STONE          = 1,
    DIRT           = 2,
    LOG            = 3,
    SAND           = 4,
    GRAVEL         = 5,
    PLANKS         = 6,
    CRAFTING_TABLE = 7,
    BED            = 8,
    COUNT
};

// Item IDs extending beyond BlockType (crafted output only).
enum class ItemId : uint16_t {
    NOTHING        =  0,
    STONE          =  1,
    DIRT           =  2,
    LOG            =  3,
    SAND           =  4,
    GRAVEL         =  5,
    PLANKS         =  6,
    CRAFTING_TABLE =  7,
    BED            =  8,
    STICK          =  9,
    WOODEN_PICKAXE = 10,
};

// ── Inventory slot ─────────────────────────────────────────────────────────────
struct ItemSlot {
    uint16_t item_id;   // 0 = empty
    uint16_t count;
};
static_assert(sizeof(ItemSlot) == 4u);

// ── Entity record ──────────────────────────────────────────────────────────────
struct MockEntity {
    int32_t id;         // unique entity id
    float   x, y, z;   // world-space position
    char    type[28];   // NUL-terminated name: "zombie", "cow", ...
    bool    alive;
    uint8_t _pad[3];
};
static_assert(sizeof(MockEntity) == 48u);

// ── Crafting recipe (single or dual input) ─────────────────────────────────────
struct Recipe {
    const char* name;
    uint16_t input1_id;    uint16_t input1_count;
    uint16_t input2_id;    uint16_t input2_count;  // 0 = no second input
    uint16_t output_id;    uint16_t output_count;
};

// Global recipe table (N recipes).
extern const Recipe   kRecipeTable[];
extern const uint32_t kRecipeCount;

// ── MockWorld ──────────────────────────────────────────────────────────────────
struct MockWorld {
    static constexpr int32_t  kGridSize      = 16;   // [0..15] in x/y/z
    static constexpr int32_t  kInventorySize = 36;
    static constexpr int32_t  kMaxEntities   = 16;

    // ── Block grid [x][y][z] — coords clamped to [0..kGridSize-1] ─────────────
    BlockType grid[kGridSize][kGridSize][kGridSize];

    // ── Inventory ─────────────────────────────────────────────────────────────
    ItemSlot inventory[kInventorySize];

    // ── Nearby entities ───────────────────────────────────────────────────────
    MockEntity entities[kMaxEntities];
    uint32_t   entity_count;
    uint32_t   _pad0;

    // ── Player state ──────────────────────────────────────────────────────────
    float    player_x, player_y, player_z;
    float    player_yaw, player_pitch;
    float    player_health;          // [0..20]
    uint8_t  player_food;            // [0..20]
    uint8_t  _pad1[3];
    char     biome[32];              // e.g. "plains"

    // ── Active mission ────────────────────────────────────────────────────────
    char     current_mission[64];
    uint8_t  mission_active;         // 0=none, 1=running
    uint8_t  _pad2[7];

    // ── Skill checkpoint ──────────────────────────────────────────────────────
    char     skill_name[64];
    char     skill_description[128];
    uint32_t skill_success;
    uint32_t skill_fail;

    // ── Last chat message ─────────────────────────────────────────────────────
    char     last_chat[256];

    // ── Game tick counter ─────────────────────────────────────────────────────
    uint64_t game_tick;

    // ── Lifecycle ─────────────────────────────────────────────────────────────
    // Reset to deterministic default state (STONE floor at y=0, player at 4,1,4).
    void reset() noexcept;

    // ── Grid helpers ──────────────────────────────────────────────────────────
    // Returns AIR for out-of-bounds coords.
    [[nodiscard]] BlockType get_block(int32_t x, int32_t y, int32_t z) const noexcept;
    // Sets block; silently ignores out-of-bounds.
    void set_block(int32_t x, int32_t y, int32_t z, BlockType t) noexcept;
    [[nodiscard]] static bool in_bounds(int32_t x, int32_t y, int32_t z) noexcept;

    // ── Inventory helpers ─────────────────────────────────────────────────────
    [[nodiscard]] bool has_item(uint16_t item_id, uint16_t count) const noexcept;
    bool consume_item(uint16_t item_id, uint16_t count) noexcept;
    bool add_item(uint16_t item_id, uint16_t count) noexcept;

    // ── Entity helpers ────────────────────────────────────────────────────────
    bool add_entity(int32_t id, float x, float y, float z,
                    const char* type) noexcept;
    // Returns index in entities[], or -1 if not found.
    [[nodiscard]] int32_t find_entity_index(int32_t id) const noexcept;
};

} // namespace phyriad::voyager

// Made with my soul - Swately <3
