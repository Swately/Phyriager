// apps/voyager_agent/include/voyager/BuildPlanner.hpp
// BUILD-A — diff-driven build planner + scaffold synthesis. See PHYRIAGER_CONSTRUCTION_MASTER_PLAN §5.
//
// `build_step(localmap, structure, anchor, perception)` is a PURE, noexcept, zero-alloc function.
// It diffs the target Structure against the PERCEIVED localmap (anchored at ax/ay/az) and returns
// the single highest-priority micro-action this tick:
//   Place   — aim yaw/pitch at a support face + hold the block + use
//   Clear   — dig-nav to remove an obstruction (dig_step=true for the brain's local_nav dispatch)
//   Nav     — move to a reachable build cell (brain issues has_move toward cell_x/y/z)
//   Activate— aim at act face + use the activation item (e.g., flint&steel → portal)
//   Done    — all Permanent cells placed, all scaffolds torn down, activation complete
//   None    — next block not in hand; brain's obtain acquires it
//
// Honesty (§0): reads only p.inv[] (held materials), perceived localmap faces (no byte-0/lava
// support), and verifies each cell against the live localmap every call — never assumes.
// Teardown: removes ONLY cells whose block_id == scaffold_mat AND whose role was Scaffold within
// the schema footprint — never touches a Permanent block.
//
// Dogmas: D-2 zero-alloc (pure over fixed arrays; no heap); D-4 kMaxSchemaCells=64; D-7 noexcept;
// D-8 standard-layout POD for SchemaCell, Structure, BuildAct.
#pragma once
#include "voyager/ShmChannels.hpp"    // shm::LocalMapPayload, shm::RawPerception, block::*, localmap::*

#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

inline constexpr std::uint8_t kMaxSchemaCells = 64u;   // fixed cap (D-4)

// Role of each schema cell in the target structure.
enum class CellRole : std::uint8_t {
    Permanent = 0,   // must contain block_id when construction is complete
    Air       = 1,   // must be empty (Clear if a solid is there)
    Scaffold  = 2,   // synthesised temporary support; torn down after Permanent cells are placed
};

// One cell in the schema: a relative offset from the build anchor + the expected block + role.
struct SchemaCell {
    std::int8_t    dx, dy, dz;     // offset from anchor (world block centre = anchor + d + 0.5)
    std::uint16_t  block_id;       // item_table canonical id (blk_id::* in Structures.hpp)
    CellRole       role;
    std::uint8_t   _pad;           // → sizeof(SchemaCell) == 8, standard-layout
};
static_assert(std::is_standard_layout_v<SchemaCell> && sizeof(SchemaCell) == 8,
              "SchemaCell must be an 8-byte standard-layout POD (D-8)");

// A declarative structure schema: up to kMaxSchemaCells cells + an optional activation step.
// activate_item == 0 means no activation needed (the structure is complete when all Permanent +
// Air cells match). act_dx/dy/dz is the offset of the face the activation item is aimed at.
struct Structure {
    SchemaCell    cells[kMaxSchemaCells];
    std::uint8_t  n;               // number of valid cells (≤ kMaxSchemaCells)
    std::uint8_t  _pad[1];
    std::uint16_t activate_item;   // canonical item id (0 = none)
    std::int8_t   act_dx, act_dy, act_dz;  // activation face offset from anchor
    std::uint8_t  _pad2;           // → total + cells[] = well-defined size
};
static_assert(std::is_standard_layout_v<Structure>,
              "Structure must be standard-layout (D-8)");

// The build action returned by build_step each tick.
enum class BuildOp : std::uint8_t { None, Nav, Place, Clear, Activate, Done };

struct BuildAct {                  // POD (D-8); consumed by the brain loop (BUILD-B)
    BuildOp       op        = BuildOp::None;
    std::int32_t  cell_x    = 0;   // world-block coord of the target cell
    std::int32_t  cell_y    = 0;
    std::int32_t  cell_z    = 0;
    std::uint16_t block_id  = 0;   // Place: the block to hold + use; Clear: the block to remove
    float         yaw       = 0.f; // Place/Activate: aim yaw (brain sets cmd.yaw)
    float         pitch     = 0.f; // Place/Activate: aim pitch
    bool          dig_step  = false;  // Clear: true → drive through local_nav's dig-nav
    std::uint8_t  _pad[1];
    char          say[48]   = {};  // narration string for MC chat (null-terminated)
};
static_assert(std::is_standard_layout_v<BuildAct>,
              "BuildAct must be standard-layout (D-8)");

// ── Pure, noexcept, zero-alloc build-step function (BUILD-A pinned seam) ────────────────────
// Diffs every schema cell against the live localmap, synthesises scaffolds for unreachable
// targets, and returns the single most-urgent micro-action this tick. The brain calls this
// every tick until BuildOp::Done.
//
// ax/ay/az — world-block coordinate of the build anchor (the "origin" of the structure).
// p         — latest RawPerception (used for inv[] held-material check + agent position).
//
// Returns BuildOp::None if the next required material is not held (brain must obtain it first).
BuildAct build_step(const shm::LocalMapPayload& m, const Structure& s,
                    int ax, int ay, int az,
                    const shm::RawPerception& p) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
