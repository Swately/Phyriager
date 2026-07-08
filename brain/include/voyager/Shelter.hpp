// apps/voyager_agent/include/voyager/Shelter.hpp
// SURVIVAL · SHELTER (survive the night: dig in / wall up) — a PURE decision function for the
// defensive survival layer (PHYRIAGER_SURVIVAL_MASTER_PLAN §3 pinned-seam pattern).
//
// Same shape as SurvivalVitals / Combat: read the HONEST perception (own HUD + perceived localmap
// cells) + a tiny hysteresis state, return the single shelter act this tick (DigIn / WallUp / None).
// The supervisor wires the multi-tick block-placing execution and the arbiter ordering; this module
// does NOT touch AgentBlackboard.hpp, phyriager_brain.cpp, ReflexHolon.*, arb::, or the siblings.
//
// Honesty (master-plan §0, operator-vetoed): reads ONLY `p` (HUD: day/light/sky/weather, own caps +
// inventory) and `lm` (the LoS-culled localmap — UNKNOWN cells are NOT treated as walls). No world
// scan. Bed handling stays in the existing placebook recall (NOT duplicated here).
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops (the
// hotbar + the 4 cardinal neighbours); D-7 noexcept; D-8 POD decision struct.
#pragma once
#include "voyager/AgentBlackboard.hpp"   // Threat (read-only; this module does NOT modify it)
#include "voyager/ShmChannels.hpp"       // shm::RawPerception + shm::LocalMapPayload

#include <cstdint>

namespace phyriad::voyager {

// ── Proposed arbiter urgency (master-plan §4). The supervisor adds it to `arb::`; this module uses
// it locally so the decision's `urgency` is already on the arb::URG_* scale. URG_SHELTER sits ABOVE
// hunger(25)/explore(10) — a roof beats wandering — but BELOW combat (URG_HOSTILE≈60 /
// URG_CREEPER≈90): if a mob is actually ON the agent, Combat/Creeper outrank and the supervisor
// lets them win (don't keep stacking blocks while a creeper hisses in your face).
namespace shelter_urg {
inline constexpr float SHELTER = 40.0f;
} // namespace shelter_urg

// ── Decision thresholds (master-plan §3 / handoff behaviour). ────────────────────────────────────
namespace shelter_th {
inline constexpr std::int32_t kDarkLight = 7;  // light_level <= this → dark enough that hostiles spawn
} // namespace shelter_th

enum class ShelterAct : std::uint8_t { None, DigIn, WallUp };

[[nodiscard]] const char* shelter_act_name(ShelterAct a) noexcept;

// POD decision (D-8). Default = no shelter concern this tick. Field order matches the handoff seam.
struct ShelterDecision {
    ShelterAct   act        = ShelterAct::None;
    float        urgency    = 0.0f;       // shelter_urg::* (arb::URG_* scale); 0 = nothing
    float        dir_x = 0.f, dir_z = 0.f;  // facing to dig into (DigIn) / build a wall toward (WallUp)
    std::uint8_t block_slot = 0xFF;       // hotbar slot of a placeable block (0xFF = none → cannot shelter)
};

// Hysteresis + config (no globals — the caller owns it). Commit to sheltering until day so the
// build completes instead of the agent wandering off mid-wall. `block_ids` is the placeable-block
// id set the supervisor populates from a data dump; the TEST seeds a few known ids.
struct ShelterState {
    bool                 sheltering = false;   // latched: keep sheltering until day breaks (no half-builds)
    const std::uint16_t* block_ids  = nullptr; // placeable block-id set (membership test for the hotbar scan)
    std::uint16_t        n_block    = 0;       // length of block_ids
};

// Pure, noexcept, zero-alloc. Returns the shelter act this tick. `lm` may be nullptr (then WallUp).
[[nodiscard]] ShelterDecision shelter_decide(const shm::RawPerception& p,
                                             const shm::LocalMapPayload* lm,
                                             ShelterState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
