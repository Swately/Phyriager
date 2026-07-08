// apps/voyager_agent/src/RecipeBook.cpp
// FR-PHYRIAGER-11 (brain side) — public crafting-recipe loader. See RecipeBook.hpp.
//
// Parses recipes_<ver>.json. The recipes live under the top-level "recipes" object as
// "<result_name>": { "ingredients":[ {"choices":[...names...], "count":N, "tag":"..."}, ... ],
// "result":"<name>", "result_count":N, "type":"crafting_shaped|crafting_shapeless" }. Tags are
// already resolved into the "choices" lists by the extractor (#planks -> the 12 plank names), so
// the parser just resolves each choice NAME -> item id via the ItemTable. A forward scan keyed on
// "ingredients":[ finds every recipe (by_result / _count / _source carry no "ingredients" key),
// mirroring the keyed-strstr approach BlockTable uses.
//
// Dogma: D-2 (load is the only cold path; recipe()/recipe_for_result() are array indices),
// D-7 noexcept, D-13 honesty (public game rules only).
#include "voyager/RecipeBook.hpp"
#include "voyager/ItemTable.hpp"

#include <cstdio>
#include <cstdlib>   // std::atoi
#include <cstring>

namespace phyriad::voyager {

namespace {
// File-read scratch (cold path; BSS, no heap). recipes_26.1.2.json is ~326 KB.
char s_rb_buf[1024u * 1024u];

// Find the matching close for an open bracket/brace `open` at `from` (which must point AT the
// open char). Returns the position of the matching close, or nullptr. Item names never contain
// brackets/braces, so a depth counter is safe over this machine-generated JSON.
const char* match_close(const char* from, char open, char close) noexcept {
    int depth = 0;
    for (const char* p = from; *p; ++p) {
        if (*p == open) ++depth;
        else if (*p == close) { if (--depth == 0) return p; }
    }
    return nullptr;
}

// Parse one ingredient slot object [slot, slot_end] into `out`. Reads "count" and "choices".
void parse_slot(const char* slot, const char* slot_end, const ItemTable& items,
                CraftRecipeSlot* out) noexcept {
    out->count = 1u; out->n_members = 0u;
    const char* ck = std::strstr(slot, "\"count\":");
    if (ck && ck < slot_end) {
        const int c = std::atoi(ck + 8);
        out->count = (c > 0) ? static_cast<std::uint16_t>(c) : 1u;
    }
    const char* chk = std::strstr(slot, "\"choices\":");
    if (!chk || chk >= slot_end) return;
    const char* lb = std::strchr(chk, '[');
    if (!lb || lb >= slot_end) return;
    const char* rb = match_close(lb, '[', ']');
    if (!rb) rb = slot_end;
    const char* q = lb + 1;
    char name[ItemTable::kMaxName];
    while (q < rb && out->n_members < RecipeBook::kMaxMembers) {
        const char* s = std::strchr(q, '"');
        if (!s || s >= rb) break;
        const char* e = std::strchr(s + 1, '"');
        if (!e || e > rb) break;
        std::size_t len = static_cast<std::size_t>(e - (s + 1));
        if (len >= sizeof(name)) len = sizeof(name) - 1u;
        std::memcpy(name, s + 1, len);
        name[len] = '\0';
        const std::uint16_t id = items.id_of(name);
        if (id != ItemTable::kInvalidId)              // drop names not in the item table (honest)
            out->members[out->n_members++] = id;
        q = e + 1;
    }
}
} // namespace

bool RecipeBook::load(const char* path, const ItemTable& items) noexcept {
    loaded_ = false; count_ = 0u;
    for (std::uint16_t i = 0u; i < kMaxItemId; ++i) first_recipe_of_[i] = kInvalidRecipe;
    if (!path || !items.loaded()) return false;

    std::FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    const std::size_t n = std::fread(s_rb_buf, 1u, sizeof(s_rb_buf) - 1u, f);
    std::fclose(f);
    if (n == 0u) return false;
    s_rb_buf[n] = '\0';
    const char* buf_end = s_rb_buf + n;

    const char* cur = s_rb_buf;
    while (count_ < kMaxRecipes) {
        const char* ing = std::strstr(cur, "\"ingredients\":");
        if (!ing) break;
        const char* lb = std::strchr(ing, '[');
        if (!lb) break;
        const char* ing_end = match_close(lb, '[', ']');
        if (!ing_end) break;

        CraftRecipe r{};
        // ── ingredient slots: each {...} between lb and ing_end ─────────────────────
        const char* p = lb + 1;
        while (p < ing_end && r.n_slots < kMaxSlots) {
            const char* so = std::strchr(p, '{');
            if (!so || so >= ing_end) break;
            const char* se = match_close(so, '{', '}');
            if (!se || se > ing_end) break;
            parse_slot(so, se, items, &r.slots[r.n_slots]);
            r.total_count = static_cast<std::uint16_t>(r.total_count + r.slots[r.n_slots].count);
            ++r.n_slots;
            p = se + 1;
        }

        // ── result + result_count, scoped to before the NEXT recipe's ingredients ───
        const char* next_ing = std::strstr(ing_end, "\"ingredients\":");
        const char* scope_end = next_ing ? next_ing : buf_end;
        const char* rk = std::strstr(ing_end, "\"result\":");
        std::uint16_t result_id = ItemTable::kInvalidId;
        if (rk && rk < scope_end) {
            const char* s = std::strchr(rk + 9, '"');
            if (s && s < scope_end) {
                const char* e = std::strchr(s + 1, '"');
                if (e && e < scope_end) {
                    char name[ItemTable::kMaxName];
                    std::size_t len = static_cast<std::size_t>(e - (s + 1));
                    if (len >= sizeof(name)) len = sizeof(name) - 1u;
                    std::memcpy(name, s + 1, len);
                    name[len] = '\0';
                    result_id = items.id_of(name);
                }
            }
        }
        const char* rck = std::strstr(ing_end, "\"result_count\":");
        std::uint16_t result_count = 1u;
        if (rck && rck < scope_end) {
            const int c = std::atoi(rck + 15);
            if (c > 0) result_count = static_cast<std::uint16_t>(c);
        }
        // "type" → RecipeKind. crafting_shaped/shapeless = Craft; the cooking kinds need a furnace +
        // fuel (not the inventory/table grid) — the WorldModel graph routes them as SMELT producers.
        RecipeKind rkind = RecipeKind::Craft;
        const char* tv = std::strstr(ing_end, "\"type\":");
        if (tv && tv < scope_end) {
            const char* b  = std::strstr(tv, "blasting");
            const char* s  = std::strstr(tv, "smelting");
            const char* cf = std::strstr(tv, "campfire");
            const char* sm = std::strstr(tv, "smoking");
            if      (b  && b  < scope_end) rkind = RecipeKind::Blast;
            else if (s  && s  < scope_end) rkind = RecipeKind::Smelt;
            else if (cf && cf < scope_end) rkind = RecipeKind::Campfire;
            else if (sm && sm < scope_end) rkind = RecipeKind::Smoking;
        }

        // BUG-2: "shape":[w,h] for crafting_shaped (the extractor emits it; sorted-key order puts it
        // after "ingredients", so it is in [ing_end, scope_end)). Absent ⇒ shapeless / cooking.
        std::uint8_t grid_w = 0u, grid_h = 0u;
        const char* shk = std::strstr(ing_end, "\"shape\":");
        if (shk && shk < scope_end) {
            const char* lb2 = std::strchr(shk, '[');
            if (lb2 && lb2 < scope_end) {
                const int w = std::atoi(lb2 + 1);
                const char* comma = std::strchr(lb2, ',');
                const int h = (comma && comma < scope_end) ? std::atoi(comma + 1) : 0;
                if (w > 0 && w < 256) grid_w = static_cast<std::uint8_t>(w);
                if (h > 0 && h < 256) grid_h = static_cast<std::uint8_t>(h);
            }
        }
        const bool shaped = (grid_w > 0u && grid_h > 0u);

        // Store the recipe only if its result resolves and it has ≥1 ingredient slot.
        if (result_id != ItemTable::kInvalidId && r.n_slots > 0u) {
            r.result_id    = result_id;
            r.result_count = result_count;
            r.kind         = static_cast<std::uint8_t>(rkind);
            r.width        = grid_w;
            r.height       = grid_h;
            // BUG-2 fix: shaped → needs a 3x3 table iff the grid exceeds 2x2 (a 3-wide recipe with
            // ≤4 items, e.g. iron_boots "X X"/"X X", DOES need one). Shapeless / cooking (no grid)
            // → keep the Σ slot.count > 4 rule (craft only; cooking never uses the grid).
            r.needs_table  = shaped ? ((grid_w > 2u || grid_h > 2u) ? 1u : 0u)
                                    : ((rkind == RecipeKind::Craft && r.total_count > 4u) ? 1u : 0u);
            recipes_[count_] = r;
            // CRAFT-ONLY index: recipe_for_result stays the crafting producer (FR-11 compat + the §1
            // bug fix — a cooking recipe must never masquerade as a 2x2 craft). The WorldModel graph
            // indexes cooking producers separately via recipe(i).kind == Smelt/Blast/...
            if (rkind == RecipeKind::Craft && result_id < kMaxItemId
                && first_recipe_of_[result_id] == kInvalidRecipe)
                first_recipe_of_[result_id] = count_;           // first CRAFT producer wins
            ++count_;
        }
        cur = ing_end + 1;   // result/result_count/type carry no "ingredients" key → next find = next recipe
    }

    loaded_ = (count_ > 0u);
    return loaded_;
}

const CraftRecipe* RecipeBook::recipe_for_result(std::uint16_t item_id) const noexcept {
    if (item_id >= kMaxItemId) return nullptr;
    const std::uint16_t ri = first_recipe_of_[item_id];
    if (ri == kInvalidRecipe || ri >= count_) return nullptr;
    return &recipes_[ri];
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
