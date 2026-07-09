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
};

// A goal to drive RawCommand.has_move / move_x / move_z this tick (consumed by the B1 nav).
struct ExploreGoal {
    bool  has = false;
    float x = 0.0f, z = 0.0f;     // world XZ to walk toward
    bool  surface_return = false; // underground: x/z is a far SEED — B1's light-frontier / recovery
                                  // dig-up climb out toward daylight (kept for narration/telemetry)
    bool  detour = false;         // this leg is a COMMITTED hazard-detour (narrate "Routing around hazard")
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

} // namespace phyriad::voyager
// Made with my soul - Swately <3
