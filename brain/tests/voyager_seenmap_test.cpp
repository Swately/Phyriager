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
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/SeenMap.hpp"
#include "voyager/LocalNav.hpp"   // P1 (T9): re-run the FROZEN A* over the synthesized union payload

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
// P1 (T9): a second scratch payload for the synthesized union + a nav arena (164 KiB — BSS).
LocalMapPayload   g_union;
phyriad::voyager::NavArena g_nav_arena;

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
                  (env && env[0]) ? env : paths::temp_fixture("seenmap"), name);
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

// ── T9: NAV-FALLBACK BY SYNTHESIS (P1/S5) — the walk-in-place fix, end-to-end over the FROZEN A* ──
static float horiz(float ax, float az, float bx, float bz) {
    const float dx = ax - bx, dz = az - bz; return std::sqrt(dx * dx + dz * dz);
}
static void test_nav_union() {
    std::puts("--- T9: nav-union — a degenerate live pocket + remembered corridor ⇒ the A* finds a route out ---");
    // MEMORY: the remembered corridor fixture (walkable +x corridor over a floor; agent at the mouth).
    if (!load_fixture("seen_corridor", g_pl)) { check(false, "T9 fixture seen_corridor"); return; }
    const std::int32_t ox = g_pl.origin_x, oy = g_pl.origin_y, oz = g_pl.origin_z;  // (100,60,100)
    const std::int32_t axi = ox + lm::kRMax, ayi = oy + lm::kRMax, azi = oz + lm::kRMax;  // agent world (124,84,124)
    const std::uint64_t mem_tick = g_pl.game_tick;                                        // 5000
    const std::string dir = temp_dir("nav_union");
    g_map->start(dir.c_str(), "nav_union", seenmap::SeenMap::kMaxChunks);
    g_map->ingest_localmap(g_pl, /*now*/1);
    check(g_map->seen_cell_count() == 14, "T9a: the remembered corridor ingested (14 cells: 7 corridor + 7 floor)");

    phyriad::voyager::local_nav_set_pick_tier(0);   // bare hand → no dig edges; only walkable cells count
    const float ax = static_cast<float>(axi) + 0.5f, az = static_cast<float>(azi) + 0.5f;
    const float ay = static_cast<float>(ayi);
    const float gx = static_cast<float>(axi + 8), gz = az;   // goal 8 blocks east along the corridor line

    // LIVE (degenerate): only the agent cell walkable over a floor — the walk=2 pocket (rest UNKNOWN).
    clear_payload(g_pl, ox, oy, oz, /*R*/12, /*tick*/mem_tick + 100);
    set_local(g_pl, lm::kRMax, lm::kRMax,     lm::kRMax, mk(blk::AIR,   true),  15);  // agent stand cell
    set_local(g_pl, lm::kRMax, lm::kRMax - 1, lm::kRMax, mk(blk::SOLID, false),  0);  // floor below
    const phyriad::voyager::NavResult live_nr =
        phyriad::voyager::local_nav(g_pl, ax, ay, az, gx, ay, gz, g_nav_arena);
    const bool live_degenerate = !live_nr.has_path
                               || horiz(live_nr.step_x, live_nr.step_z, ax, az) < 0.6f;
    check(live_degenerate, "T9b: LIVE nav is degenerate — no path OR walk-in-place step (the frozen freeze)");

    // UNION: synthesize live-pisa-memoria → the corridor is restored in the UNKNOWNs → the A* advances.
    const std::size_t filled = g_map->synthesize(g_pl, g_union);
    check(filled >= 10, "T9c: the union filled the live UNKNOWNs from memory (≥10 corridor/floor cells)");
    const phyriad::voyager::NavResult uni_nr =
        phyriad::voyager::local_nav(g_union, ax, ay, az, gx, ay, gz, g_nav_arena);
    check(uni_nr.has_path && uni_nr.step_x > ax + 0.4f,
          "T9d: over the UNION the A* has a path and the next step ADVANCES east (out of the pocket)");

    // STALENESS: the same memory beyond the horizon does NOT enter the union (honest §1.3).
    clear_payload(g_pl, ox, oy, oz, /*R*/12, /*tick*/mem_tick + seenmap::SeenMap::kStaleHorizonTicks + 100);
    set_local(g_pl, lm::kRMax, lm::kRMax,     lm::kRMax, mk(blk::AIR,   true),  15);
    set_local(g_pl, lm::kRMax, lm::kRMax - 1, lm::kRMax, mk(blk::SOLID, false),  0);
    const std::size_t filled_stale = g_map->synthesize(g_pl, g_union);
    check(filled_stale == 0, "T9e: memory older than kStaleHorizonTicks is REFUSED by the union (0 cells filled)");
}

// ── T10: seen/unseen FRONTIER target (P1/S6) ──────────────────────────────────────────────────
static void test_frontier() {
    std::puts("--- T10: frontier — target is a walkable-SEEN cell bordering the unseen, never an UNKNOWN cell ---");
    const std::string dir = temp_dir("frontier");
    g_map->start(dir.c_str(), "frontier", seenmap::SeenMap::kMaxChunks);

    float fx = 0.0f, fz = 0.0f;
    check(!g_map->find_seen_frontier(0, 88, 0, false, 0.0f, 0.0f, fx, fz), "T10a: empty store → no frontier");

    // Ingest a walkable 7×7 patch confined to chunk (0,0): origin (−24,64,−24) → agent world (0,88,0);
    // walkable cells lx,lz 24..30 → world x,z 0..6 (all inside chunk 0,0); neighbours stay unseen.
    clear_payload(g_pl, -24, 64, -24, /*R*/8, /*tick*/5000);
    for (int lx = lm::kRMax; lx <= lm::kRMax + 6; ++lx)
        for (int lz = lm::kRMax; lz <= lm::kRMax + 6; ++lz) {
            set_local(g_pl, lx, lm::kRMax,     lz, mk(blk::AIR,   true),  15);   // walkable plane
            set_local(g_pl, lx, lm::kRMax - 1, lz, mk(blk::SOLID, false),  0);   // floor
        }
    g_map->ingest_localmap(g_pl, /*now*/1);
    check(g_map->covered_chunks() >= 1, "T10b: coverage registered (≥1 chunk with seen cells)");
    check(g_map->seen_cells_fast() == g_map->seen_cell_count(), "T10c: n_seen counter matches the exact scan");

    const bool got = g_map->find_seen_frontier(0, 88, 0, false, 0.0f, 0.0f, fx, fz);
    check(got, "T10d: a frontier target is found (chunk 0,0 borders unseen neighbours)");
    const seenmap::SeenCell* tgt = g_map->peek_cell(static_cast<std::int32_t>(std::floor(fx)), 88,
                                                    static_cast<std::int32_t>(std::floor(fz)));
    check(tgt != nullptr, "T10e: the frontier target is a SEEN cell (peek_cell non-null — never UNKNOWN)");
    check(walkable(tgt), "T10f: the frontier target is WALKABLE (stepped from what was seen, not the void)");
}

// ── T11: live-ingest persistence round-trip (n_seen survives save/reload) ─────────────────────
static void test_live_ingest_roundtrip() {
    std::puts("--- T11: live-ingest round-trip — ingest → save → reload, seen count + coverage survive ---");
    const std::string dir = temp_dir("live_rt");
    g_map->start(dir.c_str(), "live_rt", seenmap::SeenMap::kMaxChunks);

    clear_payload(g_pl, 200, 60, 200, /*R*/6, /*tick*/7777);
    for (int lx = lm::kRMax - 3; lx <= lm::kRMax + 3; ++lx) {
        set_local(g_pl, lx, lm::kRMax,     lm::kRMax, mk(blk::AIR,   true), 12);
        set_local(g_pl, lx, lm::kRMax - 1, lm::kRMax, mk(blk::SOLID, false), 0);
    }
    g_map->ingest_localmap(g_pl, /*now*/1);
    const std::size_t seen_before  = g_map->seen_cells_fast();
    const std::size_t cover_before = g_map->covered_chunks();
    check(seen_before == g_map->seen_cell_count() && seen_before == 14, "T11a: 14 cells ingested (7 walk + 7 floor)");
    check(g_map->save_all(), "T11b: save_all() persists the dirty chunk(s)");

    g_map->start(dir.c_str(), "live_rt", seenmap::SeenMap::kMaxChunks);   // reload from disk
    check(g_map->seen_cell_count() == seen_before, "T11c: exact seen-cell count survives the round-trip");
    check(g_map->seen_cells_fast() == seen_before, "T11d: n_seen counter RECOMPUTED correctly on load");
    check(g_map->covered_chunks() == cover_before, "T11e: chunk coverage recomputed on load");
    const seenmap::SeenCell* c = g_map->peek_cell(200 + lm::kRMax, 60 + lm::kRMax, 200 + lm::kRMax);
    check(c && walkable(c) && c->last_seen == 7777, "T11f: a walkable cell round-trips (walkable + last_seen)");
}

// ── T12: synthesize() timing (PF0.2 gate — MEASURE before making the union first-class) ───────
// NOT an assertion on hardware speed (the voyager_motion_test flake lesson): prints µs/call for
// the PF0.2 cadence decision. Two independent runs with different fills (DATA_INSPECTION DI-3
// spirit — the run-to-run spread IS the reliability of the number).
static void test_synthesize_timing() {
    std::puts("--- T12: synthesize() timing — the PF0.2 measure-first gate ---");
    for (int run = 0; run < 2; ++run) {
        const std::string dir = temp_dir(run == 0 ? "timing_a" : "timing_b");
        g_map->start(dir.c_str(), "timing", seenmap::SeenMap::kMaxChunks);
        // Populate a realistic memory neighbourhood: 3x3 chunk area via dense full-R payloads
        // (alternating solid floors + walkable air bands so cells are non-zero and ingest).
        for (int cx = 0; cx < 3; ++cx) {
            for (int cz = 0; cz < 3; ++cz) {
                clear_payload(g_pl, cx * 16 - 24 + run, 60, cz * 16 - 24, lm::kRMax, 5000);
                for (int ly = 20; ly < 29; ++ly)
                    for (int lz = 0; lz < static_cast<int>(lm::kSide); ++lz)
                        for (int lx = 0; lx < static_cast<int>(lm::kSide); ++lx)
                            set_local(g_pl, lx, ly, lz,
                                      (ly % 2 == 0) ? mk(blk::SOLID, false) : mk(blk::AIR, true),
                                      (ly % 2 == 0) ? 0 : 12);
                g_map->ingest_localmap(g_pl, /*now*/1000 + cx * 10 + cz);
            }
        }
        // Live payload: mostly UNKNOWN (worst case: maximum fill work), agent centred in memory.
        clear_payload(g_pl, -24 + run, 60, -24, lm::kRMax, 6000);
        set_local(g_pl, lm::kRMax, 24, lm::kRMax, mk(blk::AIR, true), 15);
        const int kIters = 100;
        std::size_t sink = 0u;
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kIters; ++i) sink += g_map->synthesize(g_pl, g_union);
        const auto t1 = std::chrono::steady_clock::now();
        const double us = std::chrono::duration<double, std::micro>(t1 - t0).count() / kIters;
        std::printf("T12 run %d: synthesize() mean %.1f us/call over %d iters (filled %zu cells/call)\n",
                    run, us, kIters, sink / kIters);
        check(sink > 0u, "T12: the timed union actually filled cells (the measurement is real work)");
    }
}

int main() {
    std::puts("=== voyager_seenmap_test (SEENMAP P0/P1 — store · merge · persist · union · frontier · scan) ===");
    g_map = new seenmap::SeenMap();   // ONE 192 MiB store, allocated outside every counting window

    test_merge_honesty();
    test_fine_id_guard();
    test_lru_pressure();
    test_staleness();
    test_persistence_roundtrip();
    test_corruption_and_refuse();
    test_python_fixtures();
    test_nav_union();                 // P1/S5
    test_frontier();                  // P1/S6
    test_live_ingest_roundtrip();     // P1/S3 persistence of the live ingest
    test_synthesize_timing();         // PF0.2 measure-first gate (prints µs/call, no hw assert)
    test_budget();                    // last (commits the full 192 MiB pool)

    delete g_map; g_map = nullptr;
    if (failures == 0) { std::puts("\nvoyager_seenmap_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_seenmap_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
