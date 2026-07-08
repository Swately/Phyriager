// apps/voyager_agent/src/MockDataTap.cpp
// Mock-mode DataTap backend implementation (VOYAGER_AGENT_DESIGN §3/§6).
//
// The 5 captureless DataTap function pointers (dogma 9) synthesise perception PODs
// from a MockWorld* passed as ctx. No allocation, no I/O — pure in-memory mapping.
#include "voyager/MockDataTap.hpp"

#include <cstdio>
#include <cstring>

namespace phyriad::voyager {

namespace {

// Map a MockWorld biome name to a small numeric id (the bridge sends the real
// Minecraft registry id; mock uses this stable stand-in).
std::uint32_t mock_biome_id(const char* biome) noexcept {
    if (biome == nullptr)                       return 0u;
    if (std::strcmp(biome, "plains") == 0)      return 1u;
    if (std::strcmp(biome, "desert") == 0)      return 2u;
    if (std::strcmp(biome, "forest") == 0)      return 3u;
    if (std::strcmp(biome, "mountains") == 0)   return 4u;
    return 0u;  // unknown
}

// Write a compact "id:count id:count ..." excerpt of the inventory into out[cap].
void build_inv_summary(const MockWorld& w, char* out, std::size_t cap) noexcept {
    if (out == nullptr || cap == 0u) return;
    out[0] = '\0';
    std::size_t pos = 0u;
    int written = 0;
    for (int i = 0; i < MockWorld::kInventorySize && pos + 1u < cap; ++i) {
        if (w.inventory[i].item_id == 0u || w.inventory[i].count == 0u) continue;
        char frag[24];
        const int m = std::snprintf(frag, sizeof(frag), "%s%u:%u",
                                    (written > 0 ? " " : ""),
                                    static_cast<unsigned>(w.inventory[i].item_id),
                                    static_cast<unsigned>(w.inventory[i].count));
        if (m <= 0) break;
        if (pos + static_cast<std::size_t>(m) >= cap) break;  // would overflow
        std::memcpy(out + pos, frag, static_cast<std::size_t>(m));
        pos += static_cast<std::size_t>(m);
        out[pos] = '\0';
        ++written;
    }
}

// ── DataTap function pointers (captureless; ctx = MockWorld*) ───────────────────

bool mt_read_player_state(void* ctx, PlayerState* out) noexcept {
    auto* w = static_cast<MockWorld*>(ctx);
    if (w == nullptr || out == nullptr) return false;
    PlayerState ps{};
    ps.pos_x   = w->player_x;
    ps.pos_y   = w->player_y;
    ps.pos_z   = w->player_z;
    ps.health  = w->player_health;
    ps.hunger  = static_cast<float>(w->player_food);
    ps.biome_id   = mock_biome_id(w->biome);
    ps.world_time = static_cast<std::int64_t>(w->game_tick % 24000ull);
    ps.game_tick  = w->game_tick;
    build_inv_summary(*w, ps.inventory_summary, sizeof(ps.inventory_summary));
    *out = ps;
    return true;   // MockWorld always has a valid player
}

std::uint32_t mt_drain_chat(void* /*ctx*/, ChatRingEvent* /*out*/, std::uint32_t /*cap*/) noexcept {
    // MockWorld has no inbound chat queue (last_chat is outbound). The bridge ring
    // carries inbound chat; mock mode has none.
    return 0u;
}

bool mt_assemble_inventory(void* ctx, InventoryChunk chunks[3]) noexcept {
    auto* w = static_cast<MockWorld*>(ctx);
    if (w == nullptr || chunks == nullptr) return false;
    const std::uint32_t seq = static_cast<std::uint32_t>(w->game_tick & 0xFFFFFFFFu);
    for (std::uint8_t c = 0u; c < 3u; ++c) {
        InventoryChunk ic{};
        ic.chunk_index = c;
        ic.chunk_count = 3u;
        ic.sequence    = seq;
        for (int s = 0; s < 12; ++s) {
            const int slot = static_cast<int>(c) * 12 + s;   // 0..35
            const ItemSlot& src = w->inventory[slot];
            ic.item_id[s] = static_cast<std::uint8_t>(src.item_id & 0xFFu);
            ic.count[s]   = static_cast<std::uint8_t>(src.count > 64u ? 64u : src.count);
            ic.meta[s]    = 0u;
        }
        chunks[c] = ic;
    }
    return true;
}

std::uint32_t mt_assemble_entities(void* ctx, EntityChunk chunks[4]) noexcept {
    auto* w = static_cast<MockWorld*>(ctx);
    if (w == nullptr || chunks == nullptr) return 0u;
    const std::uint32_t total = w->entity_count > 16u ? 16u : w->entity_count;
    if (total == 0u) return 0u;
    const std::uint32_t seq = static_cast<std::uint32_t>(w->game_tick & 0xFFFFFFFFu);
    std::uint32_t n_chunks = 0u;
    for (std::uint8_t c = 0u; c < 4u; ++c) {
        const std::uint32_t base = static_cast<std::uint32_t>(c) * 4u;
        if (base >= total) break;
        EntityChunk ec{};
        ec.chunk_index = c;
        ec.sequence    = seq;
        std::uint8_t in_chunk = 0u;
        for (std::uint32_t e = 0u; e < 4u && (base + e) < total; ++e) {
            const MockEntity& src = w->entities[base + e];
            ec.entries[e].x           = src.x;
            ec.entries[e].y           = src.y;
            ec.entries[e].z           = src.z;
            ec.entries[e].entity_type = 0u;                 // mock: type id unmapped
            ec.entries[e].health_pct  = src.alive ? 100u : 0u;
            ++in_chunk;
        }
        ec.entity_count = in_chunk;
        chunks[c] = ec;
        ++n_chunks;
    }
    return n_chunks;
}

bool mt_emit_action(void* ctx, const GameAction* act) noexcept {
    // Mock execution path is the tools mutating MockWorld directly; emit_action is a
    // no-op here (records nothing). Unifying execution through emit_action is Phase 1c.
    auto* w = static_cast<MockWorld*>(ctx);
    if (w == nullptr || act == nullptr) return false;
    return true;
}

} // anonymous namespace

DataTap make_mock_datatap(MockWorld& w) noexcept {
    DataTap t{};
    t.read_player_state  = &mt_read_player_state;
    t.drain_chat         = &mt_drain_chat;
    t.assemble_inventory = &mt_assemble_inventory;
    t.assemble_entities  = &mt_assemble_entities;
    t.emit_action        = &mt_emit_action;
    t.ctx                = &w;
    return t;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
