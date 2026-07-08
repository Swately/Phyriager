// apps/voyager_agent/include/voyager/pods/ActionPods.hpp
// Action-side PODs for the Phyriad-native Voyager agent (S1, VOYAGER_AGENT_DESIGN §3).
//
// Three PODs carrying agent decisions and learned state:
//   GameAction   (32 B) — one game action emitted by the agent; rides L2a
//                         Publisher<GameAction,64> (action queue, drained each MC tick).
//   MissionFact  (72 B) — one active/completed mission goal; rides L2b
//                         Category<MissionFact,8> (≤8 concurrent goals).
//   SkillFact   (104 B) — one learned skill; rides L2b Category<SkillFact,256>
//                         (the agent's persistent skill library).
//
// All sizeofs are empirically verified (HOLONIUM_AUDIT_LOG.md audit #3, gcc 15.2.0).
// All types satisfy schema::PodMessage<T> and are asserted via PHYRIAD_ASSERT_POD.
//
// DO NOT add virtual functions, std::string, heap members, or non-trivial constructors.
// DO NOT change field layouts without re-running audit #3 and updating §3 of the spine.
#pragma once
#include <phyriad/schema/PodMessage.hpp>
#include <cstdint>

namespace phyriad::voyager {

// ── ActionKind ────────────────────────────────────────────────────────────────
// Discriminant for GameAction::action_kind. Kept as a plain enum (not enum class)
// so it truncates cleanly into a uint8_t without a cast.
enum ActionKind : uint8_t {
    kActionNone       = 0,
    kActionPlaceBlock = 1,
    kActionBreakBlock = 2,
    kActionMoveTo     = 3,
    kActionLookAt     = 4,
    kActionAttack     = 5,
    kActionCraft      = 6,
    kActionChat       = 7,
    kActionSleep      = 8,
};

// ── GameAction ────────────────────────────────────────────────────────────────
// One game action emitted by the Planner into the action queue. The JNI thread
// drains the Publisher<GameAction,64> ring each Minecraft tick and executes
// up to 4 actions per tick.
//
// flags bits:
//   0x1 IMMEDIATE — execute in the same tick as drained (no animation; e.g. look_at)
//   0x2 QUEUED    — enqueue in Fabric FSM (has animation, 1–3 tick duration; e.g. break)
//
// arg_i / arg_f semantics are action_kind-specific:
//   kActionPlaceBlock: arg_i=item_id, arg_f={block_x, block_y, block_z}
//   kActionBreakBlock: arg_f={block_x, block_y, block_z}
//   kActionMoveTo:     arg_f={dest_x, dest_y, dest_z}
//   kActionLookAt:     arg_f={pitch, yaw, 0.0f}
//   kActionAttack:     arg_i=entity_id
//   kActionCraft:      arg_i=item_id, arg_f[0]=count
//   kActionChat:       (message carried out-of-band via a separate mechanism)
//   kActionSleep:      no args
//
// Layout (verified — note 4 B implicit padding between arg_f[2] and request_id
// required for uint64_t 8-byte alignment; total 32 B):
//   action_kind  (uint8_t   =  1 B)
//   flags        (uint8_t   =  1 B)
//   _pad         (uint16_t  =  2 B)    ← explicit padding to align arg_i
//   arg_i        (int32_t   =  4 B)    ← integer argument (item_id, entity_id, …)
//   arg_f[3]     (float[3]  = 12 B)    ← float arguments (coords, angles, …)
//   [4 B implicit padding for request_id alignment]
//   request_id   (uint64_t  =  8 B)    ← opaque link to the LLM turn that chose this
//   total = 1+1+2+4+12+4(implicit)+8 = 32 B; alignas(8) → multiple of 8 ✓
struct alignas(8) GameAction {
    uint8_t  action_kind;   // ActionKind discriminant
    uint8_t  flags;         // IMMEDIATE=0x1, QUEUED=0x2
    uint16_t _pad;          // explicit padding
    int32_t  arg_i;         // integer argument (item_id, entity_id, count, …)
    float    arg_f[3];      // float arguments (block coords, look angles, …)
    uint64_t request_id;    // opaque: which LLM turn produced this action
};
static_assert(sizeof(GameAction) == 32,
    "GameAction must be exactly 32 B (VOYAGER_AGENT_DESIGN.md §3; 4 B implicit padding before request_id)");
PHYRIAD_ASSERT_POD(GameAction);

// ── MissionStatus ─────────────────────────────────────────────────────────────
enum MissionStatus : uint8_t {
    kMissionActive    = 0,
    kMissionCompleted = 1,
    kMissionAborted   = 2,
};

// ── MissionFact ───────────────────────────────────────────────────────────────
// One agent mission (goal). Rides L2b Category<MissionFact,8> — at most 8 missions
// can be active concurrently (one per Category slot). Persists across ticks until
// explicitly completed or aborted via the mission management tools.
//
// Layout (verified):
//   goal[56]     (char[]    = 56 B)   ← NUL-padded goal description string
//   status       (uint8_t   =  1 B)   ← MissionStatus discriminant
//   _pad[3]      (uint8_t[] =  3 B)   ← explicit padding to align start_tick
//   start_tick   (uint32_t  =  4 B)   ← game tick when mission was started
//   end_tick     (uint32_t  =  4 B)   ← game tick when completed/aborted; 0 if active
//   total (before trailing pad) = 56+1+3+4+4 = 68 B
//   alignas(8) → size rounded to next multiple of 8 → 72 B (4 B trailing padding)
struct alignas(8) MissionFact {
    char     goal[56];      // NUL-padded mission goal description
    uint8_t  status;        // MissionStatus: 0=active 1=completed 2=aborted
    uint8_t  _pad[3];       // explicit padding
    uint32_t start_tick;    // game tick when start_mission tool was called
    uint32_t end_tick;      // game tick when closed; 0 while active
};
static_assert(sizeof(MissionFact) == 72,
    "MissionFact must be exactly 72 B (VOYAGER_AGENT_DESIGN.md §3; 4 B trailing padding from alignas(8))");
PHYRIAD_ASSERT_POD(MissionFact);

// ── SkillFact ─────────────────────────────────────────────────────────────────
// One learned skill in the agent's persistent skill library. Rides L2b
// Category<SkillFact,256> — the library holds up to 256 skills across sessions
// (the SHM region survives process restarts on the same machine until reboot).
//
// The Planner reads the top-8 skills by success_count on each tick and includes
// their descriptions in the system prompt to leverage learned patterns.
//
// Layout (verified):
//   name[32]           (char[]    = 32 B)   ← NUL-padded skill name
//   success_count      (uint32_t  =  4 B)
//   failure_count      (uint32_t  =  4 B)
//   last_success_tick  (uint64_t  =  8 B)   ← for recency scoring
//   description[56]    (char[]    = 56 B)   ← NUL-padded description for LLM prompt
//   total = 32+4+4+8+56 = 104 B; alignas(8) → no trailing padding needed (104 % 8 == 0)
struct alignas(8) SkillFact {
    char     name[32];              // skill name, NUL-padded (e.g. "craft_wooden_pickaxe")
    uint32_t success_count;         // times this skill was executed successfully
    uint32_t failure_count;         // times this skill failed
    uint64_t last_success_tick;     // game tick of the most recent successful execution
    char     description[56];       // NUL-padded, included in Planner prompt
};
static_assert(sizeof(SkillFact) == 104,
    "SkillFact must be exactly 104 B (VOYAGER_AGENT_DESIGN.md §3)");
PHYRIAD_ASSERT_POD(SkillFact);

} // namespace phyriad::voyager
// Made with my soul - Swately <3
