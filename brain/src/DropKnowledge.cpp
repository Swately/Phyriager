// apps/voyager_agent/src/DropKnowledge.cpp
// FR-PHYRIAGER-9 — block-drop knowledge loader + query. See DropKnowledge.hpp.
//
// The coarse table is BAKED from the verified values of block_drops_26.1.2.json (so the
// agent works even if the file is missing) and REFINED at load() from the on-disk numbers
// (version-resilient). The harvest-tool gate (pickaxe for stone/ore) is a SEPARATE public
// rule encoded here — never read from the loot table's per-drop `tool` field.
//
// Dogma: D-2 (load is the only cold path that touches the file; expected_drops() is a pure
// array index), D-7 noexcept.
#include "voyager/DropKnowledge.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>   // std::atof / std::atoi (cold-path JSON number parse)
#include <cstring>

namespace phyriad::voyager {

namespace {

namespace bc = shm::block;
namespace ic = shm::item;
namespace cp = shm::caps;

// ── item name → coarse item_cat (mirrors the Java mod's itemCategory) ────────────
// wood-family = 1, stone-family = 2, tools = 3, everything else = 9.
std::uint16_t item_cat_of(const char* name) noexcept {
    if (!name) return ic::OTHER;
    auto has = [&](const char* s) noexcept { return std::strstr(name, s) != nullptr; };
    if (has("log") || has("plank") || has("wood") || has("stick")) return ic::WOOD;
    if (has("cobble") || has("stone"))                              return ic::STONE;
    if (has("pickaxe") || has("axe") || has("sword")
        || has("shovel") || has("hoe"))                            return ic::TOOL;
    return ic::OTHER;
}

// Representative block_id per coarse category + the harvest-tool gate (public rule, NOT
// from the loot table). load() reads each rep block's drops from the file to refine the
// item_cat + base_chance; the tool_cap here is the authoring decision (mirrors MC harvest
// requirements). Categories not listed drop ~nothing of interest (baked as chance 0).
struct RepBlock { std::uint8_t cat; const char* block_id; std::int32_t tool_cap; };
constexpr RepBlock kRepBlocks[] = {
    { bc::LOG,    "oak_log",    0           },  // logs drop their wood by hand
    { bc::LEAVES, "oak_leaves", 0           },  // leaves: rare sapling/stick/apple by hand
    { bc::STONE,  "stone",      cp::PICKAXE },  // stone → cobblestone ONLY with a pickaxe
    { bc::ORE,    "coal_ore",   cp::PICKAXE },  // ore → resource ONLY with a pickaxe
    { bc::SAND,   "sand",       0           },  // sand drops itself by hand
    { bc::SOLID,  "dirt",       0           },  // generic solid (dirt) drops itself by hand
};

// File-read scratch (cold path; BSS, no heap). 512 KB covers the ~110 KB table + growth.
char s_json_buf[512u * 1024u];

// Parse a JSON number starting at p (returns the value; advances nothing).
float parse_chance(const char* p) noexcept {
    return static_cast<float>(std::atof(p));
}

// Find the KEY "<id>": in the JSON (the quote+id+quote+colon uniquely identifies the key,
// never an item value which is followed by a comma). Returns a pointer just past ':' or null.
const char* find_key(const char* json, const char* id) noexcept {
    char needle[96];
    std::snprintf(needle, sizeof(needle), "\"%s\":", id);
    const char* k = std::strstr(json, needle);
    return k ? (k + std::strlen(needle)) : nullptr;
}

// From a rep block's drop array, distil the PRIMARY normal-break drop: skip silk/shears
// variants, prefer a deterministic (chance≈1.0) drop, else the highest-chance one. Writes
// the item_cat + base_chance. Returns true if at least one normal-break drop was found.
bool distil_primary(const char* arr_start, std::uint16_t* out_item, float* out_chance) noexcept {
    // The array runs from '[' to its matching ']'. Bound the scan to that.
    const char* p = arr_start;
    while (*p && *p != '[') ++p;
    if (*p != '[') return false;
    const char* end = p;
    int depth = 0;
    for (; *end; ++end) { if (*end == '[') ++depth; else if (*end == ']') { if (--depth == 0) break; } }

    std::uint16_t best_item = ic::OTHER;
    float         best_chance = -1.0f;
    bool          found = false;

    // Walk each object: gather "chance", "item", "tool" until the array end.
    const char* o = p;
    while (o < end) {
        const char* obj = std::strchr(o, '{');
        if (!obj || obj >= end) break;
        const char* obj_end = std::strchr(obj, '}');
        if (!obj_end || obj_end > end) break;

        // chance
        float chance = 0.0f;
        if (const char* c = std::strstr(obj, "\"chance\":"); c && c < obj_end)
            chance = parse_chance(c + std::strlen("\"chance\":"));
        // item
        char item[64] = {};
        if (const char* it = std::strstr(obj, "\"item\":"); it && it < obj_end) {
            const char* q = std::strchr(it + std::strlen("\"item\":"), '"');
            if (q && q < obj_end) {
                const char* q2 = std::strchr(q + 1, '"');
                if (q2 && q2 <= obj_end) {
                    std::size_t n = static_cast<std::size_t>(q2 - (q + 1));
                    if (n >= sizeof(item)) n = sizeof(item) - 1;
                    std::memcpy(item, q + 1, n); item[n] = '\0';
                }
            }
        }
        // tool — skip silk/shears special-break variants (a normal break won't produce them).
        bool skip = false;
        if (const char* tk = std::strstr(obj, "\"tool\":"); tk && tk < obj_end) {
            const char* tv = tk + std::strlen("\"tool\":");
            // tv points at ` null` or ` "silk_touch"` etc.
            if (std::strstr(tv, "silk") && std::strstr(tv, "silk") < obj_end) skip = true;
            if (std::strstr(tv, "shears") && std::strstr(tv, "shears") < obj_end) skip = true;
        }

        if (!skip && item[0]) {
            found = true;
            // Prefer deterministic; else the highest-chance normal drop.
            const bool better = (chance >= 0.999f && best_chance < 0.999f) || (chance > best_chance);
            if (better) { best_chance = chance; best_item = item_cat_of(item); }
        }
        o = obj_end + 1;
    }

    if (found) { *out_item = best_item; *out_chance = (best_chance < 0.0f ? 0.0f : best_chance); }
    return found;
}

} // namespace

DropKnowledge::DropKnowledge() noexcept {
    // ── Baked coarse table (verified from block_drops_26.1.2.json) ────────────────
    // Index = block::* value. {item_cat, base_chance, tool_cap}.
    for (auto& c : coarse_) c = { ic::OTHER, 0.0f, 0 };   // default: drops ~nothing of interest
    coarse_[bc::SOLID]  = { ic::OTHER, 1.0f, 0           }; // dirt/grass-as-dirt → itself, hand
    coarse_[bc::LOG]    = { ic::WOOD,  1.0f, 0           }; // log → wood, any tool / hand
    coarse_[bc::LEAVES] = { ic::OTHER, 0.05f, 0          }; // leaves → sapling ~5% by hand (NOT wood)
    coarse_[bc::ORE]    = { ic::OTHER, 1.0f, cp::PICKAXE }; // ore → resource, needs a pickaxe
    coarse_[bc::SAND]   = { ic::OTHER, 1.0f, 0           }; // sand/gravel → itself, hand
    coarse_[bc::STONE]  = { ic::STONE, 1.0f, cp::PICKAXE }; // stone → cobblestone, needs a pickaxe
    // AIR/WATER/LAVA/PLANT/OTHER keep the {OTHER, 0, 0} default (no useful deterministic drop).
}

bool DropKnowledge::load(const char* path) noexcept {
    loaded_ = false; source_count_ = 0u;
    if (!path) return false;

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const std::size_t n = std::fread(s_json_buf, 1u, sizeof(s_json_buf) - 1u, f);
    std::fclose(f);
    if (n == 0u) return false;
    s_json_buf[n] = '\0';

    // Provenance: the file's "_count" header (string scan; cold path).
    if (const char* cc = std::strstr(s_json_buf, "\"_count\":"))
        source_count_ = static_cast<std::uint32_t>(std::atoi(cc + std::strlen("\"_count\":")));

    // Refine each coarse category from the on-disk drops of its representative block.
    for (const auto& rb : kRepBlocks) {
        const char* arr = find_key(s_json_buf, rb.block_id);
        if (!arr) continue;
        std::uint16_t item = ic::OTHER; float chance = 0.0f;
        if (distil_primary(arr, &item, &chance)) {
            coarse_[rb.cat] = { item, chance, rb.tool_cap };
        }
    }

    loaded_ = true;
    return true;
}

DropExpectation DropKnowledge::expected_drops(std::uint8_t block_cat,
                                              std::int32_t caps) const noexcept {
    DropExpectation e{};
    if (block_cat >= kNumBlockCats) return e;   // unknown → expects nothing
    const CoarseDrop& cd = coarse_[block_cat];
    e.item_cat    = cd.item_cat;
    e.base_chance = cd.base_chance;
    e.tool_cap    = cd.tool_cap;
    e.needs_tool  = (cd.tool_cap != 0);
    e.has_tool    = (cd.tool_cap == 0) || ((caps & cd.tool_cap) != 0);
    // A drop is genuinely expected only if the harvest tool is held AND the block yields
    // something (chance > 0). Stone without a pickaxe → has_tool=false → expects_item=false.
    e.expects_item = e.has_tool && (cd.base_chance > 0.0f);
    return e;
}

std::uint32_t DropKnowledge::expected_attempts(float base_chance) noexcept {
    if (base_chance <= 0.0f)  return 0u;          // never drops → undefined
    if (base_chance >= 1.0f)  return 1u;          // deterministic
    const double a = std::ceil(1.0 / static_cast<double>(base_chance));
    return static_cast<std::uint32_t>(a);
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
