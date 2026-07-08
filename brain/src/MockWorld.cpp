// apps/voyager_agent/src/MockWorld.cpp
// MockWorld — deterministic in-memory game backend implementation.
//
// Implements the helper methods declared in MockWorld.hpp.  All operations are
// O(1) or O(kMaxEntities/kInventorySize) — no heap allocation, no filesystem,
// no network (dogma 1 zero-alloc; testable without Minecraft).
#include <voyager/MockWorld.hpp>

#include <cstring>
#include <cmath>

namespace phyriad::voyager {

// ── Recipe table ──────────────────────────────────────────────────────────────
// Hardcoded minimal set sufficient for the stone→iron progression test path.
// recipe_id = index into this table.
const Recipe kRecipeTable[] = {
    // name             in1_id  in1_n   in2_id  in2_n   out_id  out_n
    { "planks",          3u, 1u,  0u, 0u,   6u, 4u },   // LOG → PLANKS ×4
    { "crafting_table",  6u, 4u,  0u, 0u,   7u, 1u },   // PLANKS ×4 → CRAFTING_TABLE
    { "stick",           6u, 2u,  0u, 0u,   9u, 4u },   // PLANKS ×2 → STICK ×4
    { "wooden_pickaxe",  6u, 3u,  9u, 2u,  10u, 1u },   // PLANKS ×3 + STICK ×2 → WOODEN_PICKAXE
};
const uint32_t kRecipeCount = 4u;

// ── MockWorld helpers ─────────────────────────────────────────────────────────

void MockWorld::reset() noexcept {
    std::memset(this, 0, sizeof(*this));
    // STONE floor at y=0, rest AIR.
    for (int32_t x = 0; x < kGridSize; ++x)
        for (int32_t z = 0; z < kGridSize; ++z)
            grid[x][0][z] = BlockType::STONE;
    // Seed a few LOG blocks at y=1.
    grid[3][1][3] = BlockType::LOG;
    grid[4][1][3] = BlockType::LOG;
    // Player starts at (4.0, 1.0, 4.0), health 20, food 20, biome "plains".
    player_x = 4.0f; player_y = 1.0f; player_z = 4.0f;
    player_health = 20.0f;
    player_food   = 20u;
    std::strncpy(biome, "plains", sizeof(biome) - 1u);
    // Seed two entities for tests.
    add_entity(1, 5.0f, 1.0f, 5.0f, "zombie");
    add_entity(2, 7.0f, 1.0f, 3.0f, "cow");
}

bool MockWorld::in_bounds(int32_t x, int32_t y, int32_t z) noexcept {
    return x >= 0 && x < kGridSize &&
           y >= 0 && y < kGridSize &&
           z >= 0 && z < kGridSize;
}

BlockType MockWorld::get_block(int32_t x, int32_t y, int32_t z) const noexcept {
    if (!in_bounds(x, y, z)) return BlockType::AIR;
    return grid[x][y][z];
}

void MockWorld::set_block(int32_t x, int32_t y, int32_t z, BlockType t) noexcept {
    if (!in_bounds(x, y, z)) return;
    grid[x][y][z] = t;
}

bool MockWorld::has_item(uint16_t item_id, uint16_t count) const noexcept {
    uint32_t total = 0;
    for (int32_t i = 0; i < kInventorySize; ++i) {
        if (inventory[i].item_id == item_id) {
            total += inventory[i].count;
            if (total >= count) return true;
        }
    }
    return false;
}

bool MockWorld::consume_item(uint16_t item_id, uint16_t count) noexcept {
    if (!has_item(item_id, count)) return false;
    uint16_t remaining = count;
    for (int32_t i = 0; i < kInventorySize && remaining > 0; ++i) {
        if (inventory[i].item_id != item_id) continue;
        if (inventory[i].count <= remaining) {
            remaining -= inventory[i].count;
            inventory[i].count = 0;
            inventory[i].item_id = 0;
        } else {
            inventory[i].count -= remaining;
            remaining = 0;
        }
    }
    return true;
}

bool MockWorld::add_item(uint16_t item_id, uint16_t count) noexcept {
    // First pass: stack onto existing slot of same item_id.
    for (int32_t i = 0; i < kInventorySize; ++i) {
        if (inventory[i].item_id == item_id) {
            uint32_t new_count = uint32_t(inventory[i].count) + count;
            inventory[i].count = (new_count > 0xFFFFu) ? 0xFFFFu
                                                        : uint16_t(new_count);
            return true;
        }
    }
    // Second pass: find an empty slot.
    for (int32_t i = 0; i < kInventorySize; ++i) {
        if (inventory[i].item_id == 0) {
            inventory[i].item_id = item_id;
            inventory[i].count   = count;
            return true;
        }
    }
    return false;  // inventory full
}

bool MockWorld::add_entity(int32_t id, float x, float y, float z,
                           const char* type) noexcept {
    if (entity_count >= uint32_t(kMaxEntities)) return false;
    MockEntity& e = entities[entity_count++];
    e.id = id;
    e.x = x; e.y = y; e.z = z;
    e.alive = true;
    std::strncpy(e.type, type ? type : "unknown", sizeof(e.type) - 1u);
    e.type[sizeof(e.type) - 1u] = '\0';
    return true;
}

int32_t MockWorld::find_entity_index(int32_t id) const noexcept {
    for (uint32_t i = 0; i < entity_count; ++i)
        if (entities[i].id == id) return static_cast<int32_t>(i);
    return -1;
}

} // namespace phyriad::voyager

// Made with my soul - Swately <3
