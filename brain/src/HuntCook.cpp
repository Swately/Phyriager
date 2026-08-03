// apps/voyager_agent/src/HuntCook.cpp
// LOOPS · MP-1a — FOOD via HUNT & COOK. See HuntCook.hpp.
//
// huntcook_decide: (1) COOK first — if raw meat is held AND a furnace + fuel are available, smelt it
// to its cooked variant (don't waste raw). (2) else HUNT — if the cooked-food stock is below target
// AND a SEEN non-baby passive animal is within range, target the nearest (few-tick lock). (3) else
// None. Zero heap, noexcept (D-2/D-7): only scalars + a sqrt scan over the fixed entity/inv arrays.
// Honesty (§0): hunt only SEEN animals, only toward the deficit, never babies; cook is a real furnace.
#include "voyager/ItemIds.hpp"
#include "voyager/HuntCook.hpp"

#include <cmath>

namespace phyriad::voyager {

namespace {

namespace hc = phyriad::voyager::huntcook;

// Raw food item_id → cooked variant item_id (canonical item_table_26.1.2.json "i" — the SINGLE
// SOURCE the mod fills inv[].item_id from). Cooking IS a SMELTING recipe (beef → cooked_beef), so
// cook_result feeds RawCommand.smelt_item (the FR-SMELT seam). Land animals + caught fish.
struct FoodPair { std::uint16_t raw, cooked; };
constexpr FoodPair kFoodPairs[] = {
    {   72u, 277u },  // beef     → cooked_beef
    { 1038u, 281u },  // porkchop → cooked_porkchop
    {  231u, 278u },  // chicken  → cooked_chicken
    {  851u, 280u },  // mutton   → cooked_mutton
    { 1084u, 282u },  // rabbit   → cooked_rabbit
    {  268u, 279u },  // cod      → cooked_cod
    { 1147u, 283u },  // salmon   → cooked_salmon
};
constexpr int kFoodPairCount = static_cast<int>(sizeof(kFoodPairs) / sizeof(kFoodPairs[0]));

// Common fuels by fine item_id (the mod picks the cheapest via FuelValues; here we only need "is any
// fuel held"). Wood (logs/planks) is covered by the caps bits below.
constexpr std::uint16_t kCoalId = 253u, kCharcoalId = 210u;

inline int inv_n(const shm::RawPerception& p) noexcept {
    return p.inv_count > shm::RawPerception::kMaxInv
         ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
}

// First raw food in inventory → its cooked variant id (0 if none held). Cook before hunt: don't
// waste raw meat already in hand.
inline std::uint16_t raw_food_cook_result(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    for (int i = 0; i < n; ++i) {
        if (p.inv[i].count == 0u) continue;
        const std::uint16_t id = p.inv[i].item_id;
        if (id == 0u) continue;
        for (int k = 0; k < kFoodPairCount; ++k)
            if (kFoodPairs[k].raw == id) return kFoodPairs[k].cooked;
    }
    return 0u;
}

// Total cooked-food held (the food stock the goal keeps >= kFoodStockMin) — summed across all cooked
// variants (matches the deficit the loop hunts toward; see the report on the goal's category option).
inline int cooked_food_count(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    int c = 0;
    for (int i = 0; i < n; ++i) {
        const std::uint16_t id = p.inv[i].item_id;
        if (id == 0u) continue;
        for (int k = 0; k < kFoodPairCount; ++k)
            if (kFoodPairs[k].cooked == id) { c += static_cast<int>(p.inv[i].count); break; }
    }
    return c;
}

// A furnace the agent can use: it holds one to place (caps::FURNACE). The FR-SMELT seam find-or-places
// it. (W1b enrichment: a nearest-reachable furnace via interactables[] — see the report.)
inline bool furnace_available(const shm::RawPerception& p) noexcept {
    return (p.vitals.caps & shm::caps::FURNACE) != 0;
}

// Any burnable fuel held: wood (logs/planks via caps) or coal/charcoal by fine id.
inline bool has_fuel(const shm::RawPerception& p) noexcept {
    if ((p.vitals.caps & (shm::caps::LOGS | shm::caps::PLANKS)) != 0) return true;
    const int n = inv_n(p);
    for (int i = 0; i < n; ++i) {
        if (p.inv[i].count == 0u) continue;
        const std::uint16_t id = p.inv[i].item_id;
        if (id == kCoalId || id == kCharcoalId) return true;
    }
    return false;
}

inline float horiz2(float dx, float dz) noexcept { return dx * dx + dz * dz; }

} // namespace

const char* huntcook_act_name(HuntCookAct a) noexcept {
    switch (a) {
        case HuntCookAct::Hunt: return "hunt";
        case HuntCookAct::Cook: return "cook";
        default:                return "none";
    }
}

HuntCookDecision huntcook_decide(const shm::RawPerception& p, HuntCookState& st) noexcept {
    HuntCookDecision d{};   // defaults: None, urgency 0

    // ── (1) COOK first — never waste raw meat. Raw food held + a furnace + fuel → smelt it. ──
    const std::uint16_t cook = raw_food_cook_result(p);
    if (cook != 0u && furnace_available(p) && has_fuel(p)) {
        d.act         = HuntCookAct::Cook;
        d.cook_result = cook;
        d.urgency     = hc::URG_HUNTCOOK;
        st = HuntCookState{};   // cooking → drop any hunt lock
        return d;
    }

    // ── (2) HUNT — only toward the food-stock deficit (no needless slaughter), only a SEEN, non-baby
    //        passive within range. Nearest, with a few-tick target lock (anti-thrash). ──
    if (cooked_food_count(p) < static_cast<int>(hc::kFoodStockMin)) {
        const int en = p.entity_count > shm::RawPerception::kMaxEnt
                     ? shm::RawPerception::kMaxEnt : static_cast<int>(p.entity_count);
        const float maxR2 = hc::kHuntRange * hc::kHuntRange;
        const bool committed = st.commit_ticks > 0u && (st.locked_dx != 0.f || st.locked_dz != 0.f);

        int   best = -1;  float best_r2 = 1e30f;   // nearest huntable animal (fresh pick)
        int   lock = -1;  float lock_d2 = 1e30f;   // candidate closest to the locked bearing
        for (int i = 0; i < en; ++i) {
            const auto& e = p.entities[i];
            if (e.cat != shm::ent::PASSIVE) continue;                 // only food animals
            if ((e.flags & hc::kEntFlagBaby) != 0u) continue;         // NEVER hunt babies (§1d)
            const float r2 = e.dx * e.dx + e.dy * e.dy + e.dz * e.dz; // SEEN → real 3-D range
            if (r2 > maxR2) continue;                                 // out of hunt range
            if (r2 < best_r2) { best_r2 = r2; best = i; }
            if (committed) {
                const float ld2 = horiz2(e.dx - st.locked_dx, e.dz - st.locked_dz);
                if (ld2 < lock_d2) { lock_d2 = ld2; lock = i; }
            }
        }

        int chosen; bool relock;
        if (committed && lock >= 0 && lock_d2 <= hc::kLockTol * hc::kLockTol) {
            chosen = lock; relock = false;                            // keep the committed animal
            if (st.commit_ticks > 0u) --st.commit_ticks;
        } else {
            chosen = best; relock = true;                             // adopt the nearest fresh
        }

        if (chosen >= 0) {
            const auto& e = p.entities[chosen];
            d.act     = HuntCookAct::Hunt;
            d.tx      = p.px + e.dx;   // relative → world (KillForDrop approaches + attacks + collects)
            d.ty      = p.py + e.dy;
            d.tz      = p.pz + e.dz;
            d.urgency = hc::URG_HUNTCOOK;
            if (relock) { st.locked_dx = e.dx; st.locked_dz = e.dz; st.commit_ticks = hc::kCommitTicks; }
            return d;
        }
    }

    // ── (3) None — stock satisfied, or nothing huntable perceived. Release the lock. ──
    st = HuntCookState{};
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3

// ── Standing-goal registry (G-12): built at runtime, ids resolved by name. ────────────────────
namespace phyriad::voyager {
const MaintenanceGoal* food_goals() noexcept {
    static const MaintenanceGoal g[] = {
        { MaintainKind::FoodStock, huntcook::kRepCookedFood, huntcook::kFoodStockMin, 0u, huntcook::GOAL_PRIORITY },
    };
    return g;
}
}  // namespace phyriad::voyager
