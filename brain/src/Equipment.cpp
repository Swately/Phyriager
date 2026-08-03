// apps/voyager_agent/src/Equipment.cpp
// MP-2 · EQUIPMENT economy decision function. See Equipment.hpp + PHYRIAGER_LOOPS_MASTER_PLAN §1a.
//
// equipment_decide (priority high→low, return ONE act this tick):
//   1. CraftReplace — a core durable is MISSING (caps: no pickaxe / no sword), OR a worn durable is
//      about to break: the held tool (gear[MAINHAND]) or any worn armour piece (gear[HELMET..BOOTS])
//      whose durability_pct is below its threshold (hysteresis latch on the held tool so it doesn't
//      thrash). want_item = the best craftable tier of that KIND (iron if ingots on hand, else stone
//      → the planner gathers cobble). Replace BEFORE break (honesty §0: never caught bare).
//   2. Equip — an armour piece sits in the inventory while its WORN slot (gear[]) is empty → wear it.
//   3. TierUp — a better pickaxe tier is now craftable (iron ingots on hand) than the one worn/carried.
//   4. None.
//
// W1b `gear[]` LANDED (RawPerception.gear[kGearSlots]: per-slot {item_id, durability_pct 0..100,
// 255=N/A}) — this module reads it as the honest per-slot source (held tool + worn armour). `caps`
// gives clean ownership (missing-check); `inv[]` gives materials + carried armour for Equip. Honest:
// own HUD/inventory only — no world scan. Zero heap (D-2), noexcept (D-7), fixed-cap loops (D-4).
// Scope: the maintained held durables are the pickaxe + sword (+ the 4 armour slots) per kEquipGoals;
// other held tools (axe/shovel/hoe) follow the planner's normal flow, not this wear loop.
#include "voyager/ItemIds.hpp"
#include "voyager/Equipment.hpp"

namespace phyriad::voyager {

namespace sh = phyriad::voyager::shm;
namespace gr = phyriad::voyager::shm::gear;

namespace {

// ── Fine item-table ids (item_table_26.1.2.json indices — SINGLE SOURCE the mod fills from). ─────
constexpr std::uint16_t kPickWood  = 1478u, kPickStone = 1255u, kPickGold = 568u,
                        kPickIron   = 660u,  kPickDiam  = 439u,  kPickNeth = 878u;
constexpr std::uint16_t kSwordWood = 1481u, kSwordStone = 1261u, kSwordGold = 570u,
                        kSwordIron  = 663u,  kSwordDiam  = 442u,  kSwordNeth = 882u;
constexpr std::uint16_t kIronIngot = 655u;

// Armour ids grouped by the gear[] slot they occupy (leather/chainmail/iron/golden/diamond/netherite
// + turtle helmet). Used to (a) recognise armour and (b) match a carried piece to its worn slot.
constexpr std::uint16_t kHelmets[] = { 702u, 208u, 652u, 563u, 433u, 872u, 1336u };
constexpr std::uint16_t kChests[]  = { 701u, 207u, 649u, 561u, 432u, 871u };
constexpr std::uint16_t kLegsArr[] = { 704u, 209u, 656u, 566u, 436u, 876u };
constexpr std::uint16_t kBootsArr[]= { 700u, 206u, 647u, 559u, 431u, 870u };

template <std::size_t N>
bool in_set(const std::uint16_t (&set)[N], std::uint16_t id) noexcept {
    for (std::size_t i = 0; i < N; ++i) if (set[i] == id) return true;
    return false;
}

// The gear[] slot a worn armour id occupies (gr::HELMET..BOOTS), or 0xFF if `id` is not armour.
std::uint8_t armour_slot_of(std::uint16_t id) noexcept {
    if (id == 0u) return 0xFFu;
    if (in_set(kHelmets,  id)) return gr::HELMET;
    if (in_set(kChests,   id)) return gr::CHEST;
    if (in_set(kLegsArr,  id)) return gr::LEGS;
    if (in_set(kBootsArr, id)) return gr::BOOTS;
    return 0xFFu;
}
bool is_armour(std::uint16_t id) noexcept { return armour_slot_of(id) != 0xFFu; }

// Mining-tier rank of a pickaxe id (0 = not a pickaxe). wood/gold=1, stone=2, iron=3, diamond=4, neth=5.
int pickaxe_rank(std::uint16_t id) noexcept {
    if (id == kPickNeth) return 5;
    if (id == kPickDiam) return 4;
    if (id == kPickIron) return 3;
    if (id == kPickStone) return 2;
    if (id == kPickWood || id == kPickGold) return 1;
    return 0;
}
bool is_sword(std::uint16_t id) noexcept {
    return id == kSwordWood || id == kSwordStone || id == kSwordGold
        || id == kSwordIron || id == kSwordDiam  || id == kSwordNeth;
}

// Total count of an item_id across the whole inventory (slot-indexed; id 0 = empty slot).
int inv_total(const sh::RawPerception& p, std::uint16_t id) noexcept {
    int n = 0;
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id == id) n += static_cast<int>(p.inv[i].count);
    return n;
}

// Best pickaxe/sword we can realistically craft NOW: iron if enough ingots are on hand, else stone
// (the planner mines cobble — always reachable). Wood is the planner's deeper fallback.
std::uint16_t best_craftable_pickaxe(const sh::RawPerception& p) noexcept {
    return (inv_total(p, kIronIngot) >= equip_th::kIronForPick) ? kPickIron : kPickStone;
}
std::uint16_t best_craftable_sword(const sh::RawPerception& p) noexcept {
    return (inv_total(p, kIronIngot) >= 2) ? kSwordIron : kSwordStone;
}

// A gear slot has a KNOWN low durability when it holds a damageable item below `pct`.
bool worn_low(const sh::RawPerception::GearSlot& g, std::uint8_t pct) noexcept {
    return g.item_id != 0u && g.durability_pct <= 100u && g.durability_pct < pct;
}

// Best pickaxe tier the agent has worn OR carried (0 if none). Worn = gear[MAINHAND]; carried = inv.
int owned_best_pick_rank(const sh::RawPerception& p) noexcept {
    int best = pickaxe_rank(p.gear[gr::MAINHAND].item_id);
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i) {
        const int r = pickaxe_rank(p.inv[i].item_id);
        if (r > best) best = r;
    }
    return best;
}

} // namespace

const char* equip_act_name(EquipAct a) noexcept {
    switch (a) {
        case EquipAct::CraftReplace: return "craft_replace";
        case EquipAct::Equip:        return "equip";
        case EquipAct::TierUp:       return "tier_up";
        default:                     return "none";
    }
}

EquipDecision equipment_decide(const sh::RawPerception& p, EquipState& st) noexcept {
    using namespace equip_th;
    EquipDecision d;   // default: None, urgency 0

    const sh::RawPerception::GearSlot& mh = p.gear[gr::MAINHAND];
    const bool mh_is_pick  = pickaxe_rank(mh.item_id) > 0;
    const bool mh_is_sword = is_sword(mh.item_id);

    // Hysteresis latch on the HELD tool's wear (don't thrash while durability hovers at the boundary).
    if ((mh_is_pick || mh_is_sword) && mh.durability_pct <= 100u) {
        if (st.replacing) { if (mh.durability_pct >= kDurClearPct) st.replacing = false; } // fresh → unlatch
        else              { if (mh.durability_pct <  kToolDurPct)  st.replacing = true;  } // worn  → latch
    } else {
        st.replacing = false;   // not holding a maintained, damageable tool → no wear signal
    }

    // ── 1) CraftReplace — missing core durable, then worn-out tool, then worn-out armour ─────────
    if ((p.vitals.caps & sh::caps::PICKAXE) == 0) {        // own NO pickaxe → can't mine
        d.act = EquipAct::CraftReplace; d.urgency = equip_urg::MISSING;
        d.want_item = best_craftable_pickaxe(p);
        return d;
    }
    if ((p.vitals.caps & sh::caps::SWORD) == 0) {          // own NO sword → can't fight effectively
        d.act = EquipAct::CraftReplace; d.urgency = equip_urg::MISSING;
        d.want_item = best_craftable_sword(p);
        return d;
    }
    if (st.replacing) {                                    // held tool about to break → replace its KIND
        d.act = EquipAct::CraftReplace; d.urgency = equip_urg::WEAR;
        d.want_item = mh_is_sword ? best_craftable_sword(p) : best_craftable_pickaxe(p);
        return d;
    }
    for (std::uint8_t slot = gr::HELMET; slot <= gr::BOOTS; ++slot) {   // worn armour about to break
        if (worn_low(p.gear[slot], kArmorDurPct)) {
            d.act = EquipAct::CraftReplace; d.urgency = equip_urg::WEAR;
            d.want_item = p.gear[slot].item_id;            // re-craft a like-for-like replacement
            return d;
        }
    }

    // ── 2) Equip — an armour piece is carried while its worn slot is EMPTY → wear it ─────────────
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i) {
        const std::uint8_t aslot = armour_slot_of(p.inv[i].item_id);
        if (aslot != 0xFFu && p.gear[aslot].item_id == 0u) {           // nothing worn in that slot
            d.act = EquipAct::Equip; d.urgency = equip_urg::ARMOR;
            d.equip_slot = static_cast<std::uint8_t>(i);
            d.want_item  = p.inv[i].item_id;               // the piece to wear (informational)
            return d;
        }
    }

    // ── 3) TierUp — a better pickaxe tier is now craftable than the one worn/carried ─────────────
    {
        const std::uint16_t target = best_craftable_pickaxe(p);
        const int target_rank = pickaxe_rank(target);
        const int have_rank   = owned_best_pick_rank(p);
        if (have_rank > 0 && target_rank > have_rank
            && inv_total(p, kIronIngot) >= kIronForPick) {
            d.act = EquipAct::TierUp; d.urgency = equip_urg::TIERUP;
            d.want_item = target;
            return d;
        }
    }

    // ── 4) Gear is healthy this tick.
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3

// ── Standing-goal registry (G-12): built at runtime, ids resolved by name. ────────────────────
namespace phyriad::voyager {
const MaintenanceGoal* equip_goals() noexcept {
    static const MaintenanceGoal g[] = {
        { MaintainKind::Tool,   item_ids::ids().iron_pickaxe,    1u, 25u, 35.0f },
        { MaintainKind::Weapon, item_ids::ids().iron_sword,      1u, 25u, 30.0f },
        { MaintainKind::Armor,  item_ids::ids().iron_chestplate, 1u, 20u, 27.0f },
        { MaintainKind::Armor,  item_ids::ids().iron_helmet,     1u, 20u, 26.0f },
        { MaintainKind::Armor,  item_ids::ids().iron_leggings,   1u, 20u, 26.0f },
        { MaintainKind::Armor,  item_ids::ids().iron_boots,      1u, 20u, 25.0f },
    };
    return g;
}
}  // namespace phyriad::voyager
