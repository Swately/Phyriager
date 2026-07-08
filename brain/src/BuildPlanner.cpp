// apps/voyager_agent/src/BuildPlanner.cpp
// BUILD-A — diff-driven build planner + scaffold synthesis.
// See BuildPlanner.hpp + PHYRIAGER_CONSTRUCTION_MASTER_PLAN §5.
//
// build_step() algorithm (priority order, single action per tick):
//   1. Clear obstructions (Air-role cells that are currently solid).
//   2. Place Permanent cells bottom-up, nearest-reachable-first.
//      2a. If the target cell is PLACEABLE (perceived-air + ≥1 perceived-solid neighbour within
//          the localmap), emit Place.
//      2b. If NOT placeable, synthesise a scaffold: pick an adjacent cell that is itself
//          placeable + currently air + NOT a schema Permanent/Air cell; emit Place(scaffold_mat).
//      2c. If no scaffold location is available, emit Nav toward the cell.
//   3. Teardown: once all Permanent cells match the localmap, Clear any cell in the schema
//      footprint whose block_id == scaffold_mat AND role == Scaffold.
//   4. Activate (if activate_item set): emit Activate once, then Done.
//
// Honesty (§0/D-13): reads only p.inv[] for held materials; only checks PERCEIVED cells (raw != 0);
// never places into UNKNOWN (byte-0) or against a LAVA face; never infers unseen scaffolds —
// teardown is purely by material identity within the footprint (no persistent state).
//
// Dogmas: D-2 zero-alloc (all working sets are small fixed-cap stack arrays); D-4 kMaxSchemaCells;
// D-7 noexcept; D-8 POD return type; D-12 reuse (localmap, ShmChannels, no new planner).
#include "voyager/BuildPlanner.hpp"
#include "voyager/Structures.hpp"  // blk_id::COBBLE (default scaffold material)

#include <cmath>
#include <cstring>

namespace phyriad::voyager {

namespace sh  = phyriad::voyager::shm;
namespace lmc = phyriad::voyager::shm::localmap;
namespace bk  = phyriad::voyager::shm::block;

namespace {

// ── Localmap helpers ─────────────────────────────────────────────────────────────────────────
inline bool in_lm(int lx, int ly, int lz) noexcept {
    return lx >= 0 && lx < lmc::kSide && ly >= 0 && ly < lmc::kSide && lz >= 0 && lz < lmc::kSide;
}
inline int cell_of(int lx, int ly, int lz) noexcept {
    return (ly * lmc::kSide + lz) * lmc::kSide + lx;
}
inline std::uint8_t cell_raw(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    if (!in_lm(lx, ly, lz)) return 0u;
    return m.cell[static_cast<std::size_t>(cell_of(lx, ly, lz))];
}
inline std::uint8_t cell_cat(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    return cell_raw(m, lx, ly, lz) & lmc::kCatMask;
}
inline bool cell_walkable(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    return (cell_raw(m, lx, ly, lz) & lmc::kWalkable) != 0u;
}
// A cell is "solid" for support purposes: perceived (raw != 0) + category is load-bearing (not AIR,
// not WATER, not PLANT, not LAVA — you can't place against a lava face safely).
inline bool is_solid_support(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    const std::uint8_t raw = cell_raw(m, lx, ly, lz);
    if (raw == 0u) return false;
    const std::uint8_t cat = raw & lmc::kCatMask;
    return cat != bk::AIR && cat != bk::WATER && cat != bk::LAVA && cat != bk::PLANT;
}
// A cell is "air" in the localmap: perceived (raw != 0) and not solid.
inline bool cell_is_air(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    const std::uint8_t raw = cell_raw(m, lx, ly, lz);
    if (raw == 0u) return false;   // UNKNOWN — treat as opaque for placement safety (honesty)
    const std::uint8_t cat = raw & lmc::kCatMask;
    return cat == bk::AIR || (raw & lmc::kWalkable) != 0u;
}

// ── World ↔ local conversion ──────────────────────────────────────────────────────────────────
// World-block coord (wx,wy,wz) → local offset in the localmap.
inline void world_to_local(const sh::LocalMapPayload& m, int wx, int wy, int wz,
                            int& lx, int& ly, int& lz) noexcept {
    lx = wx - m.origin_x;
    ly = wy - m.origin_y;
    lz = wz - m.origin_z;
}

// ── Agent distance (Chebyshev in XZ, ignoring Y for reachability) ────────────────────────────
inline int xz_dist(float px, float pz, int wx, int wz) noexcept {
    const int dx = static_cast<int>(px) - wx;
    const int dz = static_cast<int>(pz) - wz;
    return (dx < 0 ? -dx : dx) > (dz < 0 ? -dz : dz)
         ? (dx < 0 ? -dx : dx) : (dz < 0 ? -dz : dz);
}
// Within-reach: a block is reachable if the agent can stand adjacent (4.5 block Chebyshev).
constexpr int kReach = 4;
inline bool in_reach(float px, float pz, int wx, int wz) noexcept {
    return xz_dist(px, pz, wx, wz) <= kReach;
}

// ── Aim (yaw/pitch from agent eye toward the centre of a face) ───────────────────────────────
// The face to aim at is the centre of the SUPPORT neighbour.  MC yaw: -sin(yaw)=dx, cos(yaw)=dz.
void aim_at(float px, float py, float pz,   // agent position (feet)
            float fx, float fy, float fz,   // face centre (world)
            float& yaw, float& pitch) noexcept {
    const float eye_y = py + 1.6f;
    const float dx = fx - px, dy = fy - eye_y, dz = fz - pz;
    const float horiz = std::sqrtf(dx*dx + dz*dz);
    yaw   = std::atan2f(-dx, dz) * (180.0f / 3.14159265f);
    pitch = (horiz > 0.001f) ? (std::atan2f(-dy, horiz) * (180.0f / 3.14159265f)) : 0.0f;
}

// ── Inventory helpers ─────────────────────────────────────────────────────────────────────────
// Count of a specific item id in the agent's hotbar + inventory.
int inv_count(const sh::RawPerception& p, std::uint16_t item_id) noexcept {
    int n = 0;
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id == item_id) n += static_cast<int>(p.inv[i].count);
    return n;
}

// ── Placement feasibility ─────────────────────────────────────────────────────────────────────
// Direction arrays for the 6 cardinal face neighbours.
static constexpr int kFDX[6] = { 1,-1, 0, 0, 0, 0 };
static constexpr int kFDY[6] = { 0, 0, 1,-1, 0, 0 };
static constexpr int kFDZ[6] = { 0, 0, 0, 0, 1,-1 };

struct FaceHit { int nx, ny, nz; bool found; };  // neighbour that serves as support face

// A cell (wx,wy,wz) is placeable if it is perceived-air AND has ≥1 perceived-solid neighbour.
// Returns the best support face (prefer below → above → sides, MC convention).
FaceHit placeable(const sh::LocalMapPayload& m, int wx, int wy, int wz) noexcept {
    int lx, ly, lz;
    world_to_local(m, wx, wy, wz, lx, ly, lz);
    if (!cell_is_air(m, lx, ly, lz)) return { 0,0,0, false };  // already solid or unknown
    // Prefer below (natural ground placement), then above, then sides.
    const int order[6] = { 3, 2, 0, 1, 4, 5 };  // -y, +y, +x, -x, +z, -z
    for (int o : order) {
        const int nx = lx + kFDX[o], ny = ly + kFDY[o], nz = lz + kFDZ[o];
        if (is_solid_support(m, nx, ny, nz))
            return { m.origin_x + nx, m.origin_y + ny, m.origin_z + nz, true };
    }
    return { 0, 0, 0, false };
}

// ── BuildAct factory helpers ──────────────────────────────────────────────────────────────────
BuildAct make_place(int wx, int wy, int wz, std::uint16_t id,
                    float yaw, float pitch, const char* msg) noexcept {
    BuildAct a;
    a.op = BuildOp::Place;
    a.cell_x = wx; a.cell_y = wy; a.cell_z = wz;
    a.block_id = id;
    a.yaw = yaw; a.pitch = pitch;
    a.dig_step = false;
    std::strncpy(a.say, msg, sizeof(a.say) - 1u);
    return a;
}
BuildAct make_clear(int wx, int wy, int wz, std::uint16_t id,
                    const char* msg) noexcept {
    BuildAct a;
    a.op = BuildOp::Clear;
    a.cell_x = wx; a.cell_y = wy; a.cell_z = wz;
    a.block_id = id;
    a.dig_step = true;   // drive local_nav's dig edge
    std::strncpy(a.say, msg, sizeof(a.say) - 1u);
    return a;
}
BuildAct make_nav(int wx, int wy, int wz, const char* msg) noexcept {
    BuildAct a;
    a.op = BuildOp::Nav;
    a.cell_x = wx; a.cell_y = wy; a.cell_z = wz;
    std::strncpy(a.say, msg, sizeof(a.say) - 1u);
    return a;
}
BuildAct make_activate(int wx, int wy, int wz, std::uint16_t id,
                       float yaw, float pitch) noexcept {
    BuildAct a;
    a.op = BuildOp::Activate;
    a.cell_x = wx; a.cell_y = wy; a.cell_z = wz;
    a.block_id = id;
    a.yaw = yaw; a.pitch = pitch;
    std::strncpy(a.say, "activate structure", sizeof(a.say) - 1u);
    return a;
}

}  // namespace

// ── build_step ────────────────────────────────────────────────────────────────────────────────
BuildAct build_step(const sh::LocalMapPayload& m, const Structure& s,
                    int ax, int ay, int az,
                    const sh::RawPerception& p) noexcept {
    const float px = p.px, py = p.py, pz = p.pz;

    // ── Phase 0: scan for obstruction-Clear (Air cells that are currently solid) ───────────────
    // Priority: Clear before Place so we don't try to place where a block already is.
    for (int i = 0; i < static_cast<int>(s.n); ++i) {
        const SchemaCell& sc = s.cells[i];
        if (sc.role != CellRole::Air) continue;
        const int wx = ax + sc.dx, wy = ay + sc.dy, wz = az + sc.dz;
        int lx, ly, lz;
        world_to_local(m, wx, wy, wz, lx, ly, lz);
        if (!in_lm(lx, ly, lz)) continue;
        const std::uint8_t raw = cell_raw(m, lx, ly, lz);
        if (raw == 0u) continue;   // UNKNOWN — skip (honesty)
        const std::uint8_t cat = raw & lmc::kCatMask;
        // Only clear if there's actually a solid there (not air/water/plant)
        if (cat == bk::AIR || (raw & lmc::kWalkable) != 0u) continue;
        if (cat == bk::LAVA) continue;   // never dig lava (honesty §0)
        return make_clear(wx, wy, wz, sc.block_id, "clear obstruction");
    }

    // ── Phase 1: count how many Permanent cells are already correct ────────────────────────────
    // (We also collect candidates for the scaffold check below.)
    int permanent_total = 0, permanent_done = 0;
    for (int i = 0; i < static_cast<int>(s.n); ++i) {
        if (s.cells[i].role != CellRole::Permanent) continue;
        ++permanent_total;
        const int wx = ax + s.cells[i].dx, wy = ay + s.cells[i].dy, wz = az + s.cells[i].dz;
        int lx, ly, lz;
        world_to_local(m, wx, wy, wz, lx, ly, lz);
        if (!in_lm(lx, ly, lz)) continue;
        const std::uint8_t cat = cell_cat(m, lx, ly, lz);
        // Match: if a solid (non-air) is at the Permanent cell we count it as done.
        if (cat != bk::AIR && (cell_raw(m, lx, ly, lz) & lmc::kWalkable) == 0u) ++permanent_done;
    }

    // ── Phase 2: teardown — if all Permanent done, clear any scaffold material in footprint ────
    if (permanent_done == permanent_total && permanent_total > 0) {
        // Scan schema cells with Scaffold role: if the localmap still shows a solid there,
        // and that cell is NOT a Permanent schema cell, emit Clear.
        for (int i = 0; i < static_cast<int>(s.n); ++i) {
            const SchemaCell& sc = s.cells[i];
            if (sc.role != CellRole::Scaffold) continue;
            const int wx = ax + sc.dx, wy = ay + sc.dy, wz = az + sc.dz;
            int lx, ly, lz;
            world_to_local(m, wx, wy, wz, lx, ly, lz);
            if (!in_lm(lx, ly, lz)) continue;
            const std::uint8_t raw = cell_raw(m, lx, ly, lz);
            if (raw == 0u) continue;
            const std::uint8_t cat = raw & lmc::kCatMask;
            // Still solid → needs teardown
            if (cat == bk::AIR || (raw & lmc::kWalkable) != 0u) continue;
            if (cat == bk::LAVA) continue;   // never
            // Only clear cells that are NOT Permanent in the schema
            bool is_perm = false;
            for (int j = 0; j < static_cast<int>(s.n); ++j) {
                if (s.cells[j].role == CellRole::Permanent &&
                    s.cells[j].dx == sc.dx && s.cells[j].dy == sc.dy && s.cells[j].dz == sc.dz) {
                    is_perm = true; break;
                }
            }
            if (!is_perm) return make_clear(wx, wy, wz, sc.block_id, "teardown scaffold");
        }

        // ── Phase 3: Activate ─────────────────────────────────────────────────────────────────
        if (s.activate_item != 0u) {
            if (inv_count(p, s.activate_item) > 0) {
                const int wx = ax + s.act_dx, wy = ay + s.act_dy, wz = az + s.act_dz;
                // Face centre = (wx+0.5, wy+0.5, wz+0.5)
                const float fx = static_cast<float>(wx) + 0.5f;
                const float fy = static_cast<float>(wy) + 0.5f;
                const float fz = static_cast<float>(wz) + 0.5f;
                float yaw = 0.f, pitch = 0.f;
                aim_at(px, py, pz, fx, fy, fz, yaw, pitch);
                return make_activate(wx, wy, wz, s.activate_item, yaw, pitch);
            }
            // Activation item not held → need to obtain it
            BuildAct a;
            a.op = BuildOp::None;
            std::strncpy(a.say, "need activation item", sizeof(a.say) - 1u);
            return a;
        }

        // ── Phase 4: Done ─────────────────────────────────────────────────────────────────────
        BuildAct a;
        a.op = BuildOp::Done;
        std::strncpy(a.say, "structure complete", sizeof(a.say) - 1u);
        return a;
    }

    // ── Phase 5: Place Permanent AND Scaffold cells, bottom-up, nearest-reachable-first ─────────
    // SCAFFOLD FIX (§2.C): Scaffold cells are placed exactly like Permanent cells (they appear in
    // the schema with declared positions + materials).  This makes every placed scaffold findable
    // by Phase 2's Scaffold scan → clean teardown, no stranded cobble.  The old runtime ad-hoc
    // synthesis (placing scaffolds at arbitrary adjacent cells NOT in the schema) is removed.
    int best_dy = 32767;   // start very high
    // First pass: find the minimum dy among missing Permanent OR Scaffold cells
    for (int i = 0; i < static_cast<int>(s.n); ++i) {
        const SchemaCell& sc = s.cells[i];
        if (sc.role != CellRole::Permanent && sc.role != CellRole::Scaffold) continue;
        const int wx = ax + sc.dx, wy = ay + sc.dy, wz = az + sc.dz;
        int lx, ly, lz;
        world_to_local(m, wx, wy, wz, lx, ly, lz);
        if (!in_lm(lx, ly, lz)) continue;
        const std::uint8_t raw = cell_raw(m, lx, ly, lz);
        if (raw == 0u) continue;   // unknown — skip
        const std::uint8_t cat = raw & lmc::kCatMask;
        const bool is_filled = (cat != bk::AIR && (raw & lmc::kWalkable) == 0u);
        if (!is_filled && static_cast<int>(sc.dy) < best_dy) best_dy = sc.dy;
    }

    if (best_dy < 32767) {
        // Second pass: among all missing cells at best_dy, pick the nearest one the agent holds.
        // Includes both Permanent and Scaffold cells (same logic; sc.block_id determines material).
        int   best_dist  = 99999;
        int   best_idx   = -1;
        for (int i = 0; i < static_cast<int>(s.n); ++i) {
            const SchemaCell& sc = s.cells[i];
            if (sc.role != CellRole::Permanent && sc.role != CellRole::Scaffold) continue;
            if (static_cast<int>(sc.dy) != best_dy) continue;
            const int wx = ax + sc.dx, wy = ay + sc.dy, wz = az + sc.dz;
            int lx, ly, lz;
            world_to_local(m, wx, wy, wz, lx, ly, lz);
            if (!in_lm(lx, ly, lz)) continue;
            const std::uint8_t raw = cell_raw(m, lx, ly, lz);
            if (raw == 0u) continue;
            const std::uint8_t cat = raw & lmc::kCatMask;
            const bool is_filled = (cat != bk::AIR && (raw & lmc::kWalkable) == 0u);
            if (is_filled) continue;
            // Must hold the required block
            if (inv_count(p, sc.block_id) <= 0) continue;
            const int dist = xz_dist(px, pz, wx, wz);
            if (dist < best_dist) { best_dist = dist; best_idx = i; }
        }

        if (best_idx >= 0) {
            const SchemaCell& sc = s.cells[best_idx];
            const int wx = ax + sc.dx, wy = ay + sc.dy, wz = az + sc.dz;
            FaceHit fh = placeable(m, wx, wy, wz);

            if (fh.found && in_reach(px, pz, wx, wz)) {
                // ── Directly placeable ──────────────────────────────────────────────────────
                // SCAFFOLD FIX: sc.block_id is the declared material (COBBLE for a Scaffold
                // corner, OBSIDIAN for a Permanent cell) — no separate pick_scaffold_mat needed.
                const float face_x = static_cast<float>(fh.nx) + 0.5f;
                const float face_y = static_cast<float>(fh.ny) + 0.5f;
                const float face_z = static_cast<float>(fh.nz) + 0.5f;
                float yaw = 0.f, pitch = 0.f;
                aim_at(px, py, pz, face_x, face_y, face_z, yaw, pitch);
                const char* msg = (sc.role == CellRole::Scaffold) ? "place scaffold" : "place block";
                return make_place(wx, wy, wz, sc.block_id, yaw, pitch, msg);

            } else if (!fh.found) {
                // No solid support face perceived yet.
                // SCAFFOLD FIX: runtime ad-hoc synthesis removed — all scaffold positions are
                // DECLARED in the schema (CellRole::Scaffold cells with their block_id).  If the
                // support face for this cell isn't visible yet, navigate toward it to reveal it.
                return make_nav(wx, wy, wz, "nav to build cell");
            } else {
                // Placeable but out of reach
                return make_nav(wx, wy, wz, "nav to reach cell");
            }
        } else {
            // Best-dy row exists but the agent holds none of the required materials.
            // Find ANY missing Permanent OR Scaffold cell at best_dy to signal None.
            for (int i = 0; i < static_cast<int>(s.n); ++i) {
                const SchemaCell& sc = s.cells[i];
                if ((sc.role != CellRole::Permanent && sc.role != CellRole::Scaffold)
                    || static_cast<int>(sc.dy) != best_dy) continue;
                BuildAct a;
                a.op = BuildOp::None;
                a.block_id = sc.block_id;   // the brain's obtain knows what to get
                std::strncpy(a.say, "need material", sizeof(a.say) - 1u);
                return a;
            }
        }
    }

    // Nothing left to do
    BuildAct a; a.op = BuildOp::Done;
    std::strncpy(a.say, "structure complete", sizeof(a.say) - 1u);
    return a;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
