// apps/voyager_agent/include/voyager/LandmarkMemory.hpp
// Foundation C / Front C1 — persistent landmark-memory engine (the agent's durable place-book).
//
// A fixed-capacity (kCap=256), world-coord-keyed store of places the agent honestly perceived:
// iron veins it can't yet mine (DeferredOre), its bed, crafting stations, hazards. Complements
// the decaying FR-4 PerceptionCortex: the cortex is "what's around me NOW, fading"; this is
// "the named places I know, durably". Dedup per vein, salience eviction, region query, JSON
// persistence. Pure brain-side; holds NO world/Level handle (D-13: X-ray structurally impossible).
//
// API is PINNED: C1 ships it; C2 (#include's it) codes against these exact signatures without
// renames. See PHYRIAGER_PLACEBOOK_IMPLEMENTATION_STRATEGIES.md §1.
//
// Dogmas: D-2 (upsert/nearest/mark_consumed are O(kCap) zero-alloc scans; persistence is cold),
// D-4 (kCap fixed), D-7 (noexcept), D-8 (Landmark is trivially-copyable POD == 28 bytes).
#pragma once
#include <cstdint>
#include <type_traits>

namespace phyriad::voyager {

enum class LmKind : std::uint8_t {
    None = 0, Bed, Base, DeferredOre, Station, Chest, Hazard, Water, Structure
};
namespace lmflag { inline constexpr std::uint8_t PINNED = 1u, CONSUMED = 2u, STALE = 4u; }

// Tool tier (mirrors block_table): 0 hand · 1 wood/stone-tier · 2 iron · 3 diamond.
struct Landmark {                    // POD, trivially-copyable, standard-layout (== 32 bytes)
    std::int32_t  x, y, z;           // world block coord (cluster centroid)
    LmKind        kind;
    std::uint8_t  need_tier;         // DeferredOre: tier required to harvest (else 0)
    std::uint16_t ref_id;            // block_table/item index (iron_ore, crafting_table, …); 0 = generic
    std::uint32_t first_seen_tick;
    std::uint32_t last_seen_tick;    // recency (salience + staleness)
    std::uint8_t  flags;             // lmflag::*
    std::uint8_t  hits;              // re-perceive count (confidence; saturates at 255)
    // ── recorded container stock (MENU_PRIMITIVE P2) ────────────────────────────────────────────
    // What a Chest landmark was LAST SEEN to hold. HONEST by construction: only written from
    // shm::RawPerception.container[] while is_container_open == 1 — i.e. only from a chest the agent
    // actually had OPEN in front of it (the mod's packContainer is the same honesty gate; there is
    // no through-wall / unopened-container read). It is a MEMORY, so it can be STALE — another
    // player or a hopper can empty the chest behind the agent's back, and nothing here would know.
    // Consumers must treat it as "last known", never as "currently true".
    // Only the DOMINANT stack is kept (the item with the largest total count across the 27 slots):
    // one 4-byte pair instead of a 27-entry mirror, which is what keeps Landmark a small POD.
    std::uint16_t stock_item;        // item-table id of that dominant stack; 0 = NOTHING RECORDED
    std::uint16_t stock_count;       // how many were counted then; 0 = nothing recorded
    std::uint16_t _pad;
};

static_assert(std::is_trivially_copyable_v<Landmark> && sizeof(Landmark) == 32,
              "Landmark must be a 32-byte trivially-copyable POD (D-8)");
static_assert(std::is_standard_layout_v<Landmark>,
              "Landmark must be standard-layout for cross-boundary use");

class LandmarkMemory {
public:
    static constexpr int kCap         = 256;   // fixed capacity (D-4)
    static constexpr int kMergeBlocks = 6;     // same kind+ref within this radius → merge (one per vein)

    // ── populate (honest: caller passes ONLY perceived coords) ──
    // Insert or merge-update. Dedup by (kind, ref_id, within kMergeBlocks of an existing centroid):
    // a merge refreshes last_seen_tick + bumps hits + nudges the centroid. If full and the new entry
    // outranks the weakest non-pinned, evict that one. Returns true if stored/merged.
    bool upsert(const Landmark& lm, std::uint32_t now_tick) noexcept;
    // Revisit found it gone → set CONSUMED (kept a while so the planner stops recalling it).
    void mark_consumed(std::int32_t x, std::int32_t y, std::int32_t z, LmKind kind) noexcept;

    // ── query (recall) ── linear scan (kCap small → µs; D-2 no alloc)
    // Nearest non-CONSUMED landmark of `kind` within max_dist of (fx,fy,fz); optional ref_id filter and
    // "need_tier ≤ have_tier" gate (for DeferredOre recall once tooled up). -1 if none.
    int  nearest(LmKind kind, float fx, float fy, float fz, float max_dist,
                 std::uint16_t ref_id = 0u, std::uint8_t have_tier = 255u) const noexcept;
    const Landmark& at(int i) const noexcept;
    int  size() const noexcept;

    // ── persistence (per-world, JSON; cold path) ──
    bool save(const char* path) const noexcept;
    bool load(const char* path) noexcept;       // replaces contents; tolerant of a missing file

private:
    float salience(const Landmark&, std::uint32_t now_tick) const noexcept;  // PINNED → +inf
    Landmark items_[kCap];
    int      n_ = 0;
};
} // namespace phyriad::voyager
// Made with my soul - Swately <3
