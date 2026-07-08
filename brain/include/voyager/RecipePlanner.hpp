// apps/voyager_agent/include/voyager/RecipePlanner.hpp
// FR-PHYRIAGER-11 (brain side) — the data-driven tech-tree planner. CONSUMES `search`.
//
// Replaces the hardcoded 5-rung ladder (goal_for_progress/gather_for_progress) AND the caps-bit
// craft selection (bug 2). It builds ONE phyriad::search::Graph of the whole crafting tree at
// startup (cold) from the ItemTable + RecipeBook — items are OR nodes, recipes are AND nodes, a
// multi-choice ingredient slot (a resolved tag like #planks) is an OR "group" node over its
// members, and a gatherable raw (logs, stone) is an AND "drop" leaf. Given a goal ITEM,
// search::plan_backward proves reachability + yields the recipe chain; a recursive demand
// resolver then walks the recipes with the COUNTED inventory (Σ inv.count by fine item_id, summed
// across a tag's members) to pick the single concrete next step — and NEVER reports Craft unless
// every ingredient count (and a 3x3 table, when the recipe needs one) is actually satisfied. That
// quantity check is the fix for bug 2 ("≥1 plank" caps-bit firing a 4-plank table craft).
//
// Dogmas: D-2 (graph + tables built once at startup; plan_next is zero-alloc over caller-owned
// arenas — the big buffers are a heap PIMPL allocated once), D-7 noexcept, D-12 (reuses the
// search pillar — no hand-rolled planner), D-13 honesty (only public recipe/drop rules; counts
// only what the HUD knows). The reflex still arbitrates ABOVE this.
#pragma once
#include "voyager/ShmChannels.hpp"   // shm::RawPerception, block::*, item::*

#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

class ItemTable;
class RecipeBook;

// What the planner decided to do RIGHT NOW toward the goal.
enum class PlanKind : std::uint8_t {
    NoPlan = 0,   // goal unreachable from current knowledge (honest no-plan)
    Done   = 1,   // already have the goal — nothing to do
    Gather = 2,   // break a block to obtain a raw material (gather_block_cat/item_cat)
    Craft  = 3,   // craft a result item (craft_item_id) — counts are sufficient
};

struct PlanDecision {
    PlanKind      kind            = PlanKind::NoPlan;
    std::uint16_t craft_item_id   = 0u;   // Craft: result item id → RawCommand.craft_item
    std::uint8_t  gather_block_cat= 0u;   // Gather: block::* category to seek in the FOV fan
    std::uint16_t gather_item_cat = 0u;   // Gather: item::* the block drops (verifier expectation)
    std::uint16_t want_item_id    = 0u;   // the immediate sub-target this step is about
    std::uint32_t need            = 0u;   // units of want needed for the next recipe
    std::uint32_t have            = 0u;   // units of want currently held
    char          digest[96]      = {};   // "make X: need N of Y, have M" — for the LLM + bb.goal
};

class RecipePlanner {
public:
    RecipePlanner() noexcept = default;
    ~RecipePlanner() noexcept;
    RecipePlanner(const RecipePlanner&)            = delete;   // holds a big address-stable graph
    RecipePlanner& operator=(const RecipePlanner&) = delete;

    // Cold path: build the crafting graph once from the tables. Both must outlive this planner
    // (non-owning). Returns false if a table is empty or allocation fails (honest degrade →
    // plan_next yields NoPlan). Safe to call once.
    [[nodiscard]] bool build(const ItemTable& items, const RecipeBook& book) noexcept;
    [[nodiscard]] bool ready() const noexcept;

    // Hot-ish path (brain tick freq), zero-alloc: count the inventory by fine item_id, then
    // compute the next concrete step toward `goal_item_id` (search::plan_backward for
    // reachability + a counted demand walk for the action). Returns NoPlan if not built.
    [[nodiscard]] PlanDecision plan_next(const shm::RawPerception& p,
                                         std::uint16_t goal_item_id) const noexcept;

    // Convenience for milestone selection (cold/warm): total held count of one item id, summed
    // across inventory slots. Lets the brain pick the goal = first milestone it does not yet hold.
    [[nodiscard]] static std::uint32_t count_item(const shm::RawPerception& p,
                                                  std::uint16_t item_id) noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;   // heap PIMPL (the ~graph/arena live here; built once, address-stable)
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
