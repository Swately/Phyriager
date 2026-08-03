// apps/voyager_agent/src/Enchanting.cpp
// LOOPS · MP-5 — XP, ENCHANTING & REPAIR decision function. See Enchanting.hpp +
// PHYRIAGER_MP5_XP_ENCHANT_HANDOFF.md.
//
// enchant_decide (per gear slot, priority order mainhand ▸ chest ▸ helmet ▸ legs ▸ boots, with the
// busy_slot retried first for commit hysteresis; returns the single power-loop act this tick):
//   PLAIN enchant-worthy item (state says not enchanted):
//     • enchanted_book held + XP ≥ anvil-floor → AnvilCombine at a SEEN anvil (DETERMINISTIC; the
//       preferred Mending path) — or BuildStation(anvil) if none is seen.
//     • else XP ≥ table-min + lapis held → Enchant at a SEEN enchant table (random roll) — or
//       BuildStation(enchant_table) if none is seen.  [gate a: no table + means → BuildStation]
//   ENCHANTED item, worn below kWornPct: anvil + its repair material + XP ≥ anvil-floor → AnvilRepair
//     (cheaper than a re-craft, KEEPS the enchants) — or BuildStation(anvil) if none seen.  [gate c]
//   Nothing actionable (low XP / no materials / all key gear enchanted+repaired) → None.  [gates d,e]
//
// HONESTY (master-plan §0): real XP (vitals.xp_level), real SEEN stations (interactables[], LoS-culled),
// real lapis/books/material consumed. "Is this slot enchanted / Mending" is NOT in the v3 contract
// (gap #2 in the header) — it lives in EnchantState, which the agent legitimately knows (it did the
// enchant). Zero heap (D-2), noexcept (D-7), fixed-cap loops over the 5 gear slots / kMaxInteract /
// kMaxInv (D-4).
#include "voyager/ItemIds.hpp"
#include "voyager/Enchanting.hpp"

namespace phyriad::voyager {

namespace sh = phyriad::voyager::shm;
namespace gr = phyriad::voyager::shm::gear;
namespace ia = phyriad::voyager::shm::interact;

namespace {

// Nearest SEEN-in-reach interactable of a given kind, or -1. interactables[] is already LoS-culled +
// within reach by the mod (honest); we just pick the closest of the requested kind.
inline int find_interactable(const sh::RawPerception& p, std::uint8_t kind) noexcept {
    int   best = -1;
    float bestd = 0.0f;
    const int n = (p.interact_count < sh::RawPerception::kMaxInteract)
                      ? p.interact_count : sh::RawPerception::kMaxInteract;
    for (int i = 0; i < n; ++i) {
        if (p.interactables[i].kind != kind) continue;
        const float dx = p.interactables[i].dx, dz = p.interactables[i].dz;
        const float dd = dx * dx + dz * dz;
        if (best < 0 || dd < bestd) { bestd = dd; best = i; }
    }
    return best;
}

// Total count of an item id across the inventory window (own HUD — no discern gate).
inline int inv_total(const sh::RawPerception& p, std::uint16_t item_id) noexcept {
    int total = 0;
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id == item_id) total += p.inv[i].count;
    return total;
}

// Fill `d` with a station-using act (Enchant/AnvilRepair/AnvilCombine): aim at the SEEN station.
inline void fill_use(EnchantDecision& d, EnchantAct act, float urg, std::uint8_t slot,
                     const sh::RawPerception& p, int idx) noexcept {
    d.act       = act;
    d.urgency   = urg;
    d.gear_slot = slot;
    d.tx = p.px + p.interactables[idx].dx;
    d.ty = p.py + p.interactables[idx].dy;
    d.tz = p.pz + p.interactables[idx].dz;
}

// Fill `d` with BuildStation: the planner obtains `want_block`, then places it (no station to aim at).
inline void fill_build(EnchantDecision& d, std::uint8_t slot, std::uint16_t want_block) noexcept {
    d.act        = EnchantAct::BuildStation;
    d.urgency    = ench_urg::BUILD;
    d.gear_slot  = slot;
    d.want_block = want_block;
}

// Evaluate one gear slot; if it yields an act, fill `d` and return true. Pure, noexcept.
bool evaluate_slot(const sh::RawPerception& p, const EnchantState& st, std::uint8_t slot,
                   int xp, int enchIdx, int anvilIdx, bool haveBook, bool haveLapis,
                   EnchantDecision& d) noexcept {
    const sh::RawPerception::GearSlot& g = p.gear[slot];
    if (g.item_id == 0u || !is_enchant_worthy(g.item_id)) return false;

    const bool enchanted = ((st.enchanted_mask >> slot) & 1u) != 0u;

    if (!enchanted) {
        // PLAIN enchant-worthy item → it wants an enchant.
        // Deterministic book+anvil first (the Mending path); then a random table enchant.
        if (haveBook && xp >= enchant_cost::kAnvilMinXp) {
            if (anvilIdx >= 0) { fill_use(d, EnchantAct::AnvilCombine, ench_urg::COMBINE, slot, p, anvilIdx); }
            else               { fill_build(d, slot, ench_item::ANVIL); }
            return true;
        }
        if (xp >= enchant_cost::kTableMinXp && haveLapis) {
            if (enchIdx >= 0) { fill_use(d, EnchantAct::Enchant, ench_urg::ENCHANT, slot, p, enchIdx); }
            else              { fill_build(d, slot, ench_item::ENCHANTING_TABLE); }
            return true;
        }
        return false;  // not enough XP / materials for this slot right now
    }

    // ENCHANTED item → repair it if worn (cheaper than a re-craft; preserves the enchants).
    if (g.durability_pct != ench_th::kNonDamage && g.durability_pct < ench_th::kWornPct) {
        const std::uint16_t mat = repair_material_for(g.item_id);
        if (mat != 0u && inv_total(p, mat) >= 1 && xp >= enchant_cost::kAnvilMinXp) {
            if (anvilIdx >= 0) { fill_use(d, EnchantAct::AnvilRepair, ench_urg::REPAIR, slot, p, anvilIdx); }
            else               { fill_build(d, slot, ench_item::ANVIL); }
            return true;
        }
    }
    return false;
}

} // namespace

const char* enchant_act_name(EnchantAct a) noexcept {
    switch (a) {
        case EnchantAct::BuildStation: return "build_station";
        case EnchantAct::Enchant:      return "enchant";
        case EnchantAct::AnvilRepair:  return "anvil_repair";
        case EnchantAct::AnvilCombine: return "anvil_combine";
        default:                       return "none";
    }
}

GearTier gear_tier(std::uint16_t item_id) noexcept {
    switch (item_id) {
        // diamond tools + armour
        case 439u: case 442u: case 429u: case 440u: case 434u:
        case 433u: case 432u: case 436u: case 431u:
            return GearTier::Diamond;
        // iron tools + armour
        case 660u: case 663u: case 644u: case 661u: case 653u:
        case 652u: case 649u: case 656u: case 647u:
            return GearTier::Iron;
        // netherite tools + armour
        case 878u: case 882u: case 868u: case 880u: case 873u:
        case 872u: case 871u: case 876u: case 870u:
            return GearTier::Netherite;
        default:
            return GearTier::Other;
    }
}

bool is_enchant_worthy(std::uint16_t item_id) noexcept {
    return gear_tier(item_id) != GearTier::Other;
}

std::uint16_t repair_material_for(std::uint16_t item_id) noexcept {
    switch (gear_tier(item_id)) {
        case GearTier::Diamond:   return ench_item::DIAMOND;
        case GearTier::Iron:      return ench_item::IRON_INGOT;
        case GearTier::Netherite: return ench_item::NETHERITE_INGOT;
        default:                  return 0u;
    }
}

EnchantDecision enchant_decide(const sh::RawPerception& p, EnchantState& st) noexcept {
    EnchantDecision d;   // default: None, urgency 0

    const int  xp        = p.vitals.xp_level;
    const int  enchIdx   = find_interactable(p, ia::ENCHANT_TABLE);
    const int  anvilIdx  = find_interactable(p, ia::ANVIL);
    const bool haveBook  = inv_total(p, ench_item::ENCHANTED_BOOK) >= 1;
    const bool haveLapis = inv_total(p, ench_item::LAPIS) >= static_cast<int>(ench_th::kLapisPerEnchant);

    // Priority: the held tool first (Mending here closes MP-2's most-used durability loop), then chest,
    // helmet, legs, boots. The busy slot (an op mid-flight) is retried first so one item finishes.
    static constexpr std::uint8_t kOrder[sh::RawPerception::kGearSlots] = {
        gr::MAINHAND, gr::CHEST, gr::HELMET, gr::LEGS, gr::BOOTS };

    if (st.busy_slot < sh::RawPerception::kGearSlots &&
        evaluate_slot(p, st, st.busy_slot, xp, enchIdx, anvilIdx, haveBook, haveLapis, d)) {
        return d;                       // keep finishing the committed item
    }
    for (std::uint8_t slot : kOrder) {
        if (slot == st.busy_slot) continue;   // already tried above
        if (evaluate_slot(p, st, slot, xp, enchIdx, anvilIdx, haveBook, haveLapis, d)) {
            st.busy_slot = slot;        // latch the new commit
            return d;
        }
    }
    st.busy_slot = 0xFFu;               // nothing to enhance → release the commit
    return d;                           // None
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3

// ── Standing-goal registry (G-12): built at runtime, ids resolved by name. ────────────────────
namespace phyriad::voyager {
const MaintenanceGoal* enchant_goals() noexcept {
    static const MaintenanceGoal g[] = {
        { MaintainKind::Tool,   item_ids::ids().diamond_pickaxe,    1u, 0u, 20.0f },  // MENDING tool
        { MaintainKind::Weapon, item_ids::ids().diamond_sword,      1u, 0u, 18.0f },  // MENDING weapon
        { MaintainKind::Armor,  item_ids::ids().diamond_chestplate, 1u, 0u, 16.0f },
        { MaintainKind::Armor,  item_ids::ids().diamond_helmet,     1u, 0u, 15.0f },
        { MaintainKind::Armor,  item_ids::ids().diamond_leggings,   1u, 0u, 15.0f },
        { MaintainKind::Armor,  item_ids::ids().diamond_boots,      1u, 0u, 14.0f },
    };
    return g;
}
}  // namespace phyriad::voyager
