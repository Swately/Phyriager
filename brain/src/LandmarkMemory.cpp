// apps/voyager_agent/src/LandmarkMemory.cpp
// Foundation C / Front C1 — landmark-memory engine. See LandmarkMemory.hpp.
//
// Hot-path methods (upsert, nearest, mark_consumed) are O(kCap) scans with zero heap allocation.
// Cold-path methods (save, load) use stdio + a BSS scratch buffer; no std::string or vector.
// JSON is hand-rolled with strstr/atoi (same idiom as ItemTable/BlockTable, no external lib).
//
// Salience: PINNED → +inf; CONSUMED → 0; else W[kind] * recency * (1 + 0.05*hits).
// recency(dt) = 1 / (1 + dt/kRecencyTicks). kRecencyTicks = 24000 (one Minecraft day).
// W: DeferredOre = 6 + need_tier (proxy for ore rarity without ItemTable); Station/Chest = 5;
//    Hazard = 4; Structure = 3; Water = 2; others = 1. Bed/Base are PINNED → always kept.
//
// Dogmas: D-2 zero-alloc hot path; D-4 kCap fixed; D-7 noexcept; D-13 honesty (no world handle).
#include "voyager/LandmarkMemory.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>   // atoi, atol
#include <cstring>
#include <limits>

namespace phyriad::voyager {

namespace {

// BSS scratch buffer for JSON I/O (cold path only; never touched on the hot path).
// 256 landmarks × ~120 bytes/entry + overhead ≈ 35 KB; 128 KB is ample.
char s_json_buf[128u * 1024u];

constexpr float kRecencyTicks  = 24000.0f;   // one Minecraft day

float ore_salience_weight(std::uint8_t need_tier) noexcept {
    // Proxy for ore value using the tool tier required (higher tier = rarer ore = higher value).
    // This avoids an ItemTable dependency in the hot path. The mapping:
    //   need_tier 0 → coal-class (any pickaxe) → W bonus 1
    //   need_tier 1 → iron/gold-class  → W bonus 2
    //   need_tier 2 → diamond-class    → W bonus 3
    // The absolute values match the spec's ore_value intent; C2 can refine via specific ref_ids
    // once ItemTable access is present in the populate path.
    return 6.0f + static_cast<float>(need_tier < 3u ? need_tier : 3u);
}

}  // namespace

// ── salience ────────────────────────────────────────────────────────────────────────────────────
float LandmarkMemory::salience(const Landmark& lm, std::uint32_t now) const noexcept {
    if (lm.flags & lmflag::PINNED)   return std::numeric_limits<float>::infinity();
    if (lm.flags & lmflag::CONSUMED) return 0.0f;

    float w;
    switch (lm.kind) {
        case LmKind::DeferredOre: w = ore_salience_weight(lm.need_tier); break;
        case LmKind::Station:     w = 5.0f; break;
        case LmKind::Chest:       w = 5.0f; break;
        case LmKind::Hazard:      w = 4.0f; break;
        case LmKind::Structure:   w = 3.0f; break;
        case LmKind::Water:       w = 2.0f; break;
        default:                  w = 1.0f; break;
    }
    const std::uint32_t dt = (now >= lm.last_seen_tick) ? (now - lm.last_seen_tick) : 0u;
    const float recency = 1.0f / (1.0f + static_cast<float>(dt) / kRecencyTicks);
    return w * recency * (1.0f + 0.05f * static_cast<float>(lm.hits));
}

// ── upsert ──────────────────────────────────────────────────────────────────────────────────────
bool LandmarkMemory::upsert(const Landmark& lm, std::uint32_t now_tick) noexcept {
    // 1. Dedup scan: same kind + same ref_id + within kMergeBlocks (Chebyshev distance).
    for (int i = 0; i < n_; ++i) {
        Landmark& e = items_[i];
        if (e.kind != lm.kind || e.ref_id != lm.ref_id) continue;
        const std::int32_t dx = (lm.x > e.x) ? (lm.x - e.x) : (e.x - lm.x);
        const std::int32_t dy = (lm.y > e.y) ? (lm.y - e.y) : (e.y - lm.y);
        const std::int32_t dz = (lm.z > e.z) ? (lm.z - e.z) : (e.z - lm.z);
        const std::int32_t cheb = (dx > dy ? dx : dy) > dz
                                ? (dx > dy ? dx : dy) : dz;
        if (cheb > kMergeBlocks) continue;
        // Found an existing entry within the merge radius — update it.
        e.last_seen_tick = now_tick;
        e.hits = (e.hits < 255u) ? static_cast<std::uint8_t>(e.hits + 1u) : 255u;
        // Do NOT nudge the centroid: keep the original perceived position as the durable anchor.
        // Nudging (midpoint average) would drift the centroid into the merge radius of farther
        // entries, silently coalescing distinct veins — a correctness bug in practice.
        if (lm.need_tier != 0u) e.need_tier = lm.need_tier;
        // Recorded chest stock: overwrite ONLY when the incoming record actually carries a reading.
        // This is load-bearing, not defensive. lmwire::populate_fan re-upserts every SEEN chest about
        // twice a second with a blank Landmark (stock_item == 0), so an unconditional copy would wipe
        // the contents recorded by record_open_chest within a tick or two of walking away.
        if (lm.stock_item != 0u) { e.stock_item = lm.stock_item; e.stock_count = lm.stock_count; }
        // Don't clear PINNED/CONSUMED if already set; do clear STALE on re-perception.
        e.flags = static_cast<std::uint8_t>(e.flags & ~lmflag::STALE);
        return true;
    }

    // 2. New entry. Try direct insertion first.
    if (n_ < kCap) {
        items_[n_] = lm;
        items_[n_].first_seen_tick = now_tick;
        items_[n_].last_seen_tick  = now_tick;
        // hits counts observations: a fresh upsert is the first observation (hits=1).
        // If the caller pre-set hits>0 (e.g. from a loaded save), keep that value.
        if (items_[n_].hits == 0u) items_[n_].hits = 1u;
        ++n_;
        return true;
    }

    // 3. Full — evict the weakest non-pinned entry if the newcomer outranks it.
    float weakest_sal = std::numeric_limits<float>::infinity();
    int   weakest_idx = -1;
    for (int i = 0; i < n_; ++i) {
        if (items_[i].flags & lmflag::PINNED) continue;
        const float s = salience(items_[i], now_tick);
        if (s < weakest_sal) { weakest_sal = s; weakest_idx = i; }
    }
    if (weakest_idx < 0) return false;   // all entries are PINNED — cannot evict
    const float new_sal = salience(lm, now_tick);
    if (new_sal <= weakest_sal) return false;   // newcomer is weaker than everything — skip
    items_[weakest_idx] = lm;
    items_[weakest_idx].first_seen_tick = now_tick;
    items_[weakest_idx].last_seen_tick  = now_tick;
    if (items_[weakest_idx].hits == 0u) items_[weakest_idx].hits = 1u;
    return true;
}

// ── mark_consumed ─────────────────────────────────────────────────────────────────────────────
void LandmarkMemory::mark_consumed(std::int32_t x, std::int32_t y, std::int32_t z,
                                   LmKind kind) noexcept {
    // Find the nearest same-kind entry within kMergeBlocks (Chebyshev).
    std::int32_t best_cheb = kMergeBlocks + 1;
    int best_idx = -1;
    for (int i = 0; i < n_; ++i) {
        if (items_[i].kind != kind) continue;
        const std::int32_t dx = (x > items_[i].x) ? (x - items_[i].x) : (items_[i].x - x);
        const std::int32_t dy = (y > items_[i].y) ? (y - items_[i].y) : (items_[i].y - y);
        const std::int32_t dz = (z > items_[i].z) ? (z - items_[i].z) : (items_[i].z - z);
        const std::int32_t cheb = (dx > dy ? dx : dy) > dz
                                ? (dx > dy ? dx : dy) : dz;
        if (cheb < best_cheb) { best_cheb = cheb; best_idx = i; }
    }
    if (best_idx >= 0) items_[best_idx].flags |= lmflag::CONSUMED;
}

// ── nearest ──────────────────────────────────────────────────────────────────────────────────
int LandmarkMemory::nearest(LmKind kind, float fx, float fy, float fz, float max_dist,
                            std::uint16_t ref_id, std::uint8_t have_tier) const noexcept {
    float best_d2 = max_dist * max_dist;
    int   best_idx = -1;
    for (int i = 0; i < n_; ++i) {
        const Landmark& lm = items_[i];
        if (lm.kind != kind)                  continue;
        if (lm.flags & lmflag::CONSUMED)      continue;
        if (ref_id != 0u && lm.ref_id != ref_id) continue;
        if (lm.need_tier > have_tier)         continue;
        const float dx = fx - static_cast<float>(lm.x);
        const float dy = fy - static_cast<float>(lm.y);
        const float dz = fz - static_cast<float>(lm.z);
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < best_d2) { best_d2 = d2; best_idx = i; }
    }
    return best_idx;
}

// ── at / size ─────────────────────────────────────────────────────────────────────────────────
static const Landmark s_empty_lm{};   // returned for out-of-range at()
const Landmark& LandmarkMemory::at(int i) const noexcept {
    if (i < 0 || i >= n_) return s_empty_lm;
    return items_[i];
}
int LandmarkMemory::size() const noexcept { return n_; }

// ── save ─────────────────────────────────────────────────────────────────────────────────────
bool LandmarkMemory::save(const char* path) const noexcept {
    if (!path) return false;
    std::FILE* f = std::fopen(path, "wb");
    if (!f) return false;

    std::fprintf(f, "{\"_world\":\"default\",\"n\":%d,\"landmarks\":[", n_);
    for (int i = 0; i < n_; ++i) {
        const Landmark& lm = items_[i];
        if (i > 0) std::fprintf(f, ",");
        std::fprintf(f,
            "{\"x\":%d,\"y\":%d,\"z\":%d"
            ",\"kind\":%d,\"need_tier\":%d,\"ref_id\":%d"
            ",\"first_seen_tick\":%u,\"last_seen_tick\":%u"
            ",\"flags\":%d,\"hits\":%d"
            ",\"stock_item\":%d,\"stock_count\":%d}",
            lm.x, lm.y, lm.z,
            static_cast<int>(lm.kind),
            static_cast<int>(lm.need_tier),
            static_cast<int>(lm.ref_id),
            lm.first_seen_tick, lm.last_seen_tick,
            static_cast<int>(lm.flags),
            static_cast<int>(lm.hits),
            static_cast<int>(lm.stock_item),
            static_cast<int>(lm.stock_count));
    }
    std::fprintf(f, "]}");
    std::fclose(f);
    return true;
}

// ── load ─────────────────────────────────────────────────────────────────────────────────────
// Tolerant of a missing file (→ empty, not an error). Parses the format saved above via strstr/atoi.
bool LandmarkMemory::load(const char* path) noexcept {
    n_ = 0;   // always reset; a missing file is a valid empty state
    if (!path) return false;
    std::FILE* f = std::fopen(path, "rb");
    if (!f) return true;   // missing file → empty (not an error per spec)
    const std::size_t nread = std::fread(s_json_buf, 1u, sizeof(s_json_buf) - 1u, f);
    std::fclose(f);
    if (nread == 0u) return true;
    s_json_buf[nread] = '\0';

    // Parse the "landmarks" array — each entry is a {…} object.
    const char* arr = std::strstr(s_json_buf, "\"landmarks\":");
    if (!arr) return true;   // no landmarks key → treat as empty
    const char* p = std::strchr(arr, '[');
    if (!p) return true;
    ++p;

    while (n_ < kCap) {
        // Find next '{' opening a landmark object.
        const char* ob = std::strchr(p, '{');
        if (!ob) break;
        // Find its closing '}'.
        const char* oe = ob; int depth = 0;
        for (; *oe; ++oe) {
            if (*oe == '{') ++depth;
            else if (*oe == '}') { if (--depth == 0) break; }
        }
        if (*oe != '}') break;

        // Parse each field from the object [ob, oe].
        auto read_int = [&](const char* key) -> long {
            const char* k = std::strstr(ob, key);
            if (!k || k >= oe) return 0;
            const char* v = std::strchr(k + std::strlen(key), ':');
            if (!v || v >= oe) return 0;
            return std::atol(v + 1);
        };

        Landmark lm{};
        lm.x               = static_cast<std::int32_t>(read_int("\"x\""));
        lm.y               = static_cast<std::int32_t>(read_int("\"y\""));
        lm.z               = static_cast<std::int32_t>(read_int("\"z\""));
        lm.kind            = static_cast<LmKind>(read_int("\"kind\""));
        lm.need_tier       = static_cast<std::uint8_t>(read_int("\"need_tier\""));
        lm.ref_id          = static_cast<std::uint16_t>(read_int("\"ref_id\""));
        lm.first_seen_tick = static_cast<std::uint32_t>(read_int("\"first_seen_tick\""));
        lm.last_seen_tick  = static_cast<std::uint32_t>(read_int("\"last_seen_tick\""));
        lm.flags           = static_cast<std::uint8_t>(read_int("\"flags\""));
        lm.hits            = static_cast<std::uint8_t>(read_int("\"hits\""));
        // Recorded chest stock (MENU_PRIMITIVE P2). FORWARD/BACKWARD compatible by construction and
        // with no version field, which is how this format already handles change: read_int returns 0
        // for an absent key, so a landmarks.json written before these keys existed loads as
        // "nothing recorded" (the correct honest default) instead of failing; and the brace-depth
        // object walk above skips keys it does not know, so a file carrying them still loads in an
        // older binary. Neither direction is an error.
        lm.stock_item      = static_cast<std::uint16_t>(read_int("\"stock_item\""));
        lm.stock_count     = static_cast<std::uint16_t>(read_int("\"stock_count\""));
        lm._pad            = 0u;

        items_[n_++] = lm;
        p = oe + 1;
        // skip ',' if present
        while (*p == ',' || *p == ' ' || *p == '\n' || *p == '\r') ++p;
        if (*p == ']') break;
    }
    return true;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
