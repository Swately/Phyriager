// apps/voyager_agent/include/voyager/SurvivalVitals.hpp
// SURVIVAL · VITALS (hunger / low-health / fire-lava) — a PURE decision function for the
// vital-maintenance survival layer (PHYRIAGER_SURVIVAL_MASTER_PLAN §3 pinned seam).
//
// One self-contained module: read the HONEST perception (own HUD + seen/heard) + a small
// hysteresis state, return the single highest-urgency vital act this tick (Eat / FleeTo /
// SeekFood / None). The supervisor maps the decision onto the blackboard / command / arbiter and
// adds the arb::URG_* constants (this module PROPOSES their values in `vitals_urg` below — it does
// NOT edit arb::, AgentBlackboard.hpp, ReflexHolon.*, or phyriager_brain.cpp; new files only).
//
// Honesty (master-plan §0, operator-vetoed): reads ONLY `p` — the player's HUD (health, food,
// on_fire), own inventory, and what is SEEN (vision rays / entities) / felt. No world scan, no mob
// radar. Drowning stays in ReflexHolon (NOT duplicated here).
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops over
// kVisRays / the hotbar; D-7 noexcept; D-8 POD decision struct.
#pragma once
#include "voyager/AgentBlackboard.hpp"   // Threat (read-only; this module does NOT modify it)
#include "voyager/ShmChannels.hpp"       // shm::RawPerception (HUD + vision + inventory)

#include <cstdint>

namespace phyriad::voyager {

// ── Proposed arbiter urgencies (master-plan §4). The supervisor adds these to `arb::`; this module
// uses them locally so the decision's `urgency` is already on the arb::URG_* scale and drops in
// unchanged once arb:: gains them. Ordering vs the existing ladder (AgentBlackboard.hpp): Fire ≳
// LowHealth > {VAL_CHOP=55 .. VAL_MINE=50} > Hunger > SeekFood/VAL_EXPLORE=10. (Combat's
// URG_HOSTILE/URG_CREEPER are Opus 2's deliverable, not defined here.)
namespace vitals_urg {
inline constexpr float HUNGER      = 25.0f;  // eat between tasks (below VAL_MINE=50 — won't cut active mining)
inline constexpr float HUNGER_CRIT = 75.0f;  // food <= kStarving (starving; health drains on HARD) — eat NOW
inline constexpr float LOW_HEALTH  = 80.0f;  // health critical — eat-for-regen or disengage to safety
inline constexpr float FIRE        = 85.0f;  // on fire / lava ahead — escape NOW
inline constexpr float SEEK_FOOD   = 12.0f;  // hungry but no food in hotbar — let the planner route (low)
} // namespace vitals_urg

// ── Decision thresholds (master-plan §3 / handoff behaviours). ───────────────────────────────────
namespace vitals_th {
inline constexpr float        kLowHealth = 6.0f;   // health <= this → low-health behaviour (~3 hearts)
inline constexpr std::uint8_t kEatBelow  = 17u;    // food <= this (and food in hotbar) → eat
inline constexpr std::uint8_t kEatUntil  = 19u;    // hysteresis: once eating, keep eating until food >= this
inline constexpr std::uint8_t kStarving  = 3u;     // food <= this → HUNGER_CRIT
inline constexpr std::uint8_t kRegenFood = 18u;    // low-health: food < this → prefer Eat (regen is the real fix)
inline constexpr float        kLavaAhead = 3.0f;   // a vision ray hitting LAVA within this many blocks → flee
inline constexpr float        kFleeDist  = 12.0f;  // how far to project a FleeTo target (world blocks)
} // namespace vitals_th

enum class VitalsAct : std::uint8_t { None, Eat, FleeTo, SeekFood };

// POD decision (D-8). Default = no vitals concern this tick. Field order matches master-plan §3.
struct VitalsDecision {
    VitalsAct    act       = VitalsAct::None;
    float        urgency   = 0.0f;       // vitals_urg::* (arb::URG_* scale); 0 = no vitals concern
    float        tx = 0.f, tz = 0.f;     // FleeTo target (world XZ), when act == FleeTo
    std::uint8_t food_slot = 0xFF;       // hotbar slot of the food to eat, when act == Eat (0xFF = none)
    Threat       threat    = Threat::None;  // narration/telemetry (LowHealth / Lava / None)
};

// Hysteresis + config (no globals — the caller owns it). `food_ids` is the edible item-id set the
// supervisor populates from a data dump; the TEST seeds a few known ids.
struct VitalsState {
    bool                 eating   = false;    // latched until food is topped up (don't thrash eat on/off)
    const std::uint16_t* food_ids = nullptr;  // edible item-id set (membership test for the hotbar scan)
    std::uint16_t        n_food   = 0;        // length of food_ids
};

// Pure, noexcept, zero-alloc. Returns the single highest-urgency vital act this tick. `st` holds
// the hysteresis (so eat doesn't flicker on/off) and the edible-id set.
VitalsDecision survival_vitals_decide(const shm::RawPerception& p, VitalsState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
