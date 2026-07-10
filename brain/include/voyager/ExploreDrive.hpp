// apps/voyager_agent/include/voyager/ExploreDrive.hpp
// The Explore / surface-return drive — Phyriager's DETERMINISTIC locomotion backstop.
//
// Why it exists: the agent only MOVES when something sets RawCommand.has_move — normally the slow
// LLM holon calling move_to, or a sighted/remembered resource. When the craftable milestones are
// done (or the LLM is mid-inspect / indecisive) NOTHING sets a move, so the agent idles in place
// (move=0, "Inspecting surroundings…") even though its goals lie elsewhere. This drive fills that
// gap: when the agent is genuinely IDLE it picks a goal so the B1 nav has something to route.
//
// It does NOT re-implement movement — it only chooses a GOAL. The existing B1 pieces do the rest:
//   • Underground → a far seed; B1a's light-aware exit frontier (NAVTOPOLOGY) routes toward the
//     brightest reachable cell (the cave mouth = daylight), and when fully enclosed the Recovery
//     toolkit (B1b) digs / staircases up. The agent climbs out toward the surface.
//   • On the surface → a rotating explore waypoint so legs fan out instead of beelining one way.
//
// Honest: reads ONLY the player's own perceived state (position, can_see_sky, game_tick) — the
// same things on a player's HUD. No world scan, no omniscient targeting.
#pragma once
#include "voyager/ShmChannels.hpp"
#include <cstdint>

namespace phyriad::voyager {

// Per-instance state (lives in the brain process). Holds the surface explore leg + its compass.
struct ExploreState {
    float         wp_x = 0.0f, wp_z = 0.0f;  // current surface explore waypoint (world XZ)
    bool          has_wp = false;
    std::uint32_t picked_tick = 0u;          // game_tick the leg was chosen (stall → re-pick)
    std::uint8_t  heading_idx = 0u;          // rotating 8-point compass so legs fan out
    // ── Hazard-detour COMMITMENT (arbitration-flap fix) ──────────────────────────────────────────
    // The deterministic explore leg runs on gap ticks between the slow LLM's own cortex-guided moves.
    // Without commitment, a peril-ahead tick's detour was OVERWRITTEN the next tick by a fresh fanning
    // waypoint — the agent never rounded the hazard and the narration flapped "Routing around hazard"
    // ↔ "Exploring for resources". Now: when peril is perceived ahead we COMMIT a cortex-routed detour
    // waypoint and HOLD it for a dwell (mirrors the drive-hysteresis fixes) until reached or expired.
    bool          detour_active = false;
    float         detour_x = 0.0f, detour_z = 0.0f;   // committed detour waypoint (world XZ)
    std::uint32_t detour_tick = 0u;                   // game_tick the detour was armed (dwell budget)
    // ── SEENMAP P1 (S6): seen/unseen FRONTIER target ──────────────────────────────────────────────
    // The glue (which owns the SeenMap) refreshes these at ~1 Hz from SeenMap::find_seen_frontier when
    // coverage clears the ≥M-chunks gate. When frontier_has, the SURFACE explore leg walks toward the
    // frontier cell (a walkable-SEEN cell bordering the unseen) instead of the blind 8-point compass fan
    // — reusing the SAME reach/stall re-pick + commitment machinery below. Cleared ⇒ the compass fan
    // (honest degrade, no big-bang replacement). Fields (not a signature change) so the drive stays pure.
    bool          frontier_has = false;
    float         frontier_x = 0.0f, frontier_z = 0.0f;
    bool          wp_frontier = false;   // is the CURRENTLY-held leg a frontier leg? (honest narration)
};

// A goal to drive RawCommand.has_move / move_x / move_z this tick (consumed by the B1 nav).
struct ExploreGoal {
    bool  has = false;
    float x = 0.0f, z = 0.0f;     // world XZ to walk toward
    bool  surface_return = false; // underground: x/z is a far SEED — B1's light-frontier / recovery
                                  // dig-up climb out toward daylight (kept for narration/telemetry)
    bool  detour = false;         // this leg is a COMMITTED hazard-detour (narrate "Routing around hazard")
    bool  frontier = false;       // SEENMAP P1: this leg walks toward the seen/unseen frontier (narration)
};

// Choose an explore / surface-return goal for an otherwise-IDLE agent. Pure, noexcept, zero-alloc
// (D-2). The caller fires it only when idle (no LLM move, no seen resource, not mining/crafting/
// inspecting) and feeds the result into has_move/move_x/move_z → the B1 nav.
//   `detour_dx/dz` = the perception cortex's peril-routed bearing (0,0 = none); `peril_ahead` = a
//   hazard/obstacle is close ahead. When peril_ahead + a valid bearing, a committed detour leg is
//   armed + held (dwell) so the agent actually rounds the hazard instead of flapping to a fresh leg.
ExploreGoal explore_decide(const shm::RawPerception& p, ExploreState& st,
                           float detour_dx, float detour_dz, bool peril_ahead) noexcept;

// Back-compat overload: no hazard-detour context (used where cortex routing does not apply — e.g. the
// Expedition SeekBiome leg). Equivalent to explore_decide(p, st, 0, 0, false) — never arms a detour.
inline ExploreGoal explore_decide(const shm::RawPerception& p, ExploreState& st) noexcept {
    return explore_decide(p, st, 0.0f, 0.0f, false);
}

// ── SEENMAP P1 (S4): SCAN-BEFORE-COMMIT — a deliberate 360°+up/down look sweep ────────────────────
// When local knowledge is POOR (few walkable cells in the action radius) and the agent is about to
// COMMIT a route/escape, first sweep the head so the FOV fan + localmap fill in EVERY direction (the
// live freeze is a fixed yaw → the localmap only fills forward → the walkable set reads degenerate).
// This is a dedicated mini-drive (NOT a MotionScript): a look-only sweep carries NO movement/field_mask
// and must be trivially preemptible by the survival reflex — a small yaw/pitch FSM is simpler and honest
// than a movement executor here. While active it drives look ONLY (has_move=0, walk=0); the caller holds
// arbitration (arm decision + preemption). One sweep ≈ kScanTicks ticks (~2 s @20 Hz).
struct ScanState {
    bool          active     = false;
    std::uint32_t start_tick = 0u;    // game_tick the sweep was armed
    std::uint32_t last_scan  = 0u;    // game_tick the last sweep completed (cooldown anchor; 0 = never)
    float         base_yaw   = 0.0f;  // yaw at arm time (the sweep is relative to it → full 360° coverage)
};

inline constexpr std::uint32_t kScanTicks    = 44u;   // ~2.2 s @20 Hz: one full 360° yaw + a near up/down tilt
inline constexpr std::uint32_t kScanCooldown = 200u;  // ~10 s: min gap between sweeps (still-stuck → re-scan, not spin)

// Drive one tick of the sweep. Returns true while sweeping (the caller must emit the look command and
// NOT move / not run the B1 nav this tick); false when the sweep is complete (caller resumes commit).
// Fills out.yaw/pitch, clears walk/has_move. Pure/noexcept. The yaw ramps a full turn; the pitch traces
// a shallow triangle (near up → near down) so ceilings/floors near the agent also enter the localmap.
bool scan_step(ScanState& st, const shm::RawPerception& p, shm::RawCommand& out) noexcept;

// Should a sweep arm now? True when knowledge is poor (walk_cells < threshold) AND the cooldown has
// elapsed AND no sweep is already running. `walk_cells` = the live walkable count in the action radius.
bool scan_should_arm(const ScanState& st, const shm::RawPerception& p,
                     std::uint32_t walk_cells, std::uint32_t walk_threshold) noexcept;

// Arm a sweep NOW: latch the arm-time yaw so the 360° ramp is relative to the current facing.
inline void scan_arm(ScanState& st, const shm::RawPerception& p) noexcept {
    st.active     = true;
    st.start_tick = static_cast<std::uint32_t>(p.game_tick);
    st.base_yaw   = p.yaw;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
