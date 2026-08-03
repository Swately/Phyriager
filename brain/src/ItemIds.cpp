// brain/src/ItemIds.cpp
// Implementation of the by-name item id registry described in ItemIds.hpp.
#include "voyager/ItemIds.hpp"
#include "voyager/ItemTable.hpp"
#include "voyager/BlockTable.hpp"
#include "voyager/ProjectPaths.hpp"

#include <cstdio>
#include <cstring>

namespace phyriad::voyager::item_ids {
namespace {

Ids& mutable_ids() noexcept {
    static Ids s{};          // zero-initialised: every field is kUnresolved until resolve()
    return s;
}

bool& ready_flag() noexcept {
    static bool s = false;
    return s;
}

// Resolve one name; report the miss by NAME and leave the field at kUnresolved.
// Returns 1 on a miss so the caller can simply sum.
int assign(std::uint16_t& field, const ItemTable& table, const char* name) noexcept {
    const std::uint16_t id = table.id_of(name);
    if (id == ItemTable::kInvalidId) {
        field = kUnresolved;
        std::fprintf(stderr, "[item-ids] MISS '%s' — not in the loaded item table\n", name);
        return 1;
    }
    field = id;
    return 0;
}

}  // namespace

const Ids& ids() noexcept { return mutable_ids(); }
bool ready() noexcept { return ready_flag(); }

int count() noexcept {
    int n = 0;
#define PHYRIAGER_COUNT_ID(name) ++n;
    PHYRIAGER_ITEM_ID_LIST(PHYRIAGER_COUNT_ID)
#undef PHYRIAGER_COUNT_ID
    return n;
}

int resolve(const ItemTable& table) noexcept {
    Ids& out = mutable_ids();
    int missing = 0;

#define PHYRIAGER_RESOLVE_ID(name) missing += assign(out.name, table, #name);
    PHYRIAGER_ITEM_ID_LIST(PHYRIAGER_RESOLVE_ID)
#undef PHYRIAGER_RESOLVE_ID

    ready_flag() = (missing == 0);
    if (missing > 0) {
        // Loud on purpose. Running on with unresolved ids means the agent silently cannot name
        // the items it was built to handle — the exact failure this registry exists to prevent.
        std::fprintf(stderr,
                     "[item-ids] %d of %d symbolic ids UNRESOLVED — the item table is missing names "
                     "the brain needs. Check that the table matches the game version.\n",
                     missing, count());
    } else {
        std::fprintf(stderr, "[item-ids] resolved %d symbolic ids by name\n", count());
    }
    return missing;
}

std::uint16_t id_by_name(const char* name) noexcept {
    static ItemTable t;
    static const bool loaded = [] {
        char path[512];
        paths::data_file(path, sizeof(path), "item_table");
        return t.load(path);
    }();
    if (!loaded || !name) return kUnresolved;
    const std::uint16_t id = t.id_of(name);
    return (id == ItemTable::kInvalidId) ? kUnresolved : id;
}

std::uint16_t block_id_by_name(const char* name) noexcept {
    static BlockTable t;
    static const bool loaded = [] {
        char path[512];
        paths::data_file(path, sizeof(path), "block_table");
        return t.load(path);
    }();
    if (!loaded || !name) return kUnresolved;
    // BlockTable exposes block_name(id) but no reverse lookup, so scan. Cold path only
    // (tests and tools); the brain never asks for a block id by name at run time.
    const std::uint32_t n = t.count();
    for (std::uint32_t i = 0; i < n; ++i) {
        const char* nm = t.block_name(static_cast<std::uint16_t>(i));
        if (nm && std::strcmp(nm, name) == 0) return static_cast<std::uint16_t>(i);
    }
    return kUnresolved;
}

int resolve_from_default_table() noexcept {
    char path[512];
    paths::data_file(path, sizeof(path), "item_table");
    ItemTable t;
    if (!t.load(path)) {
        std::fprintf(stderr, "[item-ids] item table not loadable at '%s' — cannot resolve\n", path);
        return -1;
    }
    return resolve(t);
}

}  // namespace phyriad::voyager::item_ids

// Made with my soul - Swately <3
