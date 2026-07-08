// apps/voyager_agent/include/voyager/DataTap.hpp
// Perception-in / action-out seam interface for the Phyriad-native Voyager agent
// (S1, VOYAGER_AGENT_DESIGN §3 + §6).
//
// DataTap is the ONLY point of contact between VoyagerPlannerLogic and the
// Minecraft world. The Logic calls DataTap functions; the backing implementation
// swaps transparently:
//   — Mock mode  : DataTap functions hit MockWorld (deterministic, no Minecraft)
//   — Bridge mode: DataTap functions hit the SHM channels the Holonium JNI bridge
//                  fills (perception out) and drains (actions in).
//
// This swap is the "mock-first" contract (VOYAGER_AGENT_DESIGN §6): every
// green ctest with MockWorld is a pre-condition for wiring the real bridge.
//
// Design constraints (dogma 9):
//   - All functions are captureless function pointers (no std::function, no closures).
//   - ctx carries the backend state (MockWorld* or bridge handle).
//   - Every function is noexcept — no exception propagation across the seam.
//   - Zero allocation in every call — the seam never malloc().
//
// S2 (MockWorld) implements the mock backend.
// S4 (bridge wire) implements the SHM / JNI backend.
// S1 only DECLARES this struct — do not add implementation here.
#pragma once
#include "pods/GameStatePods.hpp"
#include "pods/ActionPods.hpp"
#include <cstdint>

namespace phyriad::voyager {

// DataTap — the agent's sole interface to the game world.
//
// All function pointers must be non-null before any tick() call. The owner
// (MockWorld constructor or bridge init) zero-fills the struct then fills every
// function pointer and ctx. A DataTap with a null function pointer is a bug in
// the owner, not in the agent.
struct DataTap {
    // read_player_state — fills *out with the latest PlayerState snapshot.
    // Returns true if valid data was available; false if no data has been
    // published yet (agent should skip the tick).
    // [Mock: returns a pre-configured canned state from MockWorld::player_state]
    // [Bridge: reads Category<PlayerState,1>::get(kPlayerStateKey)]
    bool (*read_player_state)(void* ctx, PlayerState* out) noexcept;

    // drain_chat — drains up to `cap` ChatRingEvents from the ring into out[].
    // Returns the number of events actually drained (0 if no new messages).
    // Non-blocking: if the ring is empty, returns 0 immediately.
    // [Mock: returns MockWorld::pending_chat events, clearing them]
    // [Bridge: drains Publisher<ChatRingEvent,32>]
    uint32_t (*drain_chat)(void* ctx, ChatRingEvent* out, uint32_t cap) noexcept;

    // assemble_inventory — tries to assemble a complete 3-chunk inventory.
    // Returns true if all 3 chunks were available with matching `sequence` values,
    // in which case chunks[0..2] are filled. Returns false if the inventory is not
    // yet consistent (caller skips the inventory this tick).
    // [Mock: fills chunks from MockWorld::inventory_slots]
    // [Bridge: reads Publisher<InventoryChunk,4> (3 chunks, sequence-matched)]
    bool (*assemble_inventory)(void* ctx, InventoryChunk chunks[3]) noexcept;

    // assemble_entities — drains available EntityChunks (up to 4) into chunks[].
    // Returns the number of valid chunks collected (0..4). Caller may use partial
    // results (e.g. 2 chunks = 8 entities) if not all 4 arrived in this tick.
    // [Mock: fills from MockWorld::nearby_entities]
    // [Bridge: reads Publisher<EntityChunk,8> chunks published by the JNI thread]
    uint32_t (*assemble_entities)(void* ctx, EntityChunk chunks[4]) noexcept;

    // emit_action — enqueues one GameAction for execution in the next Minecraft tick.
    // Returns true on success; false if the action queue is full (Publisher overflow).
    // The agent must handle false gracefully (drop the action, log the overflow).
    // [Mock: appends to MockWorld::emitted_actions for test assertion]
    // [Bridge: Publisher<GameAction,64>::try_send(act)]
    bool (*emit_action)(void* ctx, const GameAction* act) noexcept;

    // ctx — opaque backend handle passed as the first argument to every function above.
    // Ownership: the DataTap does NOT own ctx. The owner (MockWorld or bridge init)
    // ensures ctx outlives every DataTap call.
    void* ctx;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
