// apps/voyager_agent/include/voyager/BlockTable.hpp
// FR-PHYRIAGER-10 (brain side) — the canonical block table: FINE block identity.
//
// The mod fills RawPerception.VisRay.block_id with the index of the hit block in the canonical
// table (gated to ≤ kVisDiscernDist — honest visual acuity). This class loads the SAME table
// the mod loads (apps/voyager_agent/data/block_table_<ver>.json) so the indices coincide, and
// exposes the reverse: block_id → name + mining properties (which tool harvests it, what tier
// it requires). Public game knowledge — the same class as the recipe/drop tables the agent has;
// NOT hidden state, NOT X-ray (block_id is only set for what the fan actually sees within range).
//
// Loaded once at startup (cold path; file I/O ok). All lookups are zero-alloc array indices
// (D-2). Mirrors the DropKnowledge loader pattern.
#pragma once
#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

// The proper mining tool for a block (the "mine" field of the table).
enum class MineTool : std::uint8_t { None = 0, Pickaxe = 1, Axe = 2, Shovel = 3, Hoe = 4 };

// The minimum tool tier required to harvest a drop (the "tier" field): needs_<X>_tool.
enum class MineTier : std::uint8_t { None = 0, Wood = 1, Stone = 2, Iron = 3, Diamond = 4 };

struct BlockProps {
    MineTool mine  = MineTool::None;
    MineTier tier  = MineTier::None;
    bool     valid = false;   // false when this block_id has no props (unknown / out of range)
};

class BlockTable {
public:
    static constexpr std::uint16_t kMaxBlocks = 1300u;  // 1170 today + headroom
    static constexpr std::size_t   kMaxName   = 48u;    // longest registry path + NUL

    BlockTable() noexcept = default;

    // Cold path (file I/O ok): parse the JSON ("index" → names, "blocks" → {i,mine,tier}).
    // Returns true if the file loaded. Empty/unloaded → block_name()="" and props.valid=false
    // (honest degrade; the coarse cat path is unaffected). Mirrors DropKnowledge::load.
    [[nodiscard]] bool load(const char* path) noexcept;
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] std::uint32_t count() const noexcept { return count_; }

    // Hot path, zero-alloc: registry name for a block_id (""=unknown / 0 / out of range).
    [[nodiscard]] const char* block_name(std::uint16_t block_id) const noexcept;
    // Hot path, zero-alloc: mining properties for a block_id (.valid=false if unknown).
    [[nodiscard]] BlockProps  block_props(std::uint16_t block_id) const noexcept;

    // Convenience (cold/warm path): tier / mine as a short string for the planner digest + tests.
    [[nodiscard]] static const char* tier_name(MineTier t) noexcept;
    [[nodiscard]] static const char* mine_name(MineTool m) noexcept;

private:
    char       names_[kMaxBlocks][kMaxName]{};
    BlockProps props_[kMaxBlocks]{};
    bool       loaded_ = false;
    std::uint32_t count_ = 0u;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
