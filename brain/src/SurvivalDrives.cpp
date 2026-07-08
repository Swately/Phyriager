// apps/voyager_agent/src/SurvivalDrives.cpp
// DRIVE-CORE (PHYRIAGER_SURVIVAL_DRIVES §2) — Air / Footing / Exit / Rest decision functions.
// See SurvivalDrives.hpp + PHYRIAGER_SURVIVAL_DRIVES_IMPLEMENTATION_STRATEGIES.md §2.
//
// Each function is pure, noexcept, zero-alloc (D-2), with fixed-cap loops (D-4). The
// implementations read ONLY perceived state — vitals HUD, p.in_water, and the LoS-culled
// localmap — never omniscient world data (D-13 honesty). UNKNOWN cells (localmap byte 0)
// are NEVER treated as hazards or as safe ground: we act only on what we perceive.
//
// air_decide:   urgency = URG_AIR × (1 − air/300), graded monotone while submerged.
// footing_decide: scans kDropDepth cells below the next forward step; vetos if all perceived
//               cells there are void (no safe landing) and at least one is actually seen.
// exit_decide:  deep (py < kDeepY) + no walkable cells perceived above → latch until sky visible.
// rest_decide:  night (is_day==0) + bed known/held → URG_SLEEP (no hysteresis needed).
#include "voyager/SurvivalDrives.hpp"

#include <cmath>
#include <cstddef>

namespace phyriad::voyager {

namespace sh  = phyriad::voyager::shm;
namespace bk  = phyriad::voyager::shm::block;
namespace lmc = phyriad::voyager::shm::localmap;

namespace {

// ── Shared geometry helpers ────────────────────────────────────────────────────────────────

constexpr float kPi      = 3.14159265358979323846f;
constexpr float kDeg2Rad = kPi / 180.0f;

// Snap a yaw bearing to the dominant cardinal axis step (dx, dz ∈ {-1, 0, 1}).
// Used by footing_decide to pick the next-forward localmap cell.
inline void dominant_cardinal(float yaw_deg, int& dx_out, int& dz_out) noexcept {
    const float ry = yaw_deg * kDeg2Rad;
    const float fx = -std::sin(ry);   // world +X component of look
    const float fz =  std::cos(ry);   // world +Z component of look
    if (std::fabs(fx) >= std::fabs(fz)) {
        dx_out = (fx >= 0.f) ? 1 : -1;
        dz_out = 0;
    } else {
        dx_out = 0;
        dz_out = (fz >= 0.f) ? 1 : -1;
    }
}

// Safe-floor test for a localmap cell byte.
// A cell provides safe landing if:
//   – byte != 0 (i.e., it was perceived — not UNKNOWN or unpopulated air)
//   – its category is not LAVA and not WATER (those aren't safe landings)
// Note: byte == kWalkable (0x80, cat=AIR but walkable=true) means there IS a solid floor at
//   this cell's y-level (the agent can stand here) → also safe. That case has cat=0 (AIR),
//   which is != LAVA and != WATER → correctly classified as safe by this predicate.
inline bool is_safe_floor(std::uint8_t b) noexcept {
    if (b == 0u) return false;                   // UNKNOWN or non-perceived air → not safe
    const std::uint8_t cat = b & lmc::kCatMask;
    return cat != bk::LAVA && cat != bk::WATER;  // solid/ore/stone/walkable-air → safe landing
}

// Localmap cell byte at local (lx, ly, lz), or 0 if out of bounds.
inline std::uint8_t cell_at(const sh::LocalMapPayload& m, int lx, int ly, int lz) noexcept {
    constexpr int S = lmc::kSide;
    if (lx < 0 || lx >= S || ly < 0 || ly >= S || lz < 0 || lz >= S) return 0u;
    return m.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
}

} // namespace

// ══════════════════════════════════════════════════════════════════════════════════════════════
// AIR DRIVE
// ══════════════════════════════════════════════════════════════════════════════════════════════

const char* air_act_name(AirAct a) noexcept {
    switch (a) { case AirAct::SurfaceNow: return "surface_now"; default: return "none"; }
}

AirDecision air_decide(const sh::RawPerception& p) noexcept {
    AirDecision d;   // default: None, urgency 0

    // Only fire while actually submerged. A player only loses air (and can drown) in water;
    // on land, air is always full = 300. Honest: p.in_water is proprioceptive (felt).
    if (p.in_water == 0u) return d;

    // Urgency is GRADED: linearly proportional to the air deficit (how much is missing).
    // When air == kFullAir (300, full): urgency = 0 (satisfied).
    // When air == 0 (empty, suffocating): urgency = URG_AIR (95.0) — surface NOW.
    // Monotonically increasing with deficit → each lost bubble raises the urgency.
    const std::int32_t air = p.vitals.air;
    if (air >= air_th::kFullAir) return d;  // full air → no concern

    // Clamp air to [0, kFullAir] to guard against mod-side edge cases.
    const float deficit =
        (air <= 0)
            ? 1.0f
            : 1.0f - static_cast<float>(air) / static_cast<float>(air_th::kFullAir);
    d.urgency = air_urg::AIR * deficit;
    d.act     = AirAct::SurfaceNow;
    // Direction: up (dir_y = +1.0). If the supervisor has the localmap, it can refine to
    // "nearest air pocket"; the default straight-up signal is honest and sufficient here.
    // dir_x and dir_z stay 0.0 (straight up is the fastest path to air in almost all cases).
    return d;
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// FOOTING DRIVE
// ══════════════════════════════════════════════════════════════════════════════════════════════

const char* footing_act_name(FootingAct a) noexcept {
    switch (a) { case FootingAct::Backoff: return "backoff"; default: return "none"; }
}

FootingDecision footing_decide(const sh::RawPerception& p,
                               const sh::LocalMapPayload* lm) noexcept {
    FootingDecision d;
    if (lm == nullptr) return d;      // no map → can't perceive the drop → None
    if (p.in_water != 0u) return d;   // swimming → fall physics don't apply → None

    // Forward step cell in local coordinates.
    // The agent occupies local (C, C, C) where C = kRMax = 24.
    constexpr int C = lmc::kRMax;
    int sdx = 0, sdz = 0;
    dominant_cardinal(p.yaw, sdx, sdz);

    // Scan kDropDepth cells BELOW the next forward step.
    // A "safe floor" is any perceived non-LAVA, non-WATER cell (solid or walkable-air).
    // We only veto if:
    //   (a) at least one cell was actually perceived (non-zero) → we can see it's void/dangerous
    //   (b) none of those perceived cells are safe landing spots
    // If all cells are UNKNOWN (byte 0), we cannot confirm a drop → no veto (honest).
    int perceived_total = 0;
    int safe_count      = 0;
    for (int k = 1; k <= footing_th::kDropDepth; ++k) {
        const std::uint8_t b = cell_at(*lm, C + sdx, C - k, C + sdz);
        if (b == 0u) continue;          // UNKNOWN / unpopulated air → skip (can't confirm)
        ++perceived_total;
        if (is_safe_floor(b)) ++safe_count;
    }

    // Only veto if we perceive the fall zone AND none of it is safe landing.
    if (perceived_total > 0 && safe_count == 0) {
        d.act     = FootingAct::Backoff;
        d.urgency = footing_urg::FALL;
        // Backoff direction: retreat from the edge (opposite of the dangerous step).
        d.dir_x = -static_cast<float>(sdx);
        d.dir_z = -static_cast<float>(sdz);
    }
    return d;
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// EXIT DRIVE
// ══════════════════════════════════════════════════════════════════════════════════════════════

const char* exit_act_name(ExitAct a) noexcept {
    switch (a) { case ExitAct::MaintainExit: return "maintain_exit"; default: return "none"; }
}

ExitDecision exit_decide(const sh::RawPerception& p, const sh::LocalMapPayload* lm,
                         ExitState& st) noexcept {
    ExitDecision d;

    // Surface: if we can see the sky, we are definitely NOT trapped. Clear latch.
    if (p.vitals.can_see_sky != 0) { st.triggered = false; return d; }

    // Not deep → no strand concern. Only fire below the depth threshold.
    if (p.py >= exit_th::kDeepY) { st.triggered = false; return d; }

    // Check for perceived walkable cells ABOVE the agent in the localmap. Any single
    // walkable cell above us means there is at least a partial exit path we can perceive.
    // HONESTY: UNKNOWN cells (byte 0) never count as exit paths — we only trust what we see.
    if (lm != nullptr) {
        constexpr int C = lmc::kRMax;
        constexpr int S = lmc::kSide;
        const int r = static_cast<int>(lm->active_r);
        int walkable_above = 0;
        // Scan a narrow column above the agent (±2 XZ, full active Y above)
        // Fixed-cap: at most (2*2+1)^2 × active_r = 25 × 24 = 600 cells (D-4).
        for (int ly = C + 1; ly <= C + r && ly < S && walkable_above < exit_th::kMinWalkable; ++ly) {
            for (int lz = C - 2; lz <= C + 2 && walkable_above < exit_th::kMinWalkable; ++lz) {
                for (int lx = C - 2; lx <= C + 2; ++lx) {
                    const std::uint8_t b = cell_at(*lm, lx, ly, lz);
                    if ((b & lmc::kWalkable) != 0u) { ++walkable_above; break; }
                }
            }
        }
        if (walkable_above >= exit_th::kMinWalkable && !st.triggered) {
            // We can see a walkable path above and haven't latched yet → no concern.
            return d;
        }
    } else {
        // No localmap: if not yet triggered, be conservative (don't fire).
        if (!st.triggered) return d;
    }

    // Deep + no perceived exit route (or latch already set). Signal: go up.
    st.triggered = true;
    d.act        = ExitAct::MaintainExit;
    d.urgency    = exit_urg::EXIT;
    d.dir_y      = 1.0f;   // up: the supervisor dispatches the dig-nav ascent
    return d;
}

// ══════════════════════════════════════════════════════════════════════════════════════════════
// REST DRIVE
// ══════════════════════════════════════════════════════════════════════════════════════════════

const char* rest_act_name(RestAct a) noexcept {
    switch (a) { case RestAct::Sleep: return "sleep"; default: return "none"; }
}

RestDecision rest_decide(const sh::RawPerception& p, bool bedKnown) noexcept {
    RestDecision d;

    // is_day == 0 means confirmed NIGHT (the mod gates this on sky/clock visibility).
    // is_day == 1 → day; is_day == -1 → unknown (underground without clock) → None.
    // We never fire in the unknown case: honest, a player underground without a clock cannot
    // know it is night, and sleeping at the wrong time (day) would fail anyway.
    if (p.vitals.is_day != 0) return d;

    // Bed must be known (place-book gives bedKnown=true) OR the agent currently has a bed
    // item in inventory/caps (caps::BED). Both are honest: the agent knows what it owns.
    const bool has_bed = bedKnown || ((p.vitals.caps & sh::caps::BED) != 0);
    if (!has_bed) return d;

    d.act     = RestAct::Sleep;
    d.urgency = rest_urg::SLEEP;
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
