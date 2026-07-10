// brain/tests/voyager_seenmap_test.cpp
// SEENMAP P0 gates (SEENMAP_MASTER_PLAN §5-P0 / IMPLEMENTATION_STRATEGIES §S4).
//
// Covers the P0 done-bar first-hand: (a) MERGE HONESTY — a live VISITED cell overwrites
// memory, a live UNKNOWN cell never erases, a hole never seen stays UNKNOWN, and the
// NEGATIVE test (no cell exists without a prior ingest → zero fabrication/interpolation);
// (b) the fine-id degrade guard (a coarse re-visit of the SAME category keeps the fan's
// fine id; a category CHANGE overwrites everything); (c) LRU under pressure with the pool
// ceiling lowered to 4 (eviction order asserted; evict WRITES the dirty chunk; fault-in
// restores it bit-intact); (d) persistence round-trip (save→load identical); (e) per-slot
// corruption (a flipped slot is discarded loudly, the rest load), foreign version refuse,
// missing file → empty; (f) staleness (last_seen = tick of last VISIBLE observation, clamp
// ≥1); (g) the budget (D-11 — RSS of the full 256-chunk pool MEASURED, and zero heap allocs
// on the resident steady-state path); (h) the two Python-generated ASCII-art fixtures loaded
// and consumed (§S4 polyglot mandate). Pure data-structure tests — no MockWorld, no Ollama.
#include "voyager/SeenMap.hpp"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>

#include <windows.h>   // K32GetProcessMemoryInfo (via GetProcAddress — no psapi link dependency)
#include <psapi.h>     // PROCESS_MEMORY_COUNTERS layout only (header-only; not linked)

// ── zero-alloc instrumentation (D-11) ─────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)       { if (g_count) ++g_allocs; return std::malloc(n ? n : 1u); }
void* operator new[](std::size_t n)       { if (g_count) ++g_allocs; return std::malloc(n ? n : 1u); }
void  operator delete  (void* p) noexcept { std::free(p); }
void  operator delete[](void* p) noexcept { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
using phyriad::voyager::shm::LocalMapPayload;
using phyriad::voyager::shm::RawPerception;
namespace lm = phyriad::voyager::shm::localmap;
namespace blk = phyriad::voyager::shm::block;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// One reusable 192 MiB store (created once, outside every alloc-counting window).
seenmap::SeenMap* g_map = nullptr;

// A reusable localmap payload scratch (235 KiB — BSS, not stack).
LocalMapPayload   g_pl;

std::uint8_t mk(std::uint8_t cat, bool walkable) {
    return static_cast<std::uint8_t>(cat | (walkable ? lm::kWalkable : 0u));
}
void clear_payload(LocalMapPayload& m, std::int32_t ox, std::int32_t oy, std::int32_t oz,
                   std::uint32_t r, std::uint64_t tick) {
    std::memset(m.cell, 0, sizeof(m.cell));
    std::memset(m.light, 0, sizeof(m.light));
    m.origin_x = ox; m.origin_y = oy; m.origin_z = oz;
    m.eye_yaw = 0.0f; m.eye_pitch = 0.0f; m.active_r = r; m.game_tick = tick;
}
void set_local(LocalMapPayload& m, int lx, int ly, int lz, std::uint8_t cellb, std::uint8_t light) {
    const std::size_t idx = (static_cast<std::size_t>(ly) * lm::kSide + lz) * lm::kSide + lx;
    m.cell[idx] = cellb; m.light[idx] = light;
}
bool coarse_is(const seenmap::SeenCell* sc, std::uint8_t cat) {
    return sc && ((sc->flags >> seenmap::kCoarseShift) & seenmap::kCoarseMask) == cat;
}
bool walkable(const seenmap::SeenCell* sc) { return sc && (sc->flags & seenmap::kWalkable); }
bool fine(const seenmap::SeenCell* sc)     { return sc && (sc->flags & seenmap::kFineId); }

// per-test temp state dir (fresh)
std::string temp_dir(const char* name) {
    std::error_code ec;
    std::filesystem::path base = std::filesystem::temp_directory_path(ec) / "seenmap_test" / name;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    return base.string();
}

std::size_t rss_bytes() {
    using Fn = BOOL (WINAPI*)(HANDLE, PROCESS_MEMORY_COUNTERS*, DWORD);
    HMODULE k = GetModuleHandleA("kernel32.dll");
    Fn fn = k ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(k, "K32GetProcessMemoryInfo"))) : nullptr;
    if (!fn) return 0;
    PROCESS_MEMORY_COUNTERS pmc; std::memset(&pmc, 0, sizeof(pmc)); pmc.cb = sizeof(pmc);
    if (!fn(GetCurrentProcess(), &pmc, sizeof(pmc))) return 0;
    return static_cast<std::size_t>(pmc.WorkingSetSize);
}
} // namespace

// ── T1: merge honesty (§1.2) ────────────────────────────────────────────────────────────────
static void test_merge_honesty() {
    std::puts("--- T1: merge honesty — visited overwrites, UNKNOWN never erases, holes stay UNKNOWN ---");
    const std::string dir = temp_dir("merge");
    g_map->start(dir.c_str(), "merge", seenmap::SeenMap::kMaxChunks);

    // Snapshot 1: two visible cells. origin_y=64 → wy = 64+ly.
    clear_payload(g_pl, 0, 64, 0, /*R*/2, /*tick*/100);
    set_local(g_pl, 24, 24, 24, mk(blk::SOLID, false), /*light*/5);   // world (24,88,24) solid
    set_local(g_pl, 25, 24, 24, mk(blk::AIR,  true),  /*light*/10);   // world (25,88,24) walkable air
    g_map->ingest_localmap(g_pl, /*now*/1);

    const seenmap::SeenCell* a = g_map->peek_cell(24, 88, 24);
    const seenmap::SeenCell* b = g_map->peek_cell(25, 88, 24);
    check(a && a->cat == blk::SOLID && a->last_seen == 100 && !walkable(a), "T1a: solid cell stored (cat/last_seen/!walkable)");
    check(b && b->cat == blk::AIR && walkable(b) && b->last_seen == 100, "T1b: walkable-air cell stored");
    check(g_map->seen_cell_count() == 2, "T1c: NEGATIVE test — exactly the 2 ingested cells exist (no fabrication)");

    // Snapshot 2: the solid cell is re-seen as walkable air (world changed); the air cell is UNKNOWN now.
    clear_payload(g_pl, 0, 64, 0, /*R*/2, /*tick*/200);
    set_local(g_pl, 24, 24, 24, mk(blk::AIR, true), /*light*/12);      // VISITED → overwrites
    // (25,24,24) left UNKNOWN(0) → must NOT be touched
    g_map->ingest_localmap(g_pl, /*now*/2);

    a = g_map->peek_cell(24, 88, 24);
    b = g_map->peek_cell(25, 88, 24);
    check(a && a->cat == blk::AIR && walkable(a) && a->last_seen == 200, "T1d: VISITED cell overwrote memory (solid→air, last_seen=200)");
    check(b && b->cat == blk::AIR && b->last_seen == 100, "T1e: UNKNOWN live cell did NOT erase memory (last_seen still 100)");
    check(g_map->seen_cell_count() == 2, "T1f: still exactly 2 cells (UNKNOWN added nothing)");

    // Holes never seen stay UNKNOWN forever — no interpolation, no X-ray.
    check(g_map->peek_cell(24, 200, 24) == nullptr, "T1g: a never-seen Y stays UNKNOWN (nullptr)");
    check(g_map->peek_cell(500, 88, 500) == nullptr, "T1h: a never-seen column stays UNKNOWN (nullptr)");
}

// ── T2: fine-id degrade guard (fan fine vs coarse localmap re-visit) ──────────────────────────
static void test_fine_id_guard() {
    std::puts("--- T2: fine-id degrade guard (fan fine kept on same-category coarse re-visit; overwritten on category change) ---");
    const std::string dir = temp_dir("fine");
    g_map->start(dir.c_str(), "fine", seenmap::SeenMap::kMaxChunks);

    RawPerception p; std::memset(&p, 0, sizeof(p));
    p.px = 100.5f; p.py = 70.0f; p.pz = 200.5f; p.yaw = 0.0f; p.pitch = 0.0f; p.game_tick = 8888;
    for (int i = 0; i < RawPerception::kVisRays; ++i) p.vision[i].dist = RawPerception::kRayMax;  // all open
    const int ray = 27;                                    // centre ray (r=2,c=5)
    p.vision[ray].dist = 10.0f;                            // ≤ kVisDiscernDist(24) → fine
    p.vision[ray].cat = blk::ORE;
    p.vision[ray].block_id = 1234;                         // a FINE block id the localmap cannot give

    std::int32_t wx, wy, wz;
    lmwire::ray_hit_cell(p, ray, 10.0f, wx, wy, wz);       // same inverse the ingest uses → known target
    g_map->ingest_fan(p, /*now*/1);

    const seenmap::SeenCell* sc = g_map->peek_cell(wx, wy, wz);
    check(sc && fine(sc) && sc->cat == 1234 && coarse_is(sc, blk::ORE) && sc->last_seen == 8888,
          "T2a: fan upserted the FINE id (cat=1234, kFineId, coarse=ORE)");

    // Coarse localmap re-visit of the SAME category (ORE) → fine id preserved, last_seen refreshed.
    clear_payload(g_pl, wx - lm::kRMax, wy - lm::kRMax, wz - lm::kRMax, /*R*/2, /*tick*/9000);
    set_local(g_pl, lm::kRMax, lm::kRMax, lm::kRMax, mk(blk::ORE, false), /*light*/7);
    g_map->ingest_localmap(g_pl, /*now*/2);
    sc = g_map->peek_cell(wx, wy, wz);
    check(sc && fine(sc) && sc->cat == 1234 && sc->last_seen == 9000,
          "T2b: same-category coarse re-visit KEPT the fine id (not degraded), last_seen refreshed");

    // Category CHANGE (ORE→STONE) → live overwrites everything, fine id cleared.
    clear_payload(g_pl, wx - lm::kRMax, wy - lm::kRMax, wz - lm::kRMax, /*R*/2, /*tick*/9500);
    set_local(g_pl, lm::kRMax, lm::kRMax, lm::kRMax, mk(blk::STONE, false), /*light*/7);
    g_map->ingest_localmap(g_pl, /*now*/3);
    sc = g_map->peek_cell(wx, wy, wz);
    check(sc && !fine(sc) && sc->cat == blk::STONE && sc->last_seen == 9500,
          "T2c: category CHANGE overwrote everything (cat=STONE, kFineId cleared)");
}

// ── T3: LRU under pressure (cap=4), evict-writes-dirty, fault-in restores ─────────────────────
static void test_lru_pressure() {
    std::puts("--- T3: LRU under pressure (cap=4) — order asserted, evict writes dirty, fault-in restores ---");
    const std::string dir = temp_dir("lru");
    g_map->start(dir.c_str(), "lru", /*active_cap*/4);

    // Fill 4 chunks with distinct last_touch; write a recognizable cell into (0,0) and mark it dirty.
    seenmap::SeenChunk* c0 = g_map->touch(0, 0, /*now*/10);
    seenmap::SeenCell& mark = c0->cell[seenmap::cell_index(5, 100, 5)];
    mark.cat = blk::STONE; mark.flags = static_cast<std::uint8_t>(blk::STONE << seenmap::kCoarseShift);
    mark.light = 0; mark.last_seen = 777; c0->dirty = 1; c0->max_last_seen = 777;
    (void)g_map->touch(1, 0, 20);
    (void)g_map->touch(2, 0, 30);
    (void)g_map->touch(3, 0, 40);
    check(g_map->resident_count() == 4, "T3a: pool filled to active_cap (4 resident)");

    // 5th distinct chunk → evicts the LRU = (0,0) (last_touch=10, the minimum).
    (void)g_map->touch(4, 0, 50);
    check(g_map->resident_count() == 4, "T3b: still 4 resident after the 5th (one evicted)");
    check(g_map->peek(0, 0) == nullptr, "T3c: the LRU chunk (0,0) was evicted (asserted order)");
    check(g_map->peek(4, 0) != nullptr, "T3d: the new chunk (4,0) is resident");
    check(g_map->evictions() >= 1, "T3e: an eviction was counted");

    // Fault (0,0) back — it was dirty, so evict WROTE it; the recognizable cell must survive.
    (void)g_map->touch(0, 0, 60);
    const seenmap::SeenCell* back = g_map->peek_cell(5, 100, 5);
    check(back && back->cat == blk::STONE && back->last_seen == 777,
          "T3f: evicted DIRTY chunk was persisted and faulted back bit-intact");
    check(g_map->faults() >= 1, "T3g: a disk fault-in was counted");
}

// ── T4: persistence round-trip ────────────────────────────────────────────────────────────────
static void test_persistence_roundtrip() {
    std::puts("--- T4: persistence round-trip (save → reload → identical) ---");
    const std::string dir = temp_dir("rt");
    g_map->start(dir.c_str(), "rt", seenmap::SeenMap::kMaxChunks);

    clear_payload(g_pl, 0, 64, 0, /*R*/3, /*tick*/1234);
    set_local(g_pl, 24, 24, 24, mk(blk::SOLID, false), 5);
    set_local(g_pl, 25, 24, 24, mk(blk::AIR,   true),  10);
    set_local(g_pl, 23, 24, 24, mk(blk::WATER, false), 3);
    g_map->ingest_localmap(g_pl, /*now*/1);
    const std::size_t expect_seen = g_map->seen_cell_count();
    check(expect_seen == 3, "T4a: three cells ingested before save");
    check(g_map->save_all(), "T4b: save_all() succeeds");

    // Reload into the SAME object (start() = full reset + load from the file just written).
    g_map->start(dir.c_str(), "rt", seenmap::SeenMap::kMaxChunks);
    check(g_map->resident_count() == 1, "T4c: one chunk reloaded from disk");
    check(g_map->seen_cell_count() == expect_seen, "T4d: identical seen-cell count after reload");
    const seenmap::SeenCell* a = g_map->peek_cell(24, 88, 24);
    const seenmap::SeenCell* b = g_map->peek_cell(25, 88, 24);
    const seenmap::SeenCell* w = g_map->peek_cell(23, 88, 24);
    check(a && a->cat == blk::SOLID && a->last_seen == 1234 && a->light == 5, "T4e: solid cell round-trips exactly");
    check(b && b->cat == blk::AIR && walkable(b) && b->light == 10, "T4f: walkable-air cell round-trips");
    check(w && w->cat == blk::WATER && w->light == 3, "T4g: water cell round-trips");
}

// ── T5: per-slot corruption / foreign version / missing file ──────────────────────────────────
static void test_corruption_and_refuse() {
    std::puts("--- T5: per-slot corruption discarded (rest survive), foreign refused, missing → empty ---");

    // Missing file → empty store, not an error.
    {
        const std::string dir = temp_dir("missing");
        const seenmap::SeenMap::StartReport r = g_map->start(dir.c_str(), "nofile", seenmap::SeenMap::kMaxChunks);
        check(r.file_missing && r.loaded == 0 && g_map->resident_count() == 0, "T5a: missing file → empty store, no error");
    }

    // Three chunks in three slots; corrupt the middle slot's DATA (crc now stale = torn-write) → discard it only.
    const std::string dir = temp_dir("corrupt");
    g_map->start(dir.c_str(), "corrupt", seenmap::SeenMap::kMaxChunks);
    // chunk A ~ x0, B ~ x100, C ~ x200 (distinct cx). one cell each, distinct ticks.
    clear_payload(g_pl, 0,   64, 0, 1, 1000); set_local(g_pl, 24, 24, 24, mk(blk::SOLID, false), 1); g_map->ingest_localmap(g_pl, 1);
    clear_payload(g_pl, 100, 64, 0, 1, 2000); set_local(g_pl, 24, 24, 24, mk(blk::STONE, false), 1); g_map->ingest_localmap(g_pl, 2);
    clear_payload(g_pl, 200, 64, 0, 1, 3000); set_local(g_pl, 24, 24, 24, mk(blk::WATER, false), 1); g_map->ingest_localmap(g_pl, 3);
    const seenmap::SeenChunk* cb = g_map->peek(seenmap::chunk_coord(124), seenmap::chunk_coord(24));  // chunk B
    check(cb != nullptr, "T5b: chunk B resident before save");
    const int b_slot = cb ? cb->file_slot : -1;
    check(g_map->save_all(), "T5c: save_all() of three chunks");
    // save assigns file_slots on flush → re-read after save
    cb = g_map->peek(seenmap::chunk_coord(124), seenmap::chunk_coord(24));
    const int b_slot2 = cb ? cb->file_slot : b_slot;

    // Corrupt one byte of chunk B's data slot on disk (data ≠ its directory CRC).
    char path[700]; std::snprintf(path, sizeof(path), "%s/seenmap_corrupt.v1.bin", dir.c_str());
    std::FILE* f = std::fopen(path, "r+b");
    check(f != nullptr, "T5d: reopen file to inject corruption");
    if (f) {
        const long off = static_cast<long>(seenmap::SeenMap::kHeaderBytes
                         + static_cast<std::size_t>(b_slot2) * seenmap::SeenMap::kSlotBytes + 42);
        std::fseek(f, off, SEEK_SET);
        std::uint8_t v = 0xAB; std::fwrite(&v, 1, 1, f);
        std::fclose(f);
    }

    const seenmap::SeenMap::StartReport r = g_map->start(dir.c_str(), "corrupt", seenmap::SeenMap::kMaxChunks);
    check(r.slots_discarded >= 1, "T5e: the corrupted slot was discarded loudly at load");
    check(g_map->peek(seenmap::chunk_coord(124), seenmap::chunk_coord(24)) == nullptr, "T5f: corrupted chunk B is gone");
    check(g_map->peek(seenmap::chunk_coord(24),  seenmap::chunk_coord(24)) != nullptr, "T5g: chunk A survived (per-slot fail)");
    check(g_map->peek(seenmap::chunk_coord(224), seenmap::chunk_coord(24)) != nullptr, "T5h: chunk C survived (per-slot fail)");

    // Foreign version → refuse the WHOLE file.
    f = std::fopen(path, "r+b");
    if (f) { std::uint32_t bad = 999u; std::fseek(f, 4, SEEK_SET); std::fwrite(&bad, 4, 1, f); std::fclose(f); }
    const seenmap::SeenMap::StartReport r2 = g_map->start(dir.c_str(), "corrupt", seenmap::SeenMap::kMaxChunks);
    check(r2.refused_foreign && g_map->resident_count() == 0, "T5i: foreign version → whole file refused (D-16), empty store");
}

// ── T6: staleness (last_seen = last VISIBLE observation; clamp ≥1) ─────────────────────────────
static void test_staleness() {
    std::puts("--- T6: staleness — last_seen tracks last VISIBLE observation, clamps ≥1 ---");
    const std::string dir = temp_dir("stale");
    g_map->start(dir.c_str(), "stale", seenmap::SeenMap::kMaxChunks);

    clear_payload(g_pl, 0, 64, 0, 1, /*tick*/1000);
    set_local(g_pl, 24, 24, 24, mk(blk::SOLID, false), 5);
    g_map->ingest_localmap(g_pl, 1);
    const seenmap::SeenCell* sc = g_map->peek_cell(24, 88, 24);
    check(sc && sc->last_seen == 1000, "T6a: last_seen = observation tick (1000)");

    clear_payload(g_pl, 0, 64, 0, 1, /*tick*/2000);
    set_local(g_pl, 24, 24, 24, mk(blk::SOLID, false), 5);   // re-seen
    g_map->ingest_localmap(g_pl, 2);
    sc = g_map->peek_cell(24, 88, 24);
    check(sc && sc->last_seen == 2000, "T6b: re-seen → last_seen advances to 2000");

    clear_payload(g_pl, 0, 64, 0, 1, /*tick*/3000);           // cell UNKNOWN now (not set)
    g_map->ingest_localmap(g_pl, 3);
    sc = g_map->peek_cell(24, 88, 24);
    check(sc && sc->last_seen == 2000, "T6c: NOT re-seen (UNKNOWN) → last_seen frozen at 2000 (honest staleness)");

    clear_payload(g_pl, 0, 64, 0, 1, /*tick*/0);              // game_tick 0 → clamp ≥1
    set_local(g_pl, 25, 24, 24, mk(blk::AIR, true), 15);      // lx=25 ∈ active_r=1 cube [23,25]
    g_map->ingest_localmap(g_pl, 4);
    const seenmap::SeenCell* z = g_map->peek_cell(25, 88, 24);
    check(z && z->last_seen == 1, "T6d: tick 0 clamps to last_seen=1 (never the 'never-seen' 0 marker)");
}

// ── T7: budget (RSS of the full 256-chunk pool MEASURED; zero heap allocs steady state) ───────
static void test_budget() {
    std::puts("--- T7: budget (D-11) — pool RSS measured; zero allocs on the resident steady-state path ---");
    const std::string dir = temp_dir("budget");
    g_map->start(dir.c_str(), "budget", seenmap::SeenMap::kMaxChunks);

    const std::size_t rss_before = rss_bytes();
    // Commit the whole pool: touch all 256 distinct chunks (each touch memsets its 768 KiB slot).
    for (int i = 0; i < static_cast<int>(seenmap::SeenMap::kMaxChunks); ++i) (void)g_map->touch(i, 0, /*now*/1);
    check(g_map->resident_count() == seenmap::SeenMap::kMaxChunks, "T7a: all 256 chunks resident (pool full, no eviction)");
    const std::size_t rss_after = rss_bytes();

    const double pool_mib = static_cast<double>(g_map->pool_bytes()) / (1024.0 * 1024.0);
    const double rss_mib   = static_cast<double>(rss_after) / (1024.0 * 1024.0);
    const double delta_mib = static_cast<double>(rss_after - rss_before) / (1024.0 * 1024.0);
    std::printf("  T7 pool_bytes  = %.1f MiB (design §4 = 192 MiB)\n", pool_mib);
    std::printf("  T7 RSS before  = %.1f MiB\n", static_cast<double>(rss_before) / (1024.0 * 1024.0));
    std::printf("  T7 RSS after   = %.1f MiB  (delta committed by the fill = %.1f MiB)\n", rss_mib, delta_mib);
    check(std::fabs(pool_mib - 192.0) < 1.0, "T7b: pool footprint == 192 MiB by construction (kMaxChunks×768 KiB)");
    if (rss_after > 0)
        check(rss_mib >= 180.0 && rss_mib <= 400.0, "T7c: MEASURED RSS ≈ pool + overhead (180–400 MiB band)");
    else
        std::puts("NOTE: RSS probe unavailable (K32GetProcessMemoryInfo) — skipping the RSS bound (measurement printed as 0)");

    // Zero-alloc steady state: ingest into an ALREADY-RESIDENT chunk + peek, no I/O, no eviction.
    clear_payload(g_pl, 0, 64, 0, /*R*/1, /*tick*/500);        // maps into chunk (0,0), already resident
    set_local(g_pl, 24, 24, 24, mk(blk::SOLID, false), 5);
    g_allocs = 0; g_count = true;
    for (int i = 0; i < 32; ++i) {
        g_map->ingest_localmap(g_pl, static_cast<std::uint32_t>(1000 + i));
        volatile const void* v = g_map->peek_cell(24, 88, 24);
        volatile const void* w = g_map->peek(0, 0);
        (void)v; (void)w;
    }
    g_count = false;
    std::printf("  T7 steady-state allocations (ingest+peek ×32 on resident) = %zu\n", g_allocs);
    check(g_allocs == 0u, "T7d: resident ingest/peek path is zero-heap (D-2) — measured, not assumed");
}

// ── T8: the two Python ASCII-art fixtures loaded + consumed (§S4 polyglot mandate) ────────────
static bool load_fixture(const char* name, LocalMapPayload& out) {
    const char* env = std::getenv("SEENMAP_FIXTURE_DIR");
    char path[700];
    std::snprintf(path, sizeof(path), "%s/%s.bin",
                  (env && env[0]) ? env : "G:/Phyriager/brain/tests/fixtures/seenmap", name);
    std::FILE* f = std::fopen(path, "rb");
    if (!f) { std::fprintf(stderr, "  (fixture not found: %s)\n", path); return false; }
    const std::size_t n = std::fread(&out, 1, sizeof(out), f);
    std::fclose(f);
    return n == sizeof(out);
}
static std::size_t count_nonzero(const LocalMapPayload& m) {
    std::size_t n = 0;
    for (std::size_t i = 0; i < lm::kCells; ++i) if (m.cell[i] != 0) ++n;
    return n;
}
static void ingest_fixture_and_check(const char* name, int expect_seen) {
    if (!load_fixture(name, g_pl)) { check(false, name); return; }
    const std::size_t nz = count_nonzero(g_pl);
    const std::string dir = temp_dir(name);
    g_map->start(dir.c_str(), name, seenmap::SeenMap::kMaxChunks);
    g_map->ingest_localmap(g_pl, /*now*/1);
    char msg[128];
    std::snprintf(msg, sizeof(msg), "T8[%s]: seen_cell_count == fixture non-UNKNOWN cells (%zu) — no fabrication", name, nz);
    check(g_map->seen_cell_count() == nz && static_cast<int>(nz) == expect_seen, msg);
}
static void test_python_fixtures() {
    std::puts("--- T8: Python ASCII-art fixtures loaded and consumed by the store ---");
    check(sizeof(LocalMapPayload) == 235336, "T8a: sizeof(LocalMapPayload) == 235336 (fixture byte contract)");

    ingest_fixture_and_check("seen_room", 50);
    // spot-checks on seen_room (origin from the payload just ingested)
    {
        const std::int32_t ox = g_pl.origin_x, oy = g_pl.origin_y, oz = g_pl.origin_z;
        const seenmap::SeenCell* stand = g_map->peek_cell(ox + 24, oy + 24, oz + 24);  // walkable air
        const seenmap::SeenCell* floorc = g_map->peek_cell(ox + 24, oy + 23, oz + 24); // SOLID floor
        check(stand && walkable(stand) && stand->cat == blk::AIR, "T8b[room]: stand cell is walkable AIR");
        check(floorc && floorc->cat == blk::SOLID && !walkable(floorc), "T8c[room]: floor cell is SOLID");
    }

    ingest_fixture_and_check("seen_pillar", 11);
    {
        const std::int32_t ox = g_pl.origin_x, oy = g_pl.origin_y, oz = g_pl.origin_z;
        const seenmap::SeenCell* stone = g_map->peek_cell(ox + 24, oy + 24, oz + 24);  // pillar
        const seenmap::SeenCell* ore   = g_map->peek_cell(ox + 25, oy + 22, oz + 24);  // ore beside
        const seenmap::SeenCell* lava  = g_map->peek_cell(ox + 23, oy + 26, oz + 24);  // lava other side
        check(stone && stone->cat == blk::STONE, "T8d[pillar]: pillar cell is STONE");
        check(ore && ore->cat == blk::ORE, "T8e[pillar]: ore cell is ORE");
        check(lava && lava->cat == blk::LAVA, "T8f[pillar]: lava cell is LAVA");
    }
}

int main() {
    std::puts("=== voyager_seenmap_test (SEENMAP P0 — store · merge · persist · budget) ===");
    g_map = new seenmap::SeenMap();   // ONE 192 MiB store, allocated outside every counting window

    test_merge_honesty();
    test_fine_id_guard();
    test_lru_pressure();
    test_staleness();
    test_persistence_roundtrip();
    test_corruption_and_refuse();
    test_python_fixtures();
    test_budget();                    // last (commits the full 192 MiB pool)

    delete g_map; g_map = nullptr;
    if (failures == 0) { std::puts("\nvoyager_seenmap_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_seenmap_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
