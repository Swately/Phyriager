// apps/voyager_agent/src/SurvivalVitals.cpp
// SURVIVAL · VITALS decision function. See SurvivalVitals.hpp + PHYRIAGER_SURVIVAL_MASTER_PLAN §3.
//
// Priority high→low (return the single highest-urgency act this tick):
//   1. Fire / lava  — vitals.on_fire OR a vision ray hits the LAVA category within kLavaAhead →
//                     FleeTo AWAY (toward water if a water ray/entity is SEEN, else opposite the
//                     hazard bearing, else straight forward out of it). urgency=FIRE, threat=Lava.
//   2. Low health   — health <= kLowHealth: prefer Eat (food < kRegenFood + food in hotbar → full
//                     hunger enables regen, the real fix); else FleeTo away from seen hostiles
//                     (else forward). urgency=LOW_HEALTH, threat=LowHealth.
//   3. Hunger       — food <= kEatBelow + food in hotbar → Eat (CRIT if food <= kStarving);
//                     hysteresis keeps eating until food >= kEatUntil (no thrash). No food in the
//                     hotbar → SeekFood (low urgency; the planner routes to hunt/harvest).
//   4. None.
//
// Honest (master-plan §0): reads ONLY `p` — the player's HUD, own inventory, and SEEN vision rays /
// entities. No world scan, no mob radar. Zero heap (D-2), noexcept (D-7), fixed-cap loops (D-4).
#include "voyager/SurvivalVitals.hpp"

#include <cmath>

namespace phyriad::voyager {

namespace sh = phyriad::voyager::shm;
namespace bk = phyriad::voyager::shm::block;

namespace {

constexpr float kPi      = 3.14159265358979323846f;
constexpr float kDeg2Rad = kPi / 180.0f;

struct Vec2 { float x, z; };

// MC forward unit vector for a yaw in degrees: (-sin, cos) in world XZ (matches ReflexHolon).
inline Vec2 yaw_dir(float yaw_deg) noexcept {
    const float r = yaw_deg * kDeg2Rad;
    return { -std::sin(r), std::cos(r) };
}

// Membership: is `id` in the caller's edible set? (id 0 = empty slot → never food.)
inline bool is_food(std::uint16_t id, const VitalsState& st) noexcept {
    if (id == 0u || st.food_ids == nullptr) return false;
    for (std::uint16_t i = 0u; i < st.n_food; ++i)
        if (st.food_ids[i] == id) return true;
    return false;
}

// Scan the HOTBAR (inv[0..8], slot-indexed, empties = id 0) for the first edible item. Returns the
// hotbar slot (0..8) or 0xFF if none. inv[] is slot-indexed (NOT packed), so iterate slots directly
// and let item_id==0 mean empty (do NOT gate on inv_count).
inline std::uint8_t find_food_slot(const sh::RawPerception& p, const VitalsState& st) noexcept {
    constexpr int kHotbar = (sh::RawPerception::kMaxInv < 9) ? sh::RawPerception::kMaxInv : 9;
    for (int i = 0; i < kHotbar; ++i)
        if (is_food(p.inv[i].item_id, st)) return static_cast<std::uint8_t>(i);
    return 0xFFu;
}

// Horizontal yaw offset (degrees) for vision column c in [0, kVisCols): centre column → 0°.
inline float col_yaw_offset(int c) noexcept {
    constexpr int   N    = sh::RawPerception::kVisCols;          // v4: 21
    constexpr float span = 2.0f * sh::RawPerception::kVisHalfH;  // 110° (kVisHalfH unchanged)
    if constexpr (N <= 1) return 0.0f;
    return -sh::RawPerception::kVisHalfH
         + static_cast<float>(c) * (span / static_cast<float>(N - 1));
}

// Closest vision ray hitting block category `cat` within maxDist. On success fills `out_dir`
// (world-XZ unit vector toward the hit) + `out_dist`. Honest: vision rays are SEEN (LoS) only.
bool nearest_ray_cat(const sh::RawPerception& p, std::uint16_t cat, float maxDist,
                     Vec2& out_dir, float& out_dist) noexcept {
    bool  found = false;
    float best  = maxDist;
    for (int i = 0; i < sh::RawPerception::kVisRays; ++i) {
        const sh::RawPerception::VisRay& ray = p.vision[i];
        if (ray.cat != cat || ray.dist > maxDist) continue;
        if (found && ray.dist >= best) continue;
        const int   col  = i % sh::RawPerception::kVisCols;
        const float ryaw = p.yaw + col_yaw_offset(col);
        out_dir  = yaw_dir(ryaw);
        out_dist = ray.dist;
        best     = ray.dist;
        found    = true;
    }
    return found;
}

// Unit direction toward the nearest SEEN entity of category `cat`. Honest: entities[] are SEEN
// (FOV + line-of-sight + lit) only. Returns false if none / degenerate.
bool nearest_entity_dir(const sh::RawPerception& p, std::uint16_t cat, Vec2& out_dir) noexcept {
    bool  found = false;
    float best2 = 0.0f;
    Vec2  bestd{ 0.0f, 0.0f };
    const int n = (p.entity_count < sh::RawPerception::kMaxEnt) ? p.entity_count
                                                                : sh::RawPerception::kMaxEnt;
    for (int i = 0; i < n; ++i) {
        if (p.entities[i].cat != cat) continue;
        const float dx = p.entities[i].dx, dz = p.entities[i].dz;
        const float d2 = dx * dx + dz * dz;
        if (d2 <= 1e-6f) continue;
        if (!found || d2 < best2) { best2 = d2; bestd = { dx, dz }; found = true; }
    }
    if (!found) return false;
    const float inv = 1.0f / std::sqrt(best2);
    out_dir = { bestd.x * inv, bestd.z * inv };
    return true;
}

// Aggregate unit direction TOWARD all seen hostiles/creepers (flee = negate). Sum of per-mob unit
// vectors, then renormalise: mobs on opposite sides cancel → no clear flee direction (returns false,
// caller falls back to forward). Honest: SEEN entities only.
bool seen_hostiles_dir(const sh::RawPerception& p, Vec2& out_dir) noexcept {
    float sx = 0.0f, sz = 0.0f;
    bool  any = false;
    const int n = (p.entity_count < sh::RawPerception::kMaxEnt) ? p.entity_count
                                                                : sh::RawPerception::kMaxEnt;
    for (int i = 0; i < n; ++i) {
        const std::uint16_t c = p.entities[i].cat;
        if (c != sh::ent::HOSTILE && c != sh::ent::CREEPER) continue;
        const float dx = p.entities[i].dx, dz = p.entities[i].dz;
        const float d2 = dx * dx + dz * dz;
        if (d2 <= 1e-6f) continue;
        const float inv = 1.0f / std::sqrt(d2);
        sx += dx * inv; sz += dz * inv; any = true;
    }
    if (!any) return false;
    const float m2 = sx * sx + sz * sz;
    if (m2 <= 1e-6f) return false;        // cancelled out → no clear bearing
    const float inv = 1.0f / std::sqrt(m2);
    out_dir = { sx * inv, sz * inv };
    return true;
}

// Project a FleeTo target `dist` blocks from the player along `dir` (sign chosen by the caller).
inline void set_flee(VitalsDecision& d, const sh::RawPerception& p, Vec2 dir, float dist) noexcept {
    d.tx = p.px + dir.x * dist;
    d.tz = p.pz + dir.z * dist;
}

} // namespace

VitalsDecision survival_vitals_decide(const sh::RawPerception& p, VitalsState& st) noexcept {
    using namespace vitals_th;
    VitalsDecision d;   // default: None, urgency 0

    // ── 1) Fire / lava — highest priority (escape NOW) ───────────────────────────────────────────
    const bool on_fire = (p.vitals.on_fire != 0);
    Vec2  lava_dir{ 0.0f, 0.0f };
    float lava_dist = 0.0f;
    const bool lava_ahead = nearest_ray_cat(p, bk::LAVA, kLavaAhead, lava_dir, lava_dist);
    if (on_fire || lava_ahead) {
        d.act     = VitalsAct::FleeTo;
        d.urgency = vitals_urg::FIRE;
        d.threat  = Threat::Lava;
        Vec2  wdir{ 0.0f, 0.0f };
        float wdist = 0.0f;
        if (nearest_ray_cat(p, bk::WATER, sh::RawPerception::kRayMax, wdir, wdist)) {
            set_flee(d, p, wdir, kFleeDist);              // toward seen water (douses the fire)
        } else if (nearest_entity_dir(p, sh::ent::WATER, wdir)) {
            set_flee(d, p, wdir, kFleeDist);              // toward a seen water mob's water
        } else if (lava_ahead) {
            set_flee(d, p, { -lava_dir.x, -lava_dir.z }, kFleeDist);  // opposite the lava bearing
        } else {
            set_flee(d, p, yaw_dir(p.yaw), kFleeDist);    // on fire, no bearing → move forward out of it
        }
        return d;
    }

    // ── 2) Low health — disengage / eat-for-regen ────────────────────────────────────────────────
    if (p.health <= kLowHealth) {
        d.urgency = vitals_urg::LOW_HEALTH;
        d.threat  = Threat::LowHealth;
        if (p.food < kRegenFood) {
            const std::uint8_t slot = find_food_slot(p, st);
            if (slot != 0xFFu) {                          // full hunger enables regen — the real fix
                d.act       = VitalsAct::Eat;
                d.food_slot = slot;
                st.eating   = true;                       // keep the hunger latch consistent
                return d;
            }
        }
        // No food (or hunger already topped) → flee to safety: away from seen hostiles, else forward.
        d.act = VitalsAct::FleeTo;
        Vec2 hdir{ 0.0f, 0.0f };
        if (seen_hostiles_dir(p, hdir)) set_flee(d, p, { -hdir.x, -hdir.z }, kFleeDist);
        else                            set_flee(d, p, yaw_dir(p.yaw), kFleeDist);
        return d;
    }

    // ── 3) Hunger — eat with hysteresis, or seek food ────────────────────────────────────────────
    if (st.eating) {
        if (p.food >= kEatUntil) st.eating = false;       // topped up → unlatch (stop eating)
    } else {
        if (p.food <= kEatBelow) st.eating = true;        // dropped low → latch (start eating)
    }
    if (st.eating) {
        const std::uint8_t slot = find_food_slot(p, st);
        if (slot != 0xFFu) {
            d.act       = VitalsAct::Eat;
            d.food_slot = slot;
            d.urgency   = (p.food <= kStarving) ? vitals_urg::HUNGER_CRIT : vitals_urg::HUNGER;
            return d;
        }
        // Latched to eat but nothing edible in the hotbar → let the planner route to food (low urg).
        d.act     = VitalsAct::SeekFood;
        d.urgency = vitals_urg::SEEK_FOOD;
        return d;
    }

    // ── 4) Nothing pressing this tick.
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
