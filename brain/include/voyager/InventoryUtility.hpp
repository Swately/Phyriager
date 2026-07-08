// apps/voyager_agent/include/voyager/InventoryUtility.hpp
// INV-A — marginal item-utility ranker. See PHYRIAGER_INVENTORY_UTILITY_MASTER_PLAN §5.
//
// rank_inventory(p, wg, goal_item) → InvRanking
//   utility(item) = role(item) × goal_relevance(item, goal) × marginal(qty, sufficiency)
//
// Produces:
//   items[]     — utility score per unique item in the perceived inventory
//   hotbar_want — top-K hand-worthy items (by utility, desc) to keep in the hotbar (≤9)
//   discard[]   — excess + low-utility items in DROP ORDER (ascending utility) ≤8
//   capacity_tight — free_slots ≤ kCapTightThreshold
//
// Pure, noexcept, zero-alloc (D-2). Honesty (D-13): reads ONLY the perceived inventory
// (p.inv[]) + public-knowledge role/sufficiency data. WorldGraph supplies goal-prereq context.
//
// Dogmas: D-2 zero-alloc; D-4 fixed-cap (kMaxInv/9/8); D-7 noexcept; D-8 POD seam types.
#pragma once
#include "voyager/ShmChannels.hpp"    // shm::RawPerception
#include "voyager/WorldGraph.hpp"     // WorldGraph (goal_relevance prereq walk)
#include "voyager/ItemTable.hpp"      // ItemTable (item_sufficiency name lookup)

#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

// ── Inventory-utility constants ───────────────────────────────────────────────────────────────
namespace inv_th {
// Role weights (public-knowledge category table, §1 strategy).
inline constexpr float kRoleHigh    = 8.0f;   // tool / weapon / armor / food
inline constexpr float kRoleMedHigh = 4.0f;   // torch / build-block (cobble / planks)
inline constexpr float kRoleMed     = 3.0f;   // raw ore / ingot / coal / fuel
inline constexpr float kRoleMedLow  = 2.0f;   // other useful (logs / stone / misc)
inline constexpr float kRoleLow     = 1.0f;   // junk (seeds / dirt / diorite / gravel)

// Sufficiency thresholds (how much is "enough" per category).
inline constexpr float kSufTool     = 2.0f;   // one spare tool is enough
inline constexpr float kSufArmor    = 1.0f;   // one worn piece
inline constexpr float kSufFood     = 64.0f;  // two stacks of food
inline constexpr float kSufTorch    = 16.0f;  // torch stock (also the Light-drive goal)
inline constexpr float kSufBuild    = 128.0f; // two stacks of build-blocks
inline constexpr float kSufOre      = 16.0f;  // modest ore/ingot stock
inline constexpr float kSufJunk     = 8.0f;   // tiny — anything above is excess fast
inline constexpr float kSufDefault  = 32.0f;  // general fallback

// Hotbar hand-worthy threshold: role ≥ this → item belongs in the hotbar.
inline constexpr float kHandWorthy  = 4.0f;   // MedHigh and above (tools/food/torch/build)

// Marginal decay floor: the Nth unit past sufficiency is worth at least this fraction.
inline constexpr float kMarginalMin = 0.05f;

// capacity_tight when free_slots <= this.
inline constexpr int kCapTightThreshold = 3;

} // namespace inv_th

// ── Seam types (§5 master-plan) ───────────────────────────────────────────────────────────────
struct ItemUtility {
    std::uint16_t item_id     = 0u;
    std::uint16_t qty         = 0u;    // total across all inv slots
    float         utility     = 0.f;
    bool          excess      = false; // qty > sufficiency
    bool          hand_worthy = false; // role ≥ kHandWorthy (belongs in hotbar)
};
static_assert(std::is_standard_layout_v<ItemUtility>,
              "ItemUtility must be standard-layout (D-8)");

struct InvRanking {
    ItemUtility   items[shm::RawPerception::kMaxInv];  // utility per unique item; n valid
    std::uint8_t  n         = 0u;
    std::uint16_t hotbar_want[9]; std::uint8_t n_hotbar = 0u;  // desired hotbar (desc utility)
    std::uint16_t discard[8];    std::uint8_t n_discard = 0u;  // drop order (asc utility)
    bool          capacity_tight = false;
};
static_assert(std::is_standard_layout_v<InvRanking>,
              "InvRanking must be standard-layout (D-8)");

// ── Public API ────────────────────────────────────────────────────────────────────────────────
// Compute the full inventory ranking: utility per item + hotbar_want + discard + capacity_tight.
// goal_item = current objective item_id (0 = unknown); wg used for goal-prereq relevance.
// Pure, noexcept, zero-alloc (D-2). Operates on p.inv[] only (honest: perceived inventory).
[[nodiscard]]
InvRanking rank_inventory(const shm::RawPerception& p,
                          const WorldGraph& wg,
                          std::uint16_t goal_item) noexcept;

// Sufficiency threshold for a single item_id (how many is "enough").
// With a loaded ItemTable, uses name patterns for finer classification;
// without (empty/unloaded), falls back to item_id-based lookup.
[[nodiscard]]
float item_sufficiency(std::uint16_t item_id, const ItemTable& it) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
