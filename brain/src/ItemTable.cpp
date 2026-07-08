// apps/voyager_agent/src/ItemTable.cpp
// FR-PHYRIAGER-11 (brain side) — canonical item table loader. See ItemTable.hpp.
//
// Parses item_table_<ver>.json: the "index" array gives names by item_id (position == id).
// The mod loads the same file, so the item_id it writes into RawPerception.Inv matches what we
// resolve here. The "items" object (name -> {i, cat}) is redundant with "index" for our needs,
// so we parse only "index" (name_of is the array; id_of is a linear scan) — mirrors BlockTable.
//
// Dogma: D-2 (load is the only cold path; name_of is a pure array index), D-7 noexcept.
#include "voyager/ItemTable.hpp"

#include <cstdio>
#include <cstring>

namespace phyriad::voyager {

namespace {
// File-read scratch (cold path; BSS, no heap). item_table_26.1.2.json is ~100 KB.
char s_it_buf[512u * 1024u];
} // namespace

bool ItemTable::load(const char* path) noexcept {
    loaded_ = false; count_ = 0u;
    if (!path) return false;

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const std::size_t n = std::fread(s_it_buf, 1u, sizeof(s_it_buf) - 1u, f);
    std::fclose(f);
    if (n == 0u) return false;
    s_it_buf[n] = '\0';

    // ── "index" array → names_[item_id] (item_id = position in the array) ──────────
    const char* ix = std::strstr(s_it_buf, "\"index\":");
    if (!ix) return false;
    const char* p = std::strchr(ix, '[');
    if (!p) return false;
    // The array runs from '[' to its matching ']'.
    const char* arr_end = p; int depth = 0;
    for (; *arr_end; ++arr_end) {
        if (*arr_end == '[') ++depth;
        else if (*arr_end == ']') { if (--depth == 0) break; }
    }
    std::uint16_t k = 0u;
    const char* q = p + 1;
    while (q < arr_end && k < kMaxItems) {
        const char* s = std::strchr(q, '"');
        if (!s || s >= arr_end) break;
        const char* e = std::strchr(s + 1, '"');
        if (!e || e > arr_end) break;
        std::size_t len = static_cast<std::size_t>(e - (s + 1));
        if (len >= kMaxName) len = kMaxName - 1u;
        std::memcpy(names_[k], s + 1, len);
        names_[k][len] = '\0';
        ++k;
        q = e + 1;
    }
    count_  = k;
    loaded_ = true;
    return true;
}

const char* ItemTable::name_of(std::uint16_t item_id) const noexcept {
    if (item_id >= kMaxItems || item_id >= count_) return "";
    return names_[item_id];
}

std::uint16_t ItemTable::id_of(const char* name) const noexcept {
    if (!name || !name[0]) return kInvalidId;
    for (std::uint16_t i = 0u; i < count_; ++i)
        if (std::strcmp(names_[i], name) == 0) return i;
    return kInvalidId;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
