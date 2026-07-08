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

namespace phyriad::voyager {

// ── Block-id constants (item_table_26.1.2.json "index" — the SINGLE SOURCE the mod fills from) ─
namespace blk_id {
inline constexpr std::uint16_t OBSIDIAN    = 905u;
inline constexpr std::uint16_t COBBLE      = 262u;
inline constexpr std::uint16_t DIRT        = 447u;
inline constexpr std::uint16_t FLINT_STEEL = 522u;
inline constexpr std::uint16_t STONE       = 1247u;
inline constexpr std::uint16_t OAK_LOG     = 894u;
inline constexpr std::uint16_t TORCH       = 1311u;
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
