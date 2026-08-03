// apps/voyager_agent/include/voyager/Structures.hpp
// BUILD-A — declarative structure schema REGISTRY (data, not behaviour).
// A small table of named structures the BuildPlanner consumes. Each Structure is a fixed-cap
// array of SchemaCells (dx/dy/dz relative to the build anchor + the expected block_id and role).
//
// Honesty (master-plan §0): the planner only READS these schemas and diffs them against the
// PERCEIVED localmap — it never assumes the world matches the schema; it verifies every tick.
//
// Dogmas: D-4 fixed-cap (kMaxSchemaCells=64); D-8 standard-layout POD (SchemaCell/Structure).
// NO §9 footer needed — this is a pure DATA header (the BuildPlanner.hpp/.cpp carry it).
#pragma once
#include "voyager/BuildPlanner.hpp"
#include "voyager/ItemIds.hpp"   // ids resolved by name, never compiled in (G-12)

namespace phyriad::voyager {

// ── Item ids used when PLACING (you place from an item, which is why these resolve against the
//    item table despite the historical `blk_id` name). Resolved BY NAME at startup — see
//    ItemIds.hpp and logbook G-12: these were compiled-in numbers until 2026-08-03, and the
//    26.2 harvest moved every one of them. Each is a reference into the registry, so it reads
//    kUnresolved (0) before item_ids::resolve() and the live id afterwards. ─────────────────
namespace blk_id {
inline const std::uint16_t& OBSIDIAN    = item_ids::ids().obsidian;
inline const std::uint16_t& COBBLE      = item_ids::ids().cobblestone;
inline const std::uint16_t& DIRT        = item_ids::ids().dirt;
inline const std::uint16_t& FLINT_STEEL = item_ids::ids().flint_and_steel;
inline const std::uint16_t& STONE       = item_ids::ids().stone;
inline const std::uint16_t& OAK_LOG     = item_ids::ids().oak_log;
inline const std::uint16_t& TORCH       = item_ids::ids().torch;
} // namespace blk_id

// ── Structure registry entries (singletons, BSS) ─────────────────────────────────────────────

// A 4-cell cobblestone pillar straight up: anchor at foot, cells y=+1..+4.
// Tests the basics: placement bottom-up, scaffold synthesis, self-verification.
const Structure& structure_pillar_up() noexcept;

// A hollow 3×3×3 cobblestone shelter box around the anchor (the agent stands inside).
// Interior is Air cells; the 26-cell shell is Permanent cobble.
const Structure& structure_shelter_box() noexcept;

// A 4×5 obsidian Nether-portal frame + 2×3 Air interior + flint&steel activation.
//   - 10 obsidian Permanent cells forming the frame (dx=0,dy=0..4,dz=0 columns at dz=0 and dz=3,
//     plus the top and bottom rows)
//   - 6 Air cells in the 2×3 interior (dx=0, dy=1..3, dz=1..2)
//   - activate_item = FLINT_STEEL; activation face = bottom-left interior cell (dy=1, dz=1)
const Structure& structure_nether_portal() noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
