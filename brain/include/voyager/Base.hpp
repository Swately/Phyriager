// apps/voyager_agent/include/voyager/Base.hpp
// MP-3 · BASE, STORAGE & INVENTORY (chests, home, lighting) — a PURE decision module for the
// self-sustenance spine (PHYRIAGER_LOOPS_MASTER_PLAN §1a/§2 module pattern).
//
// Same shape as SurvivalVitals / Combat / Shelter / Equipment: read the HONEST perception (own HUD:
// inventory fullness, SEEN interactables, OPEN-container contents, light) + a tiny hysteresis state,
// return one base/storage act this tick (Deposit / PlaceChest / Withdraw / PlaceTorch / ReturnToBase
// / None) and EXPORT a MaintenanceGoal[] registry the supervisor concatenates. It does NOT touch
// phyriager_brain.cpp, AgentBlackboard.hpp, arb::, MaintenanceGoals.hpp, WorldGraph.*,
// ShmChannels.hpp, the placebook internals, or sibling modules — the supervisor wires the
// PlaceBlock/Interact primitives, pins the base site, and places the arb urgency.
//
// REUSES LandmarkMemory for the base SITE (a base = a pinned LmKind::Base landmark): `base_sync()`
// pulls the nearest Base landmark into BaseState (the supervisor calls it); `base_decide()` then
// reads st.base_*. No parallel base-coord store is invented.
//
// Honesty (master-plan §0, operator-vetoed): chest contents ONLY via interactables[] (SEEN, in
// reach) + the OPEN container (is_container_open) — no through-wall / unopened reads. Real
// place/open/deposit. Item keep/dump priority is the agent's OWN inventory (HUD).
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops over
// the inventory / interactables / container; D-7 noexcept; D-8 POD decision struct.
#pragma once
#include "voyager/ShmChannels.hpp"        // shm::RawPerception (inv, interactables, container, light)
#include "voyager/MaintenanceGoals.hpp"   // MaintainKind / MaintenanceGoal (pinned spine; NOT edited)
#include "voyager/LandmarkMemory.hpp"     // reuse for the base site (LmKind::Base; NOT duplicated)

#include <cstdint>

namespace phyriad::voyager {

// ── Proposed arbiter urgencies (master-plan §4 — maintenance band: survival preempts). The
// supervisor adds these to `arb::`; this module uses them locally so the decision's `urgency` is
// already on the arb::URG_* scale.
namespace base_urg {
inline constexpr float FULL    = 35.0f;  // inventory full — offload / expand / return (blocks the gather loop)
inline constexpr float LIGHT   = 30.0f;  // base dark — place a torch (suppress spawns)
inline constexpr float RESTOCK = 20.0f;  // withdraw a needed item from the OPEN chest (convenience)
} // namespace base_urg

// ── Decision thresholds. ─────────────────────────────────────────────────────────────────────────
namespace base_th {
inline constexpr std::uint8_t kFullCount  = 14u;  // inv_count >= this (of kMaxInv=16) → near-full → offload
inline constexpr std::uint8_t kRoomyCount = 10u;  // hysteresis: stop offloading once inv_count <= this
inline constexpr std::int32_t kDarkLight  = 7;    // light_level <= this near base → place a torch
inline constexpr float        kBaseNear   = 12.0f;// within this many blocks of base = "at/near base"
inline constexpr int          kTorchStock = 8;    // keep >= this many torches (Light goal / withdraw target)
} // namespace base_th

enum class BaseAct : std::uint8_t { None, PlaceChest, Deposit, Withdraw, PlaceTorch, ReturnToBase };

[[nodiscard]] const char* base_act_name(BaseAct a) noexcept;

// POD decision (D-8). Default = no base concern this tick. Field order matches the handoff seam.
struct BaseDecision {
    BaseAct      act     = BaseAct::None;
    float        urgency = 0.0f;          // base_urg::* (arb::URG_* scale); 0 = nothing
    float        tx = 0.f, ty = 0.f, tz = 0.f;  // where to place / the chest to use / the base coord
    std::uint8_t slot    = 0xFF;          // Deposit: inv slot to offload; PlaceTorch/PlaceChest: the block
                                          // slot; Withdraw: the OPEN-container slot to take from. 0xFF = none.
};

// Hysteresis + base site (no globals — the caller owns it). `base_*` is filled from the placebook
// via base_sync(); `offloading` latches a full-inventory clear-out so it doesn't thrash at the edge.
struct BaseState {
    bool  has_base   = false;
    float base_x = 0.f, base_y = 0.f, base_z = 0.f;
    bool  offloading = false;   // latched while clearing a full inventory (don't thrash deposit on/off)
};

// Pure, noexcept, zero-alloc. Returns the base/storage act this tick.
[[nodiscard]] BaseDecision base_decide(const shm::RawPerception& p, BaseState& st) noexcept;

// REUSE the placebook: pull the nearest pinned Base landmark near (fx,fy,fz) into BaseState (the
// supervisor calls this each tick; base_decide reads st.base_*). Reads LandmarkMemory's PINNED public
// API only — no duplication, no edit. noexcept, zero-alloc (nearest() is an O(kCap) scan).
void base_sync(BaseState& st, const LandmarkMemory& mem, float fx, float fy, float fz) noexcept;

// ── EXPORTED standing-goal registry (master-plan §1a; the supervisor concatenates it). Keep the base
// stations present + the area lit. Ids are item_table_26.1.2.json indices (the SINGLE SOURCE the mod
// fills inv[].item_id from).
inline constexpr MaintenanceGoal kBaseGoals[] = {
    { MaintainKind::BaseInfra, 320u  /*crafting_table*/, 1u, 0u, 22.0f },
    { MaintainKind::BaseInfra, 534u  /*furnace*/,        1u, 0u, 22.0f },
    { MaintainKind::BaseInfra, 229u  /*chest*/,          1u, 0u, 21.0f },
    { MaintainKind::Light,     1311u /*torch*/, base_th::kTorchStock, 0u, 20.0f }, // keep torches stocked
};
inline constexpr int kBaseGoalCount = static_cast<int>(sizeof(kBaseGoals) / sizeof(kBaseGoals[0]));

} // namespace phyriad::voyager
// Made with my soul - Swately <3
