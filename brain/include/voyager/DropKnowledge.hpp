// apps/voyager_agent/include/voyager/DropKnowledge.hpp
// FR-PHYRIAGER-9 — public block-drop knowledge for OUTCOME-AWARE verification.
//
// The drop tables of Minecraft are PUBLIC game rules (the same class of knowledge as the
// crafting recipes the agent already has) — NOT hidden world state. Knowing "a broken oak
// log drops a log, stone needs a pickaxe to drop cobblestone, leaves rarely drop a sapling"
// is exactly what a player knows; it is NOT X-ray and reads no private server state. So the
// honesty contract (PHYRIAGER_CANON §honesty) permits it.
//
// Source data: apps/voyager_agent/data/block_drops_26.1.2.json — the 1085 loot tables of the
// game distilled to {block_id: [{item, chance, tool, state?}]} by tools/extract_block_drops.py
// (re-runnable per game version). This class LOADS that file at startup (cold path; file I/O
// ok) and distils it into a small COARSE table keyed by the agent's perceived block::* cat.
//
// The block_id→block_cat gap (the delicate point): the agent perceives COARSE categories
// (block::LOG/LEAVES/STONE/…) while the JSON is keyed per block_id. We resolve it by picking
// a REPRESENTATIVE block_id per coarse category (oak_log for LOG, stone for STONE, …) and
// reading its drops from the file; the coarse grouping mirrors the mod's categoryOf, and the
// item→item_cat mapping mirrors the mod's itemCategory (wood=1, stone=2, tool=3, other=9).
//
// CRITICAL (the loot-table caveat): the per-drop `tool` field is the tool for THAT drop
// VARIANT (e.g. silk_touch yields the whole block), NOT the harvest gate. The real "needs
// the correct tool to drop ANYTHING" rule (stone/ore require a pickaxe) is a SEPARATE public
// rule, encoded here per coarse category — never read from the loot table's tool field.
//
// Dogmas: D-2 (loaded once at startup; expected_drops() is a zero-alloc array lookup),
// D-7 noexcept, D-13 honesty (public rules only, no hidden state).
#pragma once
#include "voyager/ShmChannels.hpp"
#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

// The expectation for breaking one block of a coarse category, with the player's tools.
struct DropExpectation {
    std::uint16_t item_cat    = shm::item::OTHER;  // the primary useful drop's item category
    float         base_chance = 0.0f;              // 0..1 — probability per break (deterministic ≈ 1.0)
    bool          needs_tool  = false;             // the block has a harvest-tool requirement
    std::int32_t  tool_cap    = 0;                 // caps bit that satisfies it (caps::PICKAXE), 0 = none
    bool          has_tool    = true;              // whether the player currently holds that tool
    bool          expects_item = false;            // true → a drop is genuinely expected (tool ok + chance>0)
};

class DropKnowledge {
public:
    DropKnowledge() noexcept;   // bakes the coarse fallback table

    // Cold path (file I/O ok): read the JSON, record provenance, and refine the coarse table
    // from the on-disk drop numbers (version-resilient). The baked table stays valid if the
    // file is absent/unparseable — honest degradation. Returns true if the file loaded.
    [[nodiscard]] bool load(const char* path) noexcept;
    [[nodiscard]] bool loaded() const noexcept { return loaded_; }
    [[nodiscard]] std::uint32_t source_count() const noexcept { return source_count_; }

    // Hot path, zero-alloc: the expected drop for a COARSE block category given the player's
    // tool caps. Applies the harvest-tool gate (STONE without a pickaxe → expects_item=false,
    // needs_tool=true). `caps` = RawVitals.caps. noexcept.
    [[nodiscard]] DropExpectation expected_drops(std::uint8_t block_cat,
                                                 std::int32_t caps) const noexcept;

    // How many break-attempts a probabilistic drop is expected to need on average
    // (≈ ceil(1 / base_chance)); used so the planner knows the cost instead of brute-forcing.
    [[nodiscard]] static std::uint32_t expected_attempts(float base_chance) noexcept;

    static constexpr std::size_t kNumBlockCats = 11u;  // block::* values 0..10

private:
    struct CoarseDrop {
        std::uint16_t item_cat;     // primary (most-likely useful) drop's item category
        float         base_chance;  // its chance (1.0 = deterministic)
        std::int32_t  tool_cap;     // caps bit required to harvest ANY drop (0 = hand works)
    };
    CoarseDrop    coarse_[kNumBlockCats]{};
    bool          loaded_       = false;
    std::uint32_t source_count_ = 0u;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
