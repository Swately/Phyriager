// apps/voyager_agent/src/Mining.cpp
// LOOPS · MP-4 — MINING & RESOURCE DESCENT decision function. See Mining.hpp +
// PHYRIAGER_MP4_MINING_DESCENT_HANDOFF.md.
//
// mining_decide (priority order, returns the single mining act this tick):
//   0. No campaign (st.target_ore == None) → None.
//   1. Stock satisfied — the campaign ore's product is held in >= target_count → None (clear latches).
//   2. Capacity / tool — inventory full (no free SHM slot) OR held pickaxe durability low → latch
//      `returning`. While returning, ascend (ReturnUp) until SURFACED (py ≥ kSurfaceY or sky seen)
//      AND no longer full/low → only then resume the campaign (anti yo-yo at the band boundary).
//   3. Above the band (py > target_y + kBandTol) → DescendTo: staircase down a hazard-safe heading.
//      If a perceived lava cell blocks the descent, fall through to branch sideways around it.
//   4. At / below the band → BranchMine: a straight, safe 1×2 tunnel heading. Re-routes off any
//      cardinal whose immediate path holds a PERCEIVED lava/water cell.
//   5. Boxed in by hazard on every cardinal → ReturnUp (retreat).
//
// HONESTY (master-plan §0): the depth is the statistically-right level (resource_depth, baked in the
// header) — NOT an X-ray to the ore. At depth we mine what the localmap/FOV actually reveals. We dig
// only toward cells that are NOT a PERCEIVED lava/water hazard; UNKNOWN cells are not danger (we reveal
// them as we tunnel; the per-tick re-check catches a hazard the instant it is seen). Zero heap (D-2),
// noexcept (D-7), fixed-cap loops over the 4 cardinals / kMaxInv (D-4).
#include "voyager/ItemIds.hpp"
#include "voyager/Mining.hpp"

#include <cmath>
#include <cstddef>

namespace phyriad::voyager {

namespace sh  = phyriad::voyager::shm;
namespace bk  = phyriad::voyager::shm::block;
namespace it  = phyriad::voyager::shm::item;
namespace lmc = phyriad::voyager::shm::localmap;

namespace {

constexpr float kPi      = 3.14159265358979323846f;
constexpr float kDeg2Rad = kPi / 180.0f;

struct Vec2 { float x, z; };

// MC forward unit vector for a yaw in degrees: (-sin, cos) in world XZ (matches ReflexHolon/Shelter).
inline Vec2 yaw_dir(float yaw_deg) noexcept {
    const float r = yaw_deg * kDeg2Rad;
    return { -std::sin(r), std::cos(r) };
}

// Snap a facing vector to the dominant cardinal (a unit XZ axis step). The straight-tunnel default
// when there is no localmap to route around.
inline void snap_cardinal(const Vec2& fwd, int& dx, int& dz) noexcept {
    if (std::fabs(fwd.x) >= std::fabs(fwd.z)) { dx = (fwd.x >= 0.f) ? 1 : -1; dz = 0; }
    else                                      { dz = (fwd.z >= 0.f) ? 1 : -1; dx = 0; }
}

// Free inventory slots in the SHM-exposed window (item_id == 0 → empty). kMaxInv is a proxy for the
// real 36-slot pack (the brain only sees this window) — the honest "am I out of room" signal we have.
inline int count_free_slots(const sh::RawPerception& p) noexcept {
    int occupied = 0;
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id != 0u) ++occupied;
    return sh::RawPerception::kMaxInv - occupied;
}

// Total count of a specific item id across the inventory window (the campaign ore's product). The
// agent's own inventory is fully known to a player (the HUD) — no discern gate.
inline std::uint32_t inv_count_of(const sh::RawPerception& p, std::uint16_t item_id) noexcept {
    std::uint32_t total = 0u;
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id == item_id) total += p.inv[i].count;
    return total;
}

// The held tool is a pickaxe-class tool running low — time to return + repair/replace. held_cat lumps
// the tool families (item::TOOL); during a mine the agent holds the pickaxe (supervisor force-holds it).
inline bool pickaxe_low(const sh::RawPerception& p) noexcept {
    return p.vitals.held_cat == static_cast<std::int32_t>(it::TOOL)
        && p.vitals.held_durability >= 0
        && p.vitals.held_durability <= mine_th::kToolLowDura;
}

// A PERCEIVED lava/water hazard at local (lx,ly,lz). Out-of-map and UNKNOWN(0) are NOT hazards
// (honesty §0: we only route around danger we actually see). Agent sits at local (C,C,C), C = kRMax.
inline bool is_hazard_cell(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    constexpr int S = lmc::kSide;
    if (lx < 0 || lx >= S || ly < 0 || ly >= S || lz < 0 || lz >= S) return false;
    const std::uint8_t b = m.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
    if (b == 0u) return false;                       // UNKNOWN → not a known hazard
    const std::uint8_t cat = b & lmc::kCatMask;
    return cat == bk::LAVA || cat == bk::WATER;
}

struct Card { int dx, dz; };
constexpr Card kCards[4] = { {1, 0}, {-1, 0}, {0, 1}, {0, -1} };

// Pick the safest straight-tunnel heading for a 1×2 BranchMine: a cardinal whose immediate path (the
// foot + head cell one step out, and one cell further) holds NO perceived lava/water. Among safe
// cardinals, prefer the one best aligned with the current facing (a natural, straight tunnel). Returns
// false only if EVERY cardinal's path is a perceived hazard (boxed in).
bool choose_branch(const sh::LocalMapPayload& m, const Vec2& fwd, int& ox, int& oz) noexcept {
    constexpr int C = lmc::kRMax;
    bool  found = false;
    float best  = -2.0f;
    int   bx = 0, bz = 0;
    for (const Card& c : kCards) {
        const bool unsafe =
            is_hazard_cell(m, C + c.dx,     C,     C + c.dz)     ||   // foot, one step
            is_hazard_cell(m, C + c.dx,     C + 1, C + c.dz)     ||   // head, one step
            is_hazard_cell(m, C + 2 * c.dx, C,     C + 2 * c.dz) ||   // foot, two steps (no break-in)
            is_hazard_cell(m, C + 2 * c.dx, C + 1, C + 2 * c.dz);     // head, two steps
        if (unsafe) continue;
        const float dot = fwd.x * static_cast<float>(c.dx) + fwd.z * static_cast<float>(c.dz);
        if (!found || dot > best) { best = dot; bx = c.dx; bz = c.dz; found = true; }
    }
    ox = bx; oz = bz;
    return found;
}

// Pick a hazard-safe staircase-down heading: a cardinal whose step-down cells hold no perceived lava/
// water. If lava is perceived DIRECTLY below the agent, no descent is safe (don't sink into it).
bool choose_descend(const sh::LocalMapPayload& m, const Vec2& fwd, int& ox, int& oz) noexcept {
    constexpr int C = lmc::kRMax;
    if (is_hazard_cell(m, C, C - 1, C)) return false;          // lava under our feet → never descend
    bool  found = false;
    float best  = -2.0f;
    int   bx = 0, bz = 0;
    for (const Card& c : kCards) {
        const bool unsafe =
            is_hazard_cell(m, C + c.dx,     C - 1, C + c.dz)     ||   // the step-down block
            is_hazard_cell(m, C + c.dx,     C - 2, C + c.dz)     ||   // two down (staircase reveals)
            is_hazard_cell(m, C + 2 * c.dx, C - 1, C + 2 * c.dz);
        if (unsafe) continue;
        const float dot = fwd.x * static_cast<float>(c.dx) + fwd.z * static_cast<float>(c.dz);
        if (!found || dot > best) { best = dot; bx = c.dx; bz = c.dz; found = true; }
    }
    ox = bx; oz = bz;
    return found;
}

} // namespace

const char* mine_act_name(MineAct a) noexcept {
    switch (a) {
        case MineAct::DescendTo:  return "descend_to";
        case MineAct::BranchMine: return "branch_mine";
        case MineAct::ReturnUp:   return "return_up";
        default:                  return "none";
    }
}

float mine_target_y(MineOre ore) noexcept {
    switch (ore) {
        case MineOre::Coal:     return mine_depth::COAL;
        case MineOre::Copper:   return mine_depth::COPPER;
        case MineOre::Iron:     return mine_depth::IRON;
        case MineOre::Lapis:    return mine_depth::LAPIS;
        case MineOre::Gold:     return mine_depth::GOLD;
        case MineOre::Redstone: return mine_depth::REDSTONE;
        case MineOre::Diamond:  return mine_depth::DIAMOND;
        case MineOre::Emerald:  return mine_depth::EMERALD;
        default:                return 0.0f;
    }
}

std::uint16_t mine_product_item(MineOre ore) noexcept {
    switch (ore) {
        case MineOre::Coal:     return mine_item::COAL;
        case MineOre::Copper:   return mine_item::RAW_COPPER;
        case MineOre::Iron:     return mine_item::RAW_IRON;
        case MineOre::Lapis:    return mine_item::LAPIS;
        case MineOre::Gold:     return mine_item::RAW_GOLD;
        case MineOre::Redstone: return mine_item::REDSTONE;
        case MineOre::Diamond:  return mine_item::DIAMOND;
        case MineOre::Emerald:  return mine_item::EMERALD;
        default:                return 0u;
    }
}

MineOre mine_ore_for_item(std::uint16_t item_id) noexcept {
    // An if-chain rather than a switch: since G-12 the ids are resolved by name at startup, so they
    // are no longer compile-time constants and cannot be `case` labels. Same ordering, same result.
    // Guard against the unresolved state: id 0 must never match a campaign, or every unresolved
    // lookup would silently answer "Coal".
    if (item_id == item_ids::kUnresolved)   return MineOre::None;
    if (item_id == mine_item::COAL)         return MineOre::Coal;
    if (item_id == mine_item::RAW_IRON ||
        item_id == mine_item::IRON_INGOT)   return MineOre::Iron;   // raw + smelted both feed the iron goal
    if (item_id == mine_item::RAW_COPPER)   return MineOre::Copper;
    if (item_id == mine_item::RAW_GOLD)     return MineOre::Gold;
    if (item_id == mine_item::REDSTONE)     return MineOre::Redstone;
    if (item_id == mine_item::LAPIS)        return MineOre::Lapis;
    if (item_id == mine_item::DIAMOND)      return MineOre::Diamond;
    if (item_id == mine_item::EMERALD)      return MineOre::Emerald;
    return MineOre::None;
}

MineDecision mining_decide(const sh::RawPerception& p, const sh::LocalMapPayload* lm,
                           MineState& st) noexcept {
    MineDecision d;   // default: None, urgency 0

    // 0. No campaign set (the supervisor hasn't selected a mining goal this tick).
    const MineOre ore = static_cast<MineOre>(st.target_ore);
    if (ore == MineOre::None) return d;

    // 1. Stock satisfied — the campaign ore's product is held in >= target_count → done (clear latches).
    const std::uint16_t product = mine_product_item(ore);
    if (product != 0u &&
        inv_count_of(p, product) >= static_cast<std::uint32_t>(st.target_count)) {
        st.returning = 0u;
        st.at_depth  = 0u;
        return d;
    }

    const float target_y = mine_target_y(ore);

    // 2. Capacity / tool → latch returning; ascend until surfaced AND no longer full/low, then resume.
    const bool full    = count_free_slots(p) <= static_cast<int>(mine_th::kReturnFreeSlots);
    const bool toollow = pickaxe_low(p);
    if (full || toollow) st.returning = 1u;

    if (st.returning != 0u) {
        const bool at_surface = (p.py >= mine_th::kSurfaceY) || (p.vitals.can_see_sky != 0);
        if (at_surface && !full && !toollow) {
            st.returning = 0u;                 // surfaced + emptied → fall through and resume the campaign
        } else {
            d.act      = MineAct::ReturnUp;
            d.urgency  = mine_urg::MINE;
            d.target_y = target_y;             // informative: the depth we will return to
            return d;
        }
    }

    const Vec2 fwd = yaw_dir(p.yaw);

    // 3. Above the band → DescendTo (staircase down a hazard-safe heading).
    if (p.py > target_y + mine_th::kBandTol) {
        int hx = 0, hz = 0;
        bool found;
        if (lm != nullptr) found = choose_descend(*lm, fwd, hx, hz);
        else { snap_cardinal(fwd, hx, hz); found = true; }
        if (found) {
            d.act      = MineAct::DescendTo;
            d.urgency  = mine_urg::MINE;
            d.target_y = target_y;
            d.dir_x    = static_cast<float>(hx);
            d.dir_z    = static_cast<float>(hz);
            st.at_depth = 0u;
            return d;
        }
        // perceived lava blocks the descent → fall through and branch sideways around it.
    }

    // 4. At / below the band (or blocked descent) → BranchMine a straight, safe tunnel.
    int bx = 0, bz = 0;
    bool bfound;
    if (lm != nullptr) bfound = choose_branch(*lm, fwd, bx, bz);
    else { snap_cardinal(fwd, bx, bz); bfound = true; }
    if (bfound) {
        d.act     = MineAct::BranchMine;
        d.urgency = mine_urg::MINE;
        d.dir_x   = static_cast<float>(bx);
        d.dir_z   = static_cast<float>(bz);
        st.at_depth = 1u;
        return d;
    }

    // 5. Every cardinal is a perceived hazard → retreat up.
    st.returning = 1u;
    d.act      = MineAct::ReturnUp;
    d.urgency  = mine_urg::MINE;
    d.target_y = target_y;
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3

// ── Standing-goal registry (G-12) ─────────────────────────────────────────────────────────────
// Was an `inline constexpr MaintenanceGoal kMineGoals[]` in the header. The item ids inside it are
// now resolved by name at startup, so the array is built on first call instead of at compile time.
// Callers must invoke it AFTER item_ids::resolve(); before that the ids read kUnresolved.
namespace phyriad::voyager {
const MaintenanceGoal* mine_goals() noexcept {
    static const MaintenanceGoal g[] = {
        { MaintainKind::ProcessRaw, mine_item::COAL,     16u, 0u, mine_prio::COAL    },  // smelting fuel buffer
        { MaintainKind::ProcessRaw, mine_item::RAW_IRON,  8u, 0u, mine_prio::IRON    },  // iron for MP-2 gear / MP-5
        { MaintainKind::ProcessRaw, mine_item::DIAMOND,   3u, 0u, mine_prio::DIAMOND },  // top-tier tools / enchant
    };
    return g;
}
}  // namespace phyriad::voyager
