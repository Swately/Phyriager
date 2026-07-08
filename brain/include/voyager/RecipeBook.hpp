// apps/voyager_agent/include/voyager/RecipeBook.hpp
// FR-PHYRIAGER-11 (brain side) — the public crafting recipes, as countable data.
//
// Minecraft's crafting recipes are PUBLIC game rules (the same class of knowledge as the drop
// tables — DropKnowledge). This class loads apps/voyager_agent/data/recipes_<ver>.json (1146
// recipes, tags pre-resolved into concrete item lists by tools/extract_recipes.py) into a flat
// fixed-capacity table the RecipePlanner reasons over. Each recipe = a RESULT item + an output
// count + N ingredient SLOTS; each slot = a required count + the set of item ids that satisfy it
// (a tag like #planks resolves to its 12 plank ids — so the brain COUNTS "total planks" across
// species, the bug-2 fix). Names are resolved to item ids via the ItemTable at load.
//
// Loaded once at startup (cold path; file I/O ok). Lookups are zero-alloc array indices (D-2).
// Mirrors the BlockTable / DropKnowledge loader pattern (D-12 reuse). noexcept (D-7).
#pragma once
#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

class ItemTable;   // resolves recipe choice names -> item ids at load (non-owning).

// recipes_<ver>.json mixes crafting with COOKING recipes (identical JSON shape, distinguished only
// by "type"). FR-PHYRIAGER-11 ingested all of them as craft (harmless to its wooden milestones, but
// wrong for iron: a smelting recipe treated as a 2x2 craft skips the furnace + fuel). The WorldModel
// graph (Frente 2) needs the distinction, so RecipeBook now records the kind from "type".
enum class RecipeKind : std::uint8_t { Craft = 0, Smelt = 1, Blast = 2, Campfire = 3, Smoking = 4 };

// One ingredient slot: `count` of ANY item in `members` (a resolved tag, or a single item).
struct CraftRecipeSlot {
    std::uint16_t count = 0u;                  // required quantity for this slot
    std::uint8_t  n_members = 0u;
    std::uint8_t  _pad = 0u;
    std::uint16_t members[24] = {};            // resolved item ids (unknown names dropped)
};

// One recipe: produce `result_count` of `result_id` by consuming all `n_slots` slots.
struct CraftRecipe {
    std::uint16_t result_id    = 0u;
    std::uint16_t result_count = 1u;
    std::uint16_t total_count  = 0u;           // Σ slot.count (drives the shapeless needs_table rule)
    std::uint8_t  n_slots      = 0u;
    std::uint8_t  needs_table  = 0u;           // 1 = needs a 3x3 table. BUG-2 fix: keyed off the grid
                                               // (shaped: width>2 || height>2), NOT the item count —
                                               // a 3-wide ≤4-item recipe (iron_boots) needs a table.
                                               // Shapeless/cooking (no grid): total_count > 4.
    std::uint8_t  kind         = 0u;           // RecipeKind from "type": Craft vs Smelt/Blast/Campfire/Smoking
    std::uint8_t  width        = 0u;           // shaped grid width  (0 = shapeless / cooking — no grid)
    std::uint8_t  height       = 0u;           // shaped grid height (0 = shapeless / cooking — no grid)
    std::uint8_t  _pad         = 0u;
    CraftRecipeSlot    slots[6];
};

class RecipeBook {
public:
    static constexpr std::uint16_t kInvalidRecipe = 0xFFFFu;
    static constexpr std::uint16_t kMaxRecipes    = 1200u;   // 1146 today + headroom
    static constexpr std::uint8_t  kMaxSlots      = 6u;      // ingredient slot-types per recipe
    static constexpr std::uint8_t  kMaxMembers    = 24u;     // resolved choices per slot (#planks=12)
    static constexpr std::uint16_t kMaxItemId     = 1600u;   // result->recipe index span (== ItemTable cap)

    RecipeBook() noexcept = default;

    // Cold path (file I/O ok): parse recipes_<ver>.json, resolve choice names -> ids via `items`,
    // and build the result_id -> first-recipe index. Returns true if the file loaded with ≥1
    // recipe. Honest degrade if absent/unparseable (count()==0 → planner reports no-plan).
    [[nodiscard]] bool load(const char* path, const ItemTable& items) noexcept;
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] std::uint16_t count() const noexcept { return count_; }

    // Hot/warm path, zero-alloc: the recipe at index i (i < count()).
    [[nodiscard]] const CraftRecipe& recipe(std::uint16_t i) const noexcept { return recipes_[i]; }

    // The FIRST recipe whose result is `item_id`, or nullptr if nothing produces it (a raw
    // material, gathered not crafted). Zero-alloc array index.
    [[nodiscard]] const CraftRecipe* recipe_for_result(std::uint16_t item_id) const noexcept;

private:
    CraftRecipe   recipes_[kMaxRecipes];
    std::uint16_t first_recipe_of_[kMaxItemId];   // item_id -> recipe index, kInvalidRecipe if none
    bool          loaded_ = false;
    std::uint16_t count_  = 0u;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
