// apps/voyager_agent/src/Farming.cpp
// LOOPS · MP-1b — FOOD via AGRICULTURE & HUSBANDRY. See Farming.hpp.
//
// farm_decide priority (handoff high→low): (1) HARVEST a ripe crop (interactables Crop, maturity ==
// kMatureAge) — collect it + free the soil; (2) PLANT a held seed on tillable soil (aim_and_use the
// seed); (3) TILL soil with a held hoe (make farmland); (4) BREED two SEEN adult breedable animals
// when no baby is already growing + their food is held; (5) None. Zero heap, noexcept (D-2/D-7): only
// scalars + fixed-cap scans over interactables[]/entities[]/inv[]. Honesty (§0): act only on what is
// PERCEIVED via the W1b fields, only when the required tool/seed/food is held; nothing conjured.
#include "voyager/ItemIds.hpp"
#include "voyager/Farming.hpp"

namespace phyriad::voyager {

namespace {

// ── Canonical fine item ids (item_table_26.1.2.json "index" — the SINGLE SOURCE the mod fills
// inv[].item_id from). The mod's hotbar fill is slot-indexed (inv[0..8] = the hotbar, empties as id 0),
// so a hotbar match's index IS the hold_slot the supervisor selects before aim_and_use. ──
constexpr std::uint16_t kHoeIds[] = {
    1477u,  // wooden_hoe
    1254u,  // stone_hoe
     653u,  // iron_hoe
     564u,  // golden_hoe
     434u,  // diamond_hoe
     873u,  // netherite_hoe
};
// Plantable seeds/crops (carrots + potatoes are planted as the item itself).
constexpr std::uint16_t kSeedIds[] = {
    1449u,  // wheat_seeds
      75u,  // beetroot_seeds
     803u,  // melon_seeds
    1058u,  // pumpkin_seeds
     198u,  // carrot   (planted directly)
    1039u,  // potato   (planted directly)
};
// Breeding foods (the held item that breeds the common farm animals: wheat→cow/sheep/mooshroom,
// carrot/potato/beetroot→pig, seeds→chicken).
constexpr std::uint16_t kBreedFoodIds[] = {
    1448u,  // wheat
     198u,  // carrot
    1039u,  // potato
      74u,  // beetroot
    1449u,  // wheat_seeds
      75u,  // beetroot_seeds
     803u,  // melon_seeds
    1058u,  // pumpkin_seeds
};
constexpr int kHoeCount       = static_cast<int>(sizeof(kHoeIds)       / sizeof(kHoeIds[0]));
constexpr int kSeedCount      = static_cast<int>(sizeof(kSeedIds)      / sizeof(kSeedIds[0]));
constexpr int kBreedFoodCount = static_cast<int>(sizeof(kBreedFoodIds) / sizeof(kBreedFoodIds[0]));

inline bool id_in(std::uint16_t id, const std::uint16_t* set, int n) noexcept {
    for (int i = 0; i < n; ++i) if (set[i] == id) return true;
    return false;
}

inline int inv_n(const shm::RawPerception& p) noexcept {
    return p.inv_count > shm::RawPerception::kMaxInv
         ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
}
inline int interact_n(const shm::RawPerception& p) noexcept {
    return p.interact_count > shm::RawPerception::kMaxInteract
         ? shm::RawPerception::kMaxInteract : static_cast<int>(p.interact_count);
}
inline int ent_n(const shm::RawPerception& p) noexcept {
    return p.entity_count > shm::RawPerception::kMaxEnt
         ? shm::RawPerception::kMaxEnt : static_cast<int>(p.entity_count);
}

// First HOTBAR slot (0..8 — the slot-indexed region) holding an item in `set`; 0xFF if none holdable.
// Only the hotbar is holdable via hold_slot (main-inventory items at slots 9+ cannot be force-held).
inline std::uint8_t hotbar_slot_of(const shm::RawPerception& p, const std::uint16_t* set, int n) noexcept {
    const int hot = inv_n(p) < 9 ? inv_n(p) : 9;   // the hotbar is the first <=9 slot-indexed entries
    for (int i = 0; i < hot; ++i) {
        if (p.inv[i].count == 0u) continue;
        if (id_in(p.inv[i].item_id, set, n)) return static_cast<std::uint8_t>(i);
    }
    return 0xFFu;
}

// Nearest interactable of `kind` within kSoilRange (horizontal); -1 if none. `want_mature` gates CROP to
// ripe (state >= kMatureAge). Returns the index; out_d2 gets its squared horizontal range.
inline int nearest_interactable(const shm::RawPerception& p, std::uint8_t kind,
                                bool want_mature, float& out_d2) noexcept {
    const int n = interact_n(p);
    const float maxR2 = farm::kSoilRange * farm::kSoilRange;
    int best = -1; float best_d2 = 1e30f;
    for (int i = 0; i < n; ++i) {
        const auto& it = p.interactables[i];
        if (it.kind != kind) continue;
        if (want_mature && it.state < farm::kMatureAge) continue;   // only RIPE crops (§1d maturity)
        const float d2 = it.dx * it.dx + it.dz * it.dz;
        if (d2 > maxR2) continue;
        if (d2 < best_d2) { best_d2 = d2; best = i; }
    }
    out_d2 = best_d2;
    return best;
}

inline float horiz2(float dx, float dz) noexcept { return dx * dx + dz * dz; }

} // namespace

const char* farm_act_name(FarmAct a) noexcept {
    switch (a) {
        case FarmAct::Till:    return "till";
        case FarmAct::Plant:   return "plant";
        case FarmAct::Harvest: return "harvest";
        case FarmAct::Breed:   return "breed";
        default:               return "none";
    }
}

FarmDecision farm_decide(const shm::RawPerception& p, FarmState& st) noexcept {
    FarmDecision d{};   // defaults: None, urgency 0, hold_slot 0xFF

    // ── (1) HARVEST — a ripe crop is the highest value: collect it AND it frees the soil. ──
    {
        float d2 = 0.f;
        const int c = nearest_interactable(p, shm::interact::CROP, /*want_mature=*/true, d2);
        if (c >= 0) {
            const auto& it = p.interactables[c];
            d.act     = FarmAct::Harvest;
            d.tx      = p.px + it.dx; d.ty = p.py + it.dy; d.tz = p.pz + it.dz;
            d.urgency = farm::URG_FARM;
            d.hold_slot = 0xFFu;        // punch the crop (no held tool needed)
            return d;
        }
    }

    // ── (2) PLANT — a held seed on tilled soil (handoff priority: fill soil before tilling more). ──
    // W1b NOTE: the perception surfaces ONE soil kind (TILLABLE_SOIL); it does not distinguish farmland
    // (already tilled). So Plant-vs-Till is decided by what is HELD — a held seed plants, a held hoe tills.
    {
        const std::uint8_t seed = hotbar_slot_of(p, kSeedIds, kSeedCount);
        if (seed != 0xFFu) {
            float d2 = 0.f;
            const int s = nearest_interactable(p, shm::interact::TILLABLE_SOIL, false, d2);
            if (s >= 0) {
                const auto& it = p.interactables[s];
                d.act     = FarmAct::Plant;
                d.tx      = p.px + it.dx; d.ty = p.py + it.dy; d.tz = p.pz + it.dz;
                d.urgency = farm::URG_FARM;
                d.hold_slot = seed;
                return d;
            }
        }
    }

    // ── (3) TILL — make new soil with a held hoe (so future Plants have farmland). ──
    {
        const std::uint8_t hoe = hotbar_slot_of(p, kHoeIds, kHoeCount);
        if (hoe != 0xFFu) {
            float d2 = 0.f;
            const int s = nearest_interactable(p, shm::interact::TILLABLE_SOIL, false, d2);
            if (s >= 0) {
                const auto& it = p.interactables[s];
                d.act     = FarmAct::Till;
                d.tx      = p.px + it.dx; d.ty = p.py + it.dy; d.tz = p.pz + it.dz;
                d.urgency = farm::URG_FARM;
                d.hold_slot = hoe;
                return d;
            }
        }
    }

    // ── (4) BREED — two SEEN adult breedable animals + their food held, and NO baby already growing.
    //        (Don't overbreed: a perceived baby means offspring is already on the way.) ──
    {
        const std::uint8_t food = hotbar_slot_of(p, kBreedFoodIds, kBreedFoodCount);
        if (food != 0xFFu) {
            const int en = ent_n(p);
            const float maxR2 = farm::kBreedRange * farm::kBreedRange;
            const bool committed = st.commit_ticks > 0u && (st.breed_dx != 0.f || st.breed_dz != 0.f);

            bool baby_present = false;
            int  adults = 0;
            int  best = -1;  float best_r2 = 1e30f;   // nearest breedable adult (fresh pick)
            int  lock = -1;  float lock_d2 = 1e30f;   // candidate closest to the committed partner
            for (int i = 0; i < en; ++i) {
                const auto& e = p.entities[i];
                if (e.cat != shm::ent::PASSIVE) continue;
                if ((e.flags & shm::entflag::BABY) != 0u) { baby_present = true; continue; }
                if ((e.flags & shm::entflag::BREEDABLE) == 0u) continue;   // adult, ready to breed
                const float r2 = horiz2(e.dx, e.dz);
                if (r2 > maxR2) continue;
                ++adults;
                if (r2 < best_r2) { best_r2 = r2; best = i; }
                if (committed) {
                    const float ld2 = horiz2(e.dx - st.breed_dx, e.dz - st.breed_dz);
                    if (ld2 < lock_d2) { lock_d2 = ld2; lock = i; }
                }
            }

            // A baby already growing → do not breed again (gate e). Need a PAIR of adults to breed.
            if (!baby_present && adults >= 2) {
                int chosen; bool relock;
                if (committed && lock >= 0 && lock_d2 <= (farm::kSoilRange * farm::kSoilRange)) {
                    chosen = lock; relock = false;                 // keep the committed partner
                    if (st.commit_ticks > 0u) --st.commit_ticks;
                } else {
                    chosen = best; relock = true;                  // adopt the nearest fresh
                }
                if (chosen >= 0) {
                    const auto& e = p.entities[chosen];
                    d.act     = FarmAct::Breed;
                    d.tx      = p.px + e.dx; d.ty = p.py + e.dy; d.tz = p.pz + e.dz;
                    d.urgency = farm::URG_BREED;
                    d.hold_slot = food;
                    if (relock) { st.breed_dx = e.dx; st.breed_dz = e.dz; st.commit_ticks = 8u; }
                    return d;
                }
            }
        }
    }

    // ── (5) None — nothing to farm this tick. Release the breed lock. ──
    st = FarmState{};
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3

// ── Standing-goal registry (G-12): built at runtime, ids resolved by name. ────────────────────
namespace phyriad::voyager {
const MaintenanceGoal* farm_goals() noexcept {
    static const MaintenanceGoal g[] = {
        { MaintainKind::FoodStock, farm::kRepCropFood, farm::kCropFoodMin, 0u, farm::GOAL_PRIORITY },
    };
    return g;
}
}  // namespace phyriad::voyager
