// apps/voyager_agent/include/voyager/Farming.hpp
// LOOPS · MP-1b — FOOD via AGRICULTURE & HUSBANDRY (the SUSTAINABLE route). See
// PHYRIAGER_MP1B_FARMING_HANDOFF.md + PHYRIAGER_LOOPS_MASTER_PLAN.md (§0 honesty, §1a goal layer,
// §1b aim_and_use INTERACT verb, §1c Interact primitive, §1d the perception fields READ, §2 pattern).
//
// A PURE decision function (the MP-0 / Vitals-Combat-Shelter-HuntCook pattern): it reads the HONEST
// W1b perception — interactables[] (tillable soil + crops with maturity) and entities[] (animals with
// the baby/breedable Ent.flags) plus its own inventory (hoe / seeds / breeding food by fine item_id) —
// plus a tiny breed-target hysteresis, and returns ONE renewable-food act this tick: Harvest a ripe
// crop, Plant a seed on tilled soil, Till new soil with a hoe, Breed two adult animals, or None.
//
// It does NOT touch the brain, the contract, the arbiter, MaintenanceGoals.hpp, WorldGraph, or sibling
// modules — the supervisor wires the decision into the Interact primitive (aim_and_use at the target +
// hold the right slot) and registers this loop's standing goal. We READ the W1b fields; we never grow them.
//
// HONESTY (§0, operator-vetoed): act ONLY on PERCEIVED soil/crops/animals (interactables[]/flags) —
// no world scan, no conjured crops, no instant growth. Skip an act if the required tool/seed/food is
// not held. Real till/plant/harvest/feed at real targets (the supervisor's aim_and_use does the input).
//
// DEPENDS ON W1b (the batched perception bump): interactables[] crop maturity + Ent.flags baby/
// breedable. Authored against those PINNED fields; full LIVE behaviour needs W1b landed + the mod fill
// populating them. See the report for the W1b-dependency note (esp. the single TILLABLE_SOIL kind).
//
// Dogmas: noexcept + ZERO heap (D-2 — the test asserts operator-new == 0), fixed-cap loops over
// kMaxInteract / kMaxEnt / kMaxInv (D-4), POD decision struct (D-8). No per-tick alloc, no std::sort.
#pragma once
#include <cstdint>
#include "voyager/ShmChannels.hpp"        // interactables[] (kind/state/dx..), Ent.flags, inv[].item_id
#include "voyager/MaintenanceGoals.hpp"   // §1a spine — INCLUDE only (the supervisor owns this file)

namespace phyriad::voyager {

// What the farming loop wants this tick (handoff seam, verbatim).
enum class FarmAct : std::uint8_t { None, Till, Plant, Harvest, Breed };

[[nodiscard]] const char* farm_act_name(FarmAct a) noexcept;

// POD decision (D-8). The supervisor turns each act into an Interact primitive (aim_and_use at the
// target world point + hold_slot the right hotbar tool/seed/food, then `use`); Harvest punches the crop.
struct FarmDecision {
    FarmAct      act       = FarmAct::None;
    float        urgency   = 0.0f;          // farm::URG_* (arb::URG_* scale; maps post-arbitration — see report)
    float        tx = 0.f, ty = 0.f, tz = 0.f;  // the soil / crop / animal to Interact with (WORLD coords)
    std::uint8_t hold_slot = 0xFF;          // hotbar slot: hoe (Till) / seed (Plant) / food (Breed); 0xFF = none/Harvest
};

// Cross-tick breed-target hysteresis (animals MOVE; crops/soil are static so need no lock). Commit to
// one breeding partner a few ticks so two nearby animals don't make the feed target thrash.
struct FarmState {
    float        breed_dx = 0.f, breed_dz = 0.f;  // committed breed-partner bearing; (0,0) = none
    std::uint8_t commit_ticks = 0u;               // ticks left committed to the breed target
};

// ── Tunables (PROPOSED; the supervisor places them — see the report). ─────────────────────────────
namespace farm {
// Maintenance band on the arb ladder (§4): above Explore(10)/Hunger(25), BELOW survival (Shelter≥40,
// HungerCrit 75, ...) and below Mine/Chop(50-55). Farming fills the safe time; survival always preempts.
inline constexpr float         URG_FARM      = 30.0f;  // Harvest / Plant / Till
inline constexpr float         URG_BREED     = 28.0f;  // Breed (least time-sensitive — animals don't spoil)
inline constexpr float         GOAL_PRIORITY = 28.0f;  // §1a selection rank (pre-arbiter; NOT an arb urgency)
inline constexpr std::uint8_t  kMatureAge    = 7u;     // §1d CROP state == age; ripe wheat/carrot/potato = 7
inline constexpr float         kSoilRange    = 6.0f;   // act on tillable soil / crops within this range (blocks)
inline constexpr float         kBreedRange   = 10.0f;  // breed animals seen within this range (blocks)
inline constexpr std::uint16_t kCropFoodMin  = 8u;     // keep >= this many crop-derived food (the FoodStock N)
inline constexpr std::uint16_t kRepCropFood  = 198u;   // carrot — representative renewable crop food (edible)
} // namespace farm

// EXPORTED registry (§1a / §2): this loop's standing goal — keep >= kCropFoodMin renewable crop food.
// The supervisor concatenates every loop's registry into the global table fed to select_maintenance_goal.
// (item = a representative crop food; the supervisor may instead count the FoodStock CATEGORY — see report.
// Livestock "breeding-pair upkeep" has no MaintainKind, so it is driven by farm_decide's Breed act, not here.)
inline constexpr MaintenanceGoal kFarmGoals[] = {
    { MaintainKind::FoodStock, farm::kRepCropFood, farm::kCropFoodMin, 0u, farm::GOAL_PRIORITY },
};
inline constexpr int kFarmGoalsCount = static_cast<int>(sizeof(kFarmGoals) / sizeof(kFarmGoals[0]));

// Pure, noexcept, zero-alloc. Reads ONLY interactables[] (SEEN soil/crops) + entities[] (SEEN animals)
// + own inventory — never a block/mob radar. Priority: Harvest > Plant > Till > Breed > None.
[[nodiscard]] FarmDecision farm_decide(const shm::RawPerception& p, FarmState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
