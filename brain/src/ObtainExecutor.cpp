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

// Count of an item id across the perceived inventory (summed over stacks). The craft VERIFIER's ground
// truth: a rise in this count between commit and now = the mod actually produced the result.
inline std::uint32_t inv_count_of(const shm::RawPerception& p, std::uint16_t id) noexcept {
    std::uint32_t c = 0u;
    const int ic = inv_n(p);
    for (int i = 0; i < ic; ++i)
        if (p.inv[i].count != 0u && p.inv[i].item_id == id) c += p.inv[i].count;
    return c;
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

// ── OBSTRUCTION CLEARING (line-of-action honesty) ───────────────────────────────────────────────
// The committed target can be KNOWN from the perceived localmap while every fan ray toward it
// first-hits something else — leaves in front of a trunk, dirt over shallow stone. The executors
// then deferred/approached forever: the agent walked INTO the obstructor and never swung (the
// operator-observed "wants a log but will not break the leaves" wedge). These helpers identify the
// obstructing FIRST-HIT along the action ray so the executor breaks IT first. Honest: the fan is
// what the eye sees, the localmap holds only honestly-revealed cells. Tool-tier gated + budget-
// bounded per target (ObtainState.obstruct_*) so it can never strip-mine the forest.

// Nearest localmap cell of `target_cat` within `scan` blocks (agent-relative offsets out).
inline bool nearest_lm_target(const shm::LocalMapPayload* lm, std::uint8_t target_cat, float scan,
                              int& ox, int& oy, int& oz) noexcept {
    if (!lm) return false;
    const int R = static_cast<int>(scan);
    float best_d2 = scan * scan + 1.0f; bool found = false;
    for (int dy = -R; dy <= R; ++dy)
        for (int dx = -R; dx <= R; ++dx)
            for (int dz = -R; dz <= R; ++dz) {
                if (lm_cat(lm, dx, dy, dz) != target_cat) continue;
                const float d2 = static_cast<float>(dx * dx + dy * dy + dz * dz);
                if (d2 < best_d2) { best_d2 = d2; ox = dx; oy = dy; oz = dz; found = true; }
            }
    return found;
}

// ACCESS · nearest ABOVE target: the SEEN localmap cell of `cat` with dy in [dy_min,dy_max], preferring
// the one most directly OVERHEAD (smallest horizontal offset) — so build-to-reach pillars straight up
// when it can, and knows the horizontal bearing when it must stair toward an up-and-aside target. Honest:
// only cells the LoS actually revealed (lm_cat returns 0/UNKNOWN otherwise).
inline bool nearest_above_target(const shm::LocalMapPayload* lm, std::uint8_t cat,
                                 int dy_min, int dy_max, int horiz,
                                 int& ox, int& oy, int& oz) noexcept {
    if (!lm) return false;
    float best_h2 = 1e30f; bool found = false;
    for (int dy = dy_min; dy <= dy_max; ++dy)
        for (int dx = -horiz; dx <= horiz; ++dx)
            for (int dz = -horiz; dz <= horiz; ++dz) {
                if (lm_cat(lm, dx, dy, dz) != cat) continue;
                const float h2 = static_cast<float>(dx * dx + dz * dz);
                if (h2 < best_h2) { best_h2 = h2; ox = dx; oy = dy; oz = dz; found = true; }
            }
    return found;
}

// ACCESS · BUILD-TO-REACH decision (the TRIGGER): a COMMITTED target (wp.gather_block_cat) KNOWN 2..6
// blocks ABOVE that could not be struck in place → signal build-up toward it; the brain then drives
// access_build_up (pillar/stair). Fired ONLY here in an obtain executor with a seen cell — never on an
// exploration wander (that path never sets gather_block_cat / never calls this). Returns true iff armed.
inline bool try_build_to_reach(const WorldPlan& wp, const shm::RawPerception& p,
                               const shm::LocalMapPayload* lm, ObtainAct& a) noexcept {
    if (!lm || wp.gather_block_cat == 0u) return false;
    int ox = 0, oy = 0, oz = 0;
    if (!nearest_above_target(lm, wp.gather_block_cat, obtain::kBuildUpMin, obtain::kBuildUpMax,
                              obtain::kBuildHoriz, ox, oy, oz))
        return false;
    a.want_build_up  = true;
    a.build_target_y = static_cast<std::int32_t>(std::floor(p.py)) + oy;
    const float h = std::sqrt(static_cast<float>(ox * ox + oz * oz));
    a.build_dir_x  = (h > 0.001f) ? static_cast<float>(ox) / h : 0.f;
    a.build_dir_z  = (h > 0.001f) ? static_cast<float>(oz) / h : 0.f;
    a.action_value = arb::VAL_MINE;
    a.has_decision = true;
    std::snprintf(a.say, sizeof(a.say), "Building up to reach it (%d up)", oy);
    return true;
}

// Fan cell whose ray points closest to the world direction (dx,dy,dz) from the eye; false when the
// direction lies outside the current FOV fan (the caller defers — approach/look brings it in view).
inline bool fan_cell_toward(const shm::RawPerception& p, float dx, float dy, float dz,
                            int& row, int& col) noexcept {
    using RP = shm::RawPerception;
    const double horiz = std::sqrt(static_cast<double>(dx) * dx + static_cast<double>(dz) * dz);
    if (horiz < 1e-3 && std::fabs(dy) < 1e-3f) return false;
    const double des_yaw   = std::atan2(-static_cast<double>(dx), static_cast<double>(dz)) * 180.0 / kPi;
    const double des_pitch = -std::atan2(static_cast<double>(dy), horiz) * 180.0 / kPi;
    double yoff = des_yaw - static_cast<double>(p.yaw);
    while (yoff > 180.0)  yoff -= 360.0;                       // wrap to [-180, 180]
    while (yoff < -180.0) yoff += 360.0;
    const double poff = des_pitch - static_cast<double>(p.pitch);
    if (yoff < -RP::kVisHalfH || yoff > RP::kVisHalfH) return false;
    if (poff < -RP::kVisHalfV || poff > RP::kVisHalfV) return false;
    col = static_cast<int>((yoff / RP::kVisHalfH + 1.0) * (RP::kVisCols - 1) / 2.0 + 0.5);
    row = static_cast<int>((poff / RP::kVisHalfV + 1.0) * (RP::kVisRows - 1) / 2.0 + 0.5);
    if (col < 0) col = 0; else if (col >= RP::kVisCols) col = RP::kVisCols - 1;
    if (row < 0) row = 0; else if (row >= RP::kVisRows) row = RP::kVisRows - 1;
    return true;
}

// Is `cat` a cheap breakable obstructor under the agent's tooling? Leaves/plants always (hand-fast,
// usually no drop); dirt-family/sand/logs bare-hand; stone/ore ONLY with a usable pickaxe (tool-tier
// honest). Never water/lava/air/unknown — and never the target category itself (callers exclude it).
inline bool obstructor_breakable(std::uint8_t cat, bool pickaxe_ok) noexcept {
    switch (cat) {
        case bk::LEAVES: case bk::PLANT: case bk::SOLID: case bk::SAND: case bk::LOG: return true;
        case bk::STONE:  case bk::ORE:   return pickaxe_ok;
        default:                         return false;
    }
}

// The clearing sub-decision. Precondition (the call sites): no in-reach direct strike was possible
// this tick. If the target is KNOWN in the localmap within kObstructScan and the fan's first-hit
// toward it is a cheap breakable obstructor within reach → attack the OBSTRUCTOR (budget-bounded).
// An on-target first-hit at the exact toward-cell means the line is CLEAR (out of reach is a range
// problem → approach; never strike toward the target itself from here). Fills `a`, returns true.
inline bool try_clear_obstruction(const WorldPlan& wp, const shm::RawPerception& p,
                                  const shm::LocalMapPayload* lm, ObtainState& st,
                                  bool pickaxe_ok, float action_val, ObtainAct& a) noexcept {
    if (wp.gather_block_cat == 0u) return false;
    int ox = 0, oy = 0, oz = 0;
    if (!nearest_lm_target(lm, wp.gather_block_cat, obtain::kObstructScan, ox, oy, oz)) return false;
    // Budget: re-arm on a NEW target cell (WORLD coords — stable as the agent shifts); 0 = exhausted.
    const std::int32_t twx = static_cast<std::int32_t>(std::floor(p.px)) + ox;
    const std::int32_t twy = static_cast<std::int32_t>(std::floor(p.py)) + oy;
    const std::int32_t twz = static_cast<std::int32_t>(std::floor(p.pz)) + oz;
    if (twx != st.obstruct_tx || twy != st.obstruct_ty || twz != st.obstruct_tz) {
        st.obstruct_tx = twx; st.obstruct_ty = twy; st.obstruct_tz = twz;
        st.obstruct_ticks = obtain::kObstructTicks;
    }
    if (st.obstruct_ticks == 0u) return false;
    int row = 0, col = 0;                     // the fan ray toward the target (eye ≈ 1.6 above the feet)
    if (!fan_cell_toward(p, static_cast<float>(ox), static_cast<float>(oy) + 0.5f - 1.6f,
                         static_cast<float>(oz), row, col)) return false;
    using RP = shm::RawPerception;
    // 3×3 neighbourhood around the exact toward-cell (absorbs fan quantisation + eye-height error):
    // prefer the obstructor closest to the exact aim; skip on-target hits (never break the target).
    int br = -1, bc = -1; std::uint8_t bcat = 0u; int best_rank = 99;
    for (int r = row - 1; r <= row + 1; ++r)
        for (int c = col - 1; c <= col + 1; ++c) {
            if (r < 0 || r >= RP::kVisRows || c < 0 || c >= RP::kVisCols) continue;
            const auto& y = p.vision[r * RP::kVisCols + c];
            const std::uint8_t ycat = static_cast<std::uint8_t>(y.cat);
            if (ycat == wp.gather_block_cat) {
                if (r == row && c == col) return false;   // line of action CLEAR → approach, not attack
                continue;
            }
            if (y.dist > obtain::kReach) continue;
            if (!obstructor_breakable(ycat, pickaxe_ok)) continue;
            const int rank = (r > row ? r - row : row - r) + (c > col ? c - col : col - c);
            if (rank < best_rank) { best_rank = rank; br = r; bc = c; bcat = ycat; }
        }
    if (br < 0) return false;
    a.yaw   = p.yaw   + static_cast<float>(RP::kVisHalfH * (2.0 * bc / (RP::kVisCols - 1) - 1.0));
    a.pitch = p.pitch + static_cast<float>(RP::kVisHalfV * (2.0 * br / (RP::kVisRows - 1) - 1.0));
    a.attack       = 1u;
    a.has_move     = 0u;                      // clear in place (the swing needs a steady aim)
    if (pickaxe_ok && (bcat == bk::STONE || bcat == bk::ORE)) a.hold_slot = obtain::kHoldBestPickaxe;
    a.action_value = action_val;
    a.has_decision = true;
    --st.obstruct_ticks;
    std::snprintf(a.say, sizeof(a.say), "Clearing the way (cat %u) toward the target",
                  static_cast<unsigned>(bcat));
    return true;
}

// ── IN-PLACE MINE aim COMMITMENT (the spin fix) ─────────────────────────────────────────────────
// Commit a FIXED world target cell for an in-place mine and aim ABSOLUTELY at it (aim_to), held for a
// dwell — so the crosshair dwells on ONE block long enough for the client's break-progress to complete.
// Mirrors ExploreDrive's committed-waypoint dwell (kDetourDwell), reusing nearest_lm_target + aim_to.
//
// WHY: the previous path (perceived_block_in_reach's FOV-fan branch) re-picked the nearest on-target ray
// each tick and aimed RELATIVE to the live yaw (yaw = p.yaw + column_offset). When the agent is enclosed
// in the target category (mining stone to descend), the nearest fan column shifts as the agent turns, so
// the emitted yaw tracked-and-re-rotated the player yaw = a rotational limit cycle: the agent SPUN in
// place, break-progress reset every tick, the block never broke, pos froze (the live stall). Aiming at a
// fixed WORLD cell is yaw-independent — a stable fixed point — so the block breaks and the agent descends.
//
// Localmap-only (it needs geometry to name a stable world cell). Returns false when no world cell can be
// committed → the caller falls back to the FOV-relative aim (only the no-localmap case, honest).
inline bool mine_aim_locked(const shm::RawPerception& p, const shm::LocalMapPayload* lm,
                            std::uint8_t target_cat, ObtainState& st,
                            float& yaw, float& pitch) noexcept {
    const std::int32_t fx = static_cast<std::int32_t>(std::floor(p.px));
    const std::int32_t fy = static_cast<std::int32_t>(std::floor(p.py));
    const std::int32_t fz = static_cast<std::int32_t>(std::floor(p.pz));
    // (a) HOLD the current commitment while it is still a target cell within reach (the dwell).
    if (st.mine_aim_ticks > 0u && st.mine_tx != INT32_MIN) {
        const int dx = static_cast<int>(st.mine_tx - fx);
        const int dy = static_cast<int>(st.mine_ty - fy);
        const int dz = static_cast<int>(st.mine_tz - fz);
        const float d2 = static_cast<float>(dx * dx + dy * dy + dz * dz);
        if (d2 <= obtain::kReach * obtain::kReach && lm_cat(lm, dx, dy, dz) == target_cat) {
            aim_to(static_cast<float>(dx), static_cast<float>(dy), static_cast<float>(dz), yaw, pitch);
            --st.mine_aim_ticks;
            return true;
        }
        st.mine_aim_ticks = 0u; st.mine_tx = INT32_MIN;   // broken / walked off / out of reach → release
    }
    // (b) COMMIT the nearest seen target world cell within reach.
    int ox = 0, oy = 0, oz = 0;
    if (!nearest_lm_target(lm, target_cat, obtain::kReach, ox, oy, oz)) return false;
    if (static_cast<float>(ox * ox + oy * oy + oz * oz) > obtain::kReach * obtain::kReach) return false;
    st.mine_tx = fx + ox; st.mine_ty = fy + oy; st.mine_tz = fz + oz;
    st.mine_aim_ticks = obtain::kMineAimDwell;
    aim_to(static_cast<float>(ox), static_cast<float>(oy), static_cast<float>(oz), yaw, pitch);
    --st.mine_aim_ticks;
    return true;
}

} // namespace

ObtainAct obtain_execute(const WorldPlan& wp, const shm::RawPerception& p,
                         const shm::LocalMapPayload* lm, ObtainState& st,
                         const std::uint16_t* pickaxe_ids, int n_pick) noexcept {
    ObtainAct a{};
    if (st.commit_ticks > 0u) --st.commit_ticks;   // anti-thrash countdown (set when a descend is chosen)

    switch (wp.kind) {
        case Primitive::Craft: {
            // CRAFT is fire-and-forget over the SHM (the mod's tryCraftByResult picks the recipe + drives
            // the visible menu FSM). It SILENTLY no-ops when it cannot satisfy the recipe HERE — most often
            // a 3x3/needs-table recipe whose crafting_table cannot be placed (the agent boxed in a 1-wide
            // shaft: the mod's placeTableNear probes only the 4 horizontal neighbours of the feet, all
            // stone → no air-adjacent floor → no table → no-op). WITHOUT feedback this case re-emitted
            // craft_item every tick FOREVER (the operator-observed sterile loop). We VERIFY the craft by
            // the ONLY brain-visible signal — the result-item count delta — over a bounded window, and on a
            // timeout DEFER (cool down) so the explore/recovery drives relocate the agent to craftable
            // ground, then retry. Mirrors mine_aim_locked's commit/dwell + the night-arc verifier retry
            // (D-12 reuse). The mod already owns table placement, so we do NOT duplicate it brain-side.
            const std::uint16_t R = wp.result_item_id;
            const std::uint32_t have_now = inv_count_of(p, R);

            // POST-TIMEOUT COOL-DOWN: a prior craft of R did not land within the verify window → DEFER so
            // the deterministic explore/recovery drives move the agent out of the box, then re-arm below.
            if (st.craft_cool > 0u && st.craft_item == R) {
                --st.craft_cool;
                a.has_decision = false; return a;    // defer → relocate (breaks the sterile loop)
            }

            if (st.craft_item != R || st.craft_ticks == 0u) {
                // (re)COMMIT on a new target (or after a cool-down elapsed): snapshot the count + arm the
                // verify window. The delta of `have` from this snapshot is the craft's ground truth.
                st.craft_item  = R;
                st.craft_have0 = static_cast<std::uint16_t>(have_now > 0xFFFFu ? 0xFFFFu : have_now);
                st.craft_ticks = obtain::kCraftVerifyDwell;
                st.craft_cool  = 0u;
            } else if (have_now > st.craft_have0) {
                // SUCCESS — the count rose: the craft LANDED. Clear the commitment; the WorldGraph flips the
                // goal to Done (or re-plans the next batch) next tick. (Emitting once more is harmless — the
                // mod de-dupes per seq and skips while its FSM owns the menu.)
                st.craft_item = 0u; st.craft_ticks = 0u; st.craft_cool = 0u;
            } else {
                // still verifying (no delta yet) — count down; on elapse the craft is STUCK here.
                --st.craft_ticks;
                if (st.craft_ticks == 0u) {
                    st.craft_cool  = obtain::kCraftCooldown;   // cool down + relocate before retrying
                    a.has_decision = false; return a;          // defer this tick → explore/recovery relocates
                }
            }

            a.craft_item   = R;
            a.action_value = arb::VAL_MINE;          // a deliberate progress act
            a.has_decision = true;
            std::snprintf(a.say, sizeof(a.say), "Crafting item #%u", static_cast<unsigned>(R));
            return a;
        }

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
            // OBSTRUCTION CLEARING: the trunk is KNOWN in the localmap but the line of action is
            // blocked (canopy leaves) → break the cheap obstructor first — otherwise the approach
            // walks INTO the leaves and the agent never swings (the operator-observed wedge).
            if (try_clear_obstruction(wp, p, lm, st,
                                      mining_tool_state(p, pickaxe_ids, n_pick) == TOOL_OK,
                                      arb::VAL_CHOP, a))
                return a;
            // ACCESS · BUILD-TO-REACH: a committed raw KNOWN 2..6 above + line-blocked (a high log the
            // clear could not open) → build up to it. After clearing so canopy leaves are broken first.
            if (try_build_to_reach(wp, p, lm, a)) return a;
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

            // (1) the ore/stone is PERCEIVED within reach → mine it in place (hold the tier pickaxe).
            // COMMIT a fixed world cell + aim ABSOLUTELY at it (mine_aim_locked), so the crosshair dwells
            // on ONE block until it breaks — the old FOV-relative re-pick spun the agent in place when it
            // was enclosed in the target category (the live stall). Falls back to the FOV aim only when no
            // world cell can be committed (no localmap geometry).
            float yaw = 0.f, pitch = 0.f;
            if (wp.gather_block_cat != 0u &&
                (mine_aim_locked(p, lm, wp.gather_block_cat, st, yaw, pitch) ||
                 perceived_block_in_reach(p, lm, wp.gather_block_cat, yaw, pitch))) {
                a.yaw = yaw; a.pitch = pitch; a.attack = 1u; a.hold_slot = hold;
                a.action_value = arb::VAL_MINE; a.has_decision = true;
                std::snprintf(a.say, sizeof(a.say), "Mining the ore (tier %u)", static_cast<unsigned>(wp.tool_tier));
                return a;
            }

            // (1a) ACCESS · BUILD-TO-REACH (the TRIGGER): the ore is KNOWN 2..6 blocks ABOVE and could
            // not be struck in place (the in-reach strike failed) → BUILD UP to it (pillar/stair) instead
            // of tunnelling the ceiling or descending away — a goal-directed access branch (the live case:
            // an iron ore in the cave ceiling the agent cannot reach). The brain runs access_build_up.
            if (try_build_to_reach(wp, p, lm, a)) return a;

            // (1b) OBSTRUCTION CLEARING: the ore/stone is KNOWN nearby (localmap) but its line of
            // action is blocked (dirt/stone in front) → break the obstructor first, BEFORE falling
            // back to a fresh descend campaign (the known face is closer than a new staircase).
            // The pickaxe is TOOL_OK past the guard above, so stone obstructors are in-tier here.
            if (try_clear_obstruction(wp, p, lm, st, /*pickaxe_ok=*/true, arb::VAL_MINE, a))
                return a;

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
