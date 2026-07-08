// framework/tools/include/phyriad/catalog/CapabilityTag.hpp
// tools pillar — CapabilityTag (semantic role) + SideEffects bitmask.
//
// CapabilityTag is per-role (filesystem, network, game action, …), NOT per-type
// (per-type identity is schema_hash). A 32-bit enum keeps ToolDescriptor at 376 B.
// SideEffects is an OR-able bitmask so a tool can declare e.g. READS_FILESYSTEM |
// SPAWNS_PROCESS. Both are plain integers — no behaviour, just metadata a consumer
// (Danzig Area I, an LLM prompt composer) reads to group/filter tools.
#pragma once

#include <cstdint>

namespace phyriad::catalog {

// Semantic role of a registered tool. Reconciled to enum class uint32_t
// (TOOLS_MASTER_PLAN §8.Q1 / IMPL §1.2).
enum class CapabilityTag : uint32_t {
    NONE            = 0,
    FILESYSTEM      = 1,   // reads or writes the local filesystem
    NETWORK         = 2,   // HTTP, TCP, or any outbound socket
    COMPUTE         = 3,   // CPU-intensive pure computation
    IO              = 4,   // stdin/stdout/tty, non-filesystem I/O
    LLM_QUERY       = 5,   // delegates to an LLM (maid, satellite)
    GAME_ACTION     = 6,   // issues a command to a game engine
    GAME_PERCEPTION = 7,   // reads game-world state
    META            = 8,   // introspects the registry / mission state itself
};

// Side-effect bitmask. OR-able; a tool declares the union of what it touches.
namespace SideEffects {
    inline constexpr uint32_t NONE              = 0u;
    inline constexpr uint32_t READS_FILESYSTEM  = 1u << 0;
    inline constexpr uint32_t WRITES_FILESYSTEM = 1u << 1;
    inline constexpr uint32_t READS_NETWORK     = 1u << 2;
    inline constexpr uint32_t WRITES_NETWORK    = 1u << 3;
    inline constexpr uint32_t SPAWNS_PROCESS    = 1u << 4;
    inline constexpr uint32_t MODIFIES_STATE    = 1u << 5;
    inline constexpr uint32_t READS_GAME_STATE  = 1u << 6;
    inline constexpr uint32_t WRITES_GAME_STATE = 1u << 7;
} // namespace SideEffects

} // namespace phyriad::catalog
// Made with my soul - Swately <3
