// apps/voyager_agent/include/voyager/BridgeDataTap.hpp
// Bridge-mode backend for the DataTap seam (VOYAGER_AGENT_DESIGN §8, Phase 1a).
//
// MockWorld backs the DataTap in tests; this file backs it with REAL Phyriad
// transport rings (architecture::Publisher / Subscriber). It is the consumer-side
// half of the Minecraft data tap (dogma 11 — bridge on the consumer side):
//
//   PERCEPTION IN  (Java/JNI writes  → agent reads):
//     PlayerState    via Publisher<PlayerState,4>   (latest-known snapshot)
//     ChatRingEvent  via Publisher<ChatRingEvent,32>(stream — drained, not cached)
//     InventoryChunk via Publisher<InventoryChunk,4>(3 sequence-matched chunks)
//     EntityChunk    via Publisher<EntityChunk,8>   (up to 4 chunks per scan)
//   ACTION OUT     (agent emits      → Java/JNI drains):
//     GameAction     via Publisher<GameAction,64>   (drained each Minecraft tick)
//
// TOPOLOGY (Phase 1a): in-process. The Holonium bridge already runs C++ inside the
// JVM (libholonium_bridge.dll via JNI), so the JNI writer thread and this consumer
// share an address space — architecture::Publisher (process-local SPMC ring) is the
// correct primitive (HOLONIUM_IMPLEMENTATION_STRATEGIES.md §1.4). The DataTap seam
// absorbs a future separate-process topology (swap Publisher → an SHM-backed ring
// behind the same 5 function pointers) with NO change to VoyagerPlannerLogic.
//
// PERCEPTION-FIRST scope (operator decision 2026-05-29): the agent perceives + plans
// + emits the GameActions it WOULD take; the Java side drains them via
// bridge_drain_actions() but Phase 1a does not yet APPLY them to the game. Action
// injection (driving a body) is Phase 2.
//
// NAMING NOTE vs the S1 DataTap.hpp comment: that comment named
// Category<PlayerState,1> for PlayerState. Phase 1a uses Publisher<PlayerState,4> as
// the latest-state channel (no Blackboard segment setup needed for the spike);
// promoting PlayerState to a persistent Blackboard Category is a Phase-2 option
// behind the same seam. Documented divergence, not silent.
#pragma once
#include "voyager/DataTap.hpp"
#include "voyager/pods/GameStatePods.hpp"
#include "voyager/pods/ActionPods.hpp"

#include <phyriad/architecture/Publisher.hpp>
#include <phyriad/architecture/Subscriber.hpp>

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace phyriad::voyager {

// ── Ring capacities (must be powers of two — transport::Ring requirement) ───────
inline constexpr std::size_t kPlayerCap = 4u;   // latest-wins snapshot
inline constexpr std::size_t kChatCap   = 32u;  // chat burst headroom
inline constexpr std::size_t kInvCap    = 4u;   // 3 chunks + 1 slack
inline constexpr std::size_t kEntCap    = 8u;   // 4 chunks/scan + 1 scan slack
inline constexpr std::size_t kActCap    = 64u;  // action queue

// ── Process-local channel names (one BridgeChannels per process) ────────────────
inline constexpr std::string_view kPlayerChannel = "phyriad.voyager.player_state.v1";
inline constexpr std::string_view kChatChannel   = "phyriad.voyager.chat.v1";
inline constexpr std::string_view kInvChannel    = "phyriad.voyager.inventory.v1";
inline constexpr std::string_view kEntChannel    = "phyriad.voyager.entities.v1";
inline constexpr std::string_view kActChannel    = "phyriad.voyager.actions.v1";

// ── BridgeChannels ──────────────────────────────────────────────────────────────
// The bridge "ctx" object the DataTap function pointers operate on. Owns both ends
// of each channel: the perception publishers are written by the Java/JNI surrogate
// (bridge_publish_*); the perception subscribers are drained by the agent's DataTap
// reads. The action channel is reversed (agent publishes, Java drains).
//
// Move-only and non-trivial (Publisher/Subscriber release registry entries on
// destruction). Exactly ONE instance per process (channel names are global in the
// process ring registry). Stack- or BSS-allocatable; the hot path never allocates.
struct BridgeChannels {
    architecture::Publisher <PlayerState,    kPlayerCap> player_pub;
    architecture::Subscriber<PlayerState,    kPlayerCap> player_sub;
    architecture::Publisher <ChatRingEvent,  kChatCap>   chat_pub;
    architecture::Subscriber<ChatRingEvent,  kChatCap>   chat_sub;
    architecture::Publisher <InventoryChunk, kInvCap>    inv_pub;
    architecture::Subscriber<InventoryChunk, kInvCap>    inv_sub;
    architecture::Publisher <EntityChunk,    kEntCap>    ent_pub;
    architecture::Subscriber<EntityChunk,    kEntCap>    ent_sub;
    architecture::Publisher <GameAction,     kActCap>    act_pub;
    architecture::Subscriber<GameAction,     kActCap>    act_sub;

    // Latest-known caches. Perception uses "latest-known" semantics (a slow writer
    // does not blank the agent's view every tick); chat is a pure stream (no cache).
    PlayerState    last_player{};
    bool           have_player    = false;
    InventoryChunk last_inv[3]{};
    bool           have_inv       = false;
    EntityChunk    last_ent[4]{};
    std::uint32_t  last_ent_count = 0u;
    bool           have_ent       = false;
};

// ── Lifecycle (cold path) ───────────────────────────────────────────────────────
// Creates all 5 named channels and attaches the matching endpoints. Returns false
// (and leaves ch partially initialised) if any channel name is already taken in
// this process or a ring allocation fails. Call ONCE per process.
[[nodiscard]] bool bridge_channels_init(BridgeChannels& ch) noexcept;

// Builds a DataTap whose 5 function pointers read/write ch. ch must outlive the
// returned DataTap (the DataTap does not own ch — dogma: ctx lifetime is the owner's).
[[nodiscard]] DataTap make_bridge_datatap(BridgeChannels& ch) noexcept;

// ── Writer-side surrogate (what the Fabric mod / JNI thread will call) ──────────
// These are the symmetric publish/drain operations the Java side performs. In the
// in-repo Phase-1a test a fake writer calls them; in Phase 2 the JNI bridge does.
bool          bridge_publish_player   (BridgeChannels& ch, const PlayerState& ps) noexcept;
bool          bridge_publish_chat     (BridgeChannels& ch, const ChatRingEvent& ev) noexcept;
bool          bridge_publish_inventory(BridgeChannels& ch, const InventoryChunk chunks[3]) noexcept;
bool          bridge_publish_entities (BridgeChannels& ch, const EntityChunk* chunks,
                                       std::uint32_t n) noexcept;
std::uint32_t bridge_drain_actions    (BridgeChannels& ch, GameAction* out,
                                       std::uint32_t cap) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
