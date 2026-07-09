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
// Urgency ladder (master-plan §5, placed in arb::) — EVIDENCE-GATED (fix 2026-07-09, resolutor-6):
// darkness ALONE models a danger that, under peaceful or with no hostile in sight, cannot exist.
// The brain does not know the world's difficulty (honestly, correctly — see D-13), so it must not
// infer threat from the light LEVEL alone; it reads for ACTUAL threat EVIDENCE instead. The bug
// this replaces: URG_BLIND(55) fired unconditionally on light ≤ 4, permanently outranking mining/
// gather work (~VAL_MINE=50) in any dim cave/hole — including the very work (digging out, gathering
// torch materials) that would fix the darkness. Live evidence: agent frozen face-into a dirt wall
// in a dim self-dug pit, NoMove escalating, while zero hostiles were present (peaceful).
//   URG_BLIND          ≈ 55  (light ≤ kBlindThresh = 4) AND recent hostile-class evidence (a
//                       HOSTILE or CREEPER entity seen, sticky for kHostileEvidenceWindow ticks) —
//                       ABOVE VAL_MINE(50) → darkness vetoes work ONLY while a real threat is
//                       evidenced. This is the ONLY case that keeps the old veto behaviour.
//   URG_BLIND_NUISANCE ≈ 12  (light ≤ kBlindThresh = 4) with NO recent hostile evidence — a mild
//                       nuisance that prefers torch-placing when convenient but NEVER outranks
//                       work (~50). This is the fix: it stops darkness from vetoing arm's-reach
//                       work when nothing is actually threatening the agent.
//   URG_DARK           ≈ 30  (light 5..7, dim, anti-spawn) — UNCHANGED, not evidence-gated: this
//                       models Minecraft's own spawn mechanic (mobs CAN spawn on a low-light
//                       block), a proactive concern independent of a CURRENTLY observed threat,
//                       and it was already below work value so it never vetoed anything.
//   0                   (light ≥ 8 or above-ground daylight) — satisfied.
//
// D-13 honesty on the evidence signal: this module has no sound-history / threat-tracker threaded
// into its inputs — RawPerception.sounds[] carries only a subtitle TEXT string (no category), so
// keying off it would mean matching on localized text, not an honest signal; that wiring is future
// work, NOT invented here. The honest MINIMAL proxy used instead: entities[] in the CURRENT
// perception tick (cat==ent::HOSTILE or ent::CREEPER), held sticky for kHostileEvidenceWindow
// ticks (LightState::hostile_evidence, a plain decrementing counter) so a hostile that steps out
// of line-of-sight for a moment doesn't instantly zero the threat.
//
// Adjacent-work veto (never veto arm's-reach work): this module cannot see whether the CURRENT
// action targets an adjacent block — that context (the executor's active target) is not part of
// RawPerception/LocalMapPayload and this module's inputs are deliberately not widened to fetch it.
// Evidence-gating above is what keeps darkness from vetoing arm's-reach work when no threat exists;
// it is a general fix (any action, not just adjacent ones), which is stronger than a narrow
// adjacency carve-out would have been.
//
// Dogmas: D-2 zero-alloc (pure over PODs); D-4 fixed-cap (hotbar scan, entity scan); D-7 noexcept;
//         D-8 LightDecision standard-layout POD; D-12 reuse (ShmChannels perception/localmap);
//         D-13 honesty (perceived vitals.light_level + localmap light[] + CURRENT entities[];
//         never global scan, never an omniscient threat oracle).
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
inline constexpr float BLIND          = 55.0f;  // light ≤ kBlindThresh WITH hostile evidence: veto
inline constexpr float BLIND_NUISANCE = 12.0f;  // light ≤ kBlindThresh, NO evidence: below VAL_MINE
inline constexpr float DARK           = 30.0f;  // light 5..7: anti-spawn / dim comfort (unchanged)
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

// Hostile-evidence sticky window (D-13 honesty proxy — see the header block above). A HOSTILE or
// CREEPER entity seen in the CURRENT perception refreshes LightState::hostile_evidence to this
// value; it decrements by 1 every vision_light_decide() call while no hostile is seen. Non-zero =
// "recent evidence" = URG_BLIND(55) applies; zero = URG_BLIND_NUISANCE(12) applies. At 20 Hz,
// 600 ticks ≈ 30 s — long enough that a hostile briefly stepping out of line-of-sight (a corner, a
// door) doesn't instantly zero the threat, short enough that a threat that is truly gone stops
// vetoing work well within a play session.
inline constexpr std::uint16_t kHostileEvidenceWindow = 600u;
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
    std::uint8_t  commit          = 0u;   // ticks left committed to the current act (anti-thrash)
    std::int32_t  last_torch_x    = 0;    // world X of the last torch placed (spacing gate)
    std::int32_t  last_torch_z    = 0;    // world Z of the last torch placed
    bool          has_last        = false; // whether last_torch_* is valid
    std::uint16_t seek_dwell      = 0u;   // consecutive no-torch SeekLight ticks (dwell budget)
    std::uint16_t seek_backoff    = 0u;   // cooldown ticks: yield to obtain so it can craft torches
    std::uint16_t hostile_evidence = 0u;  // sticky ticks-remaining since a HOSTILE/CREEPER was last
                                          // seen (light_th::kHostileEvidenceWindow when refreshed;
                                          // decrements by 1 per call; >0 == "recent evidence").
};

// Pure, noexcept, zero-alloc. Returns the light act this tick.
//   p  — latest RawPerception (vitals.light_level, vitals.can_see_sky, px/py/pz, inv[]).
//   lm — optional localmap (for support-face selection and SeekLight; nullptr → fallback).
[[nodiscard]] LightDecision vision_light_decide(const shm::RawPerception& p,
                                                const shm::LocalMapPayload* lm,
                                                LightState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
