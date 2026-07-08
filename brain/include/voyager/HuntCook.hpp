// apps/voyager_agent/include/voyager/HuntCook.hpp
// LOOPS · MP-1a — FOOD via HUNT & COOK (the fast renewable food loop). See
// PHYRIAGER_MP1A_HUNTCOOK_HANDOFF.md + PHYRIAGER_LOOPS_MASTER_PLAN.md (§0 honesty, §1a goal layer,
// §1c KillForDrop, §2 module pattern, §4 arbiter rank).
//
// A PURE decision function (the MP-0 / Vitals-Combat-Shelter pattern): it reads the HONEST
// perception (seen entities + own inventory + caps) plus its own target-lock hysteresis, and returns
// ONE of: Cook (smelt raw meat → cooked, via the FR-SMELT seam), Hunt (target a SEEN passive animal
// for the supervisor's KillForDrop), or None. It does NOT touch the brain, the contract, the arbiter,
// MaintenanceGoals, WorldGraph, or sibling modules — the supervisor wires the decision + the
// KillForDrop primitive + registers this loop's standing goals.
//
// HONESTY (§0, operator-vetoed): hunt ONLY animals the agent SEES (entities[]), only toward the
// food-stock deficit (NO needless slaughter), and skip babies. Cook is a REAL furnace cook (real
// fuel + real time via RawCommand.smelt_item) — no conjured meat, no instant processing.
//
// Dogmas: noexcept + ZERO heap (D-2 — the test asserts operator-new == 0), fixed-cap loops over
// kMaxEnt / kMaxInv (D-4), POD decision struct (D-8). No per-tick allocation, no std::sort.
#pragma once
#include <cstdint>
#include "voyager/ShmChannels.hpp"      // shm::RawPerception (entities/inv/caps/food), ent::PASSIVE

// ── §1a maintenance-goal layer — the PINNED spine (supervisor-owned, wave W1a). ───────────────────
// Until MaintenanceGoals.hpp lands, mirror the PINNED §1a types locally so this module COMPILES and
// tests NOW; __has_include swaps to the real header the instant the supervisor publishes it (identical
// layout → zero drift). We never EDIT/CREATE their file. The fallback is keyed on a SHARED guard so
// that if several loop modules ship the same fallback into one TU pre-spine, only the first defines it.
#if defined(__has_include)
#  if __has_include("voyager/MaintenanceGoals.hpp")
#    include "voyager/MaintenanceGoals.hpp"
#    define PHYRIAGER_MAINTENANCE_GOALS_PROVIDED 1
#  endif
#endif
#if !defined(PHYRIAGER_MAINTENANCE_GOALS_PROVIDED) && !defined(PHYRIAGER_MAINTENANCE_GOAL_FALLBACK)
#define PHYRIAGER_MAINTENANCE_GOAL_FALLBACK 1
namespace phyriad::voyager {
// VERBATIM from LOOPS_MASTER_PLAN §1a — keep byte-identical to the supervisor's header.
enum class MaintainKind : std::uint8_t { None, Tool, Weapon, Armor, FoodStock, Light, ProcessRaw, BaseInfra };
struct MaintenanceGoal {
    MaintainKind  kind;
    std::uint16_t item;               // canonical item to keep (0 = category, resolved by the planner)
    std::uint16_t min_count;          // keep >= this many (stock); 1 for a single durable
    std::uint8_t  min_durability_pct; // durable: re-acquire below this best-held % (0 = ignore)
    float         priority;           // selection rank (NOT arb::URG_*; goal priority, pre-arbiter)
};
} // namespace phyriad::voyager
#endif

namespace phyriad::voyager {

// What the food loop wants this tick.
enum class HuntCookAct : std::uint8_t { None, Hunt, Cook };

[[nodiscard]] const char* huntcook_act_name(HuntCookAct a) noexcept;

// The decision struct — VERBATIM from the handoff. POD (D-8): the supervisor turns Hunt into a
// KillForDrop primitive (approach + attack + collect) and Cook into RawCommand.smelt_item.
struct HuntCookDecision {
    HuntCookAct   act         = HuntCookAct::None;
    float         urgency     = 0.0f;        // huntcook::URG_* (arb scale; maps to arb::URG_*, see report)
    float         tx = 0.f, ty = 0.f, tz = 0.f;   // Hunt: the target animal in WORLD coords
    std::uint16_t cook_result = 0u;          // Cook: cooked-food item id to smelt (→ RawCommand.smelt_item)
};

// Cross-tick target-lock hysteresis — like CombatState. Commit to one animal a few ticks so two
// nearby animals don't make the hunt target thrash.
struct HuntCookState {
    float        locked_dx = 0.f, locked_dz = 0.f;  // engaged animal's relative bearing; (0,0) = none
    std::uint8_t commit_ticks = 0u;                 // ticks left committed to the locked target
};

// ── Tunables (PROPOSED; the supervisor places them — see the report). ─────────────────────────────
namespace huntcook {
inline constexpr float         URG_HUNTCOOK   = 35.0f;  // arb scale: above Explore(10)/Hunger(25), below survival (≥40)
inline constexpr float         GOAL_PRIORITY  = 30.0f;  // §1a selection rank (pre-arbiter; NOT an arb urgency)
inline constexpr std::uint16_t kFoodStockMin  = 8u;     // keep >= this many cooked-food items (the food-stock N)
inline constexpr float         kHuntRange     = 12.0f;  // only hunt a SEEN passive within this many blocks
inline constexpr float         kLockTol       = 4.0f;   // a candidate within this of the locked bearing = same animal
inline constexpr std::uint8_t  kCommitTicks   = 8u;     // hold a hunt target this many ticks (anti-thrash)
inline constexpr std::uint8_t  kEntFlagBaby   = 0x2u;   // §1d PINNED: Ent.flags bit1 = baby (mod fills post-W1b)
inline constexpr std::uint16_t kRepCookedFood = 277u;   // cooked_beef — the representative cooked-food goal item
} // namespace huntcook

// EXPORTED registry (§1a / §2): this loop's standing goal — keep >= kFoodStockMin cooked food. The
// supervisor concatenates every loop's registry into the global table fed to select_maintenance_goal.
// (item = a concrete cooked food; the supervisor may instead count the FoodStock CATEGORY — see report.)
inline constexpr MaintenanceGoal kFoodGoals[] = {
    { MaintainKind::FoodStock, huntcook::kRepCookedFood, huntcook::kFoodStockMin, 0u, huntcook::GOAL_PRIORITY },
};
inline constexpr int kFoodGoalsCount = static_cast<int>(sizeof(kFoodGoals) / sizeof(kFoodGoals[0]));

// Pure, noexcept, zero-alloc. Reads ONLY entities[] (seen) + own inventory/caps — never a mob radar.
[[nodiscard]] HuntCookDecision huntcook_decide(const shm::RawPerception& p, HuntCookState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
