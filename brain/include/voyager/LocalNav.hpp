// apps/voyager_agent/include/voyager/LocalNav.hpp
// Foundation B1a — nav-graph + A* path analysis + obstruction diagnosis over the live localmap.
//
// Builds a search::Graph from kWalkable localmap cells, runs search::astar to the goal-ward
// frontier (honest: goal outside the map → clamp to the boundary in goal-dir), and when A*
// finds no path, diagnoses WHY (Pit/Wall/Gap/Ledge/HazardAhead/Unreachable) and records the
// obstructing cell so B1b (Recovery) can pick a human maneuver.
//
// PINNED SEAM: B1a fills NavResult; B1b #include's this and codes against these exact
// signatures. Do NOT rename or re-shape. See PHYRIAGER_LOCOMOTION_IMPL_STRATEGIES §1.
// B1b reads ONLY `NavResult` + `Obstruction`; local_nav/follow_step are B1a entry points.
//
// Dogmas: D-2 zero-alloc per tick (graph + A* on a caller NavArena); D-4 (kNavMaxNodes fixed);
// D-7 noexcept; D-8 NavResult is standard-layout POD.  X-ray impossible (no world handle).
#pragma once
#include <cstdint>
#include <type_traits>
#include "voyager/ShmChannels.hpp"        // shm::LocalMapPayload, shm::RawCommand, localmap::*
#include <phyriad/search/SearchArena.hpp> // phyriad::search::SearchArena<MaxN>

namespace phyriad::voyager {

enum class Obstruction : std::uint8_t {
    None = 0,    // has_path == true; just follow step_*
    Ledge,       // 1-block lip, walkable on top → step-up / jump
    Wall,        // solid between me and the goal-ward frontier (see `breakable`)
    Pit,         // walls around + floor below + goal ABOVE → ascend out
    Gap,         // drop/void ahead, goal across → cross
    HazardAhead, // lava / big-drop on the direct line → route or cross, never into
    Water,       // agent in water (medium; only "blocked" if also no progress/drowning)
    Unreachable, // no path and no obvious maneuver within the localmap → retreat/re-plan
};

struct NavResult {                   // POD; B1a → B1b
    bool         has_path;           // A* reached the goal-ward frontier over walkable cells
    float        step_x, step_y, step_z;   // next waypoint (world) when has_path, OR the solid cell
                                     //   centre to aim at when dig_step (world coords)
    Obstruction  obstruction;        // why blocked (when !has_path)
    std::int32_t block_x, block_y, block_z;// the obstructing cell (wall face / pit lip / gap edge)
    std::uint8_t block_cat;          // block::* category of the obstruction
    bool         breakable;          // obstruction is mineable (not bedrock / not a fluid)
    std::int8_t  goal_dy;            // goal above(+1) / level(0) / below(-1) → ascend/cross/descend
    float        goal_dir_x, goal_dir_z;   // unit horizontal direction toward the goal
    float        dist_to_goal;       // straight-line (for arbitration / frontier decisions)
    bool         dig_step;           // NEW (FR-MININGNAV A): true → the next cell is SOLID;
                                     //   aim at step_* + hold attack in-place (has_move=0).
                                     //   false → walk/step to step_* as today (unchanged behaviour).
    bool         jump_run;          // TRUE ⇔ the emitted run CONTAINS a real jump edge (a ≥2-cell hop
                                     //   between consecutive path nodes). The old distance heuristic
                                     //   (target >2 blocks ⇒ jump) read every colinear-merged WALK as a
                                     //   jump: bunny-hop everywhere, guard exempted, three lip deaths.
    bool         place_step;         // BRIDGE (obstacle course 6): true → the next cell is a VOID the
                                     //   agent can bridge INTO by sneak-placing a block against its own
                                     //   support (the classic bridge). Emit sneak+use+move toward step_*;
                                     //   the client's BRIDGE branch owns the micro-mechanics. Gated by
                                     //   local_nav_set_place_blocks (0 = no place edges, the default).
};
static_assert(std::is_standard_layout_v<NavResult>,
              "NavResult must be standard-layout for the B1a→B1b cross-module seam (D-8)");

// Fixed nav-graph capacity (BSS static in the brain; NOT stack-allocate NavArena).
// FR-NAVTOPOLOGY: the box-aware evaluator emits up to ~16 edges/node (4 cardinal + 4 diagonal +
// 4 step-up + safe-drop + jump-gap), so the edge cap is 16× the node cap (excess fails cleanly).
// 16384 (2026-08-08, operator's range directive): R=24 explore is 49^3 = 117,649 cells; the old
// 8192 could silently truncate the graph on dense terrain at wide R (the PF0.1 guard). BSS-only
// cost (~2x arena + edge pool); the A* still early-exits at the goal frontier.
static constexpr std::uint32_t kNavMaxNodes = 16384u;
static constexpr std::uint32_t kNavMaxEdges = kNavMaxNodes * 16u;

// The concrete arena type the caller owns once and passes per call (~328 KB; pre-allocate at startup).
using NavArena = phyriad::search::SearchArena<kNavMaxNodes>;

namespace sh = phyriad::voyager::shm;

// B1a entry points (LocalNav.cpp):
// Build the nav graph from the latest localmap + run A* to the frontier nearest the goal.
// Signature UNCHANGED (FR-MININGNAV A); the dig-edge set is controlled by the pick tier below.
NavResult local_nav(const sh::LocalMapPayload& map, float ax, float ay, float az,
                    float goal_x, float goal_y, float goal_z,
                    NavArena& arena) noexcept;

// Set the agent's best pickaxe tier before local_nav (file-static, zero-alloc per D-2).
//   0 = no pickaxe (bare hand) → NO dig edges at all (all solid cells remain impassable).
//   1 = wood / stone-tier pickaxe.
//   2 = iron-tier pickaxe.
//   3 = diamond / netherite pickaxe (dig costs halved → A* digs more readily).
// Default is 0 so pre-existing call-sites that never call this get zero dig edges.
void local_nav_set_pick_tier(std::uint8_t tier) noexcept;

// BRIDGE (obstacle course 6): how many placeable blocks the agent carries (vanilla BlockItem
// count from the inventory's placeable bit). 0 = no place edges (the default — pre-existing
// call-sites unaffected). >0 enables cardinal same-level PLACE edges into bridgeable void.
void local_nav_set_place_blocks(std::uint32_t n) noexcept;

// ── UB-A: committed escape from an enclosure (PHYRIAGER_INSTRUMENTAL_ESCALATION §2) ────────────
// Routes toward the nearest *perceived-open* escape: the walkable cell with the highest escape
// score (light_weight × light[] + open_weight × air-neighbour count) reachable from the agent.
// Reuses the SAME dig-aware A* as local_nav (s_pick_tier gates dig edges; set it before calling).
//
// Returns a committed `NavResult` (walk OR dig) without needing an external goal:
//   • If a reachable walkable cell scores better than the agent's own cell: A* there (may walk or dig).
//   • Else if a perceived breakable wall borders the agent: dig toward the brightest one
//     (commits to reshape the world — the Minecraft advantage). D-13: UNKNOWN/LAVA never cleared.
//   • Only when NO perceived escape AND no breakable wall: has_path=false (supervisor reveal-sweeps).
//
// Signature FROZEN (the supervisor wires against it). NavResult / follow_step reused as-is.
[[nodiscard]] NavResult local_nav_escape(const sh::LocalMapPayload& m,
                                         float px, float py, float pz, NavArena& arena) noexcept;

// ── NAV-A: goal-directed, reach-bounded local step (PHYRIAGER_MICROPATH_NAV §1) ─────────────────
// Returns the BEST EXECUTABLE LOCAL STEP toward (gx,gy,gz), re-evaluated every tick:
//   • Walkable next cell on the A* path → WALK into it (advance; dig_step=false).
//   • Adjacent breakable cell on the A* path (kReachCells=1) → DIG (dig_step=true).
//   • A* path cell not adjacent (jump-gap 2 blocks away) → WALK toward it (never a far dig).
//   • No A* path → GREEDY: pick the neighbour (|d|≤1 per axis) that most reduces dist-to-goal
//     and is executable — walkable→walk, adjacent breakable→dig. Down-diagonal (dx,−1,dz) digs
//     ARE allowed: this is the staircase-descend primitive.
//   • has_path=false ONLY when no goal-ward neighbour is walkable or adjacent-breakable
//     (every goal-ward cell is UNKNOWN/LAVA) → supervisor reveal-sweeps.
// No full path needed: partial perception is normal — commit to the local step and re-plan.
// D-13: UNKNOWN (byte-0) and LAVA are NEVER targeted or dug. D-2 zero-alloc (BSS arenas reused).
// Signature FROZEN (supervisor wires NAV-B against it). Use local_nav_set_pick_tier before calling.
[[nodiscard]] NavResult local_nav_micro(const sh::LocalMapPayload& m,
                                        float px, float py, float pz,
                                        float gx, float gy, float gz,
                                        NavArena& arena) noexcept;
// kReachCells: a dig is emitted ONLY when the target is within this many block offsets per axis
// (|dx|≤1, |dy|≤1, |dz|≤1 — arm's reach). A farther breakable cell → WALK to close the gap first.
static constexpr int kReachCells = 1;

// Convenience: write the command from a has_path result.
//   dig_step == true  → aim at step_* + attack=1 + has_move=0 + hold_slot=0x40 (ensure pickaxe).
//                       The caller (brain) sets yaw/pitch from step_* − agent_eye_pos (Piece B).
//   dig_step == false → walk/step (has_move=1, move_x/z=step_x/z, jump if step_y elevated).
void follow_step(const NavResult& nr, sh::RawCommand& out) noexcept;

// ── TOUCH-NAV: learned-blocked cells (honest physics feedback) ──────────────────────────────────
// The perception can mark a cell walkable (kWalkable) that the PHYSICS won't admit — a partial
// collision (pointed dripstone) or a solid destination-head cell. A commanded WALK toward such a
// cell produces ~0 real displacement (walk-in-place). That is 100 %-honest information — a human
// feels the wall. When the brain detects that failed move-expectation it calls mark_blocked; the
// nav then STOPS routing a walk INTO that world cell (link/greedy suppress it) and — since the cell
// is solid-in-effect — lets the dig machinery mine a real way out instead (the agent has a pick).
//
// The store is a nav-local fixed ring (D-4, kTouchBlockCap) in BSS — NOT SeenMap: a learned-block
// is an EPHEMERAL physics hypothesis that must DECAY (the world changes; dripstone is mineable) and
// must NOT persist across a restart (that would leave stale phantom-walls), whereas SeenMap is
// durable perception memory saved to disk. Different lifecycle → different home. The ONLY consumer
// is the nav, so it lives here (D-16, one owner). World-keyed (the localmap window moves each tick).
namespace touchnav {
inline constexpr std::uint32_t kTouchBlockCap    = 64u;    // D-4 fixed ring capacity
inline constexpr std::uint64_t kTouchBlockTtl    = 1200u;  // TTL in ticks (~60 s @ 20 Hz) — then decays
} // namespace touchnav

// Advance the learned-block clock to `now_tick` and drop expired entries. Call ~once per brain tick
// BEFORE any local_nav* call so build_graph reads a current window (zero-alloc; noexcept).
void local_nav_touch_tick(std::uint64_t now_tick) noexcept;

// Mark the world cell (wx,wy,wz) blocked-in-effect (a commanded walk from (fx,fy,fz) did not move).
// Refreshes the TTL if already present; evicts the soonest-expiring entry when full. Never no-ops on
// a full ring. `now_tick` stamps the entry (expire = now + kTouchBlockTtl).
void local_nav_mark_blocked(std::int32_t wx, std::int32_t wy, std::int32_t wz,
                            std::int32_t fx, std::int32_t fy, std::int32_t fz,
                            std::uint64_t now_tick) noexcept;

// Clear the learned-block on the world cell (wx,wy,wz) if present (e.g. the agent just entered it →
// it is walkable after all). No-op if absent. Also clears on world-reload via local_nav_clear_blocked.
void local_nav_clear_blocked_cell(std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept;

// Clear ALL learned-blocks (teleport / world reload / test reset).
void local_nav_clear_blocked() noexcept;

// Introspection (tests / telemetry): live (non-expired) count, and whether a world cell is blocked.
[[nodiscard]] std::uint32_t local_nav_blocked_count() noexcept;
[[nodiscard]] bool local_nav_is_blocked(std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
