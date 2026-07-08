// apps/voyager_agent/src/Combat.cpp
// SURVIVAL · COMBAT — threat-response decision. See Combat.hpp.
//
// combat_decide: build the HONEST threat list (entities SEEN + sounds HEARD) → pick the single
// most dangerous (creeper imminent ▸ approaching hostile ▸ nearest hostile ▸ heard hostile ▸ far
// creeper) with a few-tick commitment → drive Fight / Flee / Backoff. Zero heap, noexcept
// (D-2/D-7): all working state is a fixed stack array + scalars; sqrt/atan2 only. Honesty (§0):
// we NEVER invent a threat we cannot see or hear — no mob radar, no through-wall tracking.
#include "voyager/Combat.hpp"

#include <cmath>

namespace phyriad::voyager {

namespace {

namespace cb = phyriad::voyager::combat;

constexpr float kPi = 3.14159265358979323846f;

// MC convention: forward = (-sin(yaw), cos(yaw)) → the yaw that faces a horizontal (dx,dz).
inline float yaw_facing(float dx, float dz) noexcept {
    return std::atan2(-dx, dz) * 180.0f / kPi;
}

// Smallest signed angle a−b folded to [-180,180] (degrees).
inline float angle_diff(float a, float b) noexcept {
    float d = a - b;
    while (d > 180.0f)  d -= 360.0f;
    while (d < -180.0f) d += 360.0f;
    return d;
}

// Bounded length of a NUL- or 24-truncated subtitle (no allocation, no <cstring> dependency).
inline int snd_len(const char* s) noexcept {
    int n = 0;
    while (n < 24 && s[n] != '\0') ++n;
    return n;
}

// Case-sensitive substring test over a bounded buffer (the game's subtitles are fixed-case).
// Zero-alloc, fixed loops (D-2/D-4).
inline bool contains(const char* hay, int haylen, const char* needle) noexcept {
    int nl = 0; while (needle[nl] != '\0') ++nl;
    if (nl == 0 || nl > haylen) return false;
    for (int i = 0; i + nl <= haylen; ++i) {
        int j = 0;
        for (; j < nl; ++j) if (hay[i + j] != needle[j]) break;
        if (j == nl) return true;
    }
    return false;
}

// A hostile subtitle → CREEPER (the fuse) / HOSTILE / not a threat. Substrings per the handoff.
enum class SndKind : std::uint8_t { NotThreat, Creeper, Hostile };
inline SndKind classify_sound(const char* text) noexcept {
    const int n = snd_len(text);
    if (n == 0) return SndKind::NotThreat;
    if (contains(text, n, "Creeper") || contains(text, n, "hisses")) return SndKind::Creeper;
    if (contains(text, n, "Zombie")  || contains(text, n, "Skeleton")
     || contains(text, n, "Spider")  || contains(text, n, "groans"))  return SndKind::Hostile;
    return SndKind::NotThreat;
}

// Fine item-table identities (item_table_26.1.2.json "i") of every sword tier — SINGLE SOURCE the
// mod fills inv[].item_id from. item_cat lumps all tools as TOOL(3), so a SWORD needs the fine id.
constexpr std::uint16_t kSwordIds[6] = { 442u, 571u, 663u, 882u, 1261u, 1481u };
//                       diamond ─┘   golden ┘  iron ┘  netherite ┘ stone ┘ wooden ┘

// Hotbar slot (0..8) of a sword, by fine item_id; 0xFF if none in the hotbar. The agent's own
// inventory is fully known (HUD) → no discern gate (unlike sight).
inline std::uint8_t sword_slot(const shm::RawPerception& p) noexcept {
    int n = p.inv_count > shm::RawPerception::kMaxInv
          ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
    if (n > 9) n = 9;   // hotbar only
    for (int i = 0; i < n; ++i)
        for (int k = 0; k < 6; ++k)
            if (p.inv[i].item_id == kSwordIds[k]) return static_cast<std::uint8_t>(i);
    return 0xFFu;
}

// One perceived threat candidate (seen or heard). POD on the stack — no heap.
struct Cand {
    float dx, dz;       // horizontal bearing relative to the player
    float range;        // 3-D for SEEN entities; horizontal magnitude for HEARD sounds
    bool  creeper;      // true = creeper; false = hostile (zombie/skeleton/spider)
    bool  seen;         // true = entities[] (rangeable + facing-confident); false = sounds[]
    bool  approaching;  // SEEN flags bit0; HEARD = false (a subtitle does not say closing)
};

inline float horiz(float dx, float dz) noexcept { return std::sqrt(dx * dx + dz * dz); }

} // namespace

const char* combat_act_name(CombatAct a) noexcept {
    switch (a) {
        case CombatAct::Fight:   return "fight";
        case CombatAct::Flee:    return "flee";
        case CombatAct::Backoff: return "backoff";
        default:                 return "none";
    }
}

CombatDecision combat_decide(const shm::RawPerception& p, CombatState& st) noexcept {
    CombatDecision d{};   // defaults: None, urgency 0

    // ── 1. Honest threat list — SEEN entities + HEARD sounds (fixed-cap, zero heap). ──
    Cand cands[shm::RawPerception::kMaxEnt + shm::RawPerception::kMaxSnd];
    int  nc = 0;

    int ent_n = p.entity_count > shm::RawPerception::kMaxEnt
              ? shm::RawPerception::kMaxEnt : static_cast<int>(p.entity_count);
    for (int i = 0; i < ent_n; ++i) {
        const auto& e = p.entities[i];
        const bool creeper = (e.cat == shm::ent::CREEPER);
        const bool hostile = (e.cat == shm::ent::HOSTILE);
        if (!creeper && !hostile) continue;                 // PASSIVE/PLAYER/ITEM/WATER → never a threat
        cands[nc++] = Cand{ e.dx, e.dz,
                            std::sqrt(e.dx * e.dx + e.dy * e.dy + e.dz * e.dz),
                            creeper, /*seen=*/true, (e.flags & 0x1u) != 0u };
    }

    int snd_n = p.snd_count > shm::RawPerception::kMaxSnd
              ? shm::RawPerception::kMaxSnd : static_cast<int>(p.snd_count);
    for (int i = 0; i < snd_n; ++i) {
        const SndKind k = classify_sound(p.sounds[i].text);
        if (k == SndKind::NotThreat) continue;
        const float dx = p.sounds[i].dx, dz = p.sounds[i].dz;
        cands[nc++] = Cand{ dx, dz, horiz(dx, dz),
                            k == SndKind::Creeper, /*seen=*/false, /*approaching=*/false };
    }

    if (nc == 0) { st = CombatState{}; return d; }          // nothing perceived → None, urgency 0

    // ── 2. Tier trackers (single pass; no sort, no heap). ──
    int   imminent_creeper = -1; float imm_r   = 1e30f;     // SEEN creeper ≤ danger OR any HEARD creeper
    int   appr_hostile     = -1; float appr_r  = 1e30f;     // nearest SEEN approaching hostile
    int   near_hostile     = -1; float near_r  = 1e30f;     // nearest SEEN hostile
    int   heard_hostile    = -1; float heard_r = 1e30f;     // nearest HEARD hostile (blind spot)
    int   far_creeper      = -1; float far_r   = 1e30f;     // SEEN creeper > danger AND approaching
    int   lock_match       = -1; float lock_r  = 1e30f;     // candidate closest to the locked bearing
    int   seen_hostiles    = 0;                             // for the outnumbered gate
    float mean_hdx = 0.f, mean_hdz = 0.f;                   // mean bearing of SEEN hostiles (flee cluster)

    const bool committed = st.commit_ticks > 0u
                        && (st.locked_dx != 0.f || st.locked_dz != 0.f);

    for (int i = 0; i < nc; ++i) {
        const Cand& c = cands[i];
        if (committed) {
            const float ld = horiz(c.dx - st.locked_dx, c.dz - st.locked_dz);
            if (ld < lock_r) { lock_r = ld; lock_match = i; }
        }
        if (c.creeper) {
            if ((c.seen && c.range <= cb::kCreeperDanger) || !c.seen) {
                if (c.range < imm_r) { imm_r = c.range; imminent_creeper = i; }
            } else if (c.approaching) {
                if (c.range < far_r) { far_r = c.range; far_creeper = i; }
            }
        } else {                                            // hostile
            if (c.seen) {
                ++seen_hostiles; mean_hdx += c.dx; mean_hdz += c.dz;
                if (c.range < near_r) { near_r = c.range; near_hostile = i; }
                if (c.approaching && c.range < appr_r) { appr_r = c.range; appr_hostile = i; }
            } else {
                if (c.range < heard_r) { heard_r = c.range; heard_hostile = i; }
            }
        }
    }

    // ── 3. Pick the most dangerous, with a few-tick commitment (anti-thrash). ──
    // An imminent creeper ALWAYS preempts (safety): drop the fight, back off NOW.
    int chosen;
    bool relock;
    if (imminent_creeper >= 0) {
        chosen = imminent_creeper; relock = true;
    } else {
        int fresh = appr_hostile >= 0 ? appr_hostile
                  : near_hostile >= 0 ? near_hostile
                  : heard_hostile >= 0 ? heard_hostile
                  : far_creeper;                            // may be -1 (only a far idle creeper seen)
        if (committed && lock_match >= 0 && lock_r <= cb::kLockTol) {
            chosen = lock_match; relock = false;            // maintain the locked target
            if (st.commit_ticks > 0u) --st.commit_ticks;
        } else {
            chosen = fresh; relock = true;                  // adopt a fresh target (or none)
        }
    }

    if (chosen < 0) { st = CombatState{}; return d; }       // only an idle far creeper → ignore (None)

    const Cand& t = cands[chosen];
    if (relock) { st.locked_dx = t.dx; st.locked_dz = t.dz; st.commit_ticks = cb::kCommitTicks; }

    // Unit horizontal bearing toward the threat (default straight ahead if degenerate/overhead).
    const float mag = horiz(t.dx, t.dz);
    const float ux = mag > 1e-3f ? t.dx / mag : 0.0f;
    const float uz = mag > 1e-3f ? t.dz / mag : 1.0f;

    // ── 4. Drive the chosen threat. ──
    if (t.creeper) {
        // Creeper: imminent → Backoff (track it, move away, NEVER melee); far+approaching → Flee.
        d.threat      = Threat::Creeper;
        d.want_attack = false;
        d.weapon_slot = 0xFFu;
        if (imminent_creeper == chosen) {
            d.act      = CombatAct::Backoff;
            d.urgency  = cb::URG_CREEPER;
            d.face_yaw = yaw_facing(t.dx, t.dz);            // keep eyes on the creeper
        } else {
            d.act      = CombatAct::Flee;
            d.urgency  = cb::URG_HOSTILE;                   // a distant creeper — leave, don't panic
            d.face_yaw = yaw_facing(-t.dx, -t.dz);
        }
        d.tx = p.px - ux * cb::kFleeDist;                   // directly AWAY from the creeper
        d.tz = p.pz - uz * cb::kFleeDist;
        return d;
    }

    // Hostile (zombie/skeleton/spider).
    d.threat = Threat::Hostile;
    d.urgency = cb::URG_HOSTILE;
    const std::uint8_t slot = sword_slot(p);
    const bool can_fight = t.seen                           // can't melee a mob you only HEAR (blind spot)
                        && slot != 0xFFu                    // a sword in the hotbar
                        && p.health > cb::kFightHealth       // healthy enough to trade blows
                        && seen_hostiles <= cb::kMaxFightable; // not outnumbered

    if (can_fight) {
        d.act         = CombatAct::Fight;
        d.weapon_slot = slot;
        d.face_yaw    = yaw_facing(t.dx, t.dz);             // face the mob
        d.tx          = p.px + t.dx;                        // close the gap (walk onto its spot)
        d.tz          = p.pz + t.dz;
        const bool facing = std::fabs(angle_diff(p.yaw, d.face_yaw)) <= cb::kFaceTolDeg;
        d.want_attack = (t.range <= cb::kMeleeRange) && facing;  // swing only in range AND facing
    } else {
        // No sword / low health / outnumbered → Flee away from the SEEN hostile cluster's mean
        // bearing (toward open; the brain's nav + light-frontier route it to real safety).
        d.act         = CombatAct::Flee;
        d.weapon_slot = 0xFFu;
        d.want_attack = false;
        float fdx = t.dx, fdz = t.dz;
        if (seen_hostiles > 0) { fdx = mean_hdx; fdz = mean_hdz; }   // cluster mean when several seen
        const float fmag = horiz(fdx, fdz);
        const float fux = fmag > 1e-3f ? fdx / fmag : ux;
        const float fuz = fmag > 1e-3f ? fdz / fmag : uz;
        d.face_yaw = yaw_facing(-fdx, -fdz);               // face away from the cluster
        d.tx       = p.px - fux * cb::kFleeDist;
        d.tz       = p.pz - fuz * cb::kFleeDist;
    }
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
