// apps/voyager_agent/src/Base.cpp
// MP-3 · BASE, STORAGE & INVENTORY decision function. See Base.hpp + PHYRIAGER_LOOPS_MASTER_PLAN §1a.
//
// base_decide (priority high→low, return ONE act this tick):
//   FULL inventory (inv_count >= kFullCount, hysteresis-latched until kRoomyCount):
//     1. Deposit     — a chest is reachable (interactables CHEST) AND we carry dump items
//                      (cobble/dirt/gravel/...) → offload the lowest-priority slot (keep tools/food).
//     2. PlaceChest  — NO chest reachable AND we carry a chest → place one.
//     3. ReturnToBase— can't deposit/place here AND we have a base AND we're far → head to base.
//   4. PlaceTorch   — at/near base AND light_level low AND we carry torches → light it up.
//   5. Withdraw     — a chest is OPEN and holds torches while we're below kTorchStock → take some.
//   6. None.
//
// Reads W1b honestly: inv[]/inv_count (fullness), interactables[] (SEEN chests in reach),
// is_container_open + container[] (OPEN chest contents), vitals.light_level. The base SITE comes from
// the placebook via base_sync() (LmKind::Base). Honest §0: no through-wall/unopened reads, no world
// scan. Zero heap (D-2), noexcept (D-7), fixed-cap loops (D-4).
#include "voyager/ItemIds.hpp"
#include "voyager/Base.hpp"

namespace phyriad::voyager {

namespace sh = phyriad::voyager::shm;

namespace {

// ── Fine item-table ids (item_table_26.1.2.json indices — SINGLE SOURCE the mod fills from). ─────
constexpr std::uint16_t kTorch = 1311u;
constexpr std::uint16_t kChest = 229u;

// Bulk "excess" the agent over-collects while mining — the first things to dump (lowest keep-priority).
// Tools, food, ores/ingots, and useful building blocks are NOT here → they are kept.
constexpr std::uint16_t kDumpIds[] = {
    262u,  // cobblestone
    447u,  // dirt
    577u,  // gravel
    258u,  // cobbled_deepslate
    26u,   // andesite
    443u,  // diorite
    572u,  // granite
    884u,  // netherrack
};
constexpr int kNDump = static_cast<int>(sizeof(kDumpIds) / sizeof(kDumpIds[0]));

bool is_dump(std::uint16_t id) noexcept {
    if (id == 0u) return false;
    for (int i = 0; i < kNDump; ++i) if (kDumpIds[i] == id) return true;
    return false;
}

// First hotbar/inventory slot holding a dump item (lowest keep-priority), or 0xFF.
std::uint8_t find_dump_slot(const sh::RawPerception& p) noexcept {
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (is_dump(p.inv[i].item_id)) return static_cast<std::uint8_t>(i);
    return 0xFFu;
}

// First inventory slot holding a specific item id, or 0xFF.
std::uint8_t find_item_slot(const sh::RawPerception& p, std::uint16_t id) noexcept {
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id == id) return static_cast<std::uint8_t>(i);
    return 0xFFu;
}

// Total count of an item id across the inventory.
int inv_total(const sh::RawPerception& p, std::uint16_t id) noexcept {
    int n = 0;
    for (int i = 0; i < sh::RawPerception::kMaxInv; ++i)
        if (p.inv[i].item_id == id) n += static_cast<int>(p.inv[i].count);
    return n;
}

// Nearest SEEN, in-reach chest interactable → its index (or -1). interactables are LoS-culled.
int nearest_chest(const sh::RawPerception& p) noexcept {
    int   best = -1;
    float best2 = 0.0f;
    const int n = (p.interact_count < sh::RawPerception::kMaxInteract)
                ? p.interact_count : sh::RawPerception::kMaxInteract;
    for (int i = 0; i < n; ++i) {
        if (p.interactables[i].kind != sh::interact::CHEST) continue;
        const float dx = p.interactables[i].dx, dy = p.interactables[i].dy, dz = p.interactables[i].dz;
        const float d2 = dx * dx + dy * dy + dz * dz;
        if (best < 0 || d2 < best2) { best = i; best2 = d2; }
    }
    return best;
}

// First OPEN-container slot holding `id` (0..kMaxContainer), or -1. Honest: only when is_container_open.
int container_find(const sh::RawPerception& p, std::uint16_t id) noexcept {
    if (!p.is_container_open) return -1;
    for (int i = 0; i < sh::RawPerception::kMaxContainer; ++i)
        if (p.container[i].item_id == id && p.container[i].count > 0u) return i;
    return -1;
}

} // namespace

const char* base_act_name(BaseAct a) noexcept {
    switch (a) {
        case BaseAct::PlaceChest:   return "place_chest";
        case BaseAct::Deposit:      return "deposit";
        case BaseAct::Withdraw:     return "withdraw";
        case BaseAct::PlaceTorch:   return "place_torch";
        case BaseAct::ReturnToBase: return "return_to_base";
        default:                    return "none";
    }
}

void base_sync(BaseState& st, const LandmarkMemory& mem, float fx, float fy, float fz) noexcept {
    const int i = mem.nearest(LmKind::Base, fx, fy, fz, 1.0e9f);   // any pinned Base landmark
    if (i < 0) { st.has_base = false; return; }
    const Landmark& lm = mem.at(i);
    st.has_base = true;
    st.base_x = static_cast<float>(lm.x);
    st.base_y = static_cast<float>(lm.y);
    st.base_z = static_cast<float>(lm.z);
}

BaseDecision base_decide(const sh::RawPerception& p, BaseState& st) noexcept {
    using namespace base_th;
    BaseDecision d;   // default: None, urgency 0

    // Fullness hysteresis: latch a clear-out at kFullCount, release it at kRoomyCount (no thrash).
    if (st.offloading) { if (p.inv_count <= kRoomyCount) st.offloading = false; }
    else               { if (p.inv_count >= kFullCount)  st.offloading = true;  }
    const bool full = st.offloading;

    const int chest_i = nearest_chest(p);

    float base_d2 = 0.0f;
    if (st.has_base) {
        const float dx = p.px - st.base_x, dz = p.pz - st.base_z;
        base_d2 = dx * dx + dz * dz;
    }
    const bool near_base = st.has_base && base_d2 <= (kBaseNear * kBaseNear);

    // ── 1) FULL inventory → Deposit / PlaceChest / ReturnToBase ──────────────────────────────────
    if (full) {
        if (chest_i >= 0) {                                  // (1) a reachable chest → offload dump items
            const std::uint8_t s = find_dump_slot(p);
            if (s != 0xFFu) {
                d.act = BaseAct::Deposit; d.urgency = base_urg::FULL; d.slot = s;
                d.tx = p.px + p.interactables[chest_i].dx;
                d.ty = p.py + p.interactables[chest_i].dy;
                d.tz = p.pz + p.interactables[chest_i].dz;
                return d;
            }
            // full of keepers, chest reachable but nothing to dump → fall through.
        } else {                                             // no chest in reach
            const std::uint8_t cs = find_item_slot(p, kChest);
            if (cs != 0xFFu) {                               // (2) carry a chest → place one here
                d.act = BaseAct::PlaceChest; d.urgency = base_urg::FULL; d.slot = cs;
                d.tx = p.px; d.ty = p.py; d.tz = p.pz;       // supervisor picks the adjacent cell
                return d;
            }
            if (st.has_base && !near_base) {                 // (3) can't store here → return to base
                d.act = BaseAct::ReturnToBase; d.urgency = base_urg::FULL;
                d.tx = st.base_x; d.ty = st.base_y; d.tz = st.base_z;
                return d;
            }
        }
    }

    // ── 4) PlaceTorch — at/near base, dark, carrying torches → light it up ───────────────────────
    if (near_base && p.vitals.light_level <= kDarkLight) {
        const std::uint8_t ts = find_item_slot(p, kTorch);
        if (ts != 0xFFu) {
            d.act = BaseAct::PlaceTorch; d.urgency = base_urg::LIGHT; d.slot = ts;
            d.tx = p.px; d.ty = p.py; d.tz = p.pz;
            return d;
        }
    }

    // ── 5) Withdraw — an OPEN chest holds torches while we're below stock → take some ────────────
    if (p.is_container_open && inv_total(p, kTorch) < kTorchStock) {
        const int cslot = container_find(p, kTorch);
        if (cslot >= 0) {
            d.act = BaseAct::Withdraw; d.urgency = base_urg::RESTOCK;
            d.slot = static_cast<std::uint8_t>(cslot);       // the OPEN-container slot to take from
            return d;
        }
    }

    // ── 6) Nothing pressing this tick.
    return d;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3

// ── Standing-goal registry (G-12): built at runtime, ids resolved by name. ────────────────────
namespace phyriad::voyager {
const MaintenanceGoal* base_goals() noexcept {
    static const MaintenanceGoal g[] = {
        { MaintainKind::BaseInfra, item_ids::ids().crafting_table, 1u, 0u, 22.0f },
        { MaintainKind::BaseInfra, item_ids::ids().furnace,        1u, 0u, 22.0f },
        { MaintainKind::BaseInfra, item_ids::ids().chest,          1u, 0u, 21.0f },
        { MaintainKind::Light,     item_ids::ids().torch, base_th::kTorchStock, 0u, 20.0f }, // keep torches stocked
    };
    return g;
}
}  // namespace phyriad::voyager
