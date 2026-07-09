// apps/voyager_agent/include/voyager/VisionLight.hpp
// DRIVE-LIGHT (§1) — the Vision/Light instinct: "it's dark → place a torch."
//
// Mirrors Shelter.hpp exactly in shape (a pure *_decide → *Decision POD, same dogmas).
// Light is the perceptual meta-need: it restores perception (dig-nav refuses unknown cells),
// prevents mob spawns, and marks the way back. One instinct — three survivals.
//
// vision_light_decide() is PURE, noexcept, zero-alloc (D-2). It reads ONLY the agent's own
// perceived vitals.light_level (0..15) and optionally the localmap light[] around the agent
// (D-13 honesty — never omniscient). The supervisor wires the act dispatch into phyriager_brain
// (PlaceTorch = use + hold_slot(torch) + aim; SeekLight = nav toward brighter cell).
//
// Urgency ladder (master-plan §5, placed in arb::):
//   URG_BLIND ≈ 55  (light ≤ kBlindThresh = 4, underground/working) — ABOVE VAL_MINE(50) →
//                   the agent LIGHTS before it mines; darkness vetoes work.
//   URG_DARK  ≈ 30  (light 5..7, dim, anti-spawn) — below work value, above idle.
//   0               (light ≥ 8 or above-ground daylight) — satisfied.
//
// Dogmas: D-2 zero-alloc (pure over PODs); D-4 fixed-cap (hotbar scan); D-7 noexcept;
//         D-8 LightDecision standard-layout POD; D-12 reuse (ShmChannels perception/localmap);
//         D-13 honesty (perceived vitals.light_level + localmap light[]; never global scan).
#pragma once
#include "voyager/ShmChannels.hpp"    // shm::RawPerception + shm::LocalMapPayload
#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

// ── Light-drive thresholds and urgencies (proposed arb:: values; the supervisor adds them) ──
// These are the LOCAL single source used by this module AND exposed so the supervisor can copy
// them verbatim into AgentBlackboard.hpp::arb::  (following the same convention as the Shelter
// module with its shelter_urg:: namespace).
namespace light_urg {
inline constexpr float BLIND       = 55.0f;  // light ≤ kBlindThresh: darkness vetoes mining
inline constexpr float DARK        = 30.0f;  // light 5..7: anti-spawn / dim comfort
} // namespace light_urg

namespace light_th {
inline constexpr std::int32_t kBlindThresh  = 4;    // light ≤ this → URG_BLIND (can't work)
inline constexpr std::int32_t kDimThresh    = 7;    // light ≤ this → URG_DARK  (dim, mobs spawn)
inline constexpr std::int32_t kSafeFloor    = 8;    // light ≥ this → satisfied (urgency 0)
inline constexpr int          kMinSpacing   = 6;    // blocks: don't place another torch within this
                                                    // XZ Chebyshev distance of the last one
inline constexpr std::uint8_t kCommitTicks  = 4u;  // anti-thrash: hold the act for this many ticks
// NO-TORCH SeekLight dwell/backoff (anti-starvation). SeekLight (wandering toward a brighter cell
// with no torch held) is a WEAK, non-terminating action — it can never satisfy the light need on its
// own, so left unchecked it STARVES the obtain goal, which is the actionable path to light (gather
// wood → craft torches). Bound it with a duty-cycle: seek for at most kSeekDwellMax ticks, then yield
// the wheel to obtain for kSeekBackoff ticks, then retry. Difficulty-agnostic (night is a state, not
// an emergency). PlaceTorch is unaffected. At 20 Hz: ~3 s seeking / ~10 s yielding.
inline constexpr std::uint16_t kSeekDwellMax = 60u;   // no-torch SeekLight ticks before a backoff
inline constexpr std::uint16_t kSeekBackoff  = 200u;  // ticks yielded to obtain (gather → craft torches)
} // namespace light_th

enum class LightAct : std::uint8_t {
    None        = 0,   // satisfied (light ok) OR deferred (no torch held — obtain handles it)
    PlaceTorch  = 1,   // hold torch + aim at support face + use
    SeekLight   = 2,   // move toward a brighter perceived localmap cell (no torch held)
};

// POD decision (D-8). Default = satisfied.
struct LightDecision {
    float        urgency    = 0.f;    // arb:: scale; 0 = no light concern this tick
    LightAct     act        = LightAct::None;
    std::int32_t cx = 0, cy = 0, cz = 0;  // PlaceTorch: target world cell; SeekLight: nav target
    float        yaw        = 0.f;    // PlaceTorch/SeekLight: aim toward the support face
    float        pitch      = 0.f;
    std::uint8_t torch_slot = 0u;     // (0x80 | hotbar-slot) of a torch, or 0 (none found)
    std::uint8_t _pad       = 0u;
    char         say[48]    = {};     // narration
};
static_assert(std::is_standard_layout_v<LightDecision>,
              "LightDecision must be standard-layout POD (D-8)");

// Hysteresis + spacing state (caller owns, no globals).
struct LightState {
    std::uint8_t  commit       = 0u;   // ticks left committed to the current act (anti-thrash)
    std::int32_t  last_torch_x = 0;    // world X of the last torch placed (spacing gate)
    std::int32_t  last_torch_z = 0;    // world Z of the last torch placed
    bool          has_last     = false; // whether last_torch_* is valid
    std::uint16_t seek_dwell   = 0u;   // consecutive no-torch SeekLight ticks (dwell budget)
    std::uint16_t seek_backoff = 0u;   // cooldown ticks: yield to obtain so it can craft torches
};

// Pure, noexcept, zero-alloc. Returns the light act this tick.
//   p  — latest RawPerception (vitals.light_level, vitals.can_see_sky, px/py/pz, inv[]).
//   lm — optional localmap (for support-face selection and SeekLight; nullptr → fallback).
[[nodiscard]] LightDecision vision_light_decide(const shm::RawPerception& p,
                                                const shm::LocalMapPayload* lm,
                                                LightState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
