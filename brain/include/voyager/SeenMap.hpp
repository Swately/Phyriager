// brain/include/voyager/SeenMap.hpp
// SEENMAP P0 — the persistent voxel memory of everything the agent has EVER seen
// through its gated channels (SEENMAP_MASTER_PLAN + SEENMAP_IMPLEMENTATION_STRATEGIES,
// Tier 1, par abf3f7d). This header holds the PODs + the store class. The heavy cold
// paths (persistence, CRC, schema hash, low-level slot I/O) live in SeenMap.cpp.
//
// WHAT THIS IS (§0/§1 MASTER_PLAN): a fixed pool of 16×16×384 chunks, each cell an 8 B
// POD carrying {category, walkable/fine-id flags, last-observed light, last_seen tick}.
// Two ingests, both consuming ALREADY-GATED channels (information added = 0):
//   • ingest_localmap(payload, now) — the LoS-culled localmap cube (coarse category,
//     walkable, numeric light). THE MERGE RULE (§1.2, the heart): a live VISITED cell
//     (cell != 0) unconditionally overwrites memory (verify-on-revisit); a live UNKNOWN
//     cell (cell == 0) NEVER touches memory (occlusion ≠ absence). A hole never seen is
//     UNKNOWN forever — zero inference, zero hole interpolation (memory ≠ X-ray).
//   • ingest_fan(perception, now) — the FOV sight fan (RawPerception.vision[55]); a hit
//     within kVisDiscernDist (24) upserts the FINE block_id the localmap cannot give
//     (LandmarkWiring.hpp:10-12). Reuses lmwire::ray_hit_cell (D-16, single owner of the
//     castVision inverse). The fan updates cat/last_seen, NEVER light (§6 muro).
//
// HONEST STALENESS (§1.3): every cell carries last_seen (low-32 of game_tick, clamped
// ≥1; 0 == JAMÁS VISTA — resolves the localmap's AIR=0/UNKNOWN=0 ambiguity without a
// bit). The stored light is the LAST observed and ages with the cell.
//
// STRUCTURE (§1.4, D-2/D-4): pool of kMaxChunks (192 MiB at 256) preallocated in the
// SeenMap object (the object lives in BSS/static or is heap-allocated ONCE — zero heap
// in steady state, D-2). Fixed open-addressing index (cx,cz)→pool slot; full ⇒
// reject-loud, never silent growth. At pool capacity, LRU eviction with write-on-evict
// of the dirty chunk (cold path). Every ceiling is an explicit kMax* (D-4).
//
// PERSISTENCE (§1.5, SeenMap.cpp): state/seenmap_<world>.v1.bin — magic/version/
// schema-hash refuse-foreign (D-16), a fixed directory of kFileSlots, 768 KiB data slots
// appended, CRC per slot, clean-fail PER SLOT on corruption (one broken slot discarded
// loudly, the rest survive). Load at start(), incremental cold save of dirty slots.
//
// The pool ceiling is a runtime lever (active_cap, default kMaxChunks) so a test can
// lower it to 4 and assert the LRU order under pressure (§5-P0 gate b) — the "param de
// test" the strategies name; the class stays NON-template so SeenMap.cpp is a real TU.
#pragma once

#include "voyager/ShmChannels.hpp"      // LocalMapPayload, RawPerception, block::* cats
#include "voyager/LandmarkWiring.hpp"    // lmwire::ray_hit_cell — the ONE owner of the castVision inverse (D-16)

#include <cstdint>
#include <cstddef>
#include <type_traits>

namespace phyriad::voyager::seenmap {

// ── geometry (§4 MASTER_PLAN / S1) ────────────────────────────────────────────────
inline constexpr int         kChunkSide   = 16;
inline constexpr int         kWorldYMin   = -64;      // overworld band [−64, 320); Nether/End = FR futuro
inline constexpr int         kWorldYSpan  = 384;
inline constexpr std::size_t kChunkCells  = std::size_t(kChunkSide) * kChunkSide * kWorldYSpan; // 98,304
inline constexpr std::size_t kCellBytes   = 8;

// ── cell flag layout ──────────────────────────────────────────────────────────────
// bit0        = walkable (agent can STAND here)
// bit1        = fine-id  (`cat` holds a FINE block_id, not a coarse category)
// bits 2..5   = coarse block::* category (0..10, ALWAYS present — the honest degrade
//               guard: a coarse re-visit of a fine cell of the SAME category keeps the
//               fine id; a category CHANGE overwrites everything, §1.2). Kept here so the
//               store never needs a BlockTable (fine→coarse) dependency: both ingests
//               already carry the coarse category first-hand (localmap byte / VisRay.cat).
// bits 6..7   = reserved.
inline constexpr std::uint8_t kWalkable    = 0x01u;
inline constexpr std::uint8_t kFineId      = 0x02u;
inline constexpr int          kCoarseShift = 2;
inline constexpr std::uint8_t kCoarseMask  = 0x0Fu;   // 4 bits → 0..15 (block::STONE=10 fits)

// ── the 8 B cell POD (§4 — exactly 8 bytes, no padding) ─────────────────────────────
struct SeenCell {
    std::uint16_t cat;         // coarse block::* (0..10) OR fine block_id (when flags & kFineId)
    std::uint8_t  flags;       // see flag layout above
    std::uint8_t  light;       // last observed light 0..15 (localmap cube only; fan never sets it)
    std::uint32_t last_seen;   // low-32 of game_tick, clamped ≥1; 0 == NEVER SEEN
};
static_assert(sizeof(SeenCell) == 8, "SeenCell must be exactly 8 bytes (§4)");
static_assert(std::is_trivially_copyable_v<SeenCell>);
static_assert(std::is_standard_layout_v<SeenCell>);

// ── a resident chunk (16×16×384 column). The on-disk SLOT is ONLY the cell[] array
// (786,432 B = 768 KiB); every other field is RAM/directory metadata (§S2). Cell index:
//   ((wy − kWorldYMin) * 16 + (wz & 15)) * 16 + (wx & 15).
struct SeenChunk {
    std::int32_t  cx, cz;          // chunk coord = (world >> 4) (arithmetic shift = floor div)
    std::uint32_t last_touch;      // LRU key (brain loop tick)
    std::uint32_t max_last_seen;   // for load ordering (newest chunks resident first)
    std::int32_t  file_slot;       // on-disk slot index, or -1 if never persisted
    std::uint8_t  dirty;           // pending persist
    std::uint8_t  _pad[3];
    SeenCell      cell[kChunkCells];
};
static_assert(sizeof(SeenChunk::cell) == kChunkCells * kCellBytes, "slot payload must be 768 KiB");

// ── local cell index within a chunk from a WORLD coord (stable, §S1) ────────────────
[[nodiscard]] inline int cell_index(std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept {
    const int iy = static_cast<int>(wy) - kWorldYMin;             // [0, kWorldYSpan)
    const int iz = static_cast<int>(wz) & (kChunkSide - 1);
    const int ix = static_cast<int>(wx) & (kChunkSide - 1);
    return (iy * kChunkSide + iz) * kChunkSide + ix;
}
[[nodiscard]] inline bool y_in_band(std::int32_t wy) noexcept {
    return wy >= kWorldYMin && wy < (kWorldYMin + kWorldYSpan);
}
[[nodiscard]] inline std::int32_t chunk_coord(std::int32_t w) noexcept { return w >> 4; }  // floor(w/16)

// ── the store ───────────────────────────────────────────────────────────────────────
class SeenMap {
public:
    // ── fixed ceilings (D-4) ──
    static constexpr std::size_t   kMaxChunks   = 256;                 // §4: 192 MiB, justified
    static constexpr std::size_t   kHashSlots   = 512;                 // 2× pool, power of two, open addressing
    static constexpr std::size_t   kFileSlots   = 1024;                // ~768 MiB disk ceiling (§4)
    static constexpr std::uint32_t kFileMagic   = 0x4D534850u;         // 'PHSM' little-endian
    static constexpr std::uint32_t kFileVersion = 1u;
    static constexpr std::size_t   kHeaderBytes = 65536;               // reserved header+directory region
    static constexpr std::size_t   kDirOffset   = 128;                 // directory begins here (room for header fields)
    static constexpr std::size_t   kSlotBytes   = kChunkCells * kCellBytes;  // 786,432 = 768 KiB

    // on-disk directory entry — fixed 20 B (the slot's identity + integrity, NOT its data)
    struct FileDirEntry {
        std::int32_t  cx, cz;
        std::uint32_t max_last_seen;
        std::uint32_t crc32;
        std::uint8_t  used;
        std::uint8_t  _pad[3];
    };
    static_assert(sizeof(FileDirEntry) == 20, "FileDirEntry must be 20 bytes");
    static_assert(kDirOffset + kFileSlots * sizeof(FileDirEntry) <= kHeaderBytes,
                  "directory must fit inside the reserved header region");

    struct StartReport {
        bool        file_missing    = false;   // no file yet → empty store, not an error
        bool        refused_foreign = false;   // magic/version/schema/world mismatch → refused whole
        bool        file_error      = false;   // present-but-unreadable (short read etc.)
        std::size_t loaded          = 0;       // chunks installed into the pool
        std::size_t slots_discarded = 0;       // per-slot CRC failures dropped at load
    };

    SeenMap() noexcept;

    // Preallocate (the pool is a member array — already there) + LOAD the persisted state.
    // active_cap ≤ kMaxChunks lowers the eviction ceiling for a test (§5-P0 gate b). Cold path.
    StartReport start(const char* state_dir, const char* world_key,
                      std::size_t active_cap = kMaxChunks) noexcept;

    // ── the two ingests (cold path — ~1 Hz in production; each may fault-in/evict) ──
    // THE MERGE RULE (§1.2): visited overwrites, UNKNOWN never erases. `now` = brain loop
    // tick (LRU / last_touch); last_seen comes from the payload's own game_tick.
    void ingest_localmap(const shm::LocalMapPayload& m, std::uint32_t now) noexcept;
    void ingest_fan(const shm::RawPerception& p, std::uint32_t now) noexcept;
    // Task alias for the merge rule (the two authoritative docs name it differently; one impl).
    void merge_localmap(const shm::LocalMapPayload& m, std::uint32_t now) noexcept { ingest_localmap(m, now); }

    // ── pool access ──
    // touch: pool hit | disk fault-in | fresh; may evict-write a dirty chunk. COLD PATHS ONLY.
    [[nodiscard]] SeenChunk*       touch(std::int32_t cx, std::int32_t cz, std::uint32_t now) noexcept;
    // peek: pool-only, NO I/O — the only lookup permitted on nav paths (P1).
    [[nodiscard]] const SeenChunk* peek(std::int32_t cx, std::int32_t cz) const noexcept;
    // peek_cell: honest UNKNOWN → nullptr. Returns the cell ONLY if it has actually been seen
    // (last_seen != 0); a never-seen cell (even inside a resident chunk) reads as nullptr, same
    // as a non-resident chunk — memory ≠ X-ray (§1.2). No I/O.
    [[nodiscard]] const SeenCell*  peek_cell(std::int32_t wx, std::int32_t wy, std::int32_t wz) const noexcept;

    // ── persistence (cold) ──
    bool save_dirty(std::size_t budget) noexcept;   // persist up to `budget` dirty chunks (round-robin)
    bool save_all() noexcept;                        // persist every dirty chunk
    void shutdown() noexcept { save_all(); }         // cold save at close (§S2 cadence)

    // ── introspection (tests / telemetry) ──
    [[nodiscard]] std::size_t   resident_count()  const noexcept { return n_resident_; }
    [[nodiscard]] std::size_t   active_cap()      const noexcept { return active_cap_; }
    [[nodiscard]] std::uint64_t evictions()       const noexcept { return evictions_; }
    [[nodiscard]] std::uint64_t faults()          const noexcept { return faults_; }
    [[nodiscard]] std::uint64_t rejects()         const noexcept { return rejects_; }
    [[nodiscard]] std::uint64_t slot_discards()   const noexcept { return slot_discards_; }
    [[nodiscard]] std::size_t   seen_cell_count() const noexcept;   // O(pool): cells with last_seen != 0
    [[nodiscard]] std::size_t   pool_bytes()      const noexcept { return sizeof(chunks_); }
    [[nodiscard]] const char*   file_path()       const noexcept { return file_path_; }

    // Reset the in-RAM store to empty (drops resident chunks + index; keeps state_dir/world).
    // For tests that want a fresh instance loading the same file without a second 192 MiB object.
    void clear_resident() noexcept;

private:
    // ── open-addressing index (cx,cz) → pool slot ──
    struct IndexEntry { std::int32_t cx, cz, pool_idx; bool used; };

    [[nodiscard]] static std::size_t hash_cc(std::int32_t cx, std::int32_t cz) noexcept;
    [[nodiscard]] int  index_find(std::int32_t cx, std::int32_t cz) const noexcept;   // pool idx or -1
    void index_insert(std::int32_t cx, std::int32_t cz, int pool_idx) noexcept;
    void index_erase(std::int32_t cx, std::int32_t cz) noexcept;

    // ── pool management ──
    [[nodiscard]] int  alloc_pool_slot() noexcept;   // first free pool slot, or evict_lru()
    [[nodiscard]] int  evict_lru() noexcept;         // frees + returns a pool slot (write-on-evict if dirty)
    void init_fresh_chunk(int idx, std::int32_t cx, std::int32_t cz, std::uint32_t now) noexcept;
    [[nodiscard]] int  dir_find(std::int32_t cx, std::int32_t cz) const noexcept;      // dir idx or -1
    [[nodiscard]] int  dir_alloc(std::int32_t cx, std::int32_t cz) noexcept;           // first free dir slot, or -1

    // ── low-level file I/O (defined in SeenMap.cpp) ──
    [[nodiscard]] bool ensure_file() noexcept;       // create with header+zero directory if missing
    [[nodiscard]] bool flush_chunk(int idx) noexcept; // write one dirty chunk's slot + dir entry (torn-write safe)
    [[nodiscard]] StartReport load_from_file() noexcept;  // header validate + top-N slots into pool (§S2 load)
    void compute_file_path() noexcept;

    // the upsert primitives (shared by the two ingests)
    void upsert_coarse(SeenCell& sc, std::uint8_t coarse, bool walk, std::uint8_t light,
                       std::uint32_t last_seen) noexcept;
    void upsert_fine(SeenCell& sc, std::uint16_t block_id, std::uint8_t coarse,
                     std::uint32_t last_seen) noexcept;
    void upsert_fan_coarse(SeenCell& sc, std::uint8_t coarse, std::uint32_t last_seen) noexcept;

    // ── state ──
    std::size_t   active_cap_    = kMaxChunks;
    std::size_t   n_resident_    = 0;
    std::size_t   rr_cursor_     = 0;               // round-robin cursor for save_dirty
    std::uint64_t evictions_     = 0, faults_ = 0, rejects_ = 0, slot_discards_ = 0;
    bool          have_file_     = false;
    bool          file_foreign_  = false;           // an existing file we refused (foreign version/schema)

    char          state_dir_[512] = {0};
    char          world_key_[64]  = {0};
    char          file_path_[600] = {0};

    bool          slot_used_[kMaxChunks];
    IndexEntry    index_[kHashSlots];
    FileDirEntry  dir_[kFileSlots];
    SeenChunk     chunks_[kMaxChunks];              // 192 MiB — the pool (dominates the object)
};

} // namespace phyriad::voyager::seenmap
// Made with my soul - Swately <3
