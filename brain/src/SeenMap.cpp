// brain/src/SeenMap.cpp
// SEENMAP P0 implementation — see SeenMap.hpp for the design contract (SEENMAP_MASTER_PLAN
// + SEENMAP_IMPLEMENTATION_STRATEGIES, Tier 1, par abf3f7d).
//
// This TU owns the heavy cold paths: the open-addressing index, LRU eviction, the two
// ingests (the merge rule §1.2), and the fixed-slot binary persistence with per-slot CRC
// + clean-fail-per-slot (§S2). Steady state (a resident ingest / peek) is zero-heap (D-2):
// the pool is a member array; file I/O (save / load / fault-in) is the only cold path that
// may allocate a stdio buffer, and it never runs on the nav path.
#include "voyager/SeenMap.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

namespace phyriad::voyager::seenmap {

namespace {

// ── CRC-32 (IEEE 802.3, poly 0xEDB88320) — table built lazily on first use ──────────
std::uint32_t s_crc_table[256];
bool          s_crc_ready = false;
void crc_build() noexcept {
    for (std::uint32_t i = 0; i < 256u; ++i) {
        std::uint32_t c = i;
        for (int k = 0; k < 8; ++k) c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        s_crc_table[i] = c;
    }
    s_crc_ready = true;
}
std::uint32_t slot_crc32(const void* data, std::size_t n) noexcept {
    if (!s_crc_ready) crc_build();
    const std::uint8_t* p = static_cast<const std::uint8_t*>(data);
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) c = s_crc_table[(c ^ p[i]) & 0xFFu] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

// ── schema hash (FNV-1a over the layout tuple; refuse-foreign gate, D-16) ────────────
std::uint32_t schema_hash() noexcept {
    const std::uint32_t vals[5] = {
        static_cast<std::uint32_t>(sizeof(SeenCell)),
        static_cast<std::uint32_t>(kChunkCells),
        static_cast<std::uint32_t>(static_cast<std::int32_t>(kWorldYMin)),
        static_cast<std::uint32_t>(kWorldYSpan),
        static_cast<std::uint32_t>(SeenMap::kFileSlots),
    };
    std::uint32_t h = 2166136261u;
    const std::uint8_t* p = reinterpret_cast<const std::uint8_t*>(vals);
    for (std::size_t i = 0; i < sizeof(vals); ++i) { h ^= p[i]; h *= 16777619u; }
    return h;
}

// The maximum on-disk byte offset must fit a 32-bit fseek `long` (MinGW/Windows).
static_assert(SeenMap::kHeaderBytes + SeenMap::kFileSlots * SeenMap::kSlotBytes < 0x7FFFFFFFu,
              "file layout exceeds a 32-bit fseek offset — widen to _fseeki64 before growing kFileSlots");

} // namespace

// ── ctor: index/pool/dir empty; DO NOT touch chunks_ (leave 192 MiB uncommitted until used)
SeenMap::SeenMap() noexcept {
    for (std::size_t i = 0; i < kMaxChunks; ++i) slot_used_[i] = false;
    for (std::size_t i = 0; i < kHashSlots; ++i) index_[i].used = false;
    for (std::size_t i = 0; i < kFileSlots; ++i) dir_[i].used = 0;
}

// ── open-addressing index (cx,cz) → pool slot ───────────────────────────────────────
std::size_t SeenMap::hash_cc(std::int32_t cx, std::int32_t cz) noexcept {
    std::uint64_t h = static_cast<std::uint64_t>(static_cast<std::uint32_t>(cx)) * 0x9E3779B185EBCA87ull;
    h ^= static_cast<std::uint64_t>(static_cast<std::uint32_t>(cz)) * 0xC2B2AE3D27D4EB4Full;
    h ^= h >> 29; h *= 0x165667B19E3779F9ull; h ^= h >> 32;
    return static_cast<std::size_t>(h & (kHashSlots - 1));
}

int SeenMap::index_find(std::int32_t cx, std::int32_t cz) const noexcept {
    const std::size_t h = hash_cc(cx, cz);
    for (std::size_t p = 0; p < kHashSlots; ++p) {
        const std::size_t s = (h + p) & (kHashSlots - 1);
        if (!index_[s].used) return -1;
        if (index_[s].cx == cx && index_[s].cz == cz) return index_[s].pool_idx;
    }
    return -1;
}

void SeenMap::index_insert(std::int32_t cx, std::int32_t cz, int pool_idx) noexcept {
    const std::size_t h = hash_cc(cx, cz);
    for (std::size_t p = 0; p < kHashSlots; ++p) {
        const std::size_t s = (h + p) & (kHashSlots - 1);
        if (!index_[s].used) { index_[s] = IndexEntry{cx, cz, pool_idx, true}; return; }
    }
    std::fprintf(stderr, "[SeenMap] index full (kHashSlots=%zu) — reject-loud\n", kHashSlots);
    ++rejects_;
}

void SeenMap::index_erase(std::int32_t cx, std::int32_t cz) noexcept {
    const std::size_t h = hash_cc(cx, cz);
    std::size_t j = 0; bool found = false;
    for (std::size_t p = 0; p < kHashSlots; ++p) {
        const std::size_t s = (h + p) & (kHashSlots - 1);
        if (!index_[s].used) break;
        if (index_[s].cx == cx && index_[s].cz == cz) { j = s; found = true; break; }
    }
    if (!found) return;
    index_[j].used = false;
    // Re-hash the contiguous probe cluster following the gap (linear-probing safe deletion).
    std::size_t k = (j + 1) & (kHashSlots - 1);
    while (index_[k].used) {
        const IndexEntry e = index_[k];
        index_[k].used = false;
        index_insert(e.cx, e.cz, e.pool_idx);
        k = (k + 1) & (kHashSlots - 1);
    }
}

// ── directory (on-disk slot registry mirror) ────────────────────────────────────────
int SeenMap::dir_find(std::int32_t cx, std::int32_t cz) const noexcept {
    for (std::size_t i = 0; i < kFileSlots; ++i)
        if (dir_[i].used && dir_[i].cx == cx && dir_[i].cz == cz) return static_cast<int>(i);
    return -1;
}
int SeenMap::dir_alloc(std::int32_t cx, std::int32_t cz) noexcept {
    for (std::size_t i = 0; i < kFileSlots; ++i)
        if (!dir_[i].used) { dir_[i].used = 1; dir_[i].cx = cx; dir_[i].cz = cz; return static_cast<int>(i); }
    return -1;
}

// ── pool management + LRU ────────────────────────────────────────────────────────────
int SeenMap::evict_lru() noexcept {
    int best = -1; std::uint32_t bestt = 0;
    for (std::size_t i = 0; i < kMaxChunks; ++i)
        if (slot_used_[i] && (best < 0 || chunks_[i].last_touch < bestt)) { best = static_cast<int>(i); bestt = chunks_[i].last_touch; }
    if (best < 0) return 0;
    if (chunks_[best].dirty) (void)flush_chunk(best);     // write-on-evict (§S1 LRU); failure logged inside
    index_erase(chunks_[best].cx, chunks_[best].cz);
    slot_used_[best] = false; --n_resident_; ++evictions_;
    return best;
}
int SeenMap::alloc_pool_slot() noexcept {
    if (n_resident_ >= active_cap_) return evict_lru();
    for (std::size_t i = 0; i < kMaxChunks; ++i) if (!slot_used_[i]) return static_cast<int>(i);
    return evict_lru();
}
void SeenMap::init_fresh_chunk(int idx, std::int32_t cx, std::int32_t cz, std::uint32_t now) noexcept {
    std::memset(chunks_[idx].cell, 0, kSlotBytes);
    chunks_[idx].cx = cx; chunks_[idx].cz = cz;
    chunks_[idx].max_last_seen = 0; chunks_[idx].file_slot = -1;
    chunks_[idx].dirty = 0; chunks_[idx].last_touch = now; chunks_[idx].n_seen = 0u;
}

// P1: recompute a chunk's seen-cell counter from its cells (cold path — load / disk fault-in). The
// on-disk slot is cell[] only, so n_seen (RAM metadata for the frontier prefilter) is derived here.
std::uint32_t SeenMap::count_seen(const SeenChunk& c) noexcept {
    std::uint32_t n = 0u;
    for (std::size_t k = 0; k < kChunkCells; ++k) if (c.cell[k].last_seen != 0u) ++n;
    return n;
}

SeenChunk* SeenMap::touch(std::int32_t cx, std::int32_t cz, std::uint32_t now) noexcept {
    const int hit = index_find(cx, cz);
    if (hit >= 0) { chunks_[hit].last_touch = now; return &chunks_[hit]; }

    const int idx = alloc_pool_slot();
    bool loaded = false;
    const int d = dir_find(cx, cz);
    if (d >= 0) {                                          // fault-in from disk (cold path)
        std::FILE* f = std::fopen(file_path_, "rb");
        if (f) {
            const long off = static_cast<long>(kHeaderBytes + static_cast<std::size_t>(d) * kSlotBytes);
            if (std::fseek(f, off, SEEK_SET) == 0 &&
                std::fread(chunks_[idx].cell, 1, kSlotBytes, f) == kSlotBytes) {
                std::fclose(f);
                if (slot_crc32(chunks_[idx].cell, kSlotBytes) == dir_[d].crc32) {
                    chunks_[idx].cx = cx; chunks_[idx].cz = cz;
                    chunks_[idx].max_last_seen = dir_[d].max_last_seen;
                    chunks_[idx].file_slot = d; chunks_[idx].dirty = 0; chunks_[idx].last_touch = now;
                    chunks_[idx].n_seen = count_seen(chunks_[idx]);   // P1: derive coverage after fault-in
                    ++faults_; loaded = true;
                } else {
                    std::fprintf(stderr, "[SeenMap] fault-in CRC mismatch slot %d chunk (%d,%d) — discarded\n", d, cx, cz);
                    ++slot_discards_; dir_[d].used = 0;
                }
            } else { std::fclose(f); }
        }
    }
    if (!loaded) init_fresh_chunk(idx, cx, cz, now);
    slot_used_[idx] = true; index_insert(cx, cz, idx); ++n_resident_;
    return &chunks_[idx];
}

const SeenChunk* SeenMap::peek(std::int32_t cx, std::int32_t cz) const noexcept {
    const int idx = index_find(cx, cz);
    return idx >= 0 ? &chunks_[idx] : nullptr;
}
const SeenCell* SeenMap::peek_cell(std::int32_t wx, std::int32_t wy, std::int32_t wz) const noexcept {
    if (!y_in_band(wy)) return nullptr;
    const SeenChunk* c = peek(chunk_coord(wx), chunk_coord(wz));
    if (!c) return nullptr;
    const SeenCell* sc = &c->cell[cell_index(wx, wy, wz)];
    // A never-seen cell (last_seen == 0) inside a resident chunk is still an honest UNKNOWN —
    // report it as "no memory here" (memory ≠ X-ray, §1.2), identical to a non-resident chunk.
    return sc->last_seen != 0u ? sc : nullptr;
}

// ── the merge upserts (§1.2 honest merge + the fine-id degrade guard) ────────────────
void SeenMap::upsert_coarse(SeenCell& sc, std::uint8_t coarse, bool walk,
                            std::uint8_t light, std::uint32_t last_seen) noexcept {
    const std::uint8_t ex_coarse = (sc.flags >> kCoarseShift) & kCoarseMask;
    const bool ex_fine = (sc.flags & kFineId) != 0;
    if (ex_fine && sc.last_seen != 0 && ex_coarse == (coarse & kCoarseMask)) {
        // same category: do NOT degrade the fine id — just refresh walkable/light/last_seen.
        sc.flags = static_cast<std::uint8_t>((sc.flags & ~kWalkable) | (walk ? kWalkable : 0u));
    } else {
        // fresh, coarse, or category CHANGED → live overwrites everything (kFineId cleared).
        sc.cat   = coarse;
        sc.flags = static_cast<std::uint8_t>((walk ? kWalkable : 0u)
                    | ((coarse & kCoarseMask) << kCoarseShift));
    }
    sc.light     = light;
    sc.last_seen = last_seen;
}
void SeenMap::upsert_fine(SeenCell& sc, std::uint16_t block_id, std::uint8_t coarse,
                          std::uint32_t last_seen) noexcept {
    sc.cat   = block_id;
    sc.flags = static_cast<std::uint8_t>((sc.flags & kWalkable) | kFineId
                | ((coarse & kCoarseMask) << kCoarseShift));   // preserve walkable; light untouched (fan muro §6)
    sc.last_seen = last_seen;
}
void SeenMap::upsert_fan_coarse(SeenCell& sc, std::uint8_t coarse, std::uint32_t last_seen) noexcept {
    const std::uint8_t ex_coarse = (sc.flags >> kCoarseShift) & kCoarseMask;
    const bool ex_fine = (sc.flags & kFineId) != 0;
    if (ex_fine && sc.last_seen != 0 && ex_coarse == (coarse & kCoarseMask)) {
        sc.last_seen = last_seen;                              // keep fine id (same category), just refresh
    } else {
        sc.cat   = coarse;
        sc.flags = static_cast<std::uint8_t>((sc.flags & kWalkable)
                    | ((coarse & kCoarseMask) << kCoarseShift));  // clear fineid, preserve walkable; light untouched
        sc.last_seen = last_seen;
    }
}

// ── ingest: localmap cube (the merge rule) ───────────────────────────────────────────
void SeenMap::ingest_localmap(const shm::LocalMapPayload& m, std::uint32_t now) noexcept {
    const int R = static_cast<int>(m.active_r);
    if (R <= 0) return;                                       // paused → no-op
    const int S = shm::localmap::kSide, RM = shm::localmap::kRMax;
    const int lo = (RM - R < 0) ? 0 : RM - R;
    const int hi = (RM + R >= S) ? S - 1 : RM + R;
    const std::uint32_t ls = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(m.game_tick));

    std::int32_t curcx = 0, curcz = 0; SeenChunk* cur = nullptr;
    for (int ly = lo; ly <= hi; ++ly) {
        const std::int32_t wy = m.origin_y + ly;
        if (!y_in_band(wy)) continue;
        for (int lz = lo; lz <= hi; ++lz) {
            const std::int32_t wz = m.origin_z + lz;
            for (int lx = lo; lx <= hi; ++lx) {
                const std::size_t lmidx = (static_cast<std::size_t>(ly) * S + lz) * S + lx;
                const std::uint8_t cellb = m.cell[lmidx];
                if (cellb == 0u) continue;                    // UNKNOWN — NEVER touch memory (§1.2)
                const std::int32_t wx = m.origin_x + lx;
                const std::int32_t cx = chunk_coord(wx), cz = chunk_coord(wz);
                if (!cur || cx != curcx || cz != curcz) { cur = touch(cx, cz, now); curcx = cx; curcz = cz; }
                SeenCell& sc = cur->cell[cell_index(wx, wy, wz)];
                const bool was_new = (sc.last_seen == 0u);            // P1: first observation of this cell
                upsert_coarse(sc, static_cast<std::uint8_t>(cellb & shm::localmap::kCatMask),
                              (cellb & shm::localmap::kWalkable) != 0u, m.light[lmidx], ls);
                if (was_new) ++cur->n_seen;
                cur->dirty = 1;
                if (ls > cur->max_last_seen) cur->max_last_seen = ls;
            }
        }
    }
}

// ── ingest: FOV fan (fine block_id ≤ discern; reuses lmwire::ray_hit_cell, D-16) ─────
void SeenMap::ingest_fan(const shm::RawPerception& p, std::uint32_t now) noexcept {
    using RP = shm::RawPerception;
    const std::uint32_t ls = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(p.game_tick));
    std::int32_t curcx = 0, curcz = 0; SeenChunk* cur = nullptr;
    for (int idx = 0; idx < RP::kVisRays; ++idx) {
        const RP::VisRay& ray = p.vision[idx];
        if (ray.dist >= RP::kRayMax) continue;                // open / no hit
        std::int32_t wx, wy, wz;
        lmwire::ray_hit_cell(p, idx, ray.dist, wx, wy, wz);
        if (!y_in_band(wy)) continue;
        const std::int32_t cx = chunk_coord(wx), cz = chunk_coord(wz);
        if (!cur || cx != curcx || cz != curcz) { cur = touch(cx, cz, now); curcx = cx; curcz = cz; }
        SeenCell& sc = cur->cell[cell_index(wx, wy, wz)];
        const bool was_new = (sc.last_seen == 0u);            // P1: first observation of this cell
        const std::uint8_t coarse = static_cast<std::uint8_t>(ray.cat & 0xFFu);
        if (ray.dist <= RP::kVisDiscernDist && ray.block_id != 0u)
            upsert_fine(sc, ray.block_id, coarse, ls);        // fine identity the localmap can't give
        else
            upsert_fan_coarse(sc, coarse, ls);
        if (was_new) ++cur->n_seen;
        cur->dirty = 1;
        if (ls > cur->max_last_seen) cur->max_last_seen = ls;
    }
}

// ── persistence ──────────────────────────────────────────────────────────────────────
void SeenMap::compute_file_path() noexcept {
    std::snprintf(file_path_, sizeof(file_path_), "%s/seenmap_%s.v%u.bin",
                  state_dir_, world_key_, kFileVersion);
}

bool SeenMap::ensure_file() noexcept {
    std::error_code ec;
    if (state_dir_[0]) std::filesystem::create_directories(state_dir_, ec);   // best-effort
    const bool exists = std::filesystem::exists(file_path_, ec);
    if (exists && !file_foreign_) return true;

    std::FILE* f = std::fopen(file_path_, "wb");
    if (!f) { std::fprintf(stderr, "[SeenMap] cannot create %s\n", file_path_); return false; }
    const std::uint32_t magic = kFileMagic, ver = kFileVersion, sh = schema_hash();
    std::fwrite(&magic, 4, 1, f); std::fwrite(&ver, 4, 1, f); std::fwrite(&sh, 4, 1, f);
    char world[64]; std::memset(world, 0, sizeof(world));
    std::snprintf(world, sizeof(world), "%s", world_key_);
    std::fwrite(world, sizeof(world), 1, f);                                  // offset 12..75
    static const char kZero[4096] = {0};
    // pad header fields region → kDirOffset
    for (std::size_t off = 12 + sizeof(world); off < kDirOffset; ) {
        const std::size_t n = std::min<std::size_t>(sizeof(kZero), kDirOffset - off);
        std::fwrite(kZero, 1, n, f); off += n;
    }
    std::fwrite(dir_, sizeof(FileDirEntry), kFileSlots, f);                   // the directory (empty after refuse/missing)
    // pad the header region tail → kHeaderBytes so slots start at a fixed offset
    for (std::size_t off = kDirOffset + kFileSlots * sizeof(FileDirEntry); off < kHeaderBytes; ) {
        const std::size_t n = std::min<std::size_t>(sizeof(kZero), kHeaderBytes - off);
        std::fwrite(kZero, 1, n, f); off += n;
    }
    std::fclose(f);
    file_foreign_ = false; have_file_ = true;
    return true;
}

bool SeenMap::flush_chunk(int idx) noexcept {
    SeenChunk* c = &chunks_[idx];
    if (c->file_slot < 0) {
        const int s = dir_alloc(c->cx, c->cz);
        if (s < 0) {   // disk ceiling reached — chunk stays RAM-only (§6 MASTER_PLAN), reject-loud
            std::fprintf(stderr, "[SeenMap] file slots full (kFileSlots=%zu) — chunk (%d,%d) RAM-only\n",
                         kFileSlots, c->cx, c->cz);
            ++rejects_; return false;
        }
        c->file_slot = s;
    }
    if (!ensure_file()) return false;
    std::FILE* f = std::fopen(file_path_, "r+b");
    if (!f) { std::fprintf(stderr, "[SeenMap] cannot open %s for write\n", file_path_); return false; }

    const std::uint32_t crc = slot_crc32(c->cell, kSlotBytes);
    // (1) write the data slot + flush (torn-write bound: data lands before the directory crc)
    const long doff = static_cast<long>(kHeaderBytes + static_cast<std::size_t>(c->file_slot) * kSlotBytes);
    if (std::fseek(f, doff, SEEK_SET) != 0) { std::fclose(f); return false; }
    if (std::fwrite(c->cell, 1, kSlotBytes, f) != kSlotBytes) { std::fclose(f); return false; }
    std::fflush(f);
    // (2) write the directory entry carrying the NEW crc + flush
    FileDirEntry e; e.cx = c->cx; e.cz = c->cz; e.max_last_seen = c->max_last_seen; e.crc32 = crc; e.used = 1;
    e._pad[0] = e._pad[1] = e._pad[2] = 0;
    const long eoff = static_cast<long>(kDirOffset + static_cast<std::size_t>(c->file_slot) * sizeof(FileDirEntry));
    if (std::fseek(f, eoff, SEEK_SET) != 0) { std::fclose(f); return false; }
    if (std::fwrite(&e, sizeof(e), 1, f) != 1) { std::fclose(f); return false; }
    std::fflush(f);
    std::fclose(f);

    dir_[c->file_slot] = e;   // mirror in RAM
    c->dirty = 0;
    return true;
}

bool SeenMap::save_dirty(std::size_t budget) noexcept {
    bool ok = true; std::size_t done = 0, scanned = 0;
    while (scanned < kMaxChunks && done < budget) {
        const std::size_t i = rr_cursor_ % kMaxChunks;
        rr_cursor_ = (rr_cursor_ + 1) % kMaxChunks;
        ++scanned;
        if (slot_used_[i] && chunks_[i].dirty) { if (flush_chunk(static_cast<int>(i))) ++done; else ok = false; }
    }
    return ok;
}
bool SeenMap::save_all() noexcept {
    bool ok = true;
    for (std::size_t i = 0; i < kMaxChunks; ++i)
        if (slot_used_[i] && chunks_[i].dirty) { if (!flush_chunk(static_cast<int>(i))) ok = false; }
    return ok;
}

SeenMap::StartReport SeenMap::load_from_file() noexcept {
    StartReport rep;
    std::FILE* f = std::fopen(file_path_, "rb");
    if (!f) { rep.file_missing = true; have_file_ = false; file_foreign_ = false; return rep; }

    std::uint32_t magic = 0, ver = 0, sh = 0; char world[64];
    const bool hdr_ok = std::fread(&magic, 4, 1, f) == 1 && std::fread(&ver, 4, 1, f) == 1 &&
                        std::fread(&sh, 4, 1, f) == 1 && std::fread(world, sizeof(world), 1, f) == 1;
    if (!hdr_ok) { std::fprintf(stderr, "[SeenMap] short header in %s — file_error\n", file_path_);
                   rep.file_error = true; std::fclose(f); have_file_ = false; return rep; }
    if (magic != kFileMagic || ver != kFileVersion || sh != schema_hash() ||
        std::strncmp(world, world_key_, sizeof(world)) != 0) {
        std::fprintf(stderr, "[SeenMap] REFUSE foreign file %s (magic/version/schema/world mismatch) — D-16\n", file_path_);
        rep.refused_foreign = true; std::fclose(f); have_file_ = false; file_foreign_ = true; return rep;
    }
    // directory
    if (std::fseek(f, static_cast<long>(kDirOffset), SEEK_SET) != 0 ||
        std::fread(dir_, sizeof(FileDirEntry), kFileSlots, f) != kFileSlots) {
        std::fprintf(stderr, "[SeenMap] short directory in %s — file_error\n", file_path_);
        rep.file_error = true; std::fclose(f); have_file_ = false; return rep;
    }
    // pick the top active_cap_ used slots by max_last_seen (newest resident first), CRC-verified.
    static bool taken[kFileSlots];
    for (std::size_t i = 0; i < kFileSlots; ++i) taken[i] = false;
    std::size_t pool_next = 0;
    while (pool_next < active_cap_) {
        int best = -1;
        for (std::size_t i = 0; i < kFileSlots; ++i)
            if (dir_[i].used && !taken[i] && (best < 0 || dir_[i].max_last_seen > dir_[best].max_last_seen))
                best = static_cast<int>(i);
        if (best < 0) break;
        taken[best] = true;
        const long off = static_cast<long>(kHeaderBytes + static_cast<std::size_t>(best) * kSlotBytes);
        if (std::fseek(f, off, SEEK_SET) != 0 ||
            std::fread(chunks_[pool_next].cell, 1, kSlotBytes, f) != kSlotBytes) {
            std::fprintf(stderr, "[SeenMap] short slot %d in %s — discarded\n", best, file_path_);
            ++rep.slots_discarded; ++slot_discards_; dir_[best].used = 0; continue;
        }
        if (slot_crc32(chunks_[pool_next].cell, kSlotBytes) != dir_[best].crc32) {
            std::fprintf(stderr, "[SeenMap] load CRC mismatch slot %d chunk (%d,%d) — discarded (rest survive)\n",
                         best, dir_[best].cx, dir_[best].cz);
            ++rep.slots_discarded; ++slot_discards_; dir_[best].used = 0; continue;
        }
        SeenChunk& c = chunks_[pool_next];
        c.cx = dir_[best].cx; c.cz = dir_[best].cz; c.max_last_seen = dir_[best].max_last_seen;
        c.file_slot = best; c.dirty = 0; c.last_touch = dir_[best].max_last_seen;
        c.n_seen = count_seen(c);                              // P1: derive coverage after load
        slot_used_[pool_next] = true; index_insert(c.cx, c.cz, static_cast<int>(pool_next));
        ++n_resident_; ++rep.loaded; ++pool_next;
    }
    std::fclose(f);
    have_file_ = true;
    return rep;
}

SeenMap::StartReport SeenMap::start(const char* state_dir, const char* world_key,
                                    std::size_t active_cap) noexcept {
    std::snprintf(state_dir_, sizeof(state_dir_), "%s", state_dir ? state_dir : "");
    std::snprintf(world_key_, sizeof(world_key_), "%s", world_key ? world_key : "default");
    active_cap_ = active_cap < 1 ? 1 : (active_cap > kMaxChunks ? kMaxChunks : active_cap);
    // full reset
    for (std::size_t i = 0; i < kMaxChunks; ++i) slot_used_[i] = false;
    for (std::size_t i = 0; i < kHashSlots; ++i) index_[i].used = false;
    for (std::size_t i = 0; i < kFileSlots; ++i) dir_[i].used = 0;
    n_resident_ = 0; rr_cursor_ = 0; evictions_ = faults_ = rejects_ = slot_discards_ = 0;
    have_file_ = false; file_foreign_ = false;
    compute_file_path();
    return load_from_file();
}

void SeenMap::clear_resident() noexcept {
    for (std::size_t i = 0; i < kMaxChunks; ++i) slot_used_[i] = false;
    for (std::size_t i = 0; i < kHashSlots; ++i) index_[i].used = false;
    n_resident_ = 0;
}

std::size_t SeenMap::seen_cell_count() const noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < kMaxChunks; ++i)
        if (slot_used_[i])
            for (std::size_t c = 0; c < kChunkCells; ++c)
                if (chunks_[i].cell[c].last_seen != 0u) ++n;
    return n;
}

std::size_t SeenMap::covered_chunks() const noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < kMaxChunks; ++i) if (slot_used_[i] && chunks_[i].n_seen != 0u) ++n;
    return n;
}
std::size_t SeenMap::seen_cells_fast() const noexcept {
    std::size_t n = 0;
    for (std::size_t i = 0; i < kMaxChunks; ++i) if (slot_used_[i]) n += chunks_[i].n_seen;
    return n;
}

// ── P1 (S5): synthesize a UNION payload — live-pisa-memoria; only UNKNOWN live cells fault to memory ──
std::size_t SeenMap::synthesize(const shm::LocalMapPayload& live,
                                shm::LocalMapPayload& out) const noexcept {
    out = live;                                               // copy header + cells + light (235 KiB, BSS out)
    const int R = static_cast<int>(live.active_r);
    if (R <= 0) return 0;                                     // paused → nothing to fill
    const int S = shm::localmap::kSide, RM = shm::localmap::kRMax;
    const int lo = (RM - R < 0) ? 0 : RM - R;
    const int hi = (RM + R >= S) ? S - 1 : RM + R;
    const std::uint32_t game_now = static_cast<std::uint32_t>(live.game_tick);
    std::size_t filled = 0;
    std::int32_t curcx = 0, curcz = 0; const SeenChunk* cur = nullptr; bool have_cur = false;
    for (int ly = lo; ly <= hi; ++ly) {
        const std::int32_t wy = live.origin_y + ly;
        if (!y_in_band(wy)) continue;
        for (int lz = lo; lz <= hi; ++lz) {
            const std::int32_t wz = live.origin_z + lz;
            for (int lx = lo; lx <= hi; ++lx) {
                const std::size_t idx = (static_cast<std::size_t>(ly) * S + lz) * S + lx;
                if (out.cell[idx] != 0u) continue;            // live already knows it (live-pisa, §1.2)
                const std::int32_t wx = live.origin_x + lx;
                const std::int32_t cx = chunk_coord(wx), cz = chunk_coord(wz);
                if (!have_cur || cx != curcx || cz != curcz) { cur = peek(cx, cz); curcx = cx; curcz = cz; have_cur = true; }
                if (!cur) continue;                           // no resident memory for this column
                const SeenCell& sc = cur->cell[cell_index(wx, wy, wz)];
                if (sc.last_seen == 0u) continue;             // never seen → honest UNKNOWN (no X-ray)
                if (game_now >= sc.last_seen && (game_now - sc.last_seen) > kStaleHorizonTicks)
                    continue;                                 // stale beyond the horizon → out of the union (§1.3)
                const std::uint8_t coarse = static_cast<std::uint8_t>((sc.flags >> kCoarseShift) & kCoarseMask);
                const std::uint8_t walk   = (sc.flags & kWalkable) ? shm::localmap::kWalkable : 0u;
                out.cell[idx]  = static_cast<std::uint8_t>((coarse & shm::localmap::kCatMask) | walk);
                out.light[idx] = sc.light;                    // declared-stale memory light (muro §6)
                ++filled;
            }
        }
    }
    return filled;
}

// ── P1 (S6): the honest seen/unseen frontier target ──────────────────────────────────────────────
bool SeenMap::find_seen_frontier(std::int32_t ax, std::int32_t ay, std::int32_t az,
                                 bool have_bearing, float bx, float bz,
                                 float& out_x, float& out_z) const noexcept {
    static constexpr int kN[4][2] = { {1,0}, {-1,0}, {0,1}, {0,-1} };
    // Pass 1 (cheap, chunk-granular): pick the best FRONTIER chunk — n_seen>0 with a 4-connected
    // neighbour column that is unseen (non-resident or resident-empty). Bias toward the goal bearing.
    int best = -1; float best_score = 1e30f;
    std::int32_t best_ncx = 0, best_ncz = 0;
    for (std::size_t i = 0; i < kMaxChunks; ++i) {
        if (!slot_used_[i] || chunks_[i].n_seen == 0u) continue;
        const std::int32_t ccx = chunks_[i].cx, ccz = chunks_[i].cz;
        std::int32_t ncx = 0, ncz = 0; bool frontier = false;
        for (int d = 0; d < 4; ++d) {
            const std::int32_t nx = ccx + kN[d][0], nz = ccz + kN[d][1];
            const SeenChunk* nb = peek(nx, nz);
            if (!nb || nb->n_seen == 0u) { frontier = true; ncx = nx; ncz = nz; break; }
        }
        if (!frontier) continue;
        const float ccwx = static_cast<float>(ccx) * 16.0f + 8.0f;
        const float ccwz = static_cast<float>(ccz) * 16.0f + 8.0f;
        const float dx = ccwx - static_cast<float>(ax), dz = ccwz - static_cast<float>(az);
        float score = dx * dx + dz * dz;                      // default: nearest to the agent
        if (have_bearing) {
            const float along = dx * bx + dz * bz;            // >0 = toward the goal heading
            if (along <= 0.0f) score += 1.0e6f;               // behind the heading → heavily penalise
            else               score -= along * 8.0f;         // reward progress along the heading
        }
        if (score < best_score) { best_score = score; best = static_cast<int>(i); best_ncx = ncx; best_ncz = ncz; }
    }
    if (best < 0) return false;
    // Pass 2 (one chunk's cells): the walkable-SEEN cell nearest the unseen side within a Y band around
    // the agent. NEVER an UNKNOWN cell — the frontier is stepped from what was actually seen.
    const SeenChunk& c = chunks_[best];
    const std::int32_t basex = c.cx * 16, basez = c.cz * 16;
    const float tgtx = static_cast<float>(best_ncx) * 16.0f + 8.0f;
    const float tgtz = static_cast<float>(best_ncz) * 16.0f + 8.0f;
    const int yband = 24;
    int ylo = ay - yband; if (ylo < kWorldYMin) ylo = kWorldYMin;
    int yhi = ay + yband; if (yhi >= kWorldYMin + kWorldYSpan) yhi = kWorldYMin + kWorldYSpan - 1;
    bool found = false; float fbest = 1e30f; std::int32_t fx = 0, fz = 0;
    for (int wy = ylo; wy <= yhi; ++wy) {
        const int iy = wy - kWorldYMin;
        for (int iz = 0; iz < 16; ++iz)
            for (int ix = 0; ix < 16; ++ix) {
                const SeenCell& sc = c.cell[(static_cast<std::size_t>(iy) * 16 + iz) * 16 + ix];
                if (sc.last_seen == 0u || !(sc.flags & kWalkable)) continue;
                const float wx = static_cast<float>(basex + ix) + 0.5f;
                const float wz = static_cast<float>(basez + iz) + 0.5f;
                const float dx = wx - tgtx, dz = wz - tgtz;
                const float d2 = dx * dx + dz * dz;
                if (d2 < fbest) { fbest = d2; found = true; fx = basex + ix; fz = basez + iz; }
            }
    }
    if (!found) return false;
    out_x = static_cast<float>(fx) + 0.5f;
    out_z = static_cast<float>(fz) + 0.5f;
    return true;
}

} // namespace phyriad::voyager::seenmap
// Made with my soul - Swately <3
