// apps/voyager_agent/src/Recovery.cpp
// Foundation B1b — the RECOVERY maneuver toolkit. See Recovery.hpp.
//
// recovery_tick: diagnosis (NavResult) → category → cheapest-feasible maneuver → drive its tiny
// per-tick FSM into the command, escalating on a stall. Zero heap, noexcept (D-2/D-7). Honesty
// (D-13): we act ONLY on perceived localmap cells (LoS-culled, lit) and never mine/place/route
// THROUGH a known LAVA cell; Water is a medium we swim across toward the goal, not a trap.
#include "voyager/Recovery.hpp"

#include <cmath>

namespace phyriad::voyager {

namespace {

constexpr float kPi          = 3.14159265358979323846f;
constexpr float kProgressEps = 1.0f;   // net blocks of displacement that count as "making progress"
constexpr int   kStallTicks  = 40;     // ~2 s at 20 Hz of no progress on a maneuver → escalate
constexpr int   kJumpGapMax  = 4;      // a gap ≤ this is sprint-jumpable (else bridge)
// ── Closed-loop ASCEND tunables (pillar_up / BuildStair — STATE-gated, poll py; not a timed replay) ─
constexpr float kPillarPlaceClear = 0.5f;   // feet must have risen ≥ this above the GROUNDED base cell
                                            //   before a block is placed under them (the "jump window")
constexpr int   kAccessTargetGap  = 1;      // stop building when feet reach (target_y − this): high enough
                                            //   to strike the target in place (a block is broken from ≤ reach)

// MC convention: forward = (-sin(yaw), cos(yaw)) → yaw that faces a horizontal (dx,dz).
inline float yaw_facing(float dx, float dz) noexcept {
    return std::atan2(-dx, dz) * 180.0f / kPi;
}

// Drive a directed walk toward a unit horizontal direction (the mod auto-yaws under has_move;
// we set yaw too so the intent is explicit and survives a follow-up explicit-look tick).
inline void walk_dir(shm::RawCommand& o, const shm::RawPerception& p,
                     float ux, float uz, float dist) noexcept {
    o.has_move = 1u;
    o.walk     = 1u;
    o.move_x   = p.px + ux * dist;
    o.move_z   = p.pz + uz * dist;
    o.yaw      = yaw_facing(ux, uz);
}

inline bool has_pickaxe(const shm::RawPerception& p) noexcept {
    return (p.vitals.caps & shm::caps::PICKAXE) != 0;
}

inline int inv_n(const shm::RawPerception& p) noexcept {
    return p.inv_count > shm::RawPerception::kMaxInv
         ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
}

// Hotbar slot (0..8) of a tool to hold for mining; -1 if none in the first 9 inventory entries.
// Coarse (item::TOOL = pickaxe/axe/sword/shovel/hoe) — the same approximation the brain's existing
// hold_slot drive uses; the caps::PICKAXE gate above confirms a pickaxe actually exists.
inline int tool_slot(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    for (int i = 0; i < n && i < 9; ++i)
        if (p.inv[i].item_cat == shm::item::TOOL) return i;
    return -1;
}

// Count of placeable building blocks (cobble-family + wood-family) for pillar/bridge feasibility.
inline int placeable_blocks(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    int c = 0;
    for (int i = 0; i < n; ++i)
        if (p.inv[i].item_cat == shm::item::STONE || p.inv[i].item_cat == shm::item::WOOD)
            c += p.inv[i].count;
    return c;
}

// Hotbar slot (0..8) of the CHEAPEST placeable block to spend on scaffold/pillar/bridge: cobble-
// family (item::STONE) before planks/logs (item::WOOD) — the marginal-utility intent of INV-A
// ("dirt/cobble first"), computed honestly from the perceived slot-indexed hotbar without pulling
// in WorldGraph/ItemTable. Returns -1 if no placeable block sits in the hotbar. (inv[0..8] is
// slot-indexed, empties = item_id 0; count>0 is the has-a-block gate.)
inline int place_slot(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    const int hb = n < 9 ? n : 9;
    int stone_slot = -1, wood_slot = -1;
    for (int i = 0; i < hb; ++i) {
        if (p.inv[i].count == 0u) continue;
        if (p.inv[i].item_cat == shm::item::STONE && stone_slot < 0) stone_slot = i;
        else if (p.inv[i].item_cat == shm::item::WOOD && wood_slot < 0) wood_slot = i;
    }
    return stone_slot >= 0 ? stone_slot : wood_slot;
}

// item_id of the cheapest placeable block ANYWHERE in the perceived inventory (cobble before wood) —
// the fallback when no placeable sits in the hotbar: the mod's hold_item (0x10) path swaps it into the
// hand from the main pack. 0 if none owned.
inline std::uint16_t place_item_id(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    std::uint16_t wood_id = 0u;
    for (int i = 0; i < n; ++i) {
        if (p.inv[i].count == 0u) continue;
        if (p.inv[i].item_cat == shm::item::STONE && p.inv[i].item_id != 0u) return p.inv[i].item_id;
        if (p.inv[i].item_cat == shm::item::WOOD && p.inv[i].item_id != 0u && wood_id == 0u)
            wood_id = p.inv[i].item_id;
    }
    return wood_id;
}

// Hold a placeable block in hand for a Place: prefer the hotbar slot (0x80|slot); else swap the block
// in from anywhere by id (0x10 + hold_item). Returns true iff a placeable block was actually armed —
// the caller must NOT emit use=1 to place without this (an unheld/wrong item would drop nothing or
// mis-fire). This is the SELECTION the old pillar/scaffold placers were missing (use=1, no hold_slot
// ⇒ the client PLACE branch, gated on holdSlotReq>=0, never fired — the placement was structurally
// inert). Now honest: a block is selected before every access placement.
inline bool hold_place_block(shm::RawCommand& o, const shm::RawPerception& p) noexcept {
    const int s = place_slot(p);
    if (s >= 0) { o.hold_slot = static_cast<std::uint8_t>(0x80u | (s & 0x0F)); return true; }
    const std::uint16_t id = place_item_id(p);
    if (id != 0u) { o.hold_slot = 0x10u; o.hold_item = id; return true; }
    return false;
}

// Set hold_slot = (0x80 | slot) for a mining maneuver, when a tool is in the hotbar.
inline void hold_tool(shm::RawCommand& o, const shm::RawPerception& p) noexcept {
    const int s = tool_slot(p);
    if (s >= 0) o.hold_slot = static_cast<std::uint8_t>(0x80u | (s & 0x0F));
}

// ── localmap cell access (honesty: a cell outside the cube is UNKNOWN, never assumed) ──
inline std::uint8_t lm_cell(const shm::LocalMapPayload& m,
                            std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept {
    const int S = shm::localmap::kSide;
    const std::int32_t lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx < 0 || ly < 0 || lz < 0 || lx >= S || ly >= S || lz >= S) return 0u;  // UNKNOWN
    return m.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
}
inline std::uint8_t lm_cat(std::uint8_t c) noexcept {
    return static_cast<std::uint8_t>(c & shm::localmap::kCatMask);
}
inline bool lm_is_lava(const shm::LocalMapPayload& m,
                       std::int32_t x, std::int32_t y, std::int32_t z) noexcept {
    return lm_cat(lm_cell(m, x, y, z)) == shm::block::LAVA;
}

// A KNOWN solid cell (opaque support / wall) — the pillar ceiling gate + the stair foot-block gate.
// UNKNOWN(0) is NOT solid (honest: reveal it as we rise); AIR/WATER/LAVA/PLANT are not a cap either.
inline bool lm_is_solid(const shm::LocalMapPayload& m,
                        std::int32_t x, std::int32_t y, std::int32_t z) noexcept {
    if (lm_cell(m, x, y, z) == 0u) return false;   // UNKNOWN → not a known cap
    const std::uint8_t c = lm_cat(lm_cell(m, x, y, z));
    return c == shm::block::SOLID || c == shm::block::STONE || c == shm::block::ORE
        || c == shm::block::LOG   || c == shm::block::SAND  || c == shm::block::LEAVES
        || c == shm::block::OTHER;
}

// Pillar height needed to climb out of a pit: lip cell y − feet y (≥1). nr.block is the lip.
inline int pit_height(const NavResult& nr, const shm::RawPerception& p) noexcept {
    const int feet = static_cast<int>(std::floor(p.py));
    const int h    = nr.block_y - feet;
    return h < 1 ? 2 : h;   // default 2 when the lip cell is not informative
}

// A gap whose far edge is within sprint-jump range. NavResult carries no width field, so we treat
// SprintJump as the cheap first attempt and let escalation fall through to Bridge — but if the
// obstructing edge is clearly far (> kJumpGapMax along the goal line), skip straight to Bridge.
inline bool gap_jumpable(const NavResult& nr, const shm::RawPerception& p) noexcept {
    const float dx = static_cast<float>(nr.block_x) + 0.5f - p.px;
    const float dz = static_cast<float>(nr.block_z) + 0.5f - p.pz;
    const float d  = std::sqrt(dx * dx + dz * dz);
    return d <= static_cast<float>(kJumpGapMax) + 1.0f;
}

// ── FR-HONESTVISION v2: per-cell NUMERIC light (0..15), same index as cell[] (meaningful where
// cell != 0). The brain reasons on DARKNESS BY NUMBER — never the LLM frame, never X-ray. ──
inline std::uint8_t lm_light(const shm::LocalMapPayload& m,
                             std::int32_t wx, std::int32_t wy, std::int32_t wz) noexcept {
    const int S = shm::localmap::kSide;
    const std::int32_t lx = wx - m.origin_x, ly = wy - m.origin_y, lz = wz - m.origin_z;
    if (lx < 0 || ly < 0 || lz < 0 || lx >= S || ly >= S || lz >= S) return 0u;  // UNKNOWN → no light
    return m.light[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
}
inline bool lm_walkable(const shm::LocalMapPayload& m,
                        std::int32_t x, std::int32_t y, std::int32_t z) noexcept {
    return (lm_cell(m, x, y, z) & shm::localmap::kWalkable) != 0u;
}

// item_table_26.1.2.json index of "water_bucket" (SINGLE SOURCE — the mod fills inv[].item_id from
// the SAME canonical item table; "i": 1369). A water bucket is in the HOTBAR when any of the first
// 9 inventory slots holds it. The agent's own inventory is fully known (HUD) → no discern gate.
inline constexpr std::uint16_t kWaterBucketItemId = 1369u;
inline bool has_water_bucket(const shm::RawPerception& p) noexcept {
    const int n = inv_n(p);
    for (int i = 0; i < n && i < 9; ++i)
        if (p.inv[i].item_id == kWaterBucketItemId) return true;
    return false;
}

// Visible drop depth past the gap edge (nr.block_*): blocks DOWN to the first SEEN standable
// landing (a kWalkable cell). Returns -1 when no landing is confirmed within kMax — an UNKNOWN/
// occluded void → NEVER blind-drop into it (honesty). Lava anywhere in the column also aborts (-1).
// NB: a seen-air cell encodes as byte 0 (== UNKNOWN), so the ONLY honest "I can land there" signal
// is the mod-confirmed kWalkable bit (solid floor + head room) — we key on that, not on air.
inline int drop_below(const shm::LocalMapPayload& m, const NavResult& nr) noexcept {
    constexpr int kMax = 8;
    for (int d = 1; d <= kMax; ++d) {
        if (lm_is_lava(m, nr.block_x, nr.block_y - d, nr.block_z)) return -1;   // hazard in the column
        if (lm_walkable(m, nr.block_x, nr.block_y - d, nr.block_z)) return d;   // confirmed landing
    }
    return -1;   // no confirmed landing within reach → treat as long/unknown
}

// Dark-pit test: underground/roofed (can_see_sky == 0) AND a SEEN cell brighter than the agent's
// own light_level exists nearby (a cave mouth / sky shaft to head for). Early-outs above ground →
// zero cost on the surface. Honest: only SEEN cells (cell != 0) contribute their numeric light[].
inline bool dark_and_lit_dir(const shm::LocalMapPayload& m, const shm::RawPerception& p) noexcept {
    if (p.vitals.can_see_sky != 0) return false;
    const int here = p.vitals.light_level;
    const std::int32_t ax = static_cast<std::int32_t>(std::floor(p.px));
    const std::int32_t ay = static_cast<std::int32_t>(std::floor(p.py));
    const std::int32_t az = static_cast<std::int32_t>(std::floor(p.pz));
    for (int dy = -1; dy <= 3; ++dy)
        for (int dz = -6; dz <= 6; ++dz)
            for (int dx = -6; dx <= 6; ++dx) {
                const std::int32_t x = ax + dx, y = ay + dy, z = az + dz;
                if (lm_cell(m, x, y, z) == 0u) continue;                 // UNKNOWN → ignore
                if (static_cast<int>(lm_light(m, x, y, z)) > here) return true;
            }
    return false;
}

// Brightest horizontal CARDINAL direction from the perceived light[] cube — toward a cave mouth /
// the sky. Scans the 4 cardinals over up to R cells at eye level + 2 up; returns the unit (dx,dz)
// of the direction whose brightest SEEN cell is highest. Falls back to (gx,gz) when nothing seen is
// brighter (e.g. a uniformly dark, unseen surround) → still head goal-ward, never freeze.
struct Dir2 { float x, z; };
inline Dir2 brightest_dir(const shm::LocalMapPayload& m, const shm::RawPerception& p,
                          float gx, float gz) noexcept {
    static constexpr int dirx[4] = { 1, -1, 0, 0 };
    static constexpr int dirz[4] = { 0, 0, 1, -1 };
    const std::int32_t ax = static_cast<std::int32_t>(std::floor(p.px));
    const std::int32_t ay = static_cast<std::int32_t>(std::floor(p.py));
    const std::int32_t az = static_cast<std::int32_t>(std::floor(p.pz));
    constexpr int R = 6;
    int best = -1, best_light = 0;
    for (int d = 0; d < 4; ++d) {
        int acc = 0;
        for (int s = 1; s <= R; ++s)
            for (int uy = 0; uy <= 2; ++uy) {
                const std::int32_t x = ax + dirx[d] * s, y = ay + uy, z = az + dirz[d] * s;
                if (lm_cell(m, x, y, z) == 0u) continue;
                const int L = static_cast<int>(lm_light(m, x, y, z));
                if (L > acc) acc = L;
            }
        if (acc > best_light) { best_light = acc; best = d; }
    }
    if (best < 0) return { gx, gz };   // nothing brighter seen → goal-ward (never freeze)
    return { static_cast<float>(dirx[best]), static_cast<float>(dirz[best]) };
}

// ── Diagnosis → category → ordered feasible candidates; escalation indexes the list. ──
// Order encodes the handoff routing + arbitration (cheapest/most-direct first; escalate on stall).
// The advanced maneuvers are now REAL: descent (ControlledDrop/StaircaseDown/WaterBucketMLG) keys
// off goal_dy<0 over a Gap; Scaffold climbs a Wall you cannot dig; CobbleOverLava is selected when
// the HazardAhead cell is perceived LAVA; DigUpToLight fronts the Pit/Unreachable chains when the
// agent is underground+dark and a brighter localmap direction is in sight (the honest way out).
Maneuver select_maneuver(const NavResult& nr, const shm::RawPerception& p,
                         const shm::LocalMapPayload& map, std::uint8_t esc) noexcept {
    const bool mineable = nr.breakable && has_pickaxe(p);
    const int  blocks   = placeable_blocks(p);
    const bool darklit  = dark_and_lit_dir(map, p);   // underground + a brighter cell is in sight

    Maneuver opts[6];
    int n = 0;
    switch (nr.obstruction) {
        case Obstruction::Ledge:
            opts[n++] = Maneuver::StepUp;                                  // free
            break;
        case Obstruction::Wall:
            if (mineable)   opts[n++] = Maneuver::DigThrough;              // mine (the direct solve)
            if (blocks > 0) opts[n++] = Maneuver::Scaffold;               // can't dig → place-and-climb OVER
            opts[n++] = Maneuver::ReRoute;                                 // go around / re-plan
            break;
        case Obstruction::Pit: {
            const int needed = pit_height(nr, p);
            if (darklit && mineable) opts[n++] = Maneuver::DigUpToLight;   // dark pit → carve toward the light
            if (mineable)            opts[n++] = Maneuver::StaircaseOut;    // mine
            if (blocks >= needed)    opts[n++] = Maneuver::PillarOut;      // place
            if (nr.breakable)        opts[n++] = Maneuver::DigToOpening;   // dig (soft block, even bare-handed)
            opts[n++] = Maneuver::Backtrack;                              // retreat the way we came
            break;
        }
        case Obstruction::Gap:
            if (nr.goal_dy < 0) {
                // DESCENT — the goal is BELOW across a drop. Cheapest-safe first; never blind-drop
                // into an UNKNOWN void (drop_below confirms a SEEN landing or returns -1).
                const int depth = drop_below(map, nr);
                if (depth >= 1 && depth <= 3)              opts[n++] = Maneuver::ControlledDrop;  // free, ≤3 no damage
                else if (depth > 3 && has_water_bucket(p)) opts[n++] = Maneuver::WaterBucketMLG;  // long drop clutch
                if (mineable)                              opts[n++] = Maneuver::StaircaseDown;   // mine a controlled descent
                opts[n++] = Maneuver::ReRoute;
            } else {
                if (gap_jumpable(nr, p)) opts[n++] = Maneuver::SprintJump; // free (gap ≤ ~4)
                if (blocks > 0)          opts[n++] = Maneuver::Bridge;     // place
                opts[n++] = Maneuver::ReRoute;
            }
            break;
        case Obstruction::HazardAhead:
            // Bridge blocks OVER the hazard. When the obstructing cell is perceived LAVA, the
            // lava-specialised CobbleOverLava is named first (same safe place-over trajectory).
            if (blocks > 0 && lm_is_lava(map, nr.block_x, nr.block_y, nr.block_z))
                                     opts[n++] = Maneuver::CobbleOverLava;
            if (blocks > 0)          opts[n++] = Maneuver::Bridge;
            opts[n++] = Maneuver::ReRoute;
            break;
        case Obstruction::Water:
            opts[n++] = Maneuver::Swim;                                    // toward the goal, never escape
            break;
        case Obstruction::Unreachable:
        case Obstruction::None:
        default:
            if (darklit && mineable) opts[n++] = Maneuver::DigUpToLight;   // dark + trapped → toward the light
            opts[n++] = Maneuver::Backtrack;        // retreat to last-good (reverse the goal line)
            opts[n++] = Maneuver::ReRoute;          // sidestep + re-plan
            opts[n++] = Maneuver::FrontierExplore;  // push toward a goal beyond the localmap
            opts[n++] = Maneuver::AbandonGoal;      // mark unreachable (Foundation C) — last resort
            break;
    }
    if (n == 0) return Maneuver::ReRoute;           // safety net — never a blind spin
    int idx = static_cast<int>(esc);
    if (idx >= n) idx = n - 1;
    return opts[idx];
}

// ── Closed-loop ASCEND step drivers (STATE-gated on py — NOT a timed replay) ───────────────────────
// pillar_up: look straight down, jump, and place a block UNDER the feet ONLY when the feet have cleared
// the grounded base cell (poll py) AND we have not already placed at this standing level (one block per
// rise — the brain re-emits a fresh seq each tick, so it must de-dup, not rely on the client's per-seq
// place-dedup). Honest ABORT (returns false → the caller sidesteps / falls through): no placeable block
// owned, or a KNOWN solid ceiling caps the rise. Never a dead flail.
bool drive_pillar_step(const shm::RawPerception& p, const shm::LocalMapPayload& map,
                       RecoveryState& st, shm::RawCommand& out) noexcept {
    const int fx = static_cast<int>(std::floor(p.px));
    const int fz = static_cast<int>(std::floor(p.pz));
    const int lvl = static_cast<int>(std::floor(p.py + 0.001f));
    // Anchor the standing base while GROUNDED (or on first entry); the rise is measured against it.
    if (p.on_ground != 0u || st.pillar_stand == INT32_MIN) st.pillar_stand = lvl;
    // Ceiling honesty: a KNOWN solid directly above the head (stand+2) caps the tower → cannot rise.
    if (lm_is_solid(map, fx, st.pillar_stand + 2, fz)) return false;
    if (!hold_place_block(out, p)) return false;         // no placeable block → honest abort
    out.has_move = 0u;
    out.yaw   = p.yaw;                    // keep facing; the block drops straight under the feet
    out.pitch = 90.0f;                    // look straight down at the feet
    out.jump  = 1u;                       // rise
    const float clr = p.py - static_cast<float>(st.pillar_stand);   // feet clearance above the base
    if (clr >= kPillarPlaceClear && st.pillar_base != st.pillar_stand) {
        out.use = 1u;                     // feet cleared the base cell → place ONE block under them
        st.pillar_base = st.pillar_stand;
    } else {
        out.use = 0u;                     // still rising / already placed at this level → hold
    }
    return true;
}

// Choose (and COMMIT) a BuildStair cardinal: the cardinal nearest the goal direction whose foot-ahead
// cell is not a KNOWN solid/lava (room to step). Committed in st.build_dir so the stair does not
// flip-flop. Returns FALSE — HONEST "no horizontal room" — when every foot-level cardinal is a known
// solid/lava (the caller then aborts rather than placing a block uselessly into a wall).
bool choose_stair_dir(const shm::RawPerception& p, const shm::LocalMapPayload& map,
                      float gx, float gz, RecoveryState& st) noexcept {
    if (st.build_dir_x != 0 || st.build_dir_z != 0) return true;   // already committed
    const int fx = static_cast<int>(std::floor(p.px));
    const int fy = static_cast<int>(std::floor(p.py));
    const int fz = static_cast<int>(std::floor(p.pz));
    static constexpr int dx4[4] = { 1, -1, 0, 0 };
    static constexpr int dz4[4] = { 0, 0, 1, -1 };
    // rank cardinals by alignment with the goal direction (desc)
    int order[4] = { 0, 1, 2, 3 };
    float score[4];
    for (int d = 0; d < 4; ++d) score[d] = static_cast<float>(dx4[d]) * gx + static_cast<float>(dz4[d]) * gz;
    for (int a = 0; a < 4; ++a) for (int b = a + 1; b < 4; ++b)
        if (score[order[b]] > score[order[a]]) { const int t = order[a]; order[a] = order[b]; order[b] = t; }
    for (int oi = 0; oi < 4; ++oi) {
        const int d = order[oi];
        const int ax = fx + dx4[d], az = fz + dz4[d];
        if (lm_is_lava(map, ax, fy, az) || lm_is_solid(map, ax, fy, az)) continue;  // blocked at foot level
        st.build_dir_x = static_cast<std::int8_t>(dx4[d]);
        st.build_dir_z = static_cast<std::int8_t>(dz4[d]);
        return true;
    }
    return false;   // fully boxed at foot level → no room to stair (honest)
}

// BuildStair: place a block AHEAD at the feet level, then step up onto it (the client's collision-hop
// climbs it — LIVE-executable on the current mod, unlike a straight pillar which needs a mid-air place).
// 2-phase FSM (place ↔ step), mirroring Bridge/Scaffold. Honest ABORT (false): no placeable block, or
// no open horizontal cell to build the step into.
bool drive_stair_step(const shm::RawPerception& p, const shm::LocalMapPayload& map,
                      float gx, float gz, RecoveryState& st, shm::RawCommand& out) noexcept {
    if (!hold_place_block(out, p)) return false;         // no placeable block → honest abort
    if (!choose_stair_dir(p, map, gx, gz, st)) return false;  // no horizontal room → honest abort
    const float dxr = static_cast<float>(st.build_dir_x);
    const float dzr = static_cast<float>(st.build_dir_z);
    if (st.phase == 0u) {                                // PLACE the step block ahead at the feet level
        out.has_move = 0u;
        out.yaw   = yaw_facing(dxr, dzr);
        out.pitch = 55.0f;                               // look down-forward at the step's support face
        out.use   = 1u;
        st.phase  = 1u;
    } else {                                             // STEP forward + up onto the placed block
        walk_dir(out, p, dxr, dzr, 1.2f);
        out.jump = 1u;                                   // hint; the client also hops on horizontalCollision
        st.phase = 0u;
    }
    return true;
}

// ── Per-maneuver drivers (fill the command for this tick) ──────────────────────────────
void drive(Maneuver m, const NavResult& nr, const shm::RawPerception& p,
           const shm::LocalMapPayload& map, RecoveryState& st, shm::RawCommand& out) noexcept {
    const float gx = nr.goal_dir_x, gz = nr.goal_dir_z;   // unit horizontal toward the goal
    switch (m) {
        case Maneuver::None:                  // defensive (brain normally calls follow_step on a path)
            walk_dir(out, p, gx, gz, 2.0f);
            break;

        case Maneuver::StepUp:                // hop the 1-block lip in the goal direction
            walk_dir(out, p, gx, gz, 1.5f);
            out.jump = 1u;
            break;

        case Maneuver::SprintJump:            // leap the gap toward the goal (no sprint field → walk+jump)
            walk_dir(out, p, gx, gz, 3.0f);
            out.jump = 1u;
            break;

        case Maneuver::Swim:                  // a medium: swim TOWARD the goal (never toward escape), bob up
            walk_dir(out, p, gx, gz, 2.0f);
            out.jump = 1u;
            break;

        case Maneuver::StepDown:              // walk down the 1-block step toward the goal
        case Maneuver::ControlledDrop:        // walk off a small (≤3) drop toward the goal
            walk_dir(out, p, gx, gz, 1.5f);
            break;

        case Maneuver::StaircaseUp:           // mine the head block ahead + step up (repeat each tick)
        case Maneuver::StaircaseOut:
            if (!lm_is_lava(map, nr.block_x, nr.block_y, nr.block_z)) {   // honesty: never mine into lava
                hold_tool(out, p);
                out.attack = 1u;
                walk_dir(out, p, gx, gz, 1.5f);   // auto-face the block + push to step up as it breaks
                out.jump = 1u;
            } else {
                walk_dir(out, p, gz, -gx, 2.0f);  // lava lip → sidestep instead
            }
            break;

        case Maneuver::DigThrough:            // mine the wall toward the goal
        case Maneuver::DigToOpening:          // dig toward the nearest opening (goal-ward)
            if (!lm_is_lava(map, nr.block_x, nr.block_y, nr.block_z)) {
                hold_tool(out, p);            // (no-op if no tool — soft blocks dig bare-handed)
                out.attack = 1u;
                walk_dir(out, p, gx, gz, 1.5f);
            } else {
                walk_dir(out, p, gz, -gx, 2.0f);  // never dig into lava → sidestep
            }
            break;

        case Maneuver::PillarUp:              // CLOSED-LOOP tower up: look down, jump, STATE-gated place
        case Maneuver::PillarOut:            //   (poll py; place ONE block per rise; select a block first)
            if (!drive_pillar_step(p, map, st, out))
                walk_dir(out, p, gz, -gx, 2.0f);   // no placeable block / capped ceiling → sidestep (escalate)
            break;

        case Maneuver::BuildStair:            // place-stair to reach: place ahead at feet + step up (2-phase)
            if (!drive_stair_step(p, map, gx, gz, st, out))
                walk_dir(out, p, gz, -gx, 2.0f);   // no placeable block → sidestep (escalate)
            break;

        case Maneuver::Bridge:               // sneak-place a block forward over the gap, then step on
        case Maneuver::CobbleOverLava:       // lava-specialised bridge: identical safe place-over-then-step
            // No sneak field in the seam → 2-phase: place-forward (look down-forward, use) ↔ step.
            if (st.phase == 0u) {
                out.has_move = 0u;
                out.yaw      = yaw_facing(gx, gz);
                out.pitch    = 40.0f;        // aim at the gap/lava edge below-forward
                out.use      = 1u;           // place the bridge block (solid over the void/lava)
                st.phase     = 1u;
            } else {
                walk_dir(out, p, gx, gz, 1.0f);   // step onto the freshly placed block
                st.phase = 0u;
            }
            break;

        case Maneuver::Backtrack:            // retreat the way we came (away from the blocked frontier)
            walk_dir(out, p, -gx, -gz, 3.0f);
            break;

        case Maneuver::ReRoute:              // deliberate lateral sidestep (NOT a blind spin) → re-plan next tick
            walk_dir(out, p, gz, -gx, 3.0f);  // perpendicular to the goal line
            break;

        case Maneuver::FrontierExplore:      // goal beyond the localmap → push toward it (its edge)
            walk_dir(out, p, gx, gz, 4.0f);
            break;

        case Maneuver::AbandonGoal:          // mark the dead goal unreachable (Foundation C seam) + stop
            st.abandon   = true;
            st.abandon_x = nr.block_x;
            st.abandon_y = nr.block_y;
            st.abandon_z = nr.block_z;
            out.has_move = 0u;               // stand — the planner picks a new goal
            break;

        case Maneuver::StaircaseDown: {      // controlled diagonal descent: mine the step ahead, drop ≤1, repeat
            const int fx = static_cast<int>(std::floor(p.px));
            const int fy = static_cast<int>(std::floor(p.py));
            const int fz = static_cast<int>(std::floor(p.pz));
            const int sx = fx + (gx > 0.0f ? 1 : (gx < 0.0f ? -1 : 0));
            const int sz = fz + (gz > 0.0f ? 1 : (gz < 0.0f ? -1 : 0));
            const std::uint8_t fcell = lm_cell(map, sx, fy - 2, sz);
            const std::uint8_t fcat  = lm_cat(fcell);
            // Honesty: NEVER mine straight down over a void — require a SEEN solid floor under the
            // next step (cell two below it), and never carve into lava.
            const bool floor_solid = fcell != 0u && fcat != shm::block::AIR
                                  && fcat != shm::block::WATER && fcat != shm::block::LAVA;
            const bool step_lava   = lm_is_lava(map, sx, fy, sz) || lm_is_lava(map, sx, fy - 1, sz);
            if (!floor_solid || step_lava) {
                walk_dir(out, p, gz, -gx, 2.0f);   // no confirmed floor / lava → sidestep, let escalation reroute
            } else if (st.phase == 0u) {           // mine the floor block ahead so we can step down into it
                hold_tool(out, p);
                out.has_move = 0u;
                out.yaw      = yaw_facing(gx, gz);
                out.pitch    = 35.0f;              // look down-forward at the diagonal step
                out.attack   = 1u;
                st.phase     = 1u;
            } else {                               // step forward + down onto the carved step (drop ≤1)
                walk_dir(out, p, gx, gz, 1.0f);
                st.phase = 0u;
            }
            break;
        }

        case Maneuver::WaterBucketMLG:       // clutch a long drop: place water at the landing, descend, pick it up
            if (st.phase == 0u) {            // place water below into the drop column
                out.has_move = 0u;
                out.yaw      = yaw_facing(gx, gz);
                out.pitch    = 80.0f;        // look down at the landing column
                out.use      = 1u;           // place the water bucket
                st.phase     = 1u;
            } else if (st.phase == 1u) {     // step off into the water column (a safe descent — no fall damage)
                walk_dir(out, p, gx, gz, 1.0f);
                st.phase = 2u;
            } else {                         // at the bottom, pick the water back up (recover the bucket)
                out.has_move = 0u;
                out.pitch    = 80.0f;
                out.use      = 1u;
                st.phase     = 0u;
            }
            break;

        case Maneuver::Scaffold:             // climb a wall you cannot dig: place a block against it + step up
            if (st.phase == 0u) {            // brace a block at the wall base ahead and rise onto it
                out.has_move = 0u;
                out.yaw      = yaw_facing(gx, gz);
                out.pitch    = 30.0f;        // aim at the wall ahead to place against it
                out.use      = 1u;           // place the scaffold block
                out.jump     = 1u;           // rise as it places (step onto the new block)
                st.phase     = 1u;
            } else {                         // nudge into the wall to stand on the placed block, keep rising
                walk_dir(out, p, gx, gz, 0.8f);
                out.jump = 1u;
                st.phase = 0u;
            }
            break;

        case Maneuver::DigUpToLight: {       // dark-pit escape: mine a staircase UP toward higher localmap light[]
            const Dir2 dir = brightest_dir(map, p, gx, gz);
            const int tx = static_cast<int>(std::floor(p.px)) + (dir.x > 0.0f ? 1 : (dir.x < 0.0f ? -1 : 0));
            const int tz = static_cast<int>(std::floor(p.pz)) + (dir.z > 0.0f ? 1 : (dir.z < 0.0f ? -1 : 0));
            const int ty = static_cast<int>(std::floor(p.py)) + 1;   // the head-height block in the bright dir
            if (!lm_is_lava(map, tx, ty, tz)) {
                hold_tool(out, p);
                out.attack = 1u;                       // mine the block toward the light
                walk_dir(out, p, dir.x, dir.z, 1.5f);  // face + push toward the brighter direction
                out.jump = 1u;                         // step up as the stair carves (a staircase UP)
            } else {
                walk_dir(out, p, dir.z, -dir.x, 2.0f); // lava toward the light → sidestep around it
            }
            break;
        }

        // ── ClimbLadder — an HONEST STUB: the coarse localmap carries no ladder/vine category, so the
        // agent cannot perceive a ladder to climb (a future mod change adds the category). Named, never
        // driven; the safe fallback re-routes so it never strands the agent. ──
        case Maneuver::ClimbLadder:
        default:
            walk_dir(out, p, gz, -gx, 2.0f);
            break;
    }
}

} // namespace

const char* maneuver_name(Maneuver m) noexcept {
    switch (m) {
        case Maneuver::None:           return "none";
        case Maneuver::StepUp:         return "step_up";
        case Maneuver::SprintJump:     return "sprint_jump";
        case Maneuver::Swim:           return "swim";
        case Maneuver::ClimbLadder:    return "climb_ladder";
        case Maneuver::StaircaseUp:    return "staircase_up";
        case Maneuver::PillarUp:       return "pillar_up";
        case Maneuver::Scaffold:       return "scaffold";
        case Maneuver::BuildStair:     return "build_stair";
        case Maneuver::StepDown:       return "step_down";
        case Maneuver::StaircaseDown:  return "staircase_down";
        case Maneuver::ControlledDrop: return "controlled_drop";
        case Maneuver::WaterBucketMLG: return "water_bucket_mlg";
        case Maneuver::Bridge:         return "bridge";
        case Maneuver::CobbleOverLava: return "cobble_over_lava";
        case Maneuver::DigThrough:     return "dig_through";
        case Maneuver::StaircaseOut:   return "staircase_out";
        case Maneuver::PillarOut:      return "pillar_out";
        case Maneuver::DigToOpening:   return "dig_to_opening";
        case Maneuver::DigUpToLight:   return "dig_up_to_light";
        case Maneuver::Backtrack:      return "backtrack";
        case Maneuver::ReRoute:        return "re_route";
        case Maneuver::AbandonGoal:    return "abandon_goal";
        case Maneuver::FrontierExplore:return "frontier_explore";
        default:                       return "?";
    }
}

Maneuver recovery_tick(const NavResult& nr, const shm::RawPerception& perc,
                       const shm::LocalMapPayload& map, RecoveryState& st,
                       shm::RawCommand& out) noexcept {
    // Clear the locomotion intent for this tick (leave seq/say/craft to the caller).
    out.walk = 0u; out.jump = 0u; out.attack = 0u; out.use = 0u;
    out.has_move = 0u; out.hold_slot = 0u;
    st.abandon = false;   // one-shot: true only on the tick AbandonGoal fires

    // A path exists — recovery is not really needed; follow the step (defensive, the brain
    // normally calls follow_step here). Reset the recovery FSM so the next block starts fresh.
    if (nr.has_path) {
        st.active = Maneuver::None; st.active_obs = Obstruction::None;
        st.escalation = 0u; st.phase = 0u; st.cp_age = 0;
        drive(Maneuver::None, nr, perc, map, st, out);
        return Maneuver::None;
    }

    // Obstruction changed → fresh maneuver, reset escalation + the stall checkpoint.
    if (st.active_obs != nr.obstruction) {
        st.active_obs  = nr.obstruction;
        st.escalation  = 0u;
        st.phase       = 0u;
        st.cp_x = perc.px; st.cp_y = perc.py; st.cp_z = perc.pz; st.cp_age = 0;
    } else {
        // Same obstruction: measure progress vs the checkpoint; a stall escalates to the next option.
        ++st.cp_age;
        const float dx = perc.px - st.cp_x, dy = perc.py - st.cp_y, dz = perc.pz - st.cp_z;
        const float moved = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (moved > kProgressEps) {                       // progress → keep the current option, re-checkpoint
            st.cp_x = perc.px; st.cp_y = perc.py; st.cp_z = perc.pz; st.cp_age = 0;
        } else if (st.cp_age >= kStallTicks) {            // a real stall → escalate (cheapest → next)
            if (st.escalation < 255u) ++st.escalation;
            st.cp_x = perc.px; st.cp_y = perc.py; st.cp_z = perc.pz; st.cp_age = 0;
        }
    }

    const Maneuver m = select_maneuver(nr, perc, map, st.escalation);
    if (m != st.active) st.phase = 0u;   // a new maneuver restarts its sub-FSM
    st.active = m;
    drive(m, nr, perc, map, st, out);
    // AbandonGoal is the TERMINAL "mark unreachable → the caller re-plans" option. Make it a ONE-SHOT:
    // reset the escalation (+ re-arm the diagnosis checkpoint) so recovery does NOT keep re-selecting
    // this dead-stand every tick. While the agent stays wedged — obstruction stuck at Unreachable, so
    // the obstruction-change reset above never fires — a saturated escalation re-picked AbandonGoal
    // forever, and AbandonGoal drives has_move=0 with no locomotion: a PERMANENT freeze (the measured
    // MODE-A explore-leg freeze: driver=explore, has_move=0 for >1 h; a brain restart that zeroed this
    // RecoveryState un-froze it). Resetting here restarts the cheapest maneuver (Backtrack, a walk) on
    // the next tick, so a wedged agent keeps actively trying to walk out instead of standing dead. The
    // abandon SIGNAL (st.abandon + the marked cell) is unchanged — the caller still re-plans the goal.
    if (m == Maneuver::AbandonGoal) {
        st.escalation = 0u;
        st.active_obs = Obstruction::None;   // force a fresh diagnosis next tick
        st.cp_x = perc.px; st.cp_y = perc.py; st.cp_z = perc.pz; st.cp_age = 0;
    }
    return m;
}

// ── ACCESS · goal-directed BUILD-TO-REACH (the vertical-access branch; sibling of recovery_tick) ────
Maneuver access_build_up(std::int32_t target_y, float goal_dir_x, float goal_dir_z,
                         const shm::RawPerception& perc, const shm::LocalMapPayload& map,
                         RecoveryState& st, shm::RawCommand& out) noexcept {
    // Fresh per-tick locomotion intent (mirror recovery_tick; leave seq/say/craft to the caller).
    out.walk = 0u; out.jump = 0u; out.attack = 0u; out.use = 0u;
    out.has_move = 0u; out.hold_slot = 0u;
    st.abandon = false;

    // Already high enough to strike the target in place → done (the caller mines it, no more building).
    if (static_cast<int>(std::floor(perc.py)) >= target_y - kAccessTargetGap)
        return Maneuver::None;

    // GEOMETRY: a target roughly STRAIGHT UP → pillar_up; up-and-ASIDE (a real horizontal bearing) →
    // BuildStair toward it (also the LIVE-executable choice — a ground place + a collision-hop).
    const float gmag   = std::sqrt(goal_dir_x * goal_dir_x + goal_dir_z * goal_dir_z);
    Maneuver    chosen = (gmag < 0.35f) ? Maneuver::PillarUp : Maneuver::BuildStair;

    // A maneuver change restarts its sub-FSM (phase + committed stair dir + pillar rise anchors).
    if (st.active != chosen) {
        st.phase = 0u; st.build_dir_x = 0; st.build_dir_z = 0;
        st.pillar_stand = INT32_MIN; st.pillar_base = INT32_MIN;
        st.active = chosen;
    }
    bool ok = (chosen == Maneuver::BuildStair)
                  ? drive_stair_step(perc, map, goal_dir_x, goal_dir_z, st, out)
                  : drive_pillar_step(perc, map, st, out);
    if (ok) return chosen;

    // The preferred maneuver cannot proceed (pillar capped by a ceiling / no placeable block). Try the
    // OTHER once — a capped pillar can still stair sideways up. Both failing = no blocks → honest abort.
    const Maneuver alt = (chosen == Maneuver::BuildStair) ? Maneuver::PillarUp : Maneuver::BuildStair;
    st.active = alt; st.phase = 0u; st.build_dir_x = 0; st.build_dir_z = 0;
    st.pillar_stand = INT32_MIN; st.pillar_base = INT32_MIN;
    ok = (alt == Maneuver::BuildStair)
             ? drive_stair_step(perc, map, goal_dir_x, goal_dir_z, st, out)
             : drive_pillar_step(perc, map, st, out);
    return ok ? alt : Maneuver::None;   // both failed (no placeable block) → caller falls through (no dead stand)
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
