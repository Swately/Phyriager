// apps/voyager_agent/src/VisionLight.cpp
// DRIVE-LIGHT (§1) — Vision/Light instinct. See VisionLight.hpp.
//
// vision_light_decide (priority / logic):
//   1. Compute urgency from vitals.light_level (perceived, never omniscient):
//        light ≤ kBlindThresh (≤4) → URG_BLIND (55) — darkness vetoes work
//        light 5..kDimThresh  (7)  → URG_DARK  (30) — dim, mobs can spawn
//        light ≥ kSafeFloor   (8)  → urgency 0, act None (satisfied)
//      Above-ground daylight shortcut: vitals.can_see_sky && vitals.is_day → urgency 0.
//      Anti-thrash: if commit counter is live, keep the stored act for this many ticks.
//
//   2. Act = PlaceTorch IF a torch is in the hotbar (scan inv[0..8] for torch item_id).
//      Target cell: the agent's feet position (floor adjacent below, or beside them).
//      Support face: the solid perceived floor below the target cell.
//      Spacing gate: if the target cell is within kMinSpacing (Chebyshev XZ) of the last
//      torch placed, offset 2 blocks forward (yaw direction) instead.
//
//   3. Act = SeekLight IF no torch held but a localmap is available AND a brighter cell is
//      reachable within the map. Otherwise act = None (urgency stays → obtain/maintenance).
//
// Honesty (D-13): reads ONLY p.vitals.light_level, p.vitals.can_see_sky, p.vitals.is_day,
//                  p.px/py/pz, p.yaw, p.inv[]; and lm->cell[]/light[] for support/seek.
//                  Never omniscient.
#include "voyager/VisionLight.hpp"

#include <cmath>
#include <cstring>

namespace phyriad::voyager {

namespace sh  = phyriad::voyager::shm;
namespace lmc = phyriad::voyager::shm::localmap;
namespace bk  = phyriad::voyager::shm::block;

namespace {

// ── Constants ─────────────────────────────────────────────────────────────────────────────────
constexpr std::uint16_t kTorchId = 1311u;   // item_table_26.1.2.json "torch"
constexpr float kPi = 3.14159265358979323846f;

// ── Helpers ───────────────────────────────────────────────────────────────────────────────────
// Scan hotbar (inv[0..8], slot-indexed) for a torch. Returns (0x80 | slot) or 0.
std::uint8_t find_torch_slot(const sh::RawPerception& p) noexcept {
    constexpr int kHotbar = (sh::RawPerception::kMaxInv < 9) ? sh::RawPerception::kMaxInv : 9;
    for (int i = 0; i < kHotbar; ++i)
        if (p.inv[i].item_id == kTorchId && p.inv[i].count > 0u)
            return static_cast<std::uint8_t>(0x80u | static_cast<std::uint8_t>(i));
    return 0u;
}

// MC forward direction: (-sin(yaw), cos(yaw)) in world XZ.
inline float fwd_x(float yaw_deg) noexcept { return -std::sin(yaw_deg * kPi / 180.0f); }
inline float fwd_z(float yaw_deg) noexcept {  return  std::cos(yaw_deg * kPi / 180.0f); }

// Chebyshev XZ distance.
inline int cheb(float px, float pz, std::int32_t tx, std::int32_t tz) noexcept {
    int dx = static_cast<int>(px) - tx; if (dx < 0) dx = -dx;
    int dz = static_cast<int>(pz) - tz; if (dz < 0) dz = -dz;
    return dx > dz ? dx : dz;
}

// Simple yaw/pitch from dx,dy,dz offset (world direction, from agent eye toward target face).
// MC pitch convention: 0=horizon, +90=straight down, -90=straight up.
void aim_at_offset(float dx, float dy, float dz, float& yaw, float& pitch) noexcept {
    const float horiz = std::sqrtf(dx*dx + dz*dz);
    yaw = std::atan2f(-dx, dz) * (180.0f / kPi);
    if (horiz > 0.001f) {
        // atan2(-dy, horiz): dy<0 (target below eye) → positive arg → positive pitch (look down).
        pitch = std::atan2f(-dy, horiz) * (180.0f / kPi);
    } else if (dy < 0.f) {
        pitch = 90.0f;    // directly below: look straight down
    } else if (dy > 0.f) {
        pitch = -90.0f;   // directly above: look straight up
    } else {
        pitch = 0.0f;
    }
}

// Localmap helpers.
inline bool lm_in_bounds(int lx, int ly, int lz) noexcept {
    return lx >= 0 && lx < lmc::kSide && ly >= 0 && ly < lmc::kSide && lz >= 0 && lz < lmc::kSide;
}
inline int  lm_idx(int lx, int ly, int lz) noexcept {
    return (ly * lmc::kSide + lz) * lmc::kSide + lx;
}
inline std::uint8_t lm_raw(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    if (!lm_in_bounds(lx, ly, lz)) return 0u;
    return m.cell[lm_idx(lx, ly, lz)];
}
inline bool lm_is_solid(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    const std::uint8_t r = lm_raw(m, lx, ly, lz);
    if (r == 0u) return false;
    const std::uint8_t cat = r & lmc::kCatMask;
    return cat != bk::AIR && cat != bk::WATER && cat != bk::LAVA && cat != bk::PLANT
        && (r & lmc::kWalkable) == 0u;
}
inline bool lm_is_air(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    const std::uint8_t r = lm_raw(m, lx, ly, lz);
    if (r == 0u) return false;   // UNKNOWN → not usable
    const std::uint8_t cat = r & lmc::kCatMask;
    return cat == bk::AIR || (r & lmc::kWalkable) != 0u;
}

// ── torch placement ───────────────────────────────────────────────────────────────────────────
// Find the best cell to place a torch and fill LightDecision fields.
// Tries: (1) at agent feet (floor as support), (2) wall ahead.
// Returns true if a valid placement was found.
bool find_torch_placement(const sh::RawPerception& p, const sh::LocalMapPayload* lm,
                          LightDecision& d) noexcept {
    const float px = p.px, py = p.py, pz = p.pz, yaw = p.yaw;
    const int wx = static_cast<int>(px);
    const int wy = static_cast<int>(py);
    const int wz = static_cast<int>(pz);

    if (lm) {
        const int ox = lm->origin_x, oy = lm->origin_y, oz = lm->origin_z;

        // Option 1: place at agent's feet (wx, wy, wz) — support face = block below (wy-1).
        {
            const int lx = wx - ox, ly = wy - oy, lz = wz - oz;
            const int flx = lx, fly = ly - 1, flz = lz;   // floor below
            if (lm_in_bounds(lx, ly, lz) && lm_in_bounds(flx, fly, flz)
                && lm_is_air(*lm, lx, ly, lz)
                && lm_is_solid(*lm, flx, fly, flz)) {
                d.cx = wx; d.cy = wy; d.cz = wz;
                // Aim at the top face of the block below (px, py-0.5, pz) from eye (py+1.6)
                aim_at_offset(wx + 0.5f - px, wy - 0.5f - (py + 1.6f), wz + 0.5f - pz,
                              d.yaw, d.pitch);
                return true;
            }
        }

        // Option 2: place at the wall ahead (1 block in yaw direction) — support = wall face.
        {
            const float fdx = fwd_x(yaw), fdz = fwd_z(yaw);
            const int awx = wx + static_cast<int>(std::roundf(fdx));
            const int awz = wz + static_cast<int>(std::roundf(fdz));
            const int lx = awx - ox, ly = wy - oy, lz = awz - oz;
            // Check the cell immediately beside the agent in yaw direction is solid (wall).
            if (lm_in_bounds(lx, ly, lz) && lm_is_solid(*lm, lx, ly, lz)) {
                // Place adjacent to the wall face: the block between agent and wall is air already.
                // Target cell = agent's cell; support face = the wall block.
                d.cx = wx; d.cy = wy; d.cz = wz;
                aim_at_offset(awx + 0.5f - px, wy + 0.5f - (py + 1.6f), awz + 0.5f - pz,
                              d.yaw, d.pitch);
                return true;
            }
        }
    }

    // Fallback when no localmap: place at feet, aim straight down.
    d.cx = wx; d.cy = wy; d.cz = wz;
    d.yaw   = p.yaw;
    d.pitch = 90.0f;   // look down at the floor
    return true;       // caller still emits the act; mod gates on onGround + face check
}

// ── SeekLight via localmap light[] ───────────────────────────────────────────────────────────
// Find the nearest WALKABLE cell in the localmap with a higher light level than the agent.
// Returns false if none found.
bool seek_bright_cell(const sh::RawPerception& p, const sh::LocalMapPayload& lm,
                      LightDecision& d) noexcept {
    const int ox = lm.origin_x, oy = lm.origin_y, oz = lm.origin_z;
    const int alx = static_cast<int>(p.px) - ox;
    const int aly = static_cast<int>(p.py) - oy;
    const int alz = static_cast<int>(p.pz) - oz;
    if (!lm_in_bounds(alx, aly, alz)) return false;
    const std::uint8_t my_light = lm.light[lm_idx(alx, aly, alz)];

    // Scan a limited neighbourhood (kRMax radius would be too large; use 8 blocks).
    constexpr int kScan = 8;
    int best_light = static_cast<int>(my_light);
    int best_lx = -1, best_ly = -1, best_lz = -1;
    for (int dy = -kScan; dy <= kScan; ++dy)
    for (int dz = -kScan; dz <= kScan; ++dz)
    for (int dx = -kScan; dx <= kScan; ++dx) {
        const int lx = alx + dx, ly = aly + dy, lz = alz + dz;
        if (!lm_in_bounds(lx, ly, lz)) continue;
        const std::uint8_t r = lm.cell[lm_idx(lx, ly, lz)];
        if ((r & lmc::kWalkable) == 0u) continue;  // only walkable cells (safe to nav to)
        const int L = static_cast<int>(lm.light[lm_idx(lx, ly, lz)]);
        if (L > best_light) { best_light = L; best_lx = lx; best_ly = ly; best_lz = lz; }
    }
    if (best_lx < 0) return false;
    d.cx = ox + best_lx; d.cy = oy + best_ly; d.cz = oz + best_lz;
    aim_at_offset(static_cast<float>(d.cx) + 0.5f - p.px,
                  static_cast<float>(d.cy) - (p.py + 1.6f),
                  static_cast<float>(d.cz) + 0.5f - p.pz,
                  d.yaw, d.pitch);
    return true;
}

}  // namespace

// ── vision_light_decide ───────────────────────────────────────────────────────────────────────
LightDecision vision_light_decide(const sh::RawPerception& p,
                                   const sh::LocalMapPayload* lm,
                                   LightState& st) noexcept {
    using namespace light_th;
    LightDecision d;

    // ── 1. Sensor: perceived light level ────────────────────────────────────────────────────
    const std::int32_t lv = p.vitals.light_level;

    // Short-circuit: above ground in daylight (full sunlight, open sky) → fully satisfied.
    if (p.vitals.can_see_sky != 0 && p.vitals.is_day != 0 && lv >= kSafeFloor) {
        st.commit = 0u; st.seek_dwell = 0u; st.seek_backoff = 0u;
        return d;   // act=None, urgency=0
    }

    // Compute urgency from light level.
    float urgency = 0.f;
    if (lv <= kBlindThresh)      urgency = light_urg::BLIND;
    else if (lv <= kDimThresh)   urgency = light_urg::DARK;
    else                         urgency = 0.f;   // kSafeFloor..15 → satisfied

    if (urgency == 0.f) { st.commit = 0u; st.seek_dwell = 0u; st.seek_backoff = 0u; return d; }   // satisfied

    d.urgency = urgency;

    // ── 2. Anti-thrash commit ────────────────────────────────────────────────────────────────
    // If the commit counter is live (we started placing/seeking), keep the current act type.
    // The counter is decremented after we fill the decision below.

    // ── 3. Find a torch slot ────────────────────────────────────────────────────────────────
    const std::uint8_t tslot = find_torch_slot(p);

    if (tslot != 0u) {
        // ── 3a. Spacing gate: don't place adjacent to the last torch ────────────────────────
        bool too_close = false;
        if (st.has_last) {
            const int dist = cheb(p.px, p.pz, st.last_torch_x, st.last_torch_z);
            too_close = (dist < kMinSpacing);
        }

        if (!too_close) {
            // ── 3b. PlaceTorch ───────────────────────────────────────────────────────────────
            d.act        = LightAct::PlaceTorch;
            d.torch_slot = tslot;
            find_torch_placement(p, lm, d);
            // Update spacing / commit state.
            st.last_torch_x = d.cx;
            st.last_torch_z = d.cz;
            st.has_last      = true;
            st.commit        = kCommitTicks;
            std::strncpy(d.say,
                lv <= kBlindThresh ? "place torch — too dark to work" : "place torch — dim area",
                sizeof(d.say) - 1u);
        } else {
            // Too close to last torch: hold the urgency (maintenance will restock later)
            // but suppress the act so we don't stack torches.
            d.act = LightAct::None;
            std::strncpy(d.say, "dark but last torch nearby", sizeof(d.say) - 1u);
        }
    } else {
        // ── 3c. No torch in hotbar ────────────────────────────────────────────────────────
        // Urgency stays (maintenance/obtain will acquire more torches). SeekLight (walk toward a
        // brighter cell) is a WEAK, NON-TERMINATING action here: with no torch the light need can't
        // actually be satisfied by wandering, so left unchecked it STARVES the obtain goal — yet the
        // obtain IS the actionable path to light (gather wood → craft torches). A DWELL/BACKOFF duty-
        // cycle bounds it: seek for up to kSeekDwellMax ticks, then yield the wheel to obtain for
        // kSeekBackoff ticks (act=None → the brain's which==3 branch defers to the obtain), then retry.
        // Difficulty-agnostic; PlaceTorch is unaffected — once torches exist it terminates the need.
        if (st.seek_backoff > 0u) {
            --st.seek_backoff;
            d.act = LightAct::None;   // yielding this window → obtain gathers / crafts torches
            std::strncpy(d.say, "need torches (obtain) — yielding", sizeof(d.say) - 1u);
        } else if (lm != nullptr && seek_bright_cell(p, *lm, d)) {
            d.act = LightAct::SeekLight;
            std::strncpy(d.say, "seek brighter area (no torch)", sizeof(d.say) - 1u);
            if (++st.seek_dwell >= light_th::kSeekDwellMax) {   // dwelled long enough → back off
                st.seek_dwell   = 0u;
                st.seek_backoff = light_th::kSeekBackoff;
            }
        } else {
            d.act = LightAct::None;   // defer — maintain urgency so obtain acts
            std::strncpy(d.say, "need torches (obtain)", sizeof(d.say) - 1u);
        }
    }

    // Tick down the commit counter.
    if (st.commit > 0u) --st.commit;

    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
