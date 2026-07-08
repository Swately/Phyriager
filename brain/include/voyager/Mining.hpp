// apps/voyager_agent/include/voyager/Mining.hpp
// LOOPS · MP-4 — MINING & RESOURCE DESCENT (deliberate, not wandering). See
// PHYRIAGER_MP4_MINING_DESCENT_HANDOFF.md + PHYRIAGER_LOOPS_MASTER_PLAN.md (§0 honesty, §1a goal
// layer, §1c reuses Mine + nav, §2 module pattern, §4 arbiter rank).
//
// A PURE decision function (the MP-0 / Vitals-Combat-Shelter-HuntCook pattern): it reads the HONEST
// perception (own HUD: position/light/held-tool + inventory) and the LoS-culled localmap, plus a
// tiny dig-campaign + safety hysteresis state, and returns ONE of: DescendTo (staircase to the ore's
// statistically-right Y band), BranchMine (run a straight, safe 1×2 tunnel and mine the ore the FOV
// actually reveals), ReturnUp (inventory full / tool low / boxed in by hazard → ascend to offload),
// or None. It does NOT touch the brain, the contract, the arbiter, MaintenanceGoals.hpp, WorldGraph,
// or sibling modules — the supervisor wires the decision onto the existing Mine/StaircaseDown/nav
// primitives, sets the campaign from the selected maintenance goal, and places the arb urgency.
//
// HONESTY (§0, operator-vetoed): NO X-ray ore-finding. The agent goes to the statistically-right
// DEPTH like a player (the resource_depth knowledge, baked below from data/resource_depth_*.json),
// then mines what it ACTUALLY SEES (block::ORE in the localmap / FOV). It NEVER digs through a
// PERCEIVED lava/water hazard cell; UNKNOWN cells are not treated as danger (you reveal them as you
// tunnel — the per-tick re-check catches a hazard the instant it is seen). No teleport, no conjured ore.
//
// Dogmas: noexcept + ZERO heap (D-2 — the test asserts operator-new == 0), fixed-cap loops over the
// 4 cardinals / kMaxInv (D-4), POD decision struct (D-8). No per-tick allocation, no std::sort.
#pragma once
#include <cstdint>
#include "voyager/ShmChannels.hpp"      // shm::RawPerception (HUD/inv) + shm::LocalMapPayload + block::*

// ── §1a maintenance-goal layer — the PINNED spine (supervisor-owned, wave W1a). ───────────────────
// Mirror HuntCook/Equipment: __has_include the real header when it has landed; until then fall back to
// the byte-identical PINNED §1a types so this module COMPILES and tests NOW (identical layout → zero
// drift). We never EDIT/CREATE the supervisor's file. The fallback is keyed on a SHARED guard so that
// if several loop modules ship the same fallback into one TU pre-spine, only the first defines it.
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

// What the mining loop wants this tick — VERBATIM from the handoff seam.
enum class MineAct : std::uint8_t { None, DescendTo, BranchMine, ReturnUp };

[[nodiscard]] const char* mine_act_name(MineAct a) noexcept;

// The ore campaigns the loop knows how to descend for. The supervisor maps a selected maintenance
// goal's item → this kind (see mine_ore_for_item below) and stores it in MineState.target_ore.
enum class MineOre : std::uint16_t {
    None = 0, Coal = 1, Copper = 2, Iron = 3, Lapis = 4, Gold = 5, Redstone = 6, Diamond = 7, Emerald = 8,
};

// POD decision struct — VERBATIM from the handoff seam (D-8). The supervisor turns DescendTo into a
// StaircaseDown toward target_y, BranchMine into a straight Mine tunnel along (dir_x,dir_z), and
// ReturnUp into an ascent + MP-3 offload.
struct MineDecision {
    MineAct act      = MineAct::None;
    float   urgency  = 0.0f;          // mine_urg::MINE (arb::VAL_MINE scale); 0 = nothing this tick
    float   target_y = 0.0f;          // DescendTo: the ore's optimal Y band (baked from resource_depth)
    float   dir_x = 0.0f, dir_z = 0.0f;  // BranchMine / DescendTo heading: a straight, safe tunnel bearing
};

// Dig-campaign + safety hysteresis (no globals — the caller owns it). The supervisor sets target_ore
// (a MineOre, cast) + target_count from the selected ProcessRaw goal; the latches stop descend/branch
// from flapping at the band boundary and keep the agent ascending until it has actually surfaced.
struct MineState {
    std::uint16_t target_ore   = 0u;  // MineOre campaign (cast); 0 = no campaign → decide() returns None
    std::uint16_t target_count = 0u;  // keep >= this many of the campaign ore's product (the stock N)
    std::uint8_t  returning    = 0u;  // latched: ascend-to-offload until surfaced (no yo-yo near the band)
    std::uint8_t  at_depth     = 0u;  // reached the band at least once (telemetry / boundary anti-flap)
};

// ── Tunables (PROPOSED; the supervisor places the urgency + priorities — see the report). ─────────
namespace mine_urg {
inline constexpr float MINE = 50.0f;  // active-mining action value — master-plan §4 {Mine 50..Chop 55};
                                      // mirrors arb::VAL_MINE. Survival (≥60) still preempts via arb::.
} // namespace mine_urg

namespace mine_th {
inline constexpr float        kBandTol         = 3.0f;   // |py − target_y| ≤ this → "at depth" (branch, don't descend)
inline constexpr float        kSurfaceY        = 60.0f;  // returning: ascend until py ≥ this (≈ sea level) or sky seen
inline constexpr std::uint8_t kReturnFreeSlots = 0u;     // free SHM inv slots ≤ this → inventory full → ReturnUp
inline constexpr std::int32_t kToolLowDura     = 16;     // held PICKAXE durability in (0..this] → tool low → ReturnUp
} // namespace mine_th

// Optimal Y band per ore — BAKED from apps/voyager_agent/data/resource_depth_26.1.2.json (the game's
// own placement dump; this is the resource_depth knowledge the handoff names, transcribed as
// constexpr because a noexcept/zero-alloc hot-path function cannot read JSON). Source feature + value:
//   Coal      96  (ore_coal_buried trapezoid peak 96)
//   Copper    48  (deepslate_copper_ore trapezoid peak 48)
//   Iron      16  (deepslate_iron_ore trapezoid peak 16 — the broad cave band)
//   Lapis      0  (ore_lapis trapezoid peak 0)
//   Gold     -16  (deepslate_gold_ore trapezoid peak -16)
//   Redstone -59  (ore_redstone trapezoid peak -64 → mine at -59, safe above bedrock/deep-lava)
//   Diamond  -59  (ore_diamond_* trapezoid peak -64 → mine at -59, the player-optimal level; handoff)
//   Emerald  232  (deepslate_emerald_ore trapezoid peak 232 — mountains; data-honest, rarely a descent)
namespace mine_depth {
inline constexpr float COAL = 96.f, COPPER = 48.f, IRON = 16.f, LAPIS = 0.f,
                       GOLD = -16.f, REDSTONE = -59.f, DIAMOND = -59.f, EMERALD = 232.f;
} // namespace mine_depth

// Canonical item ids (index into apps/voyager_agent/data/item_table_26.1.2.json — the SINGLE SOURCE
// ItemTable loads). The MINED product of each campaign: iron/copper/gold drop raw_*, the rest drop
// the item directly. Used by the EXPORTED registry + mine_ore_for_item() (the supervisor's wiring hook).
namespace mine_item {
inline constexpr std::uint16_t COAL      = 253u;   // coal
inline constexpr std::uint16_t RAW_IRON  = 1096u;  // raw_iron
inline constexpr std::uint16_t IRON_INGOT= 655u;   // iron_ingot (the smelted form — also counts as iron)
inline constexpr std::uint16_t RAW_COPPER= 1092u;  // raw_copper
inline constexpr std::uint16_t RAW_GOLD  = 1094u;  // raw_gold
inline constexpr std::uint16_t REDSTONE  = 1126u;  // redstone
inline constexpr std::uint16_t LAPIS     = 692u;   // lapis_lazuli
inline constexpr std::uint16_t DIAMOND   = 428u;   // diamond
inline constexpr std::uint16_t EMERALD   = 467u;   // emerald
} // namespace mine_item

// §1a selection ranks (pre-arbiter goal priority; NOT arb::URG_*). Bootstrapping order: fuel (coal) ≥
// gear (iron) ≥ luxury (diamond) — when all are unmet, secure smelting fuel and iron first. Sit just
// below food (HuntCook 30) — you mine in the safe time, not while starving. Supervisor may re-rank.
namespace mine_prio {
inline constexpr float COAL = 28.f, IRON = 27.f, DIAMOND = 26.f;
} // namespace mine_prio

// EXPORTED registry (§1a / §2): this loop's standing goals — keep an ore/ingot stock. The supervisor
// concatenates every loop's registry into the global table fed to select_maintenance_goal, then maps
// the chosen goal's item → a MineOre campaign for decide(). Stock N values are PROPOSED (see report).
inline constexpr MaintenanceGoal kMineGoals[] = {
    { MaintainKind::ProcessRaw, mine_item::COAL,     16u, 0u, mine_prio::COAL    },  // smelting fuel buffer
    { MaintainKind::ProcessRaw, mine_item::RAW_IRON,  8u, 0u, mine_prio::IRON    },  // iron for MP-2 gear / MP-5
    { MaintainKind::ProcessRaw, mine_item::DIAMOND,   3u, 0u, mine_prio::DIAMOND },  // top-tier tools / enchant
};
inline constexpr int kMineGoalsCount = static_cast<int>(sizeof(kMineGoals) / sizeof(kMineGoals[0]));

// The optimal Y band for a campaign ore (the resource_depth knowledge). Pure, noexcept.
[[nodiscard]] float mine_target_y(MineOre ore) noexcept;

// The mined product item id to COUNT for a campaign's stock satisfaction (raw_* / gem / coal). 0 = none.
[[nodiscard]] std::uint16_t mine_product_item(MineOre ore) noexcept;

// Supervisor wiring hook (cold path): map a maintenance goal's item id → its MineOre campaign, so the
// supervisor can set MineState.target_ore from select_maintenance_goal's verdict. MineOre::None if the
// item is not a mineable ore product. Pure, noexcept.
[[nodiscard]] MineOre mine_ore_for_item(std::uint16_t item_id) noexcept;

// Pure, noexcept, zero-alloc. Returns the single mining act this tick. `lm` may be nullptr (then the
// agent descends/branches toward its current facing — no perceived hazard to route around, honest).
[[nodiscard]] MineDecision mining_decide(const shm::RawPerception& p, const shm::LocalMapPayload* lm,
                                         MineState& st) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
