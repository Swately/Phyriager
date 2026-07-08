// apps/voyager_agent/src/Structures.cpp
// BUILD-A — structure schema registry.  Pure data; see Structures.hpp.
//
// Each structure is a static BSS object (zero-alloc, D-2/D-4). The accessor functions return
// const references so callers share the single BSS instance.
#include "voyager/Structures.hpp"

namespace phyriad::voyager {

// ── structure_pillar_up ───────────────────────────────────────────────────────────────────────
// A 4-cell cobblestone pillar: anchor is the foot cell, cells rise from dy=+1 to dy=+4.
// Tests the fundamentals: Place bottom-up; scaffold for dy=+3/+4 once the column needs a base.
const Structure& structure_pillar_up() noexcept {
    static const Structure s = []() noexcept {
        Structure r{};
        r.activate_item = 0u;
        r.act_dx = 0; r.act_dy = 0; r.act_dz = 0;
        // 4 cobblestone cells straight up
        for (int i = 0; i < 4; ++i) {
            r.cells[i] = { 0, static_cast<std::int8_t>(i + 1), 0, blk_id::COBBLE, CellRole::Permanent, 0 };
        }
        r.n = 4u;
        return r;
    }();
    return s;
}

// ── structure_shelter_box ─────────────────────────────────────────────────────────────────────
// A hollow 3×3×3 cobblestone box.  The agent stands at the anchor; the 26-cell shell is Permanent
// cobble; the interior (7 cells dx/dy/dz ∈ {-1,0,+1} NOT on the shell boundary) is Air.
const Structure& structure_shelter_box() noexcept {
    static const Structure s = []() noexcept {
        Structure r{};
        r.activate_item = 0u;
        r.act_dx = 0; r.act_dy = 0; r.act_dz = 0;
        std::uint8_t n = 0u;
        for (int dy = -1; dy <= 1; ++dy)
        for (int dz = -1; dz <= 1; ++dz)
        for (int dx = -1; dx <= 1; ++dx) {
            if (dx == 0 && dy == 0 && dz == 0) continue;  // agent's own cell — skip
            const bool is_shell =
                (dx == -1 || dx == 1) || (dy == -1 || dy == 1) || (dz == -1 || dz == 1);
            SchemaCell c;
            c.dx = static_cast<std::int8_t>(dx);
            c.dy = static_cast<std::int8_t>(dy);
            c.dz = static_cast<std::int8_t>(dz);
            c.block_id = is_shell ? blk_id::COBBLE : std::uint16_t(0u);
            c.role     = is_shell ? CellRole::Permanent : CellRole::Air;
            c._pad     = 0u;
            if (n < kMaxSchemaCells) r.cells[n++] = c;
        }
        r.n = n;
        return r;
    }();
    return s;
}

// ── structure_nether_portal ───────────────────────────────────────────────────────────────────
// A classic 4-wide × 5-tall Nether portal frame (10-obsidian minimum, MC §portal rules):
//
//   C O O C       dy=4  (C = cobblestone Scaffold corner, O = obsidian Permanent bar)
//   O . . O       dy=3
//   O . . O       dy=2  (interior: Air)
//   O . . O       dy=1
//   C O O C       dy=0
//
// SCAFFOLD FIX (§2.C):  The 4 corners are declared as CellRole::Scaffold with block_id=COBBLE —
// a material DISTINCT from the obsidian Permanent cells.  build_step places them like any other
// schema cell (bottom-up in Phase 5) so teardown's Phase-2 Scaffold scan finds them by position
// and clears them cleanly.  No runtime ad-hoc synthesis; every scaffold has a declared home.
//
// Construction order (bottom-up):
//   1. Place cobble corners dy=0 (dz=0,3) — floor support; makes bottom bar placeable.
//   2. Place obsidian bottom bar (dz=1,2 at dy=0) — supported by cobble corners.
//   3. Place obsidian side columns dy=1..3 (dz=0,3) — supported from below each tick.
//   4. Place cobble corners dy=4 (dz=0,3) — supported by the dy=3 column tops.
//   5. Place obsidian top bar (dz=1,2 at dy=4) — supported by cobble corners.
//   6. TEARDOWN: Phase-2 clears the 4 cobble corners (Scaffold role; never touches obsidian).
//   7. ACTIVATE (flint&steel) → Done.
//
// Schema totals: 4 Scaffold (cobble) + 10 Permanent (obsidian) + 6 Air = 20 cells.
// dz = 0..3, dx = 0.  Activation: flint&steel aimed at the bottom-left interior cell (dy=1,dz=1).
const Structure& structure_nether_portal() noexcept {
    static const Structure s = []() noexcept {
        Structure r{};
        r.activate_item = blk_id::FLINT_STEEL;
        r.act_dx = 0; r.act_dy = 1; r.act_dz = 1;   // bottom-left interior cell
        std::uint8_t n = 0u;

        auto add_scaffold = [&](int dx, int dy, int dz) noexcept {
            // Cobblestone corner: CellRole::Scaffold — placed during construction, torn down after.
            if (n < kMaxSchemaCells)
                r.cells[n++] = { static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy),
                                 static_cast<std::int8_t>(dz), blk_id::COBBLE, CellRole::Scaffold, 0u };
        };
        auto add_perm = [&](int dx, int dy, int dz) noexcept {
            if (n < kMaxSchemaCells)
                r.cells[n++] = { static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy),
                                 static_cast<std::int8_t>(dz), blk_id::OBSIDIAN, CellRole::Permanent, 0u };
        };
        auto add_air = [&](int dx, int dy, int dz) noexcept {
            if (n < kMaxSchemaCells)
                r.cells[n++] = { static_cast<std::int8_t>(dx), static_cast<std::int8_t>(dy),
                                 static_cast<std::int8_t>(dz), std::uint16_t(0u), CellRole::Air, 0u };
        };

        // ── 4 scaffold corners (cobble; DISTINCT from obsidian → unambiguous teardown) ──────
        add_scaffold(0, 0, 0);   // bottom-left corner
        add_scaffold(0, 0, 3);   // bottom-right corner
        add_scaffold(0, 4, 0);   // top-left corner  (supported by dy=3 column)
        add_scaffold(0, 4, 3);   // top-right corner

        // ── 10 Permanent obsidian (no corners — those are cobble scaffolds) ─────────────────
        // Bottom bar: supported by the dy=0 corner scaffolds
        add_perm(0, 0, 1);
        add_perm(0, 0, 2);
        // Left column dy=1..3 (dy=0 corner is scaffold; dy=4 corner is scaffold)
        for (int dy = 1; dy <= 3; ++dy) add_perm(0, dy, 0);
        // Right column dy=1..3
        for (int dy = 1; dy <= 3; ++dy) add_perm(0, dy, 3);
        // Top bar: supported by the dy=4 corner scaffolds
        add_perm(0, 4, 1);
        add_perm(0, 4, 2);

        // ── 6 Air interior (dy=1..3, dz=1..2) ───────────────────────────────────────────────
        for (int dy = 1; dy <= 3; ++dy)
        for (int dz = 1; dz <= 2; ++dz)
            add_air(0, dy, dz);

        r.n = n;   // 4 + 10 + 6 = 20
        return r;
    }();
    return s;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
