// apps/voyager_agent/include/voyager/Enchanting.hpp
// LOOPS · MP-5 — XP, ENCHANTING & REPAIR (the power loop; Mending closes MP-2's durability loop). See
// PHYRIAGER_MP5_XP_ENCHANT_HANDOFF.md + PHYRIAGER_LOOPS_MASTER_PLAN.md (§0 honesty, §1a goal layer,
// §1b aim_and_use, §1c Interact, §1d interactables[]/gear[], §2 module pattern, §4 arbiter rank).
//
// A PURE decision function (the MP-0 / Vitals-Combat-Shelter-Equipment pattern): it reads the HONEST
// perception (own HUD: xp_level + gear[] + inventory, and SEEN-in-reach stations via interactables[])
// plus a tiny hysteresis state, and returns ONE of: BuildStation (no enchant table / anvil at base →
// obtain one), Enchant (table-enchant a plain key item when XP + lapis allow), AnvilCombine (apply an
// enchanted book — deterministic, the preferred Mending path), AnvilRepair (an anvil + the gear's
// material repairs a worn ENCHANTED item — cheaper than re-craft, keeps the enchants), or None. It
// does NOT touch the brain, the contract, the arbiter, MaintenanceGoals.hpp, WorldGraph, Equipment, or
// sibling modules — the supervisor wires the station Interact primitives + registers the goals.
//
// HONESTY (§0, operator-vetoed): real XP, real SEEN stations (interactables[], LoS-culled), real lapis/
// books consumed — no conjured enchants. The agent reads only its OWN gear/XP (HUD) + stations it sees.
//
// ── DATA GAPS this module flags (it ships the CONSUMING logic; the supervisor lands the data) ──────
//   1. ENCHANT XP COSTS are not in our game dumps. The vanilla constants are BUILT IN below
//      (enchant_cost::*) so the logic runs today; a small extract_enchant_costs.py (like recipes/fuels)
//      is the supervisor follow-up that should verify/refine them — see the report.
//   2. PER-ITEM ENCHANTMENTS are NOT in the v3 contract: gear[] carries {item_id, durability_pct,
//      slot_kind} but NO enchant list. So "is this slot enchanted / does it carry Mending" is tracked
//      in EnchantState (the agent KNOWS what it enchanted — it did it; honest, like its own inventory).
//      The supervisor sets the masks after a successful enchant; a future gear[].enchant_flags byte
//      would let the selector evaluate it directly. Flagged in the report.
//
// ── WAVE-1 SPINE (both landed): W1b gear[]/interactables[] (xp_level was already perceived) + W1a
//    MaintenanceGoals.hpp (consumed via __has_include; a §1a-verbatim fallback compiles only if absent).
//
// Dogmas: D-2 zero-alloc per tick (pure, no heap — measured in the test); D-4 fixed-cap loops over the
// 5 gear slots / kMaxInteract / kMaxInv; D-7 noexcept; D-8 POD decision struct.
#pragma once
#include "voyager/ShmChannels.hpp"   // shm::RawPerception (vitals.xp_level + gear[] + interactables[] + inv[])

#include <cstdint>

// ── W1a spine: consume the real MaintenanceGoals.hpp when present, else a verbatim fallback ────────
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

// What the power loop wants this tick — VERBATIM from the handoff seam.
enum class EnchantAct : std::uint8_t { None, BuildStation, Enchant, AnvilRepair, AnvilCombine };

[[nodiscard]] const char* enchant_act_name(EnchantAct a) noexcept;

// POD decision struct — VERBATIM from the handoff seam (D-8). The supervisor turns Enchant/Anvil* into
// the station Interact primitive (aim_and_use at the station with the gear/book/material in hand), and
// BuildStation into the planner obtaining `want_block` then placing it.
struct EnchantDecision {
    EnchantAct    act        = EnchantAct::None;
    float         urgency    = 0.0f;     // ench_urg::* (arb::URG_* scale); 0 = nothing this tick
    float         tx = 0.f, ty = 0.f, tz = 0.f;  // the station to use (WORLD coords; 0 for BuildStation)
    std::uint8_t  gear_slot  = 0xFF;     // the gear slot (gear::*) to enchant / repair (0xFF = none)
    std::uint16_t want_block = 0u;       // BuildStation: the station item id to obtain (table / anvil)
};

// Hysteresis (no globals — the caller owns it). The masks ARE the enchant perception the v3 contract
// lacks (gap #2 above): the supervisor sets a slot's bit after a successful enchant. `busy_slot` pins
// the item mid-enhance so the agent finishes one op instead of thrashing between slots.
struct EnchantState {
    std::uint8_t enchanted_mask = 0u;    // bit (1<<gear_slot): that slot's item is already enchanted
    std::uint8_t mending_mask   = 0u;    // bit (1<<gear_slot): that slot carries MENDING (self-repairs from
                                         // XP → MP-2 STOPS re-crafting it; the loop-closer interplay)
    std::uint8_t busy_slot      = 0xFFu; // commit latch: the slot currently being enhanced (0xFF = none)
};

// ── Proposed arbiter urgencies (master-plan §4 — maintenance band: > Explore 10, < survival ≥60, and
// below Equipment's MISSING/WEAR: you must be EQUIPPED before you power up). Supervisor places them. ──
namespace ench_urg {
inline constexpr float REPAIR  = 28.0f;  // anvil-repair an enchanted durable before it breaks (preserve enchants)
inline constexpr float COMBINE = 17.0f;  // apply an enchanted book (DETERMINISTIC — the Mending path)
inline constexpr float ENCHANT = 16.0f;  // table-enchant a plain key item (power-up; the roll is random)
inline constexpr float BUILD   = 15.0f;  // obtain the missing station (enchant table / anvil) — loop infra
} // namespace ench_urg

// ── Built-in enchant/anvil XP-cost table (DATA GAP #1: not in our dumps — vanilla constants, refine
// via a supervisor extract_enchant_costs.py). The logic CONSUMES these; the report flags the gap. ──
namespace enchant_cost {
inline constexpr std::int32_t kTableMinXp = 30;  // require >= this XP level for a worthwhile table enchant
                                                 // (a max roll consumes up to 30 levels — the "good" enchant)
inline constexpr std::int32_t kAnvilMinXp = 5;   // anvil ops (repair / combine) cost levels; the EXACT per-op
                                                 // cost is item-prior-work-dependent and NOT in our dumps →
                                                 // this conservative floor is the flagged gap.
} // namespace enchant_cost

// ── Decision thresholds. ───────────────────────────────────────────────────────────────────────────
namespace ench_th {
inline constexpr std::uint8_t  kWornPct        = 50u;  // an ENCHANTED durable below this % → AnvilRepair
inline constexpr std::uint8_t  kNonDamage      = 255u; // gear durability_pct sentinel: non-damageable / N/A
inline constexpr std::uint16_t kLapisPerEnchant= 1u;   // a table enchant consumes 1..3 lapis; require >= 1
} // namespace ench_th

// Canonical item ids (index into apps/voyager_agent/data/item_table_26.1.2.json — the SINGLE SOURCE the
// mod fills inv[].item_id / gear[].item_id from). Stations, consumables, and the repair materials.
namespace ench_item {
inline constexpr std::uint16_t ENCHANTING_TABLE = 472u;
inline constexpr std::uint16_t ANVIL            = 31u;
inline constexpr std::uint16_t BOOKSHELF        = 145u;
inline constexpr std::uint16_t LAPIS            = 692u;  // lapis_lazuli
inline constexpr std::uint16_t BOOK             = 144u;
inline constexpr std::uint16_t ENCHANTED_BOOK   = 470u;
inline constexpr std::uint16_t DIAMOND          = 428u;  // diamond-tier repair material
inline constexpr std::uint16_t IRON_INGOT       = 655u;  // iron-tier repair material
inline constexpr std::uint16_t NETHERITE_INGOT  = 875u;  // netherite-tier repair material
} // namespace ench_item

// The enchant-worthy gear tiers (you don't enchant wood/stone/gold here — low value/durability).
enum class GearTier : std::uint8_t { Other = 0, Iron, Diamond, Netherite };

// ── Supervisor / test hooks (cold path, pure noexcept). ─────────────────────────────────────────
[[nodiscard]] GearTier      gear_tier(std::uint16_t item_id) noexcept;          // classify a gear item id
[[nodiscard]] bool          is_enchant_worthy(std::uint16_t item_id) noexcept;  // tier ∈ {Iron,Diamond,Netherite}
[[nodiscard]] std::uint16_t repair_material_for(std::uint16_t item_id) noexcept;// the anvil repair material (0=none)

// Pure, noexcept, zero-alloc. Returns the single power-loop act this tick.
[[nodiscard]] EnchantDecision enchant_decide(const shm::RawPerception& p, EnchantState& st) noexcept;

// ── EXPORTED standing-goal registry (master-plan §1a; the supervisor concatenates it). "Keep key gear
// enchanted, prioritise MENDING": the priority order is Mending tool ▸ weapon ▸ armour. NOTE the coarse
// encoding — MaintenanceGoal has no enchant field, so these reuse Tool/Weapon/Armor over the DIAMOND
// tier (Equipment keeps you in working IRON; this loop upgrades to enchanted DIAMOND). The ENCHANTED
// vs plain satisfaction is refined by EnchantState (gap #2), and the selector treats them below
// Equipment's must-have gear. Ids are item_table_26.1.2.json indices. ──────────────────────────────
inline constexpr MaintenanceGoal kEnchantGoals[] = {
    { MaintainKind::Tool,   439u /*diamond_pickaxe*/,    1u, 0u, 20.0f },  // MENDING tool — closes MP-2's loop
    { MaintainKind::Weapon, 442u /*diamond_sword*/,      1u, 0u, 18.0f },  // MENDING weapon
    { MaintainKind::Armor,  432u /*diamond_chestplate*/, 1u, 0u, 16.0f },  // MENDING/Protection armour (chest first)
    { MaintainKind::Armor,  433u /*diamond_helmet*/,     1u, 0u, 15.0f },
    { MaintainKind::Armor,  436u /*diamond_leggings*/,   1u, 0u, 15.0f },
    { MaintainKind::Armor,  431u /*diamond_boots*/,      1u, 0u, 14.0f },
};
inline constexpr int kEnchantGoalCount = static_cast<int>(sizeof(kEnchantGoals) / sizeof(kEnchantGoals[0]));

} // namespace phyriad::voyager
// Made with my soul - Swately <3
