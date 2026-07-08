// apps/voyager_agent/include/voyager/Combat.hpp
// SURVIVAL · COMBAT — the threat-response decision layer (PHYRIAGER_SURVIVAL_MASTER_PLAN §3).
//
// A PURE decision function: it reads the HONEST perception (entities the agent SEES +
// subtitles it HEARS) plus its own tiny hysteresis state, and returns what to do about the
// most dangerous threat — fight a hostile, flee, or back off a creeper. It does NOT touch the
// blackboard, the brain loop, the reflex, or the arbiter; the supervisor maps this decision
// onto a RawCommand and orders it via the urgency ladder (master-plan §4).
//
// HONESTY (master-plan §0, operator-vetoed): the agent reacts ONLY to mobs it perceives —
// `RawPerception.entities[]` (in FOV + line-of-sight + lit → SEEN) and `RawPerception.sounds[]`
// (heard subtitles + a world-XZ bearing → covers the blind spot behind). There is NO omniscient
// mob radar: an unseen, unheard mob is UNKNOWN and the agent never reacts to it.
//
// Dogmas: noexcept + ZERO heap (D-2 — the test asserts operator-new == 0), fixed-cap loops over
// kMaxEnt / kMaxSnd (D-4), POD decision struct (D-8). No per-tick allocation, no std::sort.
#pragma once
#include <cstdint>
#include "voyager/ShmChannels.hpp"      // shm::RawPerception (entities/sounds/inv/caps/vitals)
#include "voyager/AgentBlackboard.hpp"  // Threat (READ-ONLY enum — we report it, never edit it)

namespace phyriad::voyager {

// What the combat layer wants this tick — VERBATIM from master-plan §3.
enum class CombatAct : std::uint8_t { None, Fight, Flee, Backoff };

[[nodiscard]] const char* combat_act_name(CombatAct a) noexcept;

// The decision struct — VERBATIM from master-plan §3. POD (D-8): the supervisor turns it into a
// RawCommand (Fight = hold_slot weapon + face + close + attack; Flee/Backoff = move away + face).
struct CombatDecision {
    CombatAct    act         = CombatAct::None;
    float        urgency     = 0.0f;       // combat::URG_* scale (maps to arb::URG_*, see below)
    float        face_yaw    = 0.0f;       // yaw to turn TOWARD (Fight/Backoff track) or AWAY (Flee)
    float        tx = 0.f, tz = 0.f;       // move target (world XZ): toward the mob (close) or to safety
    std::uint8_t weapon_slot = 0xFF;       // hotbar slot of the sword to hold (0xFF = none → barehand/flee)
    bool         want_attack = false;      // hold attack this tick (in melee range AND facing)
    Threat       threat      = Threat::None;   // Hostile / Creeper / None (narration / telemetry)
};

// Cross-tick hysteresis — VERBATIM from master-plan §3. Commit to one target a few ticks so two
// similar threats don't make the decision thrash (anti-flip). Plain POD, default-constructible.
struct CombatState {
    float        locked_dx = 0.f, locked_dz = 0.f;  // engaged threat's relative bearing; (0,0) = none
    std::uint8_t commit_ticks = 0;                  // ticks left committed to the locked target
};

// ── Tunables ────────────────────────────────────────────────────────────────────────────────
// The urgencies map onto arb:: (master-plan §4). We CANNOT edit arb:: (supervisor-owned), so the
// module exposes them here as the single source its cpp + test share. PROPOSED arb:: values:
//   arb::URG_HOSTILE ≈ 60, arb::URG_CREEPER ≈ 90  (see the report).
namespace combat {
inline constexpr float        URG_HOSTILE    = 60.0f;  // a hostile in range — fight or flee
inline constexpr float        URG_CREEPER    = 90.0f;  // creeper imminent — back off NOW (it one-shots)
inline constexpr float        kCreeperDanger = 5.0f;   // blocks: a SEEN creeper within → Backoff (never melee)
inline constexpr float        kFightHealth   = 8.0f;   // min health to commit to a fight (else flee)
inline constexpr int          kMaxFightable  = 2;      // SEEN hostiles ≤ this → fightable, else outnumbered → flee
inline constexpr float        kMeleeRange    = 3.0f;   // want_attack only within this range (+ facing)
inline constexpr float        kFaceTolDeg    = 35.0f;  // |yaw − face_yaw| ≤ this counts as "facing"
inline constexpr float        kLockTol       = 4.0f;   // a candidate within this of the locked bearing = same target
inline constexpr std::uint8_t kCommitTicks   = 6u;     // hold a target this many ticks (anti-thrash)
inline constexpr float        kFleeDist      = 6.0f;   // how far to project the flee/back-off target
} // namespace combat

// Pure, noexcept, zero-alloc. Reads ONLY entities[] (seen) + sounds[] (heard) — never a full mob list.
[[nodiscard]] CombatDecision combat_decide(const shm::RawPerception& p, CombatState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
