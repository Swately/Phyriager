// apps/voyager_agent/src/ObtainExecutor.cpp
// OBTAIN · Phase B — the obtain executor. See ObtainExecutor.hpp.
//
// obtain_execute maps the WorldGraph's next Primitive → a RawCommand sub-decision, reusing the landed
// loop modules as strategies (D-12): Craft/Smelt set the craft_item/smelt_item seams; Gather/Mine-in-
// sight aim+break the SEEN block (FOV ray / localmap cell within reach, holding the tier pickaxe);
// Mine-out-of-sight feeds Mining (DescendTo/BranchMine) for the dig-to-Y descend — straight-down only
// when wp.method == MineDigDown AND the localmap shows no perceived lava below (honesty); Hunt reuses
// HuntCook's hunt targeting. Pure, noexcept, zero heap (D-2): scalars + fixed-cap scans only.
#include "voyager/ObtainExecutor.hpp"
#include "voyager/AgentBlackboard.hpp"   // arb::VAL_* action values (read-only — not modified)

#include <cmath>
#include <cstdio>

namespace phyriad::voyager {

namespace {

namespace bk = phyriad::voyager::shm::block;
namespace lm_ns = phyriad::voyager::shm::localmap;
constexpr double kPi = 3.14159265358979323846;

inline int inv_n(const shm::RawPerception& p) noexcept {
    return p.inv_count > shm::RawPerception::kMaxInv
         ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
}

// Mining tool readiness from the agent's OWN perceived gear/inventory (honest — the operator's "tool
// awareness" layer). The mod keeps the BEST pickaxe in the mainhand while mining, so gear[0] reflects
// the freshest pickaxe we own.
//   TOOL_OK      = a usable pickaxe → mine.
//   TOOL_RETREAT = the held (best) pickaxe is nearly spent → do NOT break the last one deep underground
//                  (that strands the agent) → climb toward the surface; maintenance re-makes a pickaxe.
//   TOOL_NONE    = no pickaxe owned → bare-handing an ore is futile → defer (let maintenance craft one).
enum { TOOL_OK = 0, TOOL_RETREAT = 1, TOOL_NONE = 2 };
inline int mining_tool_state(const shm::RawPerception& p, const std::uint16_t* ids, int n) noexcept {
    if (!ids || n <= 0) return TOOL_OK;
    bool own = false;
    const int ic = inv_n(p);
    for (int i = 0; i < ic && !own; ++i) {
        if (p.inv[i].count == 0u) continue;
        for (int k = 0; k < n; ++k) if (p.inv[i].item_id == ids[k]) { own = true; break; }
    }
    if (!own) return TOOL_NONE;
    const auto& mh = p.gear[0];                          // mainhand (the mod keeps the best pickaxe here)
    for (int k = 0; k < n; ++k)
        if (mh.item_id == ids[k]) {
            if (mh.durability_pct != 255u && mh.durability_pct <= obtain::kPickaxeCriticalPct)
                return TOOL_RETREAT;
            break;
        }
    return TOOL_OK;
}

// block::* category of a localmap cell at the agent-relative offset (dlx,dly,dlz); 0 (UNKNOWN) if no
// localmap, out of range, or unseen. The agent sits at local (kRMax,kRMax,kRMax).
inline std::uint8_t lm_cat(const shm::LocalMapPayload* lm, int dlx, int dly, int dlz) noexcept {
    if (!lm) return 0u;
    const int lx = lm_ns::kRMax + dlx, ly = lm_ns::kRMax + dly, lz = lm_ns::kRMax + dlz;
    if (lx < 0 || lx >= lm_ns::kSide || ly < 0 || ly >= lm_ns::kSide || lz < 0 || lz >= lm_ns::kSide)
        return 0u;
    const std::size_t idx = (static_cast<std::size_t>(ly) * lm_ns::kSide + lz) * lm_ns::kSide + lx;
    return static_cast<std::uint8_t>(lm->cell[idx] & lm_ns::kCatMask);
}

// True iff a fast dig-straight-down is honest right now: the localmap must show the two cells below
// the agent are NOT a perceived lava cell (UNKNOWN is allowed — you reveal it as you dig; the per-tick
// re-check catches a hazard the instant it is seen). No localmap → cannot vet → NOT safe (use branch).
[[maybe_unused]] inline bool digdown_safe(const shm::LocalMapPayload* lm) noexcept {
    if (!lm) return false;
    return lm_cat(lm, 0, -1, 0) != bk::LAVA && lm_cat(lm, 0, -2, 0) != bk::LAVA;
}

// Aim angles (MC yaw/pitch) from the player toward an agent-relative offset (dx,dy,dz).
inline void aim_to(float dx, float dy, float dz, float& yaw, float& pitch) noexcept {
    const double horiz = std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dz) * dz);
    yaw   = static_cast<float>(std::atan2(-static_cast<double>(dx), static_cast<double>(dz)) * 180.0 / kPi);
    pitch = static_cast<float>(-std::atan2(static_cast<double>(dy), horiz) * 180.0 / kPi);
}

// Find a block of `target_cat` the agent can SEE within reach — FOV fan first (precise aim), then the
// localmap neighbourhood. Writes the aim angles. Honest: only rays the fan saw / cells the LoS revealed.
bool perceived_block_in_reach(const shm::RawPerception& p, const shm::LocalMapPayload* lm,
                              std::uint8_t target_cat, float& yaw, float& pitch) noexcept {
    using RP = shm::RawPerception;
    const int COLS = RP::kVisCols, ROWS = RP::kVisRows;
    // (1) FOV fan: the closest on-target ray within reach → aim straight down that ray's fan angle.
    int br = -1, bc = -1; float bd = 1e30f;
    for (int r = 0; r < ROWS; ++r)
        for (int c = 0; c < COLS; ++c) {
            const auto& y = p.vision[r * COLS + c];
            if (static_cast<std::uint8_t>(y.cat) != target_cat) continue;
            if (y.dist > obtain::kReach) continue;
            if (y.dist < bd) { bd = y.dist; br = r; bc = c; }
        }
    if (br >= 0) {
        yaw   = p.yaw   + static_cast<float>(RP::kVisHalfH * (2.0 * bc / (COLS - 1) - 1.0));
        pitch = p.pitch + static_cast<float>(RP::kVisHalfV * (2.0 * br / (ROWS - 1) - 1.0));
        return true;
    }
    // (2) localmap neighbourhood: the nearest seen cell of target_cat within reach → aim toward it.
    if (lm) {
        const int R = static_cast<int>(obtain::kReach);
        int bx = 0, by = 0, bz = 0; float bestd2 = 1e30f; bool found = false;
        for (int dy = -R; dy <= R; ++dy)
            for (int dx = -R; dx <= R; ++dx)
                for (int dz = -R; dz <= R; ++dz) {
                    if (lm_cat(lm, dx, dy, dz) != target_cat) continue;
                    const float d2 = static_cast<float>(dx * dx + dy * dy + dz * dz);
                    if (d2 > obtain::kReach * obtain::kReach) continue;
                    if (d2 < bestd2) { bestd2 = d2; bx = dx; by = dy; bz = dz; found = true; }
                }
        if (found) { aim_to(static_cast<float>(bx), static_cast<float>(by), static_cast<float>(bz), yaw, pitch);
                     return true; }
    }
    return false;
}

// Forward world heading (unit-ish) from the player's yaw — used when a strategy gives no bearing.
[[maybe_unused]] inline void facing_dir(float yaw_deg, float& dx, float& dz) noexcept {
    const double r = static_cast<double>(yaw_deg) * kPi / 180.0;
    dx = static_cast<float>(-std::sin(r));
    dz = static_cast<float>( std::cos(r));
}

} // namespace

ObtainAct obtain_execute(const WorldPlan& wp, const shm::RawPerception& p,
                         const shm::LocalMapPayload* lm, ObtainState& st,
                         const std::uint16_t* pickaxe_ids, int n_pick) noexcept {
    ObtainAct a{};
    if (st.commit_ticks > 0u) --st.commit_ticks;   // anti-thrash countdown (set when a descend is chosen)

    switch (wp.kind) {
        case Primitive::Craft:
            a.craft_item   = wp.result_item_id;
            a.action_value = arb::VAL_MINE;          // a deliberate progress act
            a.has_decision = true;
            std::snprintf(a.say, sizeof(a.say), "Crafting item #%u", static_cast<unsigned>(wp.result_item_id));
            return a;

        case Primitive::Smelt:
            a.smelt_item   = wp.result_item_id;
            a.action_value = arb::VAL_MINE;
            a.has_decision = true;
            std::snprintf(a.say, sizeof(a.say), "Smelting item #%u", static_cast<unsigned>(wp.result_item_id));
            return a;

        case Primitive::Gather: {                    // hand-break the SEEN raw (logs)
            float yaw = 0.f, pitch = 0.f;
            if (perceived_block_in_reach(p, lm, wp.gather_block_cat, yaw, pitch)) {
                a.yaw = yaw; a.pitch = pitch; a.attack = 1u;
                a.action_value = arb::VAL_CHOP; a.has_decision = true;
                std::snprintf(a.say, sizeof(a.say), "Gathering (cat %u)", static_cast<unsigned>(wp.gather_block_cat));
                return a;
            }
            a.has_decision = false; return a;        // not in reach → defer to the explore/seen-resource path
        }

        case Primitive::Mine:
        case Primitive::Locate: {
            // Tool-state guard FIRST (the operator's anti-strand layer): don't break the last pickaxe
            // underground, and don't bare-hand an ore.
            const int ts = mining_tool_state(p, pickaxe_ids, n_pick);
            if (ts == TOOL_NONE) { a.has_decision = false; return a; }   // no pickaxe → defer; maintenance crafts one
            if (ts == TOOL_RETREAT) {                                    // best pickaxe nearly spent → climb out
                a.want_dig_nav = true; a.nav_target_y = static_cast<std::int32_t>(p.py) + 64;   // dig-nav UP to surface
                a.action_value = arb::VAL_GOTO_WOOD; a.has_decision = true;
                std::snprintf(a.say, sizeof(a.say), "Pickaxe nearly broken — getting out");
                return a;
            }
            const std::uint8_t hold = obtain::kHoldBestPickaxe;   // the mod equips the best pickaxe from anywhere

            // (1) the ore is PERCEIVED within reach → mine it in place (hold the tier pickaxe).
            float yaw = 0.f, pitch = 0.f;
            if (wp.gather_block_cat != 0u && perceived_block_in_reach(p, lm, wp.gather_block_cat, yaw, pitch)) {
                a.yaw = yaw; a.pitch = pitch; a.attack = 1u; a.hold_slot = hold;
                a.action_value = arb::VAL_MINE; a.has_decision = true;
                std::snprintf(a.say, sizeof(a.say), "Mining the ore (tier %u)", static_cast<unsigned>(wp.tool_tier));
                return a;
            }

            // (2) NOT in sight → the brain's DIG-AWARE A* (local_nav) reaches the target Y: it walks
            // where it can and mines where it must (no hardcoded pitch/cadence — MINING-NAV B). mining_decide
            // keeps the high-level call (descend to the band vs return up when full / tool-low); we only
            // hand the brain a target Y + the dig-nav flag.
            (void)hold;   // the dig-nav's follow_step sets hold_slot=0x40 itself; in-sight mining above uses `hold`
            st.mine.target_ore   = static_cast<std::uint16_t>(mine_ore_for_item(wp.want_item_id));
            if (st.mine.target_count == 0u) st.mine.target_count = 1u;   // arm decide() (0 ⇒ None)
            if (st.mine.target_ore != 0u) {
                const MineDecision md = mining_decide(p, lm, st.mine);
                switch (md.act) {
                    case MineAct::DescendTo:
                    case MineAct::BranchMine:
                        a.want_dig_nav = true; a.nav_target_y = static_cast<std::int32_t>(md.target_y);
                        a.action_value = arb::VAL_MINE; a.has_decision = true;
                        std::snprintf(a.say, sizeof(a.say), "Mining toward the Y%d band", static_cast<int>(md.target_y));
                        return a;
                    case MineAct::ReturnUp:
                        a.want_dig_nav = true; a.nav_target_y = static_cast<std::int32_t>(p.py) + 64;  // up to surface
                        a.action_value = arb::VAL_GOTO_WOOD; a.has_decision = true;
                        std::snprintf(a.say, sizeof(a.say), "Digging back to the surface");
                        return a;
                    default: break;   // None → fall through to the generic / defer
                }
            }

            // (2c) generic descend (ore not a known MineOre campaign) → dig-nav toward locate_y.
            if (wp.locate_y != 0 && p.py > static_cast<float>(wp.locate_y) + 1.0f) {
                a.want_dig_nav = true; a.nav_target_y = wp.locate_y;
                a.action_value = arb::VAL_MINE; a.has_decision = true;
                std::snprintf(a.say, sizeof(a.say), "Digging down toward Y%d", static_cast<int>(wp.locate_y));
                return a;
            }
            a.has_decision = false; return a;        // boxed / no localmap / no campaign → defer (honest)
        }

        case Primitive::Hunt: {
            // REUSE HuntCook's hunt targeting; if it isn't hunting (food full / cooking), fall back to
            // the nearest SEEN non-baby passive (the obtain drop source) — same honest seen-only scan.
            float tx = 0.f, ty = 0.f, tz = 0.f; bool have = false;
            const HuntCookDecision hd = huntcook_decide(p, st.hunt);
            if (hd.act == HuntCookAct::Hunt) { tx = hd.tx; ty = hd.ty; tz = hd.tz; have = true; }
            else {
                const int en = p.entity_count > shm::RawPerception::kMaxEnt
                             ? shm::RawPerception::kMaxEnt : static_cast<int>(p.entity_count);
                int best = -1; float bd = obtain::kHuntRange * obtain::kHuntRange;
                for (int i = 0; i < en; ++i) {
                    const auto& e = p.entities[i];
                    if (e.cat != shm::ent::PASSIVE) continue;
                    if ((e.flags & shm::entflag::BABY) != 0u) continue;     // never hunt babies (§0 honesty)
                    const float r2 = e.dx * e.dx + e.dz * e.dz;
                    if (r2 < bd) { bd = r2; best = i; }
                }
                if (best >= 0) { const auto& e = p.entities[best];
                                 tx = p.px + e.dx; ty = p.py + e.dy; tz = p.pz + e.dz; have = true; }
            }
            if (have) {
                a.has_move = 1u; a.move_x = tx; a.move_z = tz; a.attack = 1u;
                a.action_value = arb::VAL_FIGHT; a.has_decision = true;
                (void)ty;
                std::snprintf(a.say, sizeof(a.say), "Hunting for the drop");
                return a;
            }
            a.has_decision = false; return a;        // nothing huntable perceived → defer
        }

        default:                                     // NoPlan / Done
            a.has_decision = false; return a;
    }
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
