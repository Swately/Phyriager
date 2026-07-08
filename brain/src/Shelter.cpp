// apps/voyager_agent/src/Shelter.cpp
// SURVIVAL · SHELTER decision function. See Shelter.hpp + PHYRIAGER_SURVIVAL_MASTER_PLAN §3.
//
// shelter_decide:
//   Trigger — it is night (vitals.is_day == 0, OR weather == 2 thunder which also spawns mobs) AND
//             the agent has no usable bed ((caps & caps::BED) == 0 — bed recall owns that) AND a
//             placeable block is in the hotbar AND it is exposed to spawns (can_see_sky != 0 OR
//             light_level <= kDarkLight). Else None. urgency = URG_SHELTER.
//   How     — read `lm` around the agent: a solid, non-hazard wall adjacent (a cell with a solid
//             cat, not lava/water) → DigIn toward that bearing (the supervisor digs 1–2 in and seals
//             behind). Else WallUp toward the current facing (the supervisor rings the agent with
//             blocks). lm == nullptr → WallUp.
//   Hysteresis — once sheltering, keep returning a shelter act until day breaks (so the build
//             completes instead of the agent wandering off mid-wall).
//
// Honest (master-plan §0): reads ONLY `p` (HUD + own caps/inventory) and `lm` (LoS-culled cells;
// UNKNOWN is never a wall). No world scan. Zero heap (D-2), noexcept (D-7), fixed-cap loops (D-4).
#include "voyager/Shelter.hpp"

#include <cmath>

namespace phyriad::voyager {

namespace sh  = phyriad::voyager::shm;
namespace bk  = phyriad::voyager::shm::block;
namespace lmc = phyriad::voyager::shm::localmap;

namespace {

constexpr float kPi      = 3.14159265358979323846f;
constexpr float kDeg2Rad = kPi / 180.0f;

struct Vec2 { float x, z; };

// MC forward unit vector for a yaw in degrees: (-sin, cos) in world XZ (matches ReflexHolon).
inline Vec2 yaw_dir(float yaw_deg) noexcept {
    const float r = yaw_deg * kDeg2Rad;
    return { -std::sin(r), std::cos(r) };
}

// Membership: is `id` in the caller's placeable-block set? (id 0 = empty slot → never a block.)
inline bool is_block(std::uint16_t id, const ShelterState& st) noexcept {
    if (id == 0u || st.block_ids == nullptr) return false;
    for (std::uint16_t i = 0u; i < st.n_block; ++i)
        if (st.block_ids[i] == id) return true;
    return false;
}

// Scan the HOTBAR (inv[0..8], slot-indexed, empties = id 0) for the first placeable block. Returns
// the hotbar slot (0..8) or 0xFF if none. inv[] is slot-indexed (NOT packed) — iterate slots and
// let item_id==0 mean empty (do NOT gate on inv_count).
inline std::uint8_t find_block_slot(const sh::RawPerception& p, const ShelterState& st) noexcept {
    constexpr int kHotbar = (sh::RawPerception::kMaxInv < 9) ? sh::RawPerception::kMaxInv : 9;
    for (int i = 0; i < kHotbar; ++i)
        if (is_block(p.inv[i].item_id, st)) return static_cast<std::uint8_t>(i);
    return 0xFFu;
}

// A solid, non-hazard block the agent can dig into and seal behind. AIR/WATER/LAVA/PLANT are not
// walls (passable or deadly); UNKNOWN is handled by the caller (never a known wall — honesty §0).
inline bool is_diggable_wall(std::uint8_t cat) noexcept {
    switch (cat) {
        case bk::SOLID:
        case bk::STONE:
        case bk::ORE:
        case bk::SAND:
        case bk::LOG:
        case bk::LEAVES:
        case bk::OTHER:
            return true;
        default:               // AIR, WATER, LAVA, PLANT → not a wall to dig/seal into
            return false;
    }
}

// Look at the 4 cardinal neighbours at the agent's BODY level for an adjacent diggable wall. The
// agent always sits at local (kRMax,kRMax,kRMax) (origin = agent_cell − kRMax). Returns the bearing
// toward the wall best aligned with the current facing (so the dig is natural), or false if none.
// UNKNOWN cells (byte 0) and out-of-map are NOT walls — honest: we only dig into what we perceive.
bool adjacent_wall_dir(const sh::LocalMapPayload& m, const sh::RawPerception& p, Vec2& out) noexcept {
    constexpr int C = lmc::kRMax;   // agent local coord on each axis
    constexpr int S = lmc::kSide;
    const auto cat_at = [&](int lx, int ly, int lz) -> int {
        if (lx < 0 || lx >= S || ly < 0 || ly >= S || lz < 0 || lz >= S) return -1;  // out of map
        const std::uint8_t b = m.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
        if (b == 0u) return -1;                                   // UNKNOWN → not a known wall
        return static_cast<int>(b & lmc::kCatMask);
    };
    struct Card { int dx, dz; };
    const Card dirs[4] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };
    const Vec2 fwd = yaw_dir(p.yaw);
    bool  found   = false;
    float best    = -2.0f;
    Vec2  bestdir { 0.0f, 0.0f };
    for (const Card& c : dirs) {
        const int cat = cat_at(C + c.dx, C, C + c.dz);
        if (cat < 0 || !is_diggable_wall(static_cast<std::uint8_t>(cat))) continue;
        const float dx = static_cast<float>(c.dx), dz = static_cast<float>(c.dz);
        const float dot = fwd.x * dx + fwd.z * dz;   // prefer the wall the agent already faces
        if (!found || dot > best) { best = dot; bestdir = { dx, dz }; found = true; }
    }
    if (found) out = bestdir;
    return found;
}

} // namespace

const char* shelter_act_name(ShelterAct a) noexcept {
    switch (a) {
        case ShelterAct::DigIn:  return "dig_in";
        case ShelterAct::WallUp: return "wall_up";
        default:                 return "none";
    }
}

ShelterDecision shelter_decide(const sh::RawPerception& p, const sh::LocalMapPayload* lm,
                               ShelterState& st) noexcept {
    using namespace shelter_th;
    ShelterDecision d;   // default: None, urgency 0

    // Day broke (and no thunderstorm) → safe again. Clear the commit (the ONLY thing that stops it).
    const bool is_night = (p.vitals.is_day == 0) || (p.vitals.weather == 2);
    if (!is_night) { st.sheltering = false; return d; }

    // A usable bed → the placebook recall owns night survival; never shelter (clear any latch).
    if ((p.vitals.caps & sh::caps::BED) != 0) { st.sheltering = false; return d; }

    // Need a placeable block in the hotbar to shelter at all.
    const std::uint8_t slot = find_block_slot(p, st);
    if (slot == 0xFFu) { st.sheltering = false; return d; }

    // START gate (only needed to BEGIN — once sheltering we keep going until day): exposed to
    // spawns, i.e. open to the sky or standing in low light.
    const bool exposed = (p.vitals.can_see_sky != 0) || (p.vitals.light_level <= kDarkLight);
    if (!st.sheltering && !exposed) return d;

    // ── Commit to sheltering this tick. ─────────────────────────────────────────────────────────
    st.sheltering = true;
    d.urgency     = shelter_urg::SHELTER;
    d.block_slot  = slot;

    Vec2 wall{ 0.0f, 0.0f };
    if (lm != nullptr && adjacent_wall_dir(*lm, p, wall)) {
        d.act   = ShelterAct::DigIn;          // a wall is right there → dig in + seal behind (cheap)
        d.dir_x = wall.x;
        d.dir_z = wall.z;
    } else {
        d.act = ShelterAct::WallUp;           // open ground (or no map) → ring myself with blocks
        const Vec2 fwd = yaw_dir(p.yaw);
        d.dir_x = fwd.x;
        d.dir_z = fwd.z;
    }
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
