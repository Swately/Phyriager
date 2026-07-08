// apps/voyager_agent/include/voyager/Equipment.hpp
// MP-2 · EQUIPMENT economy (durability → craft-replace, equip armour, tier up) — a PURE decision
// module for the self-sustenance spine (PHYRIAGER_LOOPS_MASTER_PLAN §1a/§2 module pattern).
//
// Same shape as SurvivalVitals / Combat / Shelter: read the HONEST perception (own HUD: caps,
// held tool + durability, inventory) + a tiny hysteresis state, return one equipment act this tick
// (CraftReplace / Equip / TierUp / None) and EXPORT a MaintenanceGoal[] registry the supervisor
// concatenates. It does NOT touch phyriager_brain.cpp, AgentBlackboard.hpp, arb::,
// MaintenanceGoals.hpp, WorldGraph.*, the contract, or sibling modules — the supervisor wires the
// `Equip` primitive, registers the goals, and places the arb urgency.
//
// Honesty (master-plan §0, operator-vetoed): reads ONLY the agent's own HUD/inventory — no conjured
// gear. The agent re-crafts BEFORE a durable breaks (durability %), so it is never caught bare. The
// RecipePlanner/WorldGraph compute HOW to obtain `want_item`; this module only decides WHAT to keep.
//
// ── WAVE-1 SPINE (both landed mid-authoring; this module composes with the real headers) ─────────
//   * W1b `RawPerception.gear[]` (per-slot {item_id, durability_pct 0..100; 255=N/A}) IS landed — we
//     read it as the honest per-slot source (gear[MAINHAND] held tool + gear[HELMET..BOOTS] worn
//     armour): precise wear, worn-tier, and worn-vs-carried armour. `caps` gives clean ownership for
//     the missing-check; `inv[]` gives crafting materials + carried armour to equip. (If a future
//     build predates gear[], the missing/ownership path via `caps` + `vitals.held_durability` is the
//     documented degrade — but gear[] is the contract today.)
//   * W1a `MaintenanceGoals.hpp` (supervisor-owned) IS landed — we #include it via __has_include and
//     consume the pinned MaintainKind/MaintenanceGoal. A §1a-VERBATIM fallback below compiles ONLY
//     when the header is absent (older checkout); when present it compiles OUT (no redefinition, and
//     we never edit/own that file).
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops over
// the inventory; D-7 noexcept; D-8 POD decision struct.
#pragma once
#include "voyager/ShmChannels.hpp"   // shm::RawPerception (caps + held_durability + inv)

#include <cstdint>

// ── W1a spine: consume the real MaintenanceGoals.hpp when it lands, else a verbatim fallback ──────
#if defined(__has_include)
#  if __has_include("voyager/MaintenanceGoals.hpp")
#    include "voyager/MaintenanceGoals.hpp"
#    define PHYRIAGER_HAVE_MAINTENANCE_GOALS 1
#  endif
#endif
#ifndef PHYRIAGER_HAVE_MAINTENANCE_GOALS
// MaintenanceGoals.hpp (W1a) not landed yet — provide the §1a types VERBATIM so loop registries
// compile in wave 2. Guarded by a shared macro so several loop headers carrying the identical
// fallback in one TU don't redefine it; supersceded entirely once the real header lands.
#  ifndef PHYRIAGER_MAINTENANCE_GOAL_FALLBACK
#    define PHYRIAGER_MAINTENANCE_GOAL_FALLBACK 1
namespace phyriad::voyager {
enum class MaintainKind : std::uint8_t { None, Tool, Weapon, Armor, FoodStock, Light, ProcessRaw, BaseInfra };
struct MaintenanceGoal {
    MaintainKind  kind;
    std::uint16_t item;               // canonical item to keep (0 = category, resolved by the planner)
    std::uint16_t min_count;          // keep >= this many (stock); 1 for a single durable
    std::uint8_t  min_durability_pct; // durable: re-acquire if best-held durability % below this (0 = ignore)
    float         priority;           // selection rank (NOT arb::URG_*; goal priority, pre-arbiter)
};
} // namespace phyriad::voyager
#  endif
#endif

namespace phyriad::voyager {

// ── Proposed arbiter urgencies (master-plan §4 — maintenance band: > Hunger 25, < active Mine/Chop).
// The supervisor adds these to `arb::`; this module uses them locally so the decision's `urgency` is
// already on the arb::URG_* scale. A maintenance goal never overrides a life-threat (Survival
// preempts) — it fills the safe time.
namespace equip_urg {
inline constexpr float MISSING = 35.0f;  // a core durable (pickaxe/sword) is MISSING — can't do core work
inline constexpr float WEAR    = 30.0f;  // a held tool is about to break — replace BEFORE it does
inline constexpr float ARMOR   = 30.0f;  // own armour not worn — wear it (defensive)
inline constexpr float TIERUP  = 18.0f;  // a better tier is now craftable — upgrade when convenient (< Hunger 25)
} // namespace equip_urg

// ── Decision thresholds (durability % to act on). ────────────────────────────────────────────────
namespace equip_th {
inline constexpr std::uint8_t kToolDurPct  = 25u;  // tool durability % below this → CraftReplace (before break)
inline constexpr std::uint8_t kArmorDurPct = 20u;  // armour durability % below this → CraftReplace (needs gear[])
inline constexpr std::uint8_t kDurClearPct = 90u;  // hysteresis: latch clears once a fresh durable (>= this %) is held
inline constexpr int          kIronForPick = 3;    // iron ingots needed to craft an iron pickaxe (tier-up gate)
} // namespace equip_th

enum class EquipAct : std::uint8_t { None, CraftReplace, Equip, TierUp };

[[nodiscard]] const char* equip_act_name(EquipAct a) noexcept;

// POD decision (D-8). Default = no equipment concern this tick. Field order matches the handoff seam.
struct EquipDecision {
    EquipAct      act        = EquipAct::None;
    float         urgency    = 0.0f;     // equip_urg::* (arb::URG_* scale); 0 = nothing
    std::uint16_t want_item  = 0;        // CraftReplace/TierUp: the item to obtain (→ the planner)
    std::uint8_t  equip_slot = 0xFF;     // Equip: inventory slot of armour/weapon to wear/hold (0xFF = none)
};

// Hysteresis (no globals — the caller owns it). Latches once a held durable drops below the replace
// threshold so the decision doesn't thrash on/off while durability hovers at the boundary.
struct EquipState {
    bool replacing = false;   // latched: keep CraftReplace until a fresh durable (>= kDurClearPct) is held
};

// Pure, noexcept, zero-alloc. Returns the equipment act this tick.
[[nodiscard]] EquipDecision equipment_decide(const shm::RawPerception& p, EquipState& st) noexcept;

// ── EXPORTED standing-goal registry (master-plan §1a; the supervisor concatenates it). Keep at least
// an iron pickaxe + iron sword (durability >= 25%) and the four iron armour pieces (>= 20%). `item`
// is the canonical tier to keep; the planner re-routes to a lower tier if iron is unreachable.
// Ids are item_table_26.1.2.json indices (the SINGLE SOURCE the mod fills inv[].item_id from).
inline constexpr MaintenanceGoal kEquipGoals[] = {
    { MaintainKind::Tool,   660u /*iron_pickaxe*/,    1u, 25u, 35.0f },
    { MaintainKind::Weapon, 663u /*iron_sword*/,      1u, 25u, 30.0f },
    { MaintainKind::Armor,  649u /*iron_chestplate*/, 1u, 20u, 27.0f },
    { MaintainKind::Armor,  652u /*iron_helmet*/,     1u, 20u, 26.0f },
    { MaintainKind::Armor,  656u /*iron_leggings*/,   1u, 20u, 26.0f },
    { MaintainKind::Armor,  647u /*iron_boots*/,      1u, 20u, 25.0f },
};
inline constexpr int kEquipGoalCount = static_cast<int>(sizeof(kEquipGoals) / sizeof(kEquipGoals[0]));

} // namespace phyriad::voyager
// Made with my soul - Swately <3
