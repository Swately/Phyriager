// apps/voyager_agent/include/voyager/ItemTable.hpp
// FR-PHYRIAGER-11 (brain side) — the canonical ITEM table: FINE item identity.
//
// The mod fills RawPerception.Inv.item_id with the index of the held item in the canonical
// item table (apps/voyager_agent/data/item_table_<ver>.json, "index" array). This class loads
// the SAME table so the brain can map name <-> id and COUNT specific items (planks != logs !=
// sticks) that the coarse item_cat lumps into "WOOD" — the root of bug 2. It is the item-side
// twin of BlockTable (which does the same for block_id). Public game knowledge (the registry
// name list), NOT hidden state: the agent's own inventory is fully known to a player (the HUD),
// so unlike sight there is NO discern gate on item_id.
//
// Loaded once at startup (cold path; file I/O ok). name_of() is a zero-alloc array index;
// id_of() is a cold linear scan used at graph-build time only (never on the brain hot path).
// Mirrors the BlockTable loader pattern (D-12 reuse).
#pragma once
#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

class ItemTable {
public:
    static constexpr std::uint16_t kInvalidId = 0xFFFFu;  // "name not in the table"
    static constexpr std::uint16_t kMaxItems  = 1600u;    // 1506 today + headroom
    static constexpr std::size_t   kMaxName   = 48u;      // longest registry path + NUL

    ItemTable() noexcept = default;

    // Cold path (file I/O ok): parse the JSON "index" array (position == item id).
    // Returns true if the file loaded. Empty/unloaded → name_of()="" and id_of()=kInvalidId
    // (honest degrade; the planner falls back to no-plan rather than guessing). Mirrors
    // BlockTable::load.
    [[nodiscard]] bool load(const char* path) noexcept;
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] std::uint16_t count() const noexcept { return count_; }

    // Hot path, zero-alloc: registry name for an item_id (""=unknown / out of range).
    [[nodiscard]] const char* name_of(std::uint16_t item_id) const noexcept;

    // Cold/warm path: item_id for a registry name, kInvalidId if absent. Linear scan over the
    // loaded names — called only at graph-build time (resolving recipe choices, goal names).
    [[nodiscard]] std::uint16_t id_of(const char* name) const noexcept;

private:
    char          names_[kMaxItems][kMaxName]{};
    bool          loaded_ = false;
    std::uint16_t count_  = 0u;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
