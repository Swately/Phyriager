// apps/voyager_agent/include/voyager/SpeciesChoice.hpp
// Foundation A quality (brain side) — deterministic canonical species for Or-group resolution (bug 1).
//
// When the demand resolver expands an Or-group (a resolved tag like #planks / #logs / a tool-material
// family) it must NOT pick arbitrarily — the live bug had the agent seek birch_log while holding
// oak_log×14. The honest, deterministic preference is: a species ALREADY HELD, then one reachable
// cheaper, then a CANONICAL default (oak — Minecraft's reference wood). This header supplies the
// canonical step both resolvers (RecipePlanner + WorldGraph) share, so the choice order is identical
// wherever a family is resolved (no parallel-front drift). No randomness; public game data only (D-13).
#pragma once
#include "voyager/RecipeBook.hpp"   // CraftRecipeSlot
#include "voyager/ItemTable.hpp"    // name_of
#include <cstdint>
#include <cstring>

namespace phyriad::voyager {

// The canonical OAK-family member of a slot (oak_planks within #planks, oak_log within #oak_logs, …),
// or the slot's first member as a last resort. Matches an "oak_" prefix or exact "oak" only — dark_oak
// and pale_oak are DISTINCT woods that merely contain "oak", so they are NOT the canonical default.
// The returned id is always a valid slot member (callable as counted[]/recipe_for_result()).
inline std::uint16_t canonical_species(const CraftRecipeSlot& sl, const ItemTable& items) noexcept {
    for (std::uint8_t k = 0u; k < sl.n_members; ++k) {
        const char* nm = items.name_of(sl.members[k]);
        if (nm && (std::strncmp(nm, "oak_", 4) == 0 || std::strcmp(nm, "oak") == 0))
            return sl.members[k];
    }
    return sl.n_members ? sl.members[0] : 0u;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
