// apps/voyager_agent/tests/voyager_placebook_test.cpp
// Foundation C1 — LandmarkMemory engine unit tests (IMPL §6 C1 cases).
//
// Covers all Done-bar cases: dedup per vein, salience eviction, pin survives a storm,
// nearest filters (kind/ref/tier/dist), mark_consumed, save→load round-trip exact,
// and zero-alloc on the hot path (measured via a global new/delete counter, D-2).
// No Ollama, no SHM, no Minecraft — pure data-structure tests over Landmark PODs.
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/LandmarkMemory.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// ── zero-alloc instrumentation ────────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n ? n : 1u); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n ? n : 1u); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Build a minimal Landmark with only the fields the test cares about.
Landmark make_lm(LmKind kind, std::int32_t x, std::int32_t y, std::int32_t z,
                 std::uint16_t ref_id = 0u, std::uint8_t need_tier = 0u,
                 std::uint8_t flags = 0u, std::uint8_t hits = 0u) {
    Landmark lm{};
    lm.x = x; lm.y = y; lm.z = z;
    lm.kind = kind; lm.ref_id = ref_id;
    lm.need_tier = need_tier; lm.flags = flags; lm.hits = hits;
    lm.first_seen_tick = 100u; lm.last_seen_tick = 100u;
    return lm;
}
} // namespace

// ── T1: dedup per vein ────────────────────────────────────────────────────────────────────────
// Two DeferredOre upserts with the same ref_id, 3 blocks apart → merged: size==1, hits==2.
static void test_dedup() {
    std::puts("--- T1: dedup per vein ---");
    LandmarkMemory lm;
    const std::uint32_t tick = 1000u;
    check(lm.upsert(make_lm(LmKind::DeferredOre, 100, 64, 200, 42u), tick),
          "T1a: first upsert accepted");
    check(lm.size() == 1, "T1b: size == 1 after first insert");
    // Same kind + same ref_id + only 3 blocks away → should merge.
    check(lm.upsert(make_lm(LmKind::DeferredOre, 103, 64, 200, 42u), tick + 10u),
          "T1c: second upsert accepted (merge)");
    check(lm.size() == 1, "T1d: size == 1 after merge (no duplicate slot)");
    check(lm.at(0).hits == 2u, "T1e: hits == 2 after two observations");
    check(lm.at(0).last_seen_tick == tick + 10u, "T1f: last_seen_tick refreshed on merge");
    // 7 blocks away: different vein → new slot.
    check(lm.upsert(make_lm(LmKind::DeferredOre, 107, 64, 200, 42u), tick + 20u),
          "T1g: third upsert 7 blocks away accepted");
    check(lm.size() == 2, "T1h: size == 2 for separate vein (7 > kMergeBlocks)");
    // Different ref_id at the same location → also a new slot.
    check(lm.upsert(make_lm(LmKind::DeferredOre, 100, 64, 200, 99u), tick + 30u),
          "T1i: different ref_id at same location → new slot");
    check(lm.size() == 3, "T1j: size == 3 (distinct ref_id is a distinct entry)");
}

// ── T2: salience eviction ────────────────────────────────────────────────────────────────────
// Fill kCap with low-value Water entries; one high-value DeferredOre(need_tier=2) insert → it
// displaces the weakest non-pinned entry.
static void test_eviction() {
    std::puts("--- T2: salience eviction ---");
    LandmarkMemory lm;
    const std::uint32_t tick = 5000u;
    // Fill to capacity with Water landmarks (low salience, W=2).
    for (int i = 0; i < LandmarkMemory::kCap; ++i) {
        check(lm.upsert(make_lm(LmKind::Water,
                                static_cast<std::int32_t>(i * 20),   // well-spaced so no merge
                                64, 0, 0u), tick),
              "T2-fill: Water entry accepted");
    }
    check(lm.size() == LandmarkMemory::kCap, "T2a: filled to kCap");

    // Insert a high-value DeferredOre(need_tier=2) at a new location — salience >> any Water.
    // DeferredOre W = 6 + 2 = 8; Water W = 2 at same tick → ore wins easily.
    const bool stored = lm.upsert(
        make_lm(LmKind::DeferredOre, 9999, 64, 9999, 7u, 2u), tick);
    check(stored, "T2b: high-salience DeferredOre evicts the weakest non-pinned Water entry");
    check(lm.size() == LandmarkMemory::kCap, "T2c: size unchanged (evict+insert)");

    // Verify the ore is actually there.
    const int idx = lm.nearest(LmKind::DeferredOre, 9999.f, 64.f, 9999.f, 50.f, 7u, 255u);
    check(idx >= 0, "T2d: the evicted-in DeferredOre is retrievable by nearest()");

    // A new Water entry with the same low salience should NOT evict anything more valuable.
    // Current lowest is Water; new Water equals it in salience → rejected (not strictly higher).
    // (Implementation: new_sal <= weakest_sal → false.)
    // We test by inserting at a location far from all existing, same tick → same salience as Water.
    // At kCap, insertion of an equal-salience item is rejected.
    const bool same_rejected = !lm.upsert(
        make_lm(LmKind::Water, 88888, 64, 88888, 0u), tick);
    check(same_rejected, "T2e: equal-salience entry at capacity is rejected");
}

// ── T3: PINNED entry (Bed) survives an eviction storm ────────────────────────────────────────
static void test_pin_survives_eviction() {
    std::puts("--- T3: pin survives eviction storm ---");
    LandmarkMemory lm;
    const std::uint32_t tick = 3000u;

    // Insert a PINNED Bed first.
    Landmark bed = make_lm(LmKind::Bed, 0, 64, 0, 0u, 0u, lmflag::PINNED);
    check(lm.upsert(bed, tick), "T3a: Bed upsert accepted");

    // Fill remaining slots with Water.
    for (int i = 1; i < LandmarkMemory::kCap; ++i)
        lm.upsert(make_lm(LmKind::Water, static_cast<std::int32_t>(i * 20), 64, 0, 0u), tick);
    check(lm.size() == LandmarkMemory::kCap, "T3b: filled to kCap");

    // Now hammer with high-value DeferredOre entries — the Bed must NEVER be evicted.
    int bed_seen_count = 0;
    for (int i = 0; i < 500; ++i) {
        lm.upsert(make_lm(LmKind::DeferredOre,
                          static_cast<std::int32_t>(50000 + i * 20), 64, 0,
                          static_cast<std::uint16_t>(100u + i % 20u), 2u), tick + static_cast<std::uint32_t>(i));
        // Verify the Bed is still in the store each iteration.
        int found = -1;
        for (int j = 0; j < lm.size(); ++j)
            if (lm.at(j).kind == LmKind::Bed && (lm.at(j).flags & lmflag::PINNED))
                { found = j; break; }
        if (found >= 0) ++bed_seen_count;
    }
    check(bed_seen_count == 500, "T3c: PINNED Bed survives 500-round eviction storm (count=500)");

    const int bed_idx = lm.nearest(LmKind::Bed, 0.f, 64.f, 0.f, 10.f);
    check(bed_idx >= 0, "T3d: Bed is still retrievable by nearest() after storm");
    check((lm.at(bed_idx).flags & lmflag::PINNED) != 0, "T3e: retrieved Bed is still PINNED");
}

// ── T4: nearest() filters ────────────────────────────────────────────────────────────────────
static void test_nearest_filters() {
    std::puts("--- T4: nearest() filters ---");
    LandmarkMemory lm;
    const std::uint32_t tick = 2000u;

    lm.upsert(make_lm(LmKind::DeferredOre, 10, 64,  0, 5u, 2u), tick);  // iron, need_tier=2
    lm.upsert(make_lm(LmKind::DeferredOre, 20, 64,  0, 9u, 2u), tick);  // diamond, need_tier=2
    lm.upsert(make_lm(LmKind::Station,     30, 64,  0, 0u, 0u), tick);  // crafting table
    lm.upsert(make_lm(LmKind::Hazard,      40, 64,  0, 0u, 0u), tick);  // lava

    // Kind filter: asking for Station returns Station, not DeferredOre.
    const int si = lm.nearest(LmKind::Station, 0.f, 64.f, 0.f, 1000.f);
    check(si >= 0 && lm.at(si).kind == LmKind::Station, "T4a: kind filter: returns Station not Ore");

    // ref_id filter: asking ref_id=5 should return only the ore with ref_id=5.
    const int ri = lm.nearest(LmKind::DeferredOre, 0.f, 64.f, 0.f, 1000.f, 5u, 255u);
    check(ri >= 0 && lm.at(ri).ref_id == 5u, "T4b: ref_id filter: returns only ref_id==5 ore");

    // Tier filter: both ores have need_tier=2; querying with have_tier=1 should return -1.
    const int ti = lm.nearest(LmKind::DeferredOre, 0.f, 64.f, 0.f, 1000.f, 0u, 1u);
    check(ti < 0, "T4c: tier filter: need_tier=2 not returned when have_tier=1");
    // With have_tier=2 the ore is reachable.
    const int ti2 = lm.nearest(LmKind::DeferredOre, 0.f, 64.f, 0.f, 1000.f, 0u, 2u);
    check(ti2 >= 0, "T4d: tier filter: need_tier=2 returned when have_tier=2");

    // Distance filter: Station is at (30,64,0); querying max_dist=5 from (0,64,0) → -1.
    const int di = lm.nearest(LmKind::Station, 0.f, 64.f, 0.f, 5.f);
    check(di < 0, "T4e: dist filter: Station at dist=30 not returned for max_dist=5");
    const int di2 = lm.nearest(LmKind::Station, 0.f, 64.f, 0.f, 100.f);
    check(di2 >= 0, "T4f: dist filter: Station at dist=30 returned for max_dist=100");
}

// ── T5: mark_consumed ────────────────────────────────────────────────────────────────────────
static void test_mark_consumed() {
    std::puts("--- T5: mark_consumed ---");
    LandmarkMemory lm;
    const std::uint32_t tick = 1500u;

    lm.upsert(make_lm(LmKind::DeferredOre, 50, 64, 50, 3u, 1u), tick);
    const int before = lm.nearest(LmKind::DeferredOre, 50.f, 64.f, 50.f, 10.f);
    check(before >= 0, "T5a: DeferredOre visible before mark_consumed");

    lm.mark_consumed(50, 64, 50, LmKind::DeferredOre);

    const int after = lm.nearest(LmKind::DeferredOre, 50.f, 64.f, 50.f, 10.f);
    check(after < 0, "T5b: DeferredOre NOT returned by nearest() after mark_consumed");
    check((lm.at(before).flags & lmflag::CONSUMED) != 0, "T5c: CONSUMED flag is set");

    // mark_consumed with wrong kind should not affect the ore.
    lm.upsert(make_lm(LmKind::DeferredOre, 80, 64, 80, 3u, 1u), tick);
    lm.mark_consumed(80, 64, 80, LmKind::Station);   // wrong kind
    const int wrong_kind = lm.nearest(LmKind::DeferredOre, 80.f, 64.f, 80.f, 10.f);
    check(wrong_kind >= 0, "T5d: wrong-kind mark_consumed does not affect the ore");

    // mark_consumed beyond kMergeBlocks should not consume a far entry.
    lm.upsert(make_lm(LmKind::Hazard, 0, 64, 0), tick);
    lm.mark_consumed(100, 64, 100, LmKind::Hazard);   // 141 blocks away — beyond kMergeBlocks
    const int far = lm.nearest(LmKind::Hazard, 0.f, 64.f, 0.f, 10.f);
    check(far >= 0, "T5e: mark_consumed 141 blocks away does not consume the near Hazard");
}

// ── T6: save → load round-trip ────────────────────────────────────────────────────────────────
static void test_save_load() {
    std::puts("--- T6: save/load round-trip ---");
    // Use a temp path in the local working area.
    const char* tmp = paths::temp_fixture("landmarks_test_tmp.json");

    LandmarkMemory store;
    const std::uint32_t tick = 9999u;
    Landmark b = make_lm(LmKind::Bed,         0, 64,   0, 0u, 0u, lmflag::PINNED);
    Landmark o = make_lm(LmKind::DeferredOre, 100, 14, 200, 42u, 2u, 0u, 5u);
    Landmark s = make_lm(LmKind::Station,     50, 64,  50, 7u);
    store.upsert(b, tick);
    store.upsert(o, tick);
    store.upsert(s, tick);
    check(store.size() == 3, "T6a: 3 entries before save");

    check(store.save(tmp), "T6b: save() succeeds");

    LandmarkMemory loaded;
    check(loaded.load(tmp), "T6c: load() succeeds");
    check(loaded.size() == 3, "T6d: loaded size == 3");

    // Round-trip exact field values.
    bool found_bed = false, found_ore = false, found_sta = false;
    for (int i = 0; i < loaded.size(); ++i) {
        const Landmark& lm = loaded.at(i);
        if (lm.kind == LmKind::Bed) {
            found_bed = true;
            check(lm.x == 0 && lm.y == 64 && lm.z == 0, "T6e: Bed coord round-trips");
            check((lm.flags & lmflag::PINNED) != 0,      "T6f: Bed PINNED flag round-trips");
        }
        if (lm.kind == LmKind::DeferredOre) {
            found_ore = true;
            check(lm.x == 100 && lm.y == 14 && lm.z == 200, "T6g: DeferredOre coord round-trips");
            check(lm.ref_id == 42u,                          "T6h: DeferredOre ref_id round-trips");
            check(lm.need_tier == 2u,                        "T6i: DeferredOre need_tier round-trips");
            // make_lm passed hits=5; on insert hits>0 is kept → round-trip should preserve 5.
            check(lm.hits == 5u,                             "T6j: DeferredOre hits round-trips (=5)");
        }
        if (lm.kind == LmKind::Station) {
            found_sta = true;
            check(lm.ref_id == 7u, "T6k: Station ref_id round-trips");
        }
    }
    check(found_bed, "T6l: Bed entry present after load");
    check(found_ore, "T6m: DeferredOre entry present after load");
    check(found_sta, "T6n: Station entry present after load");

    // Missing file → empty store (not an error).
    LandmarkMemory empty;
    check(empty.load("__no_such_dir__/landmarks.json"), "T6o: load of missing file returns true");
    check(empty.size() == 0,                           "T6p: missing file → empty store");

    // Clean up temp file.
    std::remove(tmp);
}

// ── T8: recorded chest stock (MENU_PRIMITIVE P2) — round-trip, merge-preservation, old-file compat ─
static void test_chest_stock() {
    std::puts("--- T8: chest stock round-trip + merge preservation ---");
    const char* tmp = paths::temp_fixture("landmarks_stock_tmp.json");
    const std::uint32_t tick = 4242u;

    LandmarkMemory store;
    Landmark c = make_lm(LmKind::Chest, 10, 64, 10, 229u);
    c.stock_item  = 894u;      // "this chest was last seen holding 37 of item 894"
    c.stock_count = 37u;
    check(store.upsert(c, tick), "T8a: chest landmark with recorded stock upserts");
    check(store.at(0).stock_item == 894u && store.at(0).stock_count == 37u,
          "T8b: stock survives the initial insert");

    // The load-bearing case: populate_fan re-upserts every SEEN chest ~2x/second with a BLANK
    // Landmark (stock_item == 0). That must NOT wipe what record_open_chest measured.
    Landmark blank = make_lm(LmKind::Chest, 10, 64, 10, 229u);   // same anchor, no stock reading
    check(store.upsert(blank, tick + 10u), "T8c: a blank re-perception of the same chest merges");
    check(store.size() == 1, "T8d: it merged (still one chest, not a duplicate)");
    check(store.at(0).stock_item == 894u && store.at(0).stock_count == 37u,
          "T8e: a stock-less re-perception PRESERVES the recorded stock (populate_fan must not wipe it)");

    // A re-reading with real contents DOES overwrite (the chest changed).
    Landmark reread = make_lm(LmKind::Chest, 10, 64, 10, 229u);
    reread.stock_item = 894u; reread.stock_count = 5u;
    check(store.upsert(reread, tick + 20u), "T8f: a fresh reading of the same chest merges");
    check(store.at(0).stock_count == 5u, "T8g: a real re-reading OVERWRITES the stale count (37 -> 5)");

    // Persistence round-trip.
    check(store.save(tmp), "T8h: save() with stock succeeds");
    LandmarkMemory loaded;
    check(loaded.load(tmp), "T8i: load() succeeds");
    check(loaded.size() == 1 && loaded.at(0).stock_item == 894u && loaded.at(0).stock_count == 5u,
          "T8j: stock_item + stock_count round-trip through JSON");
    std::remove(tmp);

    // BACKWARD COMPATIBILITY: a landmarks.json written BEFORE these keys existed must still load,
    // with the stock reading as "nothing recorded" rather than failing or reading garbage. This is
    // how the format handles change — there is no version field, and read_int returns 0 for an
    // absent key. Written by hand here so the test does not depend on an old binary.
    const char* legacy = paths::temp_fixture("landmarks_legacy_tmp.json");
    std::FILE* f = std::fopen(legacy, "wb");
    check(f != nullptr, "T8k: legacy fixture opens for writing");
    if (f) {
        std::fputs("{\"_world\":\"default\",\"n\":1,\"landmarks\":["
                   "{\"x\":10,\"y\":64,\"z\":10,\"kind\":5,\"need_tier\":0,\"ref_id\":229,"
                   "\"first_seen_tick\":1,\"last_seen_tick\":2,\"flags\":0,\"hits\":3}]}", f);
        std::fclose(f);
        LandmarkMemory old;
        check(old.load(legacy), "T8l: a pre-stock landmarks.json still loads (no version field needed)");
        check(old.size() == 1 && old.at(0).ref_id == 229u && old.at(0).hits == 3u,
              "T8m: its known fields still round-trip");
        check(old.at(0).stock_item == 0u && old.at(0).stock_count == 0u,
              "T8n: absent stock keys read as 'nothing recorded' (0), not garbage");
        std::remove(legacy);
    }
}

// ── T7: zero-alloc hot path ──────────────────────────────────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- T7: zero-alloc hot path (D-2) ---");
    LandmarkMemory lm;
    const std::uint32_t tick = 7000u;
    // Pre-populate (outside the counting window).
    for (int i = 0; i < 50; ++i)
        lm.upsert(make_lm(LmKind::DeferredOre, static_cast<std::int32_t>(i * 20), 64, 0,
                          static_cast<std::uint16_t>(i % 8u), 1u), tick);
    lm.upsert(make_lm(LmKind::Station, 1000, 64, 0), tick);

    g_allocs = 0; g_count = true;

    // Hot path: upsert (merge path), upsert (new), nearest, mark_consumed.
    volatile int r = 0;
    for (int i = 0; i < 16; ++i) {
        lm.upsert(make_lm(LmKind::DeferredOre, 2, 64, 0,   // merge path (within kMergeBlocks)
                          static_cast<std::uint16_t>(0u), 1u), tick + static_cast<std::uint32_t>(i));
        lm.upsert(make_lm(LmKind::Water, static_cast<std::int32_t>(90000 + i * 20), 64, 0),
                  tick + static_cast<std::uint32_t>(i));
        r += lm.nearest(LmKind::DeferredOre, 100.f, 64.f, 0.f, 500.f, 0u, 255u);
        lm.mark_consumed(90000 + i * 20, 64, 0, LmKind::Water);
    }
    g_count = false; (void)r;

    std::printf("  T7 hot-path allocations (upsert×32 + nearest×16 + mark_consumed×16) = %zu\n", g_allocs);
    check(g_allocs == 0u, "T7: upsert/nearest/mark_consumed are zero-alloc (D-2) — measured, not assumed");
}

int main() {
    std::puts("=== voyager_placebook_test (Foundation C1 — LandmarkMemory engine) ===");

    // Compile-time contract check (also done in the header, but belt-and-suspenders).
    // 28 -> 32 with the MENU_PRIMITIVE P2 stock pair (stock_item + stock_count + _pad).
    static_assert(sizeof(Landmark) == 32, "Landmark must be 32 bytes");
    static_assert(std::is_trivially_copyable_v<Landmark>, "Landmark must be trivially copyable");

    test_dedup();
    test_eviction();
    test_pin_survives_eviction();
    test_nearest_filters();
    test_mark_consumed();
    test_save_load();
    test_chest_stock();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_placebook_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_placebook_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
