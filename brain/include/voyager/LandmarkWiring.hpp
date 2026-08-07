// apps/voyager_agent/include/voyager/LandmarkWiring.hpp
// Foundation C / Front C2 — the brain's SENSES + RECALL for the landmark place-book.
//
// C2 owns the *wiring* (this header); it CONSUMES the pinned LandmarkMemory engine (C1) and never
// re-declares it. These are the honest perceive→store + recall→nav-goal helpers the brain calls
// each tick. Two honest coordinate sources, each used for what it can truthfully provide:
//   • the FOV sight fan (RawPerception.vision): FINE block_id per ray → DeferredOre (with its mine
//     tier), Station/Chest/Bed; world coord is reconstructed from the agent's own line-of-sight ray
//     (the EXACT inverse of the mod's castVision — honest, it is where the sightline hit);
//   • the localmap.v1 cube (coarse cat only): LAVA hazards + "correct on revisit" (the current cat at
//     a remembered coord). The localmap CANNOT distinguish fine ids, so tier-bearing/typed landmarks
//     come from the fan.
// Honesty (operator-vetoed): every coord is a PERCEIVED cell — fan hit or a known (non-UNKNOWN)
// localmap cell — never worldgen/inferred. Zero-alloc (D-2): fixed scans, no heap; upsert/nearest are
// the engine's fixed scans. Contract: PHYRIAGER_PLACEBOOK_{MASTER_PLAN,IMPLEMENTATION_STRATEGIES}.md §4/§5.
//
// TIER SCALE NOTE (flagged for the supervisor): need_tier/have_tier use the block_table MineTier
// numeric (None0/Wood1/Stone2/Iron3/Diamond4). So need_tier(iron_ore)=Stone=2 and a stone pickaxe
// gives have_tier=2 → recall fires — matching IMPL §6's expected `need_tier=2`. The §1 *comment*
// ("1 wood/stone-tier") describes a coarser 0-3 scale that disagrees with §6's value; §6 (the test /
// done-bar) is the authority, so this wiring aligns to block_table's MineTier. Engine gate is unchanged
// (need_tier ≤ have_tier).
#pragma once

#include "voyager/LandmarkMemory.hpp"   // the PINNED engine (C1) — consumed, never re-declared
#include "voyager/ShmChannels.hpp"      // RawPerception (fan), localmap cube, block::* categories
#include "voyager/BlockTable.hpp"       // fine block_id → name + mine tier

#include <cmath>
#include <cstdint>
#include <cstring>

namespace phyriad::voyager {

namespace lmwire {

inline constexpr float kEyeHeight = 1.62f;                 // standing eye height (matches the mod)
inline constexpr float kDeg2Rad   = 3.14159265358979323846f / 180.0f;

// MineTier (block_table) → pickaxe have_tier on the SAME numeric scale. Parallel to the brain's
// pickaxe_ids order {wooden, stone, iron, golden, diamond, netherite}.
inline constexpr std::uint8_t kPickaxeTier[6] = {
    /*wooden*/1u, /*stone*/2u, /*iron*/3u, /*golden*/1u, /*diamond*/4u, /*netherite*/4u
};

inline bool ends_with(const char* s, const char* suf) noexcept {
    if (!s || !suf) return false;
    const std::size_t ls = std::strlen(s), lf = std::strlen(suf);
    return ls >= lf && std::strcmp(s + (ls - lf), suf) == 0;
}

// The agent's best pickaxe tier from the inventory (fine item_id), on the MineTier scale (0 = none).
inline std::uint8_t best_pickaxe_tier(const shm::RawPerception& p,
                                      const std::uint16_t* pick_ids,
                                      const std::uint8_t*  pick_tiers, int n_pick) noexcept {
    std::uint8_t best = 0u;
    const int inv_n = p.inv_count > shm::RawPerception::kMaxInv
                    ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
    for (int i = 0; i < inv_n; ++i)
        for (int k = 0; k < n_pick; ++k)
            if (p.inv[i].item_id == pick_ids[k] && pick_tiers[k] > best) best = pick_tiers[k];
    return best;
}

// Classify a perceived block into a landmark kind (or None=skip). Honest: needs the FINE block_id
// for typed/tier landmarks; coarse cat only suffices for the LAVA hazard.
struct Classed { LmKind kind; std::uint8_t need_tier; std::uint8_t flags; bool store; };
inline Classed classify(const BlockTable& bt, std::uint16_t block_id,
                        std::uint16_t coarse_cat, std::uint8_t best_tier) noexcept {
    if (coarse_cat == shm::block::LAVA) return {LmKind::Hazard, 0u, 0u, true};   // hazard from cat
    const char* nm = bt.block_name(block_id);                                    // "" if id 0 / unknown
    if (nm && nm[0]) {
        if (ends_with(nm, "_bed")) return {LmKind::Bed, 0u, lmflag::PINNED, true};
        if (std::strcmp(nm, "crafting_table") == 0 || std::strcmp(nm, "furnace") == 0
            || std::strcmp(nm, "blast_furnace") == 0 || std::strcmp(nm, "smoker") == 0
            || std::strcmp(nm, "anvil") == 0 || std::strcmp(nm, "smithing_table") == 0)
            return {LmKind::Station, 0u, 0u, true};
        if (std::strstr(nm, "chest") != nullptr) return {LmKind::Chest, 0u, 0u, true};
    }
    if (coarse_cat == shm::block::ORE) {                       // DeferredOre: ore I can't mine yet
        const BlockProps bp = bt.block_props(block_id);
        const std::uint8_t need = static_cast<std::uint8_t>(bp.tier);
        if (bp.valid && need > best_tier) return {LmKind::DeferredOre, need, 0u, true};
    }
    return {LmKind::None, 0u, 0u, false};
}

// Reconstruct the world cell a fan ray hit (the EXACT inverse of the mod's castVision). idx = r*cols+c.
inline void ray_hit_cell(const shm::RawPerception& p, int idx, float dist,
                         std::int32_t& wx, std::int32_t& wy, std::int32_t& wz) noexcept {
    using RP = shm::RawPerception;
    const int r = idx / RP::kVisCols, c = idx % RP::kVisCols;
    const float pa = p.pitch * kDeg2Rad
                   + (RP::kVisHalfV * (2.0f * r / (RP::kVisRows - 1) - 1.0f)) * kDeg2Rad;
    const float ya = p.yaw * kDeg2Rad
                   + (RP::kVisHalfH * (2.0f * c / (RP::kVisCols - 1) - 1.0f)) * kDeg2Rad;
    const float cp = std::cos(pa);
    const float hx = p.px              + (-cp * std::sin(ya)) * dist;
    const float hy = (p.py + kEyeHeight) + (-std::sin(pa))    * dist;
    const float hz = p.pz              + ( cp * std::cos(ya)) * dist;
    wx = static_cast<std::int32_t>(std::floor(hx));
    wy = static_cast<std::int32_t>(std::floor(hy));
    wz = static_cast<std::int32_t>(std::floor(hz));
}

// ── populate from the FOV fan (DeferredOre + Station/Chest/Bed + Hazard) ──────────────────────────
inline void populate_fan(LandmarkMemory& mem, const shm::RawPerception& p, const BlockTable& bt,
                         std::uint8_t best_tier, std::uint32_t now) noexcept {
    using RP = shm::RawPerception;
    for (int idx = 0; idx < RP::kVisRays; ++idx) {
        const RP::VisRay& ray = p.vision[idx];
        if (ray.dist >= RP::kRayMax) continue;            // open / no hit
        const Classed cl = classify(bt, ray.block_id, ray.cat, best_tier);
        if (!cl.store) continue;
        Landmark lm{};
        ray_hit_cell(p, idx, ray.dist, lm.x, lm.y, lm.z);
        lm.kind = cl.kind; lm.need_tier = cl.need_tier; lm.flags = cl.flags; lm.ref_id = ray.block_id;
        mem.upsert(lm, now);                              // engine dedups/merges + stamps ticks/hits
    }
}

// ── populate LAVA hazards from the localmap cube (coarse cat; clean origin+cell coords) ──────────
inline void populate_localmap_hazards(LandmarkMemory& mem, const shm::LocalMapPayload& m,
                                      std::uint32_t now) noexcept {
    const int R = static_cast<int>(m.active_r);
    if (R <= 0) return;
    const int S = shm::localmap::kSide, RM = shm::localmap::kRMax;
    const int lo = (RM - R < 0) ? 0 : RM - R, hi = (RM + R >= S) ? S - 1 : RM + R;
    for (int ly = lo; ly <= hi; ++ly)
        for (int lz = lo; lz <= hi; ++lz)
            for (int lx = lo; lx <= hi; ++lx) {
                const std::uint8_t cell = m.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
                if (cell == 0u) continue;                                  // UNKNOWN
                if ((cell & 0x7Fu) == shm::block::LAVA) {
                    Landmark h{}; h.kind = LmKind::Hazard;
                    h.x = m.origin_x + lx; h.y = m.origin_y + ly; h.z = m.origin_z + lz;
                    mem.upsert(h, now);
                }
            }
}

// ── correct on revisit: within ~3 blocks, if the localmap cell at a landmark no longer matches its
//    kind → mark_consumed (the planner stops recalling a mined-out vein). Honest: only judges cells
//    the agent currently perceives (non-UNKNOWN); never fabricates a "gone".
inline void revisit_correct(LandmarkMemory& mem, const shm::RawPerception& p,
                            const shm::LocalMapPayload* m) noexcept {
    if (!m || m->active_r == 0u) return;
    const int S = shm::localmap::kSide;
    const int n = mem.size();
    for (int i = 0; i < n; ++i) {
        const Landmark& lm = mem.at(i);
        if (lm.flags & lmflag::CONSUMED) continue;
        if (lm.kind != LmKind::DeferredOre && lm.kind != LmKind::Station && lm.kind != LmKind::Chest)
            continue;
        const float dx = static_cast<float>(lm.x) + 0.5f - p.px;
        const float dy = static_cast<float>(lm.y) + 0.5f - (p.py + kEyeHeight);
        const float dz = static_cast<float>(lm.z) + 0.5f - p.pz;
        if (dx * dx + dy * dy + dz * dz > 9.0f) continue;          // only when standing on top of it
        const int lx = lm.x - m->origin_x, ly = lm.y - m->origin_y, lz = lm.z - m->origin_z;
        if (lx < 0 || lx >= S || ly < 0 || ly >= S || lz < 0 || lz >= S) continue;
        const std::uint8_t cell = m->cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
        if (cell == 0u) continue;                                  // UNKNOWN → cannot judge (honest)
        const std::uint8_t cat = cell & 0x7Fu;
        const bool gone = (cat == shm::block::AIR)
                       || (lm.kind == LmKind::DeferredOre && cat != shm::block::ORE);
        if (gone) mem.mark_consumed(lm.x, lm.y, lm.z, lm.kind);
    }
}

// ── record_open_chest: remember WHAT the chest in front of the agent holds (MENU_PRIMITIVE P2) ───
// The place-book has always remembered WHERE chests are (classify() maps any block whose name
// contains "chest" to LmKind::Chest) but never WHAT is in them, so "I left 30 dirt at x,y,z" was
// unreachable and LmKind::Chest had no consumer anywhere in the brain. This closes that: while a
// container menu is OPEN, record its DOMINANT stack (the item with the largest total across the 27
// perceived slots) into the nearest Chest landmark.
//
// HONESTY: gated on p.is_container_open, which the mod sets only for a chest the agent actually has
// open in front of it (packContainer zeroes container[] otherwise) — there is no through-wall or
// unopened-container read here, and none is possible. The result is explicitly a MEMORY and may go
// stale; WorldGraph prices it as "last known", never as "currently true".
//
// Returns true iff a Chest landmark was found within `reach` and updated. Zero-alloc, O(27²) worst
// case over a fixed 27-slot array, and only while a menu is open — nowhere near the hot path.
inline bool record_open_chest(LandmarkMemory& mem, const shm::RawPerception& p,
                              std::uint32_t now_tick, float reach = 6.0f) noexcept {
    if (!p.is_container_open) return false;          // the mod's own honesty gate

    // Dominant stack = largest TOTAL across slots (a chest with 3x20 iron beats one 32-stack of dirt).
    std::uint16_t best_item = 0u;
    std::uint32_t best_total = 0u;
    for (int i = 0; i < shm::RawPerception::kMaxContainer; ++i) {
        const std::uint16_t id = p.container[i].item_id;
        if (id == 0u || p.container[i].count == 0u) continue;
        std::uint32_t total = 0u;
        for (int j = 0; j < shm::RawPerception::kMaxContainer; ++j)
            if (p.container[j].item_id == id) total += p.container[j].count;
        if (total > best_total) { best_total = total; best_item = id; }
    }
    if (best_item == 0u) return false;               // an OPEN but EMPTY chest records nothing

    const int idx = mem.nearest(LmKind::Chest, p.px, p.py, p.pz, reach);
    if (idx < 0) return false;                       // menu open but no remembered chest here
    Landmark lm = mem.at(idx);                       // copy the anchor, then re-upsert to merge
    lm.stock_item  = best_item;
    lm.stock_count = static_cast<std::uint16_t>(best_total > 0xFFFFu ? 0xFFFFu : best_total);
    return mem.upsert(lm, now_tick);
}

// ── recall: nearest matching landmark → a world (x,z) nav goal. Returns false if none. ───────────
inline bool recall(const LandmarkMemory& mem, LmKind kind, const shm::RawPerception& p,
                   float range, std::uint16_t ref, std::uint8_t have_tier,
                   float& out_x, float& out_z) noexcept {
    const int i = mem.nearest(kind, p.px, p.py, p.pz, range, ref, have_tier);
    if (i < 0) return false;
    const Landmark& lm = mem.at(i);
    out_x = static_cast<float>(lm.x) + 0.5f;
    out_z = static_cast<float>(lm.z) + 0.5f;
    return true;
}

// ── enclosure: is the agent ACTUALLY boxed in? (honest localmap; NO walkable cardinal exit) ───────
// True only when NONE of the four horizontal cardinals offers a walkable stand cell at foot level,
// one step up, or one step down — i.e. the agent genuinely cannot walk out. False the instant ANY
// cardinal is an open step (an OPEN clearing, even under a forest canopy where can_see_sky==0).
// This is the honest enclosure gate for the UNBLOCK dig-out drive: can_see_sky==0 ALONE is a FALSE
// enclosure signal under a canopy (the "Boxed in — mining out toward the light" drive-hijack). The
// runtime localmap is agent-centred (origin = floor(agent) − kRMax), so floor(px)−origin = the agent
// cell — computed here directly so the helper is honest regardless of that invariant. Honest (D-13):
// reads ONLY perceived cells; UNKNOWN (raw 0) is not walkable, so an undisclosed shell reads as
// enclosed (conservative — a reveal-sweep then discloses it and re-decides). Zero-alloc/noexcept.
[[nodiscard]] inline bool agent_enclosed(const shm::LocalMapPayload& m,
                                         const shm::RawPerception& p) noexcept {
    const int S  = shm::localmap::kSide;
    const int ax = static_cast<int>(std::floor(p.px)) - m.origin_x;
    const int ay = static_cast<int>(std::floor(p.py)) - m.origin_y;
    const int az = static_cast<int>(std::floor(p.pz)) - m.origin_z;
    auto walkable = [&](int x, int y, int z) noexcept -> bool {
        if (x < 0 || x >= S || y < 0 || y >= S || z < 0 || z >= S) return false;
        return (m.cell[(static_cast<std::size_t>(y) * S + z) * S + x]
                & shm::localmap::kWalkable) != 0u;
    };
    static constexpr int kCard[4][2] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
    for (int i = 0; i < 4; ++i) {
        const int nx = ax + kCard[i][0], nz = az + kCard[i][1];
        if (walkable(nx, ay, nz) || walkable(nx, ay + 1, nz) || walkable(nx, ay - 1, nz))
            return false;   // a walkable step-out exists (flat / step-up / step-down) → NOT enclosed
    }
    return true;            // no cardinal exit anywhere → genuinely boxed in
}

} // namespace lmwire
} // namespace phyriad::voyager
// Made with my soul - Swately <3
