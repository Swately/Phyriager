// apps/voyager_agent/src/BlockTable.cpp
// FR-PHYRIAGER-10 (brain side) — canonical block table loader. See BlockTable.hpp.
//
// Parses block_table_<ver>.json: the "index" array gives names by block_id; the "blocks"
// object gives each block's {i, mine, tier}. Both the mod and the brain load this same file,
// so the block_id the mod writes into VisRay matches what we resolve here.
//
// Dogma: D-2 (load is the only cold path; block_name/block_props are pure array indices),
// D-7 noexcept.
#include "voyager/BlockTable.hpp"

#include <cstdio>
#include <cstdlib>   // std::atoi
#include <cstring>

namespace phyriad::voyager {

namespace {

// File-read scratch (cold path; BSS, no heap). block_table_26.1.2.json is ~205 KB.
char s_bt_buf[512u * 1024u];

// Parse the tool name in a `"mine":` value (` "pickaxe"` / ` null`). NOTE: "pickaxe" contains
// "axe" — match the longer name first.
MineTool parse_tool(const char* v, const char* end) noexcept {
    if (!v) return MineTool::None;
    const char* q = std::strchr(v, '"');
    if (!q || q >= end) return MineTool::None;     // null (no quote before end) → None
    ++q;
    if (std::strncmp(q, "pickaxe", 7) == 0) return MineTool::Pickaxe;
    if (std::strncmp(q, "axe", 3)     == 0) return MineTool::Axe;
    if (std::strncmp(q, "shovel", 6)  == 0) return MineTool::Shovel;
    if (std::strncmp(q, "hoe", 3)     == 0) return MineTool::Hoe;
    return MineTool::None;
}

// Parse the tier name in a `"tier":` value (` "iron"` / ` null`).
MineTier parse_tier(const char* v, const char* end) noexcept {
    if (!v) return MineTier::None;
    const char* q = std::strchr(v, '"');
    if (!q || q >= end) return MineTier::None;     // null → None
    ++q;
    if (std::strncmp(q, "wood", 4)    == 0) return MineTier::Wood;
    if (std::strncmp(q, "stone", 5)   == 0) return MineTier::Stone;
    if (std::strncmp(q, "iron", 4)    == 0) return MineTier::Iron;
    if (std::strncmp(q, "diamond", 7) == 0) return MineTier::Diamond;
    return MineTier::None;
}

} // namespace

bool BlockTable::load(const char* path) noexcept {
    loaded_ = false; count_ = 0u;
    if (!path) return false;

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const std::size_t n = std::fread(s_bt_buf, 1u, sizeof(s_bt_buf) - 1u, f);
    std::fclose(f);
    if (n == 0u) return false;
    s_bt_buf[n] = '\0';

    // ── 1. "index" array → names_[block_id] (block_id = position in the array) ──────
    const char* ix = std::strstr(s_bt_buf, "\"index\":");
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
    while (q < arr_end && k < kMaxBlocks) {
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
    count_ = k;

    // ── 2. "blocks" object → props_[i] from each entry's {i, mine, tier} ───────────
    // Within a block object the keys appear in order i, mine, tier (then drops). "i"/"mine"/
    // "tier" never occur inside the drops array (which uses chance/item/tool), so a linear
    // scan keyed on "i": is safe.
    const char* bk = std::strstr(s_bt_buf, "\"blocks\":");
    if (bk) {
        const char* o = bk;
        while (true) {
            const char* ik = std::strstr(o, "\"i\":");
            if (!ik) break;
            const int idx = std::atoi(ik + 4);
            // Scope mine/tier to before the NEXT block's "i": (so a missing field is None).
            const char* next_i = std::strstr(ik + 4, "\"i\":");
            const char* scope_end = next_i ? next_i : (s_bt_buf + n);
            const char* mk = std::strstr(ik + 4, "\"mine\":");
            const char* tk = std::strstr(ik + 4, "\"tier\":");
            const MineTool mine = (mk && mk < scope_end) ? parse_tool(mk + 7, scope_end) : MineTool::None;
            const MineTier tier = (tk && tk < scope_end) ? parse_tier(tk + 7, scope_end) : MineTier::None;
            if (idx >= 0 && idx < static_cast<int>(kMaxBlocks))
                props_[idx] = { mine, tier, true };
            o = ik + 4;
        }
    }

    loaded_ = true;
    return true;
}

const char* BlockTable::block_name(std::uint16_t block_id) const noexcept {
    if (block_id == 0u || block_id >= kMaxBlocks) return "";   // 0 = unknown / not discerned
    return names_[block_id];
}

BlockProps BlockTable::block_props(std::uint16_t block_id) const noexcept {
    if (block_id >= kMaxBlocks) return BlockProps{};
    return props_[block_id];
}

const char* BlockTable::tier_name(MineTier t) noexcept {
    switch (t) {
        case MineTier::Wood:    return "wood";
        case MineTier::Stone:   return "stone";
        case MineTier::Iron:    return "iron";
        case MineTier::Diamond: return "diamond";
        default:                return "none";
    }
}

const char* BlockTable::mine_name(MineTool m) noexcept {
    switch (m) {
        case MineTool::Pickaxe: return "pickaxe";
        case MineTool::Axe:     return "axe";
        case MineTool::Shovel:  return "shovel";
        case MineTool::Hoe:     return "hoe";
        default:                return "none";
    }
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
