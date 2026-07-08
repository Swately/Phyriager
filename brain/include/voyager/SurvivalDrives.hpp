// apps/voyager_agent/include/voyager/SurvivalDrives.hpp
// DRIVE-CORE (PHYRIAGER_SURVIVAL_DRIVES §2) — Air / Footing / Exit / Rest instinct modules.
//
// Four pure decision functions that mirror the shelter_decide pattern exactly: each reads the
// HONEST perception (RawPerception HUD + perceived localmap) plus, where needed, a tiny
// hysteresis state, and returns ONE POD decision struct {act, urgency, payload}. The supervisor
// scans all four every tick alongside Vitals/Combat/Shelter; the homeostat arbiter picks the
// maximum unmet urgency and dispatches its act (PHYRIAGER_SURVIVAL_DRIVES_MASTER_PLAN §3).
//
// ──────────────────────────────────────────────────────────────────────────────────────────────
// MODULE             SENSOR                    ACT           URG (proposed; arb:: adopts)
// air_decide         vitals.air (0..300 HUD)   SurfaceNow    0 → URG_AIR=95  graded monotone
// footing_decide     perceived void ≥4 ahead   Backoff       0 or URG_FALL=70 (binary: see/not)
// exit_decide        deep + no walkable above   MaintainExit  0 or URG_EXIT=45 (latched)
// rest_decide        night + bed known          Sleep         0 or URG_SLEEP=35
// ──────────────────────────────────────────────────────────────────────────────────────────────
//
// HONESTY (master-plan §0, operator-vetoed): reads ONLY perceived state — vitals.air, in_water,
// the LoS-culled localmap (UNKNOWN cells = byte 0 are NEVER treated as hazards). No omniscient
// world scan. Bed known comes from the caller (place-book or caps::BED — no hidden map lookup).
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops;
// D-7 noexcept; D-8 POD decision structs. Does NOT touch phyriager_brain.cpp, AgentBlackboard
// fields (only READS arb:: constants), or sibling modules. The supervisor does the wiring.
#pragma once
#include "voyager/AgentBlackboard.hpp"   // arb::URG_AIR/FALL/EXIT/SLEEP (read-only)
#include "voyager/ShmChannels.hpp"       // shm::RawPerception + shm::LocalMapPayload

#include <cstdint>

namespace phyriad::voyager {

// ══════════════════════════════════════════════════════════════════════════════════════════════
// §1 — AIR DRIVE: graded drowning urgency (upgrades the reflex@0 binary drowning check)
// ══════════════════════════════════════════════════════════════════════════════════════════════

namespace air_urg {
// Max urgency when air is empty (maps to arb::URG_AIR). Graded from 0..AIR as bubbles drain.
// This is the CEILING; the actual urgency returned is proportional to the air deficit.
inline constexpr float AIR = arb::URG_AIR;   // 95.0f — surface NOW (life > everything)
} // namespace air_urg

namespace air_th {
inline constexpr std::int32_t kFullAir = 300;  // vitals.air at full (HUD: 10 bubbles × 30)
} // namespace air_th

enum class AirAct : std::uint8_t { None, SurfaceNow };

[[nodiscard]] const char* air_act_name(AirAct a) noexcept;

// POD decision (D-8). urgency is graded 0..AIR proportional to the air deficit. dir_* is the
// escape vector: predominantly dir_y=+1 (up/surface), but the supervisor uses it as-is.
struct AirDecision {
    AirAct act     = AirAct::None;
    float  urgency = 0.f;    // 0 (satisfied) → 95 (near empty): monotone with air loss
    float  dir_x   = 0.f;   // escape vector (world XZ component — 0 = straight up)
    float  dir_y   = 1.f;   // escape vector (world Y — +1 = surface)
    float  dir_z   = 0.f;
};

// Pure, noexcept, zero-alloc. Urgency is GRADED and monotonically decreasing with air level:
// urgency(air=0) ≈ 95 > urgency(air=150) ≈ 47 > urgency(air=300) = 0. Only fires while
// in_water (a player only loses air while submerged — honest: felt proprioception).
[[nodiscard]] AirDecision air_decide(const shm::RawPerception& p) noexcept;

// ══════════════════════════════════════════════════════════════════════════════════════════════
// §2 — FOOTING DRIVE: perceived deadly-drop veto (don't walk off a cliff)
// ══════════════════════════════════════════════════════════════════════════════════════════════

namespace footing_urg {
inline constexpr float FALL = arb::URG_FALL;  // 70.0f — deadly drop ahead, do NOT step
} // namespace footing_urg

namespace footing_th {
inline constexpr int kDropDepth = 4;  // check this many cells below the next step (>3 = potentially lethal fall)
} // namespace footing_th

enum class FootingAct : std::uint8_t { None, Backoff };

[[nodiscard]] const char* footing_act_name(FootingAct a) noexcept;

// POD decision (D-8). dir_* is the backoff direction (away from the void edge; world XZ).
struct FootingDecision {
    FootingAct act     = FootingAct::None;
    float      urgency = 0.f;   // 0 or footing_urg::FALL
    float      dir_x   = 0.f;  // backoff direction (opposite to the dangerous step; world XZ)
    float      dir_z   = 0.f;
};

// Pure, noexcept, zero-alloc. Fires URG_FALL when at least one perceived cell below the next
// forward step is void (non-solid, not UNKNOWN) and no safe floor is seen within kDropDepth.
// lm == nullptr → None (cannot assess without perceived map). Swimming → None (can't fall in water).
// HONESTY: UNKNOWN cells (byte 0) are NOT treated as void — only confirmed perceived emptiness.
[[nodiscard]] FootingDecision footing_decide(const shm::RawPerception& p,
                                             const shm::LocalMapPayload* lm) noexcept;

// ══════════════════════════════════════════════════════════════════════════════════════════════
// §3 — EXIT DRIVE: anti-strand instinct (deep + no perceived return route)
// ══════════════════════════════════════════════════════════════════════════════════════════════

namespace exit_urg {
inline constexpr float EXIT = arb::URG_EXIT;  // 45.0f — maintain exit path; anti-strand
} // namespace exit_urg

namespace exit_th {
// Below this world-Y (≈ ocean floor / lower caves) the agent is "deep". Sea level ≈ 63.
inline constexpr float kDeepY     = 30.0f;  // py < this → deep (concern zone)
// Minimum walkable cells perceived above the agent to consider the exit "clear".
inline constexpr int   kMinWalkable = 1;   // at least one seen walkable cell upward
} // namespace exit_th

enum class ExitAct : std::uint8_t { None, MaintainExit };

[[nodiscard]] const char* exit_act_name(ExitAct a) noexcept;

// POD decision (D-8). dir_y = +1.0 signals "head upward" to the supervisor.
struct ExitDecision {
    ExitAct act     = ExitAct::None;
    float   urgency = 0.f;   // 0 or exit_urg::EXIT
    float   dir_y   = 0.f;  // +1.0 = go up (find/maintain the exit path)
};

// Hysteresis: once the exit drive fires, latch until the sky is visible (surface reached).
// Prevents flickering at depth where perceived walkable cells come in and out of view.
struct ExitState {
    bool triggered = false;  // latched: keep urging upward until can_see_sky
};

// Pure, noexcept, zero-alloc. Fires when deep (py < kDeepY) AND no walkable cells are
// perceived above the agent in the localmap. Latched until sky visible (can_see_sky).
// lm == nullptr → conservative: if triggered, keep; else None (no perception → no firing).
// HONESTY: only reads perceived walkable cells; UNKNOWN cells never count as exit paths.
[[nodiscard]] ExitDecision exit_decide(const shm::RawPerception& p,
                                       const shm::LocalMapPayload* lm,
                                       ExitState& st) noexcept;

// ══════════════════════════════════════════════════════════════════════════════════════════════
// §4 — REST DRIVE: night + known bed → sleep (sets respawn point = death insurance)
// ══════════════════════════════════════════════════════════════════════════════════════════════

namespace rest_urg {
inline constexpr float SLEEP = arb::URG_SLEEP;  // 35.0f — below shelter, above hunger
} // namespace rest_urg

enum class RestAct : std::uint8_t { None, Sleep };

[[nodiscard]] const char* rest_act_name(RestAct a) noexcept;

// POD decision (D-8). Minimal payload: the supervisor navigates to the bed via the place-book.
struct RestDecision {
    RestAct act     = RestAct::None;
    float   urgency = 0.f;   // 0 or rest_urg::SLEEP
};

// Pure, noexcept, zero-alloc. Fires when it is confirmed night (is_day==0; -1=unknown → None)
// AND a bed is known (bedKnown=true from the place-book) OR held/placed (caps::BED set).
// No hysteresis needed: the bed-use interaction has its own multi-tick FSM in the brain.
// HONESTY: is_day read from vitals (sky/clock gated in the mod); bed from place-book + caps.
[[nodiscard]] RestDecision rest_decide(const shm::RawPerception& p, bool bedKnown) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
