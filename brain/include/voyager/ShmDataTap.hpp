// apps/voyager_agent/include/voyager/ShmDataTap.hpp
// DataTap backend over the SHM grifo (PHYRIAGER_IMPLEMENTATION_STRATEGIES.md §3).
//
// This is the perception/action backend the EXTERNAL brain runs the agent on: it reads
// the latest RawPerception snapshot (filled by Minecraft over the grifo) and presents it
// through the frozen DataTap seam, and it turns the planner's emitted GameActions into a
// RawCommand the mod applies as real input. All the analysis that today lives in the
// Java mod (find trees, build the observation, exploration) lives HERE in C++ — so it
// hot-reloads with the brain, never the game.
//
// The agent (VoyagerPlannerLogic) is unchanged: only the DataTap backend swaps from the
// in-process BridgeDataTap to this cross-process SHM backend (the seam's whole purpose).
#pragma once
#include "voyager/DataTap.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/AgentBlackboard.hpp"
#include "voyager/PerceptionCortex.hpp"   // CortexHeading (FR-PHYRIAGER-4)

#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

class BlockTable;   // FR-PHYRIAGER-10 — fine block identity (ctx holds a non-owning pointer)

// The brain's per-tick working state — the DataTap `ctx`.
struct ShmBrainCtx {
    shm::RawPerception perception{};       // latest snapshot read from the grifo
    bool               have_perception = false;

    shm::RawCommand    command{};          // populated by emit_action; brain writes it out
    bool               command_dirty = false;
    bool               nav_verified  = false; // THIS tick's move came from an A*-routed step (viable
                                              // by construction) — the ledge guard skips its veto.
                                              // Brain-internal only (never in the ABI); reset each
                                              // tick with the other per-tick flags. Added after the
                                              // guard's dominant-axis approximation false-positived
                                              // on a merged multi-turn path and froze the pursuit.
    double             explore_heading = 0.0;   // rotating exploration direction (deg)
    float              explore_x = 0.0f;        // committed explore waypoint (world x)
    float              explore_z = 0.0f;        // committed explore waypoint (world z)
    bool               has_explore = false;     // an explore leg is in progress

    // Short-term sight memory (active vision): the last resource block SEEN while scanning,
    // in world coords, with a decaying TTL — so the agent can walk to it after the head turns
    // away. What resource is tracked depends on the current gather phase (gather_block_cat).
    float              seen_resource_x = 0.0f;
    float              seen_resource_z = 0.0f;
    int                seen_resource_ttl = 0;    // ticks remaining before the memory fades
    bool               has_seen_resource = false;

    // Drop-collect preemption commitment + give-up state (auditor findings a/b/c).
    // emit_action's PRIORITY drop-collect pre-empt (walk onto a dropped item) used to hijack
    // locomotion for ANY in-band ITEM every tick with no timeout — an unreachable drop (landed
    // on the canopy, down a cliff, or jittering at the ~1.5 m dead-band) hijacked forever while
    // the agent orbited. This state commits to ONE drop, measures whether the agent is actually
    // closing on it, and BLACKLISTS a drop it cannot reach so the LLM/gather loop resumes.
    // Zero allocation (dogma 1+9): a fixed struct + a tiny fixed blacklist ring (D-4 caps).
    struct DropCollectState {
        bool          committed     = false;   // we are pre-empting toward a specific drop
        float         tgt_wx        = 0.0f;    // its WORLD x when committed (stable as we move)
        float         tgt_wz        = 0.0f;    // its WORLD z when committed
        std::uint64_t first_tick    = 0u;      // game_tick we first committed to it
        float         best_d2       = 0.0f;    // closest squared-distance to it seen so far
        std::uint64_t progress_tick = 0u;      // last tick best_d2 improved (we got closer)

        static constexpr int kBlacklistN = 4;  // drops we gave up on (fixed ring, D-4 cap)
        struct Entry {
            bool          used   = false;
            float         wx     = 0.0f;
            float         wz     = 0.0f;
            std::uint64_t expiry = 0u;         // game_tick at which this blacklist lapses
        };
        Entry         blacklist[kBlacklistN]{};
    };
    DropCollectState   drop_collect{};

    // FR-PHYRIAGER-3: current gather target set by the brain from the goal↔resource table
    // (gather_for_progress in phyriager_brain.cpp — single source, D-16).
    // 0 = not in a gathering phase (crafting / idle).
    std::uint8_t       gather_block_cat = 0u;    // block::* category to look for this tick
    std::uint16_t      gather_item_cat  = 0u;    // item::* the block drops when broken
    // FR-PHYRIAGER-10: optional FINE target block_id to prefer when aiming (0 = cat-only).
    std::uint16_t      gather_block_id  = 0u;
    // FR-PHYRIAGER-10: block_id of the ray the chop-aim is currently striking (0 = none).
    // emit_action sets it; the brain reads it for the fine tool/tier gate + the planner digest.
    std::uint16_t      aim_block_id     = 0u;

    // FR-PHYRIAGER-11: the data-driven planner's chosen craft RESULT item id for this tick
    // (0 = nothing craftable yet — waiting on ingredients). The brain loop sets it from
    // RecipePlanner::plan_next; emit_action's kActionCraft writes it into RawCommand.craft_item,
    // replacing the buggy caps-bit recipe selection (bug 2). Crafting by counted result, never
    // by a coarse "≥1 wood" capability bit.
    std::uint16_t      plan_craft_item_id = 0u;

    // FR-SMELT: the WorldGraph's chosen SMELT-by-RESULT item id for this tick (0 = not smelting).
    // Set in phyriager_brain.cpp from world_graph.plan() when the next primitive is Primitive::Smelt
    // (furnace + input + fuel already counted-satisfied); the brain writes it into RawCommand.smelt_item
    // (mirrors plan_craft_item_id → craft_item). The mod runs a REAL furnace cook (no instant smelt).
    std::uint16_t      plan_smelt_item_id = 0u;

    // FR-PHYRIAGER-4: perception cortex output — set by phyriager_brain.cpp before
    // planner.tick() each sweep. emit_action consumes cortex_heading for cortex-guided
    // exploration; cortex_digest is appended to the ENV observation for the LLM.
    CortexHeading      cortex_heading{};          // best direction + cost + boxed_in flag
    char               cortex_digest[32] = {};    // short peril/nav string for the LLM

    char               observation[200]{};  // analysis text built from the raw grid
    bool               have_player_cache = false;
    PlayerState        player_cache{};

    // Weighted arbitration: emit_action stamps how worthwhile the action it just emitted is
    // (arb::VAL_*). The brain's arbiter overrides with the reflex escape only when the
    // reflex's threat urgency exceeds this — so progress endures a safe nuisance, life wins.
    float              action_value = 0.0f;

    // FR-PHYRIAGER-1: emit_action declares the expectation for the action it just emitted.
    // The brain copies this into bb.expectation after planner.tick() (D-16 single source).
    Expectation        want{};

    // Shared coordination channel (holonic fleet). Not owned — points at the brain's
    // AgentBlackboard. The observation includes its goal + any reflex threat so the LLM
    // planner is aware of what the other holons posted.
    const AgentBlackboard* bb = nullptr;

    // FR-PHYRIAGER-10: canonical block table (not owned; set by the brain). Lets the drain
    // path append "see:<block_name>@Nm" for rays with fine identity (block_id != 0).
    const BlockTable* block_table = nullptr;
};

// Build a DataTap whose ctx is the brain state. ctx must outlive the DataTap.
[[nodiscard]] DataTap make_shm_datatap(ShmBrainCtx& ctx) noexcept;

// Analyse the raw category grid + entities into the agent-facing observation text
// (the C++ migration of the Java mod's buildObservation). Public for testing.
void build_observation_from_raw(const shm::RawPerception& p, char* out, std::size_t cap) noexcept;

// Active-vision memory (FR-PHYRIAGER-3): scan the FOV fan for the block category
// `target_cat`; if seen, remember its world position with a decaying TTL.  Called every
// brain tick so the agent retains what it glimpsed while sweeping its head.
// Special rule for LOG: prefers the trunk (LOG) over leaves (LEAVES approach-hint).
// target_cat == 0 → only decay the TTL (not in a gathering phase).
void update_seen_resource(ShmBrainCtx& ctx, std::uint8_t target_cat) noexcept;

// ── FR-PHYRIAGER-10: CHOP-AIM — strike the RIGHT block, not the nearest leaf ──────
// Scan the FOV fan for the closest ray whose cat == target_cat (and, when target_block_id
// != 0, prefer an exact block_id match) that is WITHIN the game's attack reach (max_reach
// blocks). Writes the grid cell (row,col) + its distance. Returns true if such a ray exists.
// HONEST: only rays the fan actually sees (no X-ray), only within real attack reach (no
// superhuman range). It NEVER returns a leaves ray when a LOG ray is in reach — the cat
// filter excludes off-target rays, which is the fix for the "aims at leaves" live bug. Pure
// (no ctx mutation) → unit-testable. noexcept, zero-alloc.
[[nodiscard]] bool pick_chop_ray(const shm::RawPerception& p, std::uint8_t target_cat,
                                 std::uint16_t target_block_id, float max_reach,
                                 int* out_row, int* out_col, float* out_dist) noexcept;

// Aim the command's camera at fan ray (row,col) using the EXACT grid-offset angles the fan
// is cast with (yaw = player.yaw + kVisHalfH·(2c/(COLS-1)-1); pitch likewise with kVisHalfV).
// This points straight down the ray that saw the target block — far more precise than
// reconstructing a world point at eye height. noexcept.
void aim_at_ray(ShmBrainCtx* c, int row, int col) noexcept;

// ── FR-PHYRIAGER-3 narration helpers (transparency, principle 8b) ─────────────────
// narrate_goal_transition: if new_goal differs from *prev_goal, writes "Goal: <new>" into
//   say_buf (truncated to say_cap) and copies new_goal into prev_goal[prev_cap].
//   Returns true when the say was updated; false when the goal is unchanged.
//   Call this ONCE per brain tick after strncpy(bb.goal, ...) to fire a one-shot event.
bool narrate_goal_transition(char* say_buf, std::size_t say_cap,
                              char* prev_goal, std::size_t prev_cap,
                              const char* new_goal) noexcept;

// narrate_verdict: if verdict is Success or Fail (not Pending), writes the narration
//   into say_buf (truncated to say_cap) using last_outcome as the outcome text.
//   Returns true when the say was updated.
//   Success  → "<last_outcome> ✓"
//   Fail     → "<last_outcome> — re-acquiring"
//   Pending  → no-op, returns false.
bool narrate_verdict(char* say_buf, std::size_t say_cap,
                     Verdict verdict, const char* last_outcome) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
