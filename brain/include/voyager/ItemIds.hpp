// brain/include/voyager/ItemIds.hpp
// Symbolic item ids, resolved BY NAME from the loaded ItemTable — never compiled in.
//
// WHY THIS EXISTS (2026-08-03, logbook G-12): the brain used to bake item ids into the binary as
// `constexpr` values (`TORCH = 1311u`, `OBSIDIAN = 905u`, …). Those ids are INDICES into the
// per-version harvested item table, and the 26.1.2 -> 26.2 harvest moved 84 % of them (logbook E-6):
// torch 1311 -> 1342, obsidian 905 -> 916, diamond 428 -> 438. A brain carrying the old numbers
// against a new world places the wrong block and reports success, because nothing disagrees with it.
//
// The mitigation designed for DR1 — assert the data version at startup — CANNOT catch this class: a
// version gate guards table lookups, and a compile-time constant never consults the table. The only
// structural fix is to stop compiling the numbers in at all, which is what this header does.
//
// CONTRACT:
//   * Every id is 0 (kUnresolved) until resolve() runs. 0 is never a valid symbolic item here, so a
//     forgotten resolve() degrades to "no id" rather than to a plausible-but-wrong item.
//   * resolve() is COLD — one linear scan per name at startup, on the path ItemTable::id_of already
//     documents as "graph-build time only, never on the brain hot path".
//   * Adding an item is ONE line in the list below: the struct field, the resolution and the
//     diagnostics are all generated from it, so they cannot drift apart.
#pragma once
#include <cstdint>

namespace phyriad::voyager {

class ItemTable;   // fwd — resolve() takes it by const&

namespace item_ids {

/** An id that has not been resolved. Never a valid symbolic item. */
inline constexpr std::uint16_t kUnresolved = 0u;

// ── The single list. Each entry is the item's CANONICAL REGISTRY NAME (bare, no namespace),
//    which is exactly the key ItemTable::id_of() takes. Field name == registry name, always,
//    so the mapping needs no table of its own. ─────────────────────────────────────────────
#define PHYRIAGER_ITEM_ID_LIST(X)                                                  \
    /* building + structures */                                                    \
    X(obsidian) X(cobblestone) X(dirt) X(flint_and_steel) X(stone) X(oak_log)       \
    X(torch) X(crafting_table) X(furnace) X(chest)                                  \
    /* mining products */                                                          \
    X(coal) X(raw_iron) X(iron_ingot) X(raw_copper) X(raw_gold) X(redstone)         \
    X(lapis_lazuli) X(diamond) X(emerald) X(netherite_ingot)                        \
    /* enchanting */                                                               \
    X(enchanting_table) X(anvil) X(bookshelf) X(book) X(enchanted_book)             \
    /* iron gear (Equipment registry) */                                           \
    X(iron_pickaxe) X(iron_sword) X(iron_chestplate) X(iron_helmet)                 \
    X(iron_leggings) X(iron_boots)                                                  \
    /* diamond gear (Enchanting registry) */                                       \
    X(diamond_pickaxe) X(diamond_sword) X(diamond_chestplate) X(diamond_helmet)     \
    X(diamond_leggings) X(diamond_boots)                                            \
    /* food */                                                                     \
    X(carrot) X(cooked_beef)

/** Every symbolic id the brain uses. All fields are kUnresolved until resolve() succeeds. */
struct Ids {
#define PHYRIAGER_DECL_ID(name) std::uint16_t name{kUnresolved};
    PHYRIAGER_ITEM_ID_LIST(PHYRIAGER_DECL_ID)
#undef PHYRIAGER_DECL_ID
};

/** The registry. Reads are valid at any time; every field is kUnresolved before resolve(). */
[[nodiscard]] const Ids& ids() noexcept;

/**
 * Resolve every name in the list against `table`. Returns the number of names NOT found — 0 means
 * everything resolved. Each miss is reported on stderr WITH ITS NAME, because a silent miss is the
 * failure this whole header exists to prevent. Safe to call more than once (the last call wins).
 */
int resolve(const ItemTable& table) noexcept;

/** True once resolve() completed with zero misses. */
[[nodiscard]] bool ready() noexcept;

/**
 * Convenience for tests and offline tools: load the item table from the derived data directory
 * (`paths::data_file(... "item_table")`) and resolve against it. Returns the number of unresolved
 * names, or -1 when the table itself could not be loaded — a caller that cannot tell "table absent"
 * from "all names missing" would report the wrong failure.
 *
 * The live brain does NOT use this: it already loads the table for its own reasons and calls
 * resolve() with that instance, so there is exactly one load.
 */
int resolve_from_default_table() noexcept;

/**
 * Resolve ONE arbitrary item name against the default table, for callers that name items the
 * registry above does not carry (tests naming gravel or wheat_seeds, offline tools). The table is
 * loaded once and cached. Returns kUnresolved when the name is absent — never a guess.
 *
 * Prefer the registry for anything the brain itself uses: a name here is checked at run time only,
 * whereas a registry field is checked for every build.
 */
[[nodiscard]] std::uint16_t id_by_name(const char* name) noexcept;

/** Same, against the block table (block indices are a separate space from item indices). */
[[nodiscard]] std::uint16_t block_id_by_name(const char* name) noexcept;

/** How many symbolic ids exist — used by the test to prove the list and the struct agree. */
[[nodiscard]] int count() noexcept;

}  // namespace item_ids
}  // namespace phyriad::voyager

// Made with my soul - Swately <3
