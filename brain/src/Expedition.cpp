// apps/voyager_agent/src/Expedition.cpp
// MP-6 · EXPEDITION decision function. See Expedition.hpp + PHYRIAGER_MP6_EXPLORATION_HANDOFF.
//
// expedition_decide (priority high→low; returns the single act this tick):
//   GATE   — not self-sustaining (food / gear / base / health) → None (yield to the real loops).
//   (1)    — an in-flight directed target (ApproachStructure / MarkAndReturn): keep walking there
//            until arrived (commit across ticks, don't re-roll). On arrival at a structure → LOOT it
//            + pin it visited; then set up MarkAndReturn home (if a base is remembered) or clear.
//   (2)    — a NEW non-visited structure in reach (a remembered Structure landmark, else a SEEN
//            structure-signal entity e.g. a villager → a village) → ApproachStructure toward it.
//   (3)    — SeekBiome: nothing specific → DISCOVER ground. Reuse ExploreDrive's rotating compass for
//            the heading + stall/re-pick, project the leg to long range (in a wanted biome → a short
//            local sweep; else a long leg to find one).
//
// Honest (master-plan §0): reads ONLY `p` (HUD + biome + SEEN entities) and `st.places` (durably
// remembered, actually-perceived landmarks). No map reveal. Zero heap (D-2), noexcept (D-7),
// fixed-cap loops (D-4).
#include "voyager/Expedition.hpp"

#include <cmath>
#include <cstring>   // std::memcpy / std::strstr (zero-alloc biome substring match)

namespace phyriad::voyager {

namespace sh = phyriad::voyager::shm;

namespace {

inline bool reached(const sh::RawPerception& p, float tx, float tz, float r) noexcept {
    const float dx = p.px - tx, dz = p.pz - tz;
    return dx * dx + dz * dz <= r * r;
}

// Self-sustaining = the agent can keep itself alive unaided: well-fed (hunger bar high AND a food
// reserve in inventory), geared (a pickaxe to mine + a sword to defend), based (a bed = a home
// anchor), and healthy. The arbiter ALSO gates expedition by urgency; this is the module's OWN honest
// "is it safe to go wandering?" — so it yields even before the arbiter weighs in (handoff gate c).
inline bool is_self_sustaining(const sh::RawPerception& p) noexcept {
    using namespace expedition_th;
    const std::int32_t caps = p.vitals.caps;
    const bool food_ok = (p.food >= kFoodSatisfied) && ((caps & sh::caps::FOOD) != 0);
    const bool gear_ok = ((caps & sh::caps::PICKAXE) != 0) && ((caps & sh::caps::SWORD) != 0);
    const bool base_ok = (caps & sh::caps::BED) != 0;
    const bool healthy = p.health >= kHealthSatisfied;
    return food_ok && gear_ok && base_ok && healthy;
}

// Is the CURRENT biome one the agent wants? (Honest: only p.biome is known — a player's F3 screen.)
// p.biome is a fixed char[24] that may not be NUL-terminated; copy + terminate before strstr.
inline bool in_wanted_biome(const sh::RawPerception& p, const ExpeditionState& st) noexcept {
    if (st.wanted_biomes == nullptr || st.n_wanted == 0u) return false;
    char b[sizeof(p.biome) + 1];
    std::memcpy(b, p.biome, sizeof(p.biome));
    b[sizeof(p.biome)] = '\0';
    for (std::uint16_t i = 0; i < st.n_wanted; ++i) {
        const char* w = st.wanted_biomes[i];
        if (w != nullptr && w[0] != '\0' && std::strstr(b, w) != nullptr) return true;
    }
    return false;
}

inline bool is_visited(const ExpeditionState& st, std::int32_t x, std::int32_t z) noexcept {
    const std::int32_t r = expedition_th::kVisitRadius;
    for (int i = 0; i < st.n_visited; ++i) {
        const std::int32_t ddx = st.vis_x[i] - x, ddz = st.vis_z[i] - z;
        if (ddx >= -r && ddx <= r && ddz >= -r && ddz <= r) return true;
    }
    return false;
}

inline void mark_visited(ExpeditionState& st, std::int32_t x, std::int32_t z) noexcept {
    if (is_visited(st, x, z)) return;
    if (st.n_visited < ExpeditionState::kVisitedCap) {
        st.vis_x[st.n_visited] = x;
        st.vis_z[st.n_visited] = z;
        ++st.n_visited;
    } else {                                  // full → evict the oldest (ring)
        st.vis_x[st.vis_head] = x;
        st.vis_z[st.vis_head] = z;
        st.vis_head = (st.vis_head + 1) % ExpeditionState::kVisitedCap;
    }
}

struct Hit { bool found; float x, z; std::int32_t bx, bz; };

inline std::int32_t round_i(float v) noexcept { return static_cast<std::int32_t>(std::lround(v)); }

// Find a NON-VISITED structure to head for: a durably-remembered Structure landmark first (honest
// recall), else a structure-signal entity in view (e.g. a villager → a village). Zero-alloc scans.
inline Hit find_structure(const sh::RawPerception& p, const ExpeditionState& st) noexcept {
    using namespace expedition_th;
    // 1) recalled Structure landmark (LandmarkMemory; non-CONSUMED, nearest within render range).
    if (st.places != nullptr) {
        const int idx = st.places->nearest(LmKind::Structure, p.px, p.py, p.pz, kStructRecall);
        if (idx >= 0) {
            const Landmark& lm = st.places->at(idx);
            if (!is_visited(st, lm.x, lm.z))
                return { true, static_cast<float>(lm.x), static_cast<float>(lm.z), lm.x, lm.z };
        }
    }
    // 2) a structure-signal entity (config-gated; 0 = disabled so a cow is never read as a village).
    if (st.structure_ent_cat != 0u) {
        bool  found = false;
        float bestd = 0.0f, bx = 0.0f, bz = 0.0f;
        const int n = (p.entity_count < sh::RawPerception::kMaxEnt)
                          ? p.entity_count : sh::RawPerception::kMaxEnt;
        for (int i = 0; i < n; ++i) {
            const auto& e = p.entities[i];
            if (e.cat != st.structure_ent_cat) continue;
            const float wx = p.px + e.dx, wz = p.pz + e.dz;
            if (is_visited(st, round_i(wx), round_i(wz))) continue;
            const float d2 = e.dx * e.dx + e.dz * e.dz;     // nearest seen signal
            if (!found || d2 < bestd) { found = true; bestd = d2; bx = wx; bz = wz; }
        }
        if (found) return { true, bx, bz, round_i(bx), round_i(bz) };
    }
    return { false, 0.0f, 0.0f, 0, 0 };
}

// The home base to return to after looting: nearest remembered Base (else Bed) landmark.
inline Hit find_home(const sh::RawPerception& p, const ExpeditionState& st) noexcept {
    using namespace expedition_th;
    if (st.places == nullptr) return { false, 0.0f, 0.0f, 0, 0 };
    int idx = st.places->nearest(LmKind::Base, p.px, p.py, p.pz, kHomeRecall);
    if (idx < 0) idx = st.places->nearest(LmKind::Bed, p.px, p.py, p.pz, kHomeRecall);
    if (idx < 0) return { false, 0.0f, 0.0f, 0, 0 };
    const Landmark& lm = st.places->at(idx);
    return { true, static_cast<float>(lm.x), static_cast<float>(lm.z), lm.x, lm.z };
}

} // namespace

const char* expedition_act_name(ExpeditionAct a) noexcept {
    switch (a) {
        case ExpeditionAct::SeekBiome:         return "seek_biome";
        case ExpeditionAct::ApproachStructure: return "approach_structure";
        case ExpeditionAct::LootStructure:     return "loot_structure";
        case ExpeditionAct::MarkAndReturn:     return "mark_and_return";
        default:                               return "none";
    }
}

ExpeditionDecision expedition_decide(const sh::RawPerception& p, ExpeditionState& st) noexcept {
    using namespace expedition_th;
    ExpeditionDecision d;   // default: None, urgency 0

    // ── GATE: only fill genuinely SAFE time. Not self-sustaining → yield to the real loops (None).
    if (!is_self_sustaining(p)) return d;

    // ── (1) Continue an in-flight directed target. Committing across ticks keeps the agent walking
    //        to it instead of re-rolling its heading every tick.
    if (st.has_target) {
        if (!reached(p, st.tx, st.tz, kArrive)) {
            d.act = st.phase; d.tx = st.tx; d.tz = st.tz;
            d.urgency = expedition_urg::EXPEDITION;
            return d;
        }
        if (st.phase == ExpeditionAct::ApproachStructure) {
            // Arrived AT the structure → LOOT it (the brain's honest chest interaction takes from an
            // OPENED container only) and pin it visited so it is not re-approached (gate d).
            mark_visited(st, round_i(st.tx), round_i(st.tz));
            d.act = ExpeditionAct::LootStructure; d.tx = st.tx; d.tz = st.tz;
            d.urgency = expedition_urg::EXPEDITION;
            // Next: MarkAndReturn home (if a base is remembered), else clear and resume seeking.
            const Hit home = find_home(p, st);
            if (home.found) {
                st.phase = ExpeditionAct::MarkAndReturn; st.has_target = true;
                st.tx = home.x; st.tz = home.z;
            } else {
                st.phase = ExpeditionAct::None; st.has_target = false;
            }
            return d;
        }
        // phase == MarkAndReturn and we're home → clear; fall through to a fresh decision below.
        st.phase = ExpeditionAct::None; st.has_target = false;
    }

    // ── (2) A new structure in reach (recalled landmark / a seen villager) → ApproachStructure.
    const Hit s = find_structure(p, st);
    if (s.found) {
        st.phase = ExpeditionAct::ApproachStructure; st.has_target = true;
        st.tx = s.x; st.tz = s.z;
        d.act = ExpeditionAct::ApproachStructure; d.tx = s.x; d.tz = s.z;
        d.urgency = expedition_urg::EXPEDITION;
        return d;
    }

    // ── (3) SeekBiome — DISCOVER ground. Reuse ExploreDrive's rotating compass + stall/re-pick for
    //        the heading, then project the leg to long range (Expedition is the LONG-range layer
    //        ABOVE the local explorer). Already in a wanted biome → a short local sweep (structures
    //        are likely near); else a long leg to find one. Honest: a heading, never a known biome.
    const ExploreGoal eg = explore_decide(p, st.seek);
    const float dist = in_wanted_biome(p, st) ? kLocalSeek : kSeekFar;
    const float dx = eg.x - p.px, dz = eg.z - p.pz;
    const float len = std::sqrt(dx * dx + dz * dz);
    if (len > 1e-3f) { const float scale = dist / len; d.tx = p.px + dx * scale; d.tz = p.pz + dz * scale; }
    else             { d.tx = eg.x; d.tz = eg.z; }
    d.act = ExpeditionAct::SeekBiome;
    d.urgency = expedition_urg::EXPEDITION;
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
