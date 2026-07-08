// apps/voyager_agent/include/voyager/pods/GameStatePods.hpp
// Perception-side PODs for the Phyriad-native Voyager agent (S1, VOYAGER_AGENT_DESIGN §3).
//
// Four PODs carrying Minecraft world state across the DataTap seam:
//   PlayerState    (104 B) — primary player fact; rides L2b Category<PlayerState,1>.
//   InventoryChunk  (56 B) — 12 inventory slots per chunk; 3 chunks = full 36-slot inv;
//                            rides L2a Publisher×3 (full inv > 128 B → L2a chunking).
//   EntityChunk     (72 B) — 4 nearby entities per chunk; 4 chunks = up to 16 entities;
//                            rides L2a Publisher×4.
//   ChatRingEvent  (256 B) — one chat line (sender + message); rides L2a stream ring
//                            (stream semantics → never L2b).
//
// All sizeofs are empirically verified (HOLONIUM_AUDIT_LOG.md audit #3, gcc 15.2.0, C++23).
// All types satisfy schema::PodMessage<T> (TriviallyCopyable + StandardLayout +
// sizeof≤4096 + alignof≤64) and are asserted via PHYRIAD_ASSERT_POD.
//
// DO NOT add virtual functions, std::string, heap members, or non-trivial constructors.
// DO NOT change field layouts without re-running audit #3 and updating §3 of the spine.
#pragma once
#include <phyriad/schema/PodMessage.hpp>
#include <cstdint>

namespace phyriad::voyager {

// ── PlayerState ──────────────────────────────────────────────────────────────
// Primary player-state fact. Published by the JNI thread at 20 Hz (each Minecraft
// tick); consumed by VoyagerPlannerLogic::tick() via DataTap::read_player_state.
// Rides L2b Category<PlayerState,1> (single slot — one player per game instance).
// SHM region name: phyriad.architecture.voyager.player_state.v1
//
// Layout (verified):
//   pos_x/y/z  (3 × float  = 12 B)
//   health      (1 × float  =  4 B)
//   hunger      (1 × float  =  4 B)
//   inventory_summary (char[64] = 64 B)   ← compact JSON excerpt, top-8 stacks
//   biome_id    (uint32_t   =  4 B)
//   world_time  (int64_t    =  8 B)       ← mod 24000 = day cycle position
//   game_tick   (uint64_t   =  8 B)       ← monotone global counter
//   total = 104 B; alignas(8) → no trailing padding needed
struct alignas(8) PlayerState {
    float    pos_x;                   // world X coordinate
    float    pos_y;                   // world Y coordinate
    float    pos_z;                   // world Z coordinate
    float    health;                  // [0.0, 20.0]; 0 = dead
    float    hunger;                  // [0.0, 20.0]; 0 = starving
    char     inventory_summary[64];   // NUL-padded compact JSON, top-8 stacks
    uint32_t biome_id;                // Minecraft numeric biome registry ID
    int64_t  world_time;              // game ticks (mod 24000 = day position)
    uint64_t game_tick;               // global monotone tick counter
};
static_assert(sizeof(PlayerState) == 104,
    "PlayerState must be exactly 104 B (HOLONIUM_AUDIT_LOG.md audit #3)");
PHYRIAD_ASSERT_POD(PlayerState);

// ── InventoryChunk ────────────────────────────────────────────────────────────
// One of 3 chunks carrying the player's 36-slot inventory. chunk_index in [0,2];
// chunk_count always 3. A complete inventory requires assembling all 3 chunks with
// matching `sequence` values (DataTap::assemble_inventory).
//
// Note: item_id is uint8_t (256 values). Minecraft 1.21.x has >1000 registered items;
// the bridge maps to the 256 most-common items by session (configurable table).
// This is a known constraint — see HOLONIUM_IMPLEMENTATION_STRATEGIES.md §11 gap #2
// for the uint16_t upgrade path if needed.
//
// Layout (verified):
//   chunk_index  (uint8_t   =  1 B)
//   chunk_count  (uint8_t   =  1 B)
//   _pad         (uint16_t  =  2 B)    ← explicit padding
//   sequence     (uint32_t  =  4 B)    ← generational counter, incremented per full inv
//   item_id[12]  (uint8_t[] = 12 B)
//   count[12]    (uint8_t[] = 12 B)    ← stack count [0..64]
//   meta[12]     (uint16_t[]= 24 B)    ← item damage / metadata
//   total = 56 B; alignas(8) → no trailing padding needed
struct alignas(8) InventoryChunk {
    uint8_t  chunk_index;    // which chunk: 0, 1, or 2
    uint8_t  chunk_count;    // always 3 (total chunks needed for a full inventory)
    uint16_t _pad;           // explicit alignment padding
    uint32_t sequence;       // generational counter; must match across all 3 chunks
    uint8_t  item_id[12];    // Minecraft item ID (bridge-mapped to 8-bit; see note above)
    uint8_t  count[12];      // stack count per slot [0..64]; 0 = empty
    uint16_t meta[12];       // item damage value / metadata (kind-specific)
};
static_assert(sizeof(InventoryChunk) == 56,
    "InventoryChunk must be exactly 56 B (HOLONIUM_AUDIT_LOG.md audit #3; doc had 120 — corrected)");
PHYRIAD_ASSERT_POD(InventoryChunk);

// ── EntityChunk ───────────────────────────────────────────────────────────────
// One of 4 chunks carrying nearby entity data. Up to 4 entities per chunk;
// up to 16 entities total (4 chunks). entity_count in [0,4] indicates how many
// entries[] slots are populated. sequence matches across the 4 chunks of one scan.
// Published every 5 Minecraft ticks (~4 Hz) to reduce JNI serialisation overhead.
//
// Layout (verified):
//   chunk_index    (uint8_t   =  1 B)
//   entity_count   (uint8_t   =  1 B)   ← valid entries in entries[] (0..4)
//   _pad           (uint16_t  =  2 B)
//   sequence       (uint32_t  =  4 B)
//   entries[4]:    (Entry × 4 = 64 B)
//     x, y, z      (3 × float = 12 B)
//     entity_type  (uint16_t  =  2 B)   ← Minecraft numeric entity type ID
//     health_pct   (uint8_t   =  1 B)   ← [0..100]
//     _pad         (uint8_t   =  1 B)   ← Entry size = 16 B
//   total = 8 + 64 = 72 B; alignas(8) → no trailing padding needed
struct alignas(8) EntityChunk {
    struct Entry {
        float    x;            // entity world X
        float    y;            // entity world Y
        float    z;            // entity world Z
        uint16_t entity_type;  // Minecraft numeric entity type registry ID
        uint8_t  health_pct;   // current health as percentage [0..100]
        uint8_t  _pad;         // explicit padding to reach Entry size = 16 B
    };
    static_assert(sizeof(Entry) == 16, "EntityChunk::Entry must be 16 B");

    uint8_t chunk_index;    // which chunk: 0, 1, 2, or 3
    uint8_t entity_count;   // number of valid entries[] (0..4)
    uint16_t _pad;          // explicit alignment padding
    uint32_t sequence;      // generational counter; must match across all 4 chunks
    Entry    entries[4];    // entity data; only entries[0..entity_count) are valid
};
static_assert(sizeof(EntityChunk) == 72,
    "EntityChunk must be exactly 72 B (VOYAGER_AGENT_DESIGN.md §3)");
PHYRIAD_ASSERT_POD(EntityChunk);

// ── ChatRingEvent ─────────────────────────────────────────────────────────────
// One chat message received from the game. Rides an L2a Publisher<ChatRingEvent,32>
// ring (stream semantics — not an L2b fact that gets overwritten; capacity 32 handles
// typical chat bursts without blocking the JNI thread).
//
// 256 B is intentionally > 128 B (the L2b target); hence it is correctly placed in
// L2a (HOLONIUM_AUDIT_LOG.md audit #3: "ChatRingEvent is a *stream* and correctly
// uses an L2a ring, never L2b").
//
// Layout (verified):
//   tick         (uint64_t   =   8 B)   ← game tick when received
//   sender_len   (uint8_t    =   1 B)   ← valid bytes in sender[]
//   _pad         (uint8_t[3] =   3 B)   ← explicit padding
//   _pad2        (uint32_t   =   4 B)   ← aligns sender[] to offset 16
//   sender[32]   (char[]     =  32 B)   ← NUL-padded sender name
//   message[208] (char[]     = 208 B)   ← NUL-padded message text
//   total = 8+1+3+4+32+208 = 256 B; alignas(8) → no trailing padding needed
struct alignas(8) ChatRingEvent {
    uint64_t tick;          // game tick when this message was received (20 Hz clock)
    uint8_t  sender_len;    // valid bytes in sender[] (0 if sender unknown)
    uint8_t  _pad[3];       // explicit padding
    uint32_t _pad2;         // explicit padding to align sender to offset 16
    char     sender[32];    // sender name, NUL-padded (e.g. "Swately\0...")
    char     message[208];  // message text, NUL-padded
};
static_assert(sizeof(ChatRingEvent) == 256,
    "ChatRingEvent must be exactly 256 B (VOYAGER_AGENT_DESIGN.md §3)");
PHYRIAD_ASSERT_POD(ChatRingEvent);

} // namespace phyriad::voyager
// Made with my soul - Swately <3
