// apps/voyager_agent/src/ShmDataTap.cpp
// DataTap backend over the SHM grifo — the external brain's perception/action seam.
//
// Perception side: reads the latest RawPerception the brain pulled off the grifo and
// presents it to VoyagerPlannerLogic as the frozen PODs (PlayerState, ChatRingEvent
// observation, InventoryChunk, EntityChunk). The world ANALYSIS (find the nearest tree,
// describe the surroundings) lives here in C++ — the migration of the Java mod's
// buildObservation, so it hot-reloads with the brain.
//
// Action side: the planner translates each tool_call into a GameAction and calls
// emit_action (VoyagerPlannerLogic.cpp §4/§5). Here we turn that GameAction into a
// RawCommand the mod applies as real input — including the explore fallback when the
// LLM emits a degenerate move_to target (the LLM is poor at absolute coordinates).
//
// Captureless function pointers + a single ctx (ShmBrainCtx*); zero allocation (dogma 1+9).
#include <voyager/ShmDataTap.hpp>
#include <voyager/BlockTable.hpp>   // FR-PHYRIAGER-10: fine block identity for the digest

#include <cmath>
#include <cstdio>
#include <cstring>

namespace phyriad::voyager {

namespace {

constexpr double kPi = 3.14159265358979323846;

// FR-PHYRIAGER-10: the game's survival attack/break reach (~4.5 blocks). The chop-aim never
// strikes a block farther than this — honest, no superhuman range.
constexpr float kChopReach = 4.5f;

// Log/wood item category — the value the Java mod's itemCategory() assigns to logs/planks/
// wood/sticks. Sourced from the shared contract (shm::item::WOOD, == 1), NOT a magic number:
// the mod sends logs as category 1, so the chop expectation must key off 1 (cat 3 = TOOLS).
constexpr std::uint16_t kItemLog = shm::item::WOOD;

// ── Category → short label (for the observation string) ─────────────────────────
const char* block_label(std::uint8_t cat) noexcept {
    switch (cat) {
        case shm::block::AIR:    return "air";
        case shm::block::SOLID:  return "solid";
        case shm::block::LOG:    return "wood";
        case shm::block::LEAVES: return "leaves";
        case shm::block::WATER:  return "water";
        case shm::block::LAVA:   return "lava";
        case shm::block::ORE:    return "ore";
        case shm::block::SAND:   return "sand";
        case shm::block::PLANT:  return "plant";
        case shm::block::STONE:  return "stone";
        default:                 return "other";
    }
}

const char* ent_label(std::uint16_t cat) noexcept {
    switch (cat) {
        case shm::ent::PASSIVE: return "animal";
        case shm::ent::HOSTILE: return "hostile";
        case shm::ent::CREEPER: return "creeper";
        case shm::ent::PLAYER:  return "player";
        case shm::ent::ITEM:    return "item";
        case shm::ent::WATER:   return "watermob";
        default:                return "?";
    }
}

// Aim the command's camera at a world point from the player's current position.
void aim_at(ShmBrainCtx* c, float wx, float wy, float wz) noexcept {
    if (!c->have_perception) return;
    const double dx = static_cast<double>(wx) - c->perception.px;
    const double dy = static_cast<double>(wy) - c->perception.py;
    const double dz = static_cast<double>(wz) - c->perception.pz;
    const double horiz = std::sqrt(dx * dx + dz * dz);
    // Minecraft yaw: 0 = +Z (south), increasing clockwise; pitch: + = down.
    c->command.yaw   = static_cast<float>(std::atan2(-dx, dz) * 180.0 / kPi);
    c->command.pitch = static_cast<float>(-std::atan2(dy, horiz) * 180.0 / kPi);
}

} // anonymous namespace (chop-aim helpers below are public — declared in the header)

// ── FR-PHYRIAGER-10: CHOP-AIM ──────────────────────────────────────────────────────
bool pick_chop_ray(const shm::RawPerception& p, std::uint8_t target_cat,
                   std::uint16_t target_block_id, float max_reach,
                   int* out_row, int* out_col, float* out_dist) noexcept {
    using RP = shm::RawPerception;
    const int COLS = RP::kVisCols, ROWS = RP::kVisRows;
    int   bestR = -1, bestC = -1; float bestD = 1e9f; bool best_id_match = false;
    for (int r = 0; r < ROWS; ++r) {
        for (int col = 0; col < COLS; ++col) {
            const auto& y = p.vision[r * COLS + col];
            if (static_cast<std::uint8_t>(y.cat) != target_cat) continue;   // only ON-TARGET rays
            if (y.dist > max_reach) continue;                               // honest reach gate
            const bool id_match = (target_block_id != 0u && y.block_id == target_block_id);
            // Prefer an exact fine-identity match; otherwise the closest on-target ray.
            const bool better = (id_match && !best_id_match)
                             || (id_match == best_id_match && y.dist < bestD);
            if (better) { bestR = r; bestC = col; bestD = y.dist; best_id_match = id_match; }
        }
    }
    if (bestR < 0) return false;
    if (out_row)  *out_row  = bestR;
    if (out_col)  *out_col  = bestC;
    if (out_dist) *out_dist = bestD;
    return true;
}

void aim_at_ray(ShmBrainCtx* c, int row, int col) noexcept {
    if (!c->have_perception) return;
    using RP = shm::RawPerception;
    const int COLS = RP::kVisCols, ROWS = RP::kVisRows;
    const shm::RawPerception& p = c->perception;
    // EXACT inverse of the fan-cast grid offset (mirrors update_seen_resource / the mod's cast):
    //   col 0 = -kVisHalfH (left), col COLS-1 = +kVisHalfH (right);
    //   row 0 = -kVisHalfV (up),   row ROWS-1 = +kVisHalfV (down, +pitch).
    c->command.yaw   = p.yaw   + static_cast<float>(RP::kVisHalfH * (2.0 * col / (COLS - 1) - 1.0));
    c->command.pitch = p.pitch + static_cast<float>(RP::kVisHalfV * (2.0 * row / (ROWS - 1) - 1.0));
}

namespace {

// ── Drop-collect preemption tuning (auditor findings a/b/c; named, honest, D-4 caps) ──
constexpr float kDropBandMin2 = 2.25f;   // (1.5 m)^2 dead-band: closer = MC auto-pickup range
constexpr float kDropBandMax2 = 64.0f;   // (8 m)^2: farthest a walk-collect pre-empt is worthwhile
constexpr float kDropMaxDy    = 2.0f;    // |Δy| gate: a drop up the canopy / down a cliff is NOT
                                         //           walk-collectable — never hijack locomotion for it
constexpr std::uint64_t kDropGiveUpTicks  = 100u;  // absolute hijack ceiling for one drop
constexpr std::uint64_t kDropStallTicks   = 40u;   // give up if the distance stops decreasing this long
constexpr std::uint64_t kDropBlacklistTtl = 600u;  // how long a given-up drop stays blacklisted
constexpr float kDropMatchR2  = 2.25f;   // (1.5 m)^2: same-drop / blacklist-hit match radius (world XZ)
constexpr float kDropProgEps2 = 0.25f;   // (0.5 m)^2: min squared-dist improvement counted as progress

// Blacklist a drop's WORLD position into the fixed ring: reuse a free/expired slot, else evict the
// oldest. Zero allocation (dogma 1+9) — a tiny fixed array, no growth.
void blacklist_drop(ShmBrainCtx::DropCollectState& ds, float wx, float wz,
                    std::uint64_t expiry) noexcept {
    using DS = ShmBrainCtx::DropCollectState;
    int slot = 0; std::uint64_t oldest = ~0ull;
    for (int i = 0; i < DS::kBlacklistN; ++i) {
        if (!ds.blacklist[i].used) { slot = i; break; }                       // prefer a free slot
        if (ds.blacklist[i].expiry < oldest) { oldest = ds.blacklist[i].expiry; slot = i; }
    }
    ds.blacklist[slot] = DS::Entry{ true, wx, wz, expiry };
}

// ── DataTap function-pointer implementations ────────────────────────────────────

bool shm_read_player_state(void* ctx, PlayerState* out) noexcept {
    auto* c = static_cast<ShmBrainCtx*>(ctx);
    if (!c || !out || !c->have_perception) return false;
    const shm::RawPerception& p = c->perception;

    out->pos_x   = p.px;
    out->pos_y   = p.py;
    out->pos_z   = p.pz;
    out->health  = p.health;
    out->hunger  = static_cast<float>(p.food);
    out->biome_id = 0u;                       // brain has the biome NAME (in the observation)
    out->world_time = static_cast<int64_t>(p.game_tick % 24000ull);
    out->game_tick  = p.game_tick;

    // Compact inventory summary (top non-empty stacks) for the prompt.
    int n = 0;
    out->inventory_summary[0] = '\0';
    for (int i = 0; i < shm::RawPerception::kMaxInv && n < 56; ++i) {
        if (p.inv[i].count == 0u) continue;
        n += std::snprintf(out->inventory_summary + n,
                           sizeof(out->inventory_summary) - static_cast<size_t>(n),
                           "%s#%u:%u", (n ? "," : ""),
                           static_cast<unsigned>(p.inv[i].item_cat),
                           static_cast<unsigned>(p.inv[i].count));
        if (n >= static_cast<int>(sizeof(out->inventory_summary)) - 1) break;
    }
    return true;
}

uint32_t shm_drain_chat(void* ctx, ChatRingEvent* out, uint32_t cap) noexcept {
    auto* c = static_cast<ShmBrainCtx*>(ctx);
    if (!c || !out || cap == 0u || !c->have_perception) return 0u;

    // One ENV event carrying the analysed surroundings (the migrated observation).
    ChatRingEvent& e = out[0];
    std::memset(&e, 0, sizeof(e));
    e.tick = c->perception.game_tick;
    std::strncpy(e.sender, "ENV", sizeof(e.sender) - 1u);
    e.sender_len = 3u;
    build_observation_from_raw(c->perception, e.message, sizeof(e.message));
    // Active-vision memory: surface a recently seen resource position (the head may have
    // turned away) so the planner knows it is still there.  Only shown during a gathering
    // phase (gather_block_cat != 0) so crafting turns are not polluted with stale memory.
    if (c->has_seen_resource && c->gather_block_cat != 0u) {
        const std::size_t lw = std::strlen(e.message);
        const float ddx = c->seen_resource_x - c->perception.px, ddz = c->seen_resource_z - c->perception.pz;
        if (lw < sizeof(e.message))
            std::snprintf(e.message + lw, sizeof(e.message) - lw, " remember@%.0f",
                          std::sqrt(static_cast<double>(ddx * ddx + ddz * ddz)));
    }
    // Append the shared-blackboard awareness (goal + any reflex threat + last verifier
    // outcome) — holonic coordination: the planner reads what the other holons posted.
    if (c->bb) {
        const std::size_t len = std::strlen(e.message);
        if (len < sizeof(e.message)) {
            std::snprintf(e.message + len, sizeof(e.message) - len, " | goal:%s%s%s",
                          c->bb->goal,
                          (c->bb->threat != Threat::None) ? " threat:" : "",
                          (c->bb->threat != Threat::None) ? threat_name(c->bb->threat) : "");
        }
        // FR-PHYRIAGER-1: surface the last verifier outcome so the LLM reasons over results.
        if (c->bb->last_outcome[0] != '\0') {
            const std::size_t len2 = std::strlen(e.message);
            if (len2 < sizeof(e.message))
                std::snprintf(e.message + len2, sizeof(e.message) - len2,
                              " last:%s", c->bb->last_outcome);
        }
    }
    // FR-PHYRIAGER-4: append the cortex digest (peril / boxed-in state) so the LLM
    // planner knows the spatial context without reading the full perception.
    if (c->cortex_digest[0] != '\0') {
        const std::size_t lc = std::strlen(e.message);
        if (lc < sizeof(e.message))
            std::snprintf(e.message + lc, sizeof(e.message) - lc, " %s", c->cortex_digest);
    }
    // FR-PHYRIAGER-10: FINE block identity — name the nearest discerned block (block_id != 0,
    // i.e. within visual acuity) so the planner can reason over specific blocks (e.g. seek
    // "diamond_ore"). Honest: only what the fan actually saw + named in the shared block table.
    if (c->block_table) {
        using RP = shm::RawPerception;
        std::uint16_t nearestId = 0u; float nearestD = 1e9f;
        for (int i = 0; i < RP::kVisRays; ++i) {
            const auto& y = c->perception.vision[i];
            if (y.block_id != 0u && y.dist < nearestD) { nearestD = y.dist; nearestId = y.block_id; }
        }
        if (nearestId != 0u) {
            const char* nm = c->block_table->block_name(nearestId);
            if (nm && nm[0]) {
                const std::size_t lb = std::strlen(e.message);
                if (lb < sizeof(e.message))
                    std::snprintf(e.message + lb, sizeof(e.message) - lb,
                                  " see:%s@%.0f", nm, static_cast<double>(nearestD));
            }
        }
    }
    // Diagnostic: show exactly what the agent perceives each plan (pos + observation),
    // so we can tell whether it navigates by perception or invents coordinates.
    std::fprintf(stderr, "[shm] pos=(%.0f,%.0f,%.0f) obs: %s\n",
                 static_cast<double>(c->perception.px),
                 static_cast<double>(c->perception.py),
                 static_cast<double>(c->perception.pz), e.message);
    return 1u;
}

bool shm_assemble_inventory(void* ctx, InventoryChunk chunks[3]) noexcept {
    auto* c = static_cast<ShmBrainCtx*>(ctx);
    if (!c || !chunks || !c->have_perception) return false;
    const shm::RawPerception& p = c->perception;
    const uint32_t seq = static_cast<uint32_t>(p.game_tick & 0xFFFFFFFFull);

    for (int ch = 0; ch < 3; ++ch) {
        InventoryChunk& k = chunks[ch];
        std::memset(&k, 0, sizeof(k));
        k.chunk_index = static_cast<uint8_t>(ch);
        k.chunk_count = 3u;
        k.sequence    = seq;
        for (int s = 0; s < 12; ++s) {
            const int flat = ch * 12 + s;          // 0..35 inventory slot
            if (flat >= shm::RawPerception::kMaxInv) break;
            k.item_id[s] = static_cast<uint8_t>(p.inv[flat].item_cat & 0xFFu);
            k.count[s]   = static_cast<uint8_t>(p.inv[flat].count > 255u ? 255u : p.inv[flat].count);
        }
    }
    return true;
}

uint32_t shm_assemble_entities(void* ctx, EntityChunk chunks[4]) noexcept {
    auto* c = static_cast<ShmBrainCtx*>(ctx);
    if (!c || !chunks || !c->have_perception) return 0u;
    const shm::RawPerception& p = c->perception;
    const uint32_t seq = static_cast<uint32_t>(p.game_tick & 0xFFFFFFFFull);

    const int total = p.entity_count > shm::RawPerception::kMaxEnt
                          ? shm::RawPerception::kMaxEnt
                          : static_cast<int>(p.entity_count);
    const int nchunks = (total + 3) / 4;           // ceil(total/4)

    for (int ch = 0; ch < nchunks && ch < 4; ++ch) {
        EntityChunk& k = chunks[ch];
        std::memset(&k, 0, sizeof(k));
        k.chunk_index = static_cast<uint8_t>(ch);
        k.sequence    = seq;
        int cnt = 0;
        for (int s = 0; s < 4; ++s) {
            const int flat = ch * 4 + s;
            if (flat >= total) break;
            const auto& src = p.entities[flat];
            k.entries[s].x = p.px + src.dx;        // relative → absolute world coords
            k.entries[s].y = p.py + src.dy;
            k.entries[s].z = p.pz + src.dz;
            k.entries[s].entity_type = src.cat;
            k.entries[s].health_pct  = 100u;   // honest: a player cannot see a mob's health bar
            ++cnt;
        }
        k.entity_count = static_cast<uint8_t>(cnt);
    }
    return static_cast<uint32_t>(nchunks < 4 ? nchunks : 4);
}

bool shm_emit_action(void* ctx, const GameAction* act) noexcept {
    auto* c = static_cast<ShmBrainCtx*>(ctx);
    if (!c || !act) return false;

    // Reset craft ids so a non-craft command never carries a stale recipe: the legacy enum
    // (FR-PHYRIAGER-2) AND the FR-PHYRIAGER-11 craft-by-result id (else a prior tick's craft re-fires).
    c->command.craft      = 0u;
    c->command.craft_item = 0u;
    c->command.smelt_item = 0u;   // FR-SMELT: clear so a non-smelt command carries no stale smelt id.
    // FR-PHYRIAGER-10: clear the chop-aim block_id; the chop branch re-sets it when striking.
    c->aim_block_id = 0u;

    // PRIORITY (brain-owned gather loop): if a dropped item is within reach, walk onto it to
    // collect it BEFORE whatever the LLM chose. A broken log lands ~2-3 m away and auto-pickup
    // only reaches ~1.5 m; the LLM interleaves break_block (stationary) with move, so the agent
    // mines in place and never reaches the drop. Pre-empting here closes the chop→collect loop.
    // (The reflex arbiter can still override this — life > goal.)
    //
    // HARDENED (auditor findings a/b/c):
    //   FIX 1 — VERTICAL gate: a drop up the canopy or down a cliff (|Δy| > kDropMaxDy) is NOT
    //           walk-collectable, so never hijack for it (the old 2D-only band orbited forever).
    //   FIX 2 — COMMITMENT + give-up: commit to ONE drop (by stable world pos); if we cannot close
    //           on it (no progress for kDropStallTicks, or kDropGiveUpTicks elapsed), BLACKLIST it
    //           and release locomotion so the LLM/gather loop resumes — ends the permanent hijack
    //           and the dead-band jitter on an unreachable/blocked drop.
    //   FIX 4 — preserve the verifier's InvCategoryDelta expectation during an active gather so the
    //           chop-verify loop is not thrashed (old code zeroed `want` → bb.expectation=None).
    //   FIX 3 (mid-strike suppression) DELIBERATELY NOT DONE: a blanket "don't pre-empt while the
    //           prior tick was striking (attack=1,has_move=0)" would defeat the chop→collect loop
    //           itself — the drop we must collect is EXACTLY the one a stationary chop just made.
    //           FIX 2's give-up already de-thrashes the pathological case (a strike that yields a
    //           drop it cannot reach now blacklists after non-progress), so a heuristic here would
    //           add risk with no clean win. Left honest rather than guessed.
    if (c->have_perception) {
        using RP = shm::RawPerception;
        auto& ds = c->drop_collect;
        const std::uint64_t now = c->perception.game_tick;

        // Expire any blacklist entries whose TTL has lapsed.
        for (auto& b : ds.blacklist)
            if (b.used && now >= b.expiry) b.used = false;

        // Nearest ITEM drop that is IN-BAND (1.5–8 m), vertically reachable, and not blacklisted.
        int bestI = -1; float bestD = 1e9f;
        const int ec = c->perception.entity_count > RP::kMaxEnt
                     ? RP::kMaxEnt : static_cast<int>(c->perception.entity_count);
        for (int i = 0; i < ec; ++i) {
            const auto& e = c->perception.entities[i];
            if (e.cat != static_cast<std::uint8_t>(shm::ent::ITEM)) continue;
            if (std::fabs(e.dy) > kDropMaxDy) continue;                     // FIX 1: vertical gate
            const float d = e.dx * e.dx + e.dz * e.dz;
            if (d <= kDropBandMin2 || d >= kDropBandMax2) continue;         // in the 1.5–8 m band
            const float wx = c->perception.px + e.dx, wz = c->perception.pz + e.dz;
            bool blacklisted = false;                                       // FIX 2: skip given-up drops
            for (const auto& b : ds.blacklist)
                if (b.used) {
                    const float bx = wx - b.wx, bz = wz - b.wz;
                    if (bx * bx + bz * bz <= kDropMatchR2) { blacklisted = true; break; }
                }
            if (blacklisted) continue;
            if (d < bestD) { bestD = d; bestI = i; }
        }

        bool preempt = false; float wx = 0.0f, wz = 0.0f;
        if (bestI >= 0) {
            const auto& e = c->perception.entities[bestI];
            wx = c->perception.px + e.dx; wz = c->perception.pz + e.dz;
            // Same drop we were already chasing? Match by stable world position (the agent moves,
            // so a relative snapshot would drift — world XZ does not).
            const float mx = wx - ds.tgt_wx, mz = wz - ds.tgt_wz;
            const bool same = ds.committed && (mx * mx + mz * mz) <= kDropMatchR2;
            if (!same) {                                    // FIX 2: fresh commitment to this drop
                ds.committed = true; ds.tgt_wx = wx; ds.tgt_wz = wz;
                ds.first_tick = now; ds.best_d2 = bestD; ds.progress_tick = now;
                preempt = true;
            } else {
                if (bestD + kDropProgEps2 < ds.best_d2) {   // measurably closer → real progress
                    ds.best_d2 = bestD; ds.progress_tick = now;
                }
                const bool timed_out = (now - ds.first_tick)    >= kDropGiveUpTicks;
                const bool stalled   = (now - ds.progress_tick) >= kDropStallTicks;
                if (timed_out || stalled) {                 // FIX 2: give up → blacklist + release
                    blacklist_drop(ds, ds.tgt_wx, ds.tgt_wz, now + kDropBlacklistTtl);
                    ds.committed = false;
                    preempt = false;                        // fall through to the LLM/gather logic
                } else {
                    preempt = true;
                }
            }
        } else {
            ds.committed = false;    // nothing collectable (drop gone/collected) → release cleanly
        }

        if (preempt) {
            c->command.move_x   = wx;
            c->command.move_z   = wz;
            c->command.has_move = 1u;
            c->command.attack   = 0u;
            c->command.use      = 0u;
            c->action_value     = arb::VAL_GOTO_WOOD;
            // FIX 4: during an active gather, KEEP the InvCategoryDelta expectation so the verifier
            // stays in "wait:collecting" (VerifierHolon.cpp:187) until the pickup lands the item —
            // zeroing it (old code) dropped bb.expectation to None and thrashed the chop-verify loop.
            if (c->gather_block_cat != 0u)
                c->want = { ExpectKind::InvCategoryDelta, c->gather_item_cat, 1.0f, 0.0f, 0.0f };
            else
                c->want = Expectation{};   // pure navigation onto a stray drop (not gathering)
            std::snprintf(c->command.say, sizeof(c->command.say), "Collecting drop ~%.0fm",
                          std::sqrt(static_cast<double>(bestD)));
            ++c->command.seq;
            c->command_dirty = true;
            return true;
        }
    }

    // Brain-owned locomotion during ANY gathering phase (FR-PHYRIAGER-3): the LLM picks
    // low-level actions incoherently (e.g. break_block on a random block in place, which parks
    // the agent and also has has_move=0, suppressing the stuck/dig reflex).  When gather_block_cat
    // is set the brain drives the gather loop itself via the move_to path (approach sighted
    // resource → attack; else explore).  The reflex digs out of wedges, the verifier re-acquires
    // on fruitless attempts.  The LLM still owns high-level acts the brain can't decide (craft).
    int kind = act->action_kind;
    if (c->have_perception && c->gather_block_cat != 0u && kind == kActionBreakBlock)
        kind = kActionMoveTo;   // mining a random block in place parks the agent — gather instead

    switch (kind) {
        case kActionMoveTo: {
            // arg_f = {dest_x, dest_y, dest_z}. qwen3 is poor at absolute exploration
            // coords — it anchors on the position it sees and picks a target ~where it
            // already is, so the agent never travels. Policy: if a LOG is in view, trust
            // the LLM target (it navigates to wood@ correctly, verified); otherwise the
            // brain drives a COMMITTED explore leg — a 60-block waypoint in a rotating
            // heading, held until reached, so the agent actually crosses the terrain.
            bool chopping = false;
            if (c->has_seen_resource && c->gather_block_cat != 0u) {
                // FR-PHYRIAGER-10: aim at the RIGHT block. The old code reconstructed a world
                // point at eye height and aimed there — which pointed at the LEAVES above the
                // trunk ("ahead:5(leaves)" → FAIL:no-drop in a loop). Instead, scan the fan for
                // the closest ON-TARGET ray (cat == gather_block_cat) WITHIN attack reach and
                // aim straight down it. A leaves ray is never chosen when a LOG ray is in reach.
                // If no on-target ray is in reach → approach (don't strike the air).
                const float dwx = c->seen_resource_x - c->perception.px;
                const float dwz = c->seen_resource_z - c->perception.pz;
                c->has_explore = false;
                int chopR = -1, chopC = -1; float chopD = 0.0f;
                const bool in_reach = c->have_perception
                    && pick_chop_ray(c->perception, c->gather_block_cat, c->gather_block_id,
                                     kChopReach, &chopR, &chopC, &chopD);
                if (in_reach) {
                    aim_at_ray(c, chopR, chopC);            // point straight down the target ray
                    c->aim_block_id     = c->perception.vision[chopR * shm::RawPerception::kVisCols + chopC].block_id;
                    c->command.has_move = 0u;
                    c->command.attack   = 1u;   // chop or mine the block
                    c->command.use      = 0u;
                    chopping = true;
                    c->action_value = arb::VAL_CHOP;
                    // FR-PHYRIAGER-1: expect the item produced by this block to rise by ≥1.
                    // gather_item_cat is the single-source item category from gather_for_progress.
                    c->want = { ExpectKind::InvCategoryDelta,
                                c->gather_item_cat, 1.0f, 0.0f, 0.0f };
                    const char* verb = (c->gather_block_cat == shm::block::LOG)
                                       ? "Chopping the tree!" : "Mining stone!";
                    std::snprintf(c->command.say, sizeof(c->command.say), "%s (%.1fm)",
                                  verb, static_cast<double>(chopD));
                } else {
                    c->aim_block_id   = 0u;
                    c->command.move_x = c->seen_resource_x;
                    c->command.move_z = c->seen_resource_z;
                    c->action_value = arb::VAL_GOTO_WOOD;   // same urgency for any approach
                    // Navigating toward the resource — no inventory change expected yet.
                    c->want = Expectation{};
                    std::snprintf(c->command.say, sizeof(c->command.say), "Heading to resource ~%.0fm",
                                  std::sqrt(static_cast<double>(dwx * dwx + dwz * dwz)));
                }
            } else if (c->have_perception) {
                // FR-PHYRIAGER-4 cortex-guided exploration: use the perception cortex's
                // best_heading (routes around peril toward the goal) to pick the explore
                // waypoint. Falls back to the fan-based open-column heuristic when the cortex
                // has no heading yet (all zeros = hold, which never happens after first ingest).
                using RP = shm::RawPerception;
                const auto& p = c->perception;
                const int COLS = RP::kVisCols, midR = RP::kVisRows / 2, midC = COLS / 2;
                const float aheadDist = p.vision[midR * COLS + midC].dist;
                const float ex = c->explore_x - p.px, ez = c->explore_z - p.pz;
                // Re-pick waypoint when: no leg, reached it, blocked ahead, or cortex boxed-in.
                if (!c->has_explore || (ex * ex + ez * ez) < 9.0f || aheadDist < 4.0f
                        || c->cortex_heading.boxed_in) {
                    const CortexHeading& ch = c->cortex_heading;
                    if (ch.dir_x != 0.0f || ch.dir_z != 0.0f) {
                        // Cortex heading is valid — use it (peril-aware route).
                        c->explore_x = p.px + ch.dir_x * 12.0f;
                        c->explore_z = p.pz + ch.dir_z * 12.0f;
                    } else {
                        // Fallback: steer toward the fan column with the farthest line of sight.
                        int openCol = midC; float openD = -1.0f;
                        for (int col = 0; col < COLS; ++col) {
                            const float d = p.vision[midR * COLS + col].dist;
                            if (d > openD) { openD = d; openCol = col; }
                        }
                        const double colAngle = RP::kVisHalfH * (2.0 * openCol / (COLS - 1) - 1.0);
                        const double rad = (static_cast<double>(p.yaw) + colAngle) * kPi / 180.0;
                        c->explore_x = p.px + static_cast<float>(-std::sin(rad) * 24.0);
                        c->explore_z = p.pz + static_cast<float>( std::cos(rad) * 24.0);
                    }
                    c->has_explore = true;
                }
                c->command.move_x = c->explore_x;
                c->command.move_z = c->explore_z;
                c->action_value = arb::VAL_EXPLORE;
                c->want = Expectation{};
                // Narrate WHY the cortex re-routed (one-shot via Java say de-dupe, principle 8b).
                if (c->cortex_heading.boxed_in)
                    std::snprintf(c->command.say, sizeof(c->command.say), "Boxed in — digging out");
                else if (aheadDist < 4.0f)
                    std::snprintf(c->command.say, sizeof(c->command.say), "Routing around hazard");
                else
                    std::snprintf(c->command.say, sizeof(c->command.say), "Exploring for resources");
            } else {
                c->command.move_x = act->arg_f[0];
                c->command.move_z = act->arg_f[2];
                c->action_value = arb::VAL_EXPLORE;
            }
            if (!chopping) {
                c->command.has_move = 1u;
                c->command.attack   = 0u;
                c->command.use      = 0u;
            }
            break;
        }
        case kActionLookAt:
            // arg_f = {pitch, yaw, 0}.
            c->command.pitch = act->arg_f[0];
            c->command.yaw   = act->arg_f[1];
            c->action_value  = arb::VAL_LOOK;
            c->want          = Expectation{};
            std::snprintf(c->command.say, sizeof(c->command.say), "Looking around");
            break;
        case kActionBreakBlock:
            aim_at(c, act->arg_f[0], act->arg_f[1], act->arg_f[2]);
            c->command.attack   = 1u;
            c->command.has_move = 0u;
            c->action_value     = arb::VAL_MINE;
            // Generic block break — BlockCleared verification deferred (needs ray index).
            c->want = Expectation{};
            std::snprintf(c->command.say, sizeof(c->command.say), "Mining a block");
            break;
        case kActionPlaceBlock:
            // AUDIT (senseless placement, operator-observed): the LLM's free-floating place_block carries
            // NO purpose and NO block selection (no hold_slot). Emitting use=1 here falls through to the
            // client's BRANCH-C "hold use" (PhyriagerClient.java:320-330) which — unlike the de-duped
            // BUILD PLACE branch — spam-places WHATEVER block is in hand for as long as the command lives
            // (a stack of blocks dropped for no reason). Placement is BRAIN-owned and PURPOSE-gated:
            // build plan (BuildPlanner → phyriager_brain.cpp:1031), shelter fixture (Shelter → :1361), or
            // access maneuver (Recovery pillar/stair/bridge/scaffold — which now SELECT a block first).
            // An unconditioned LLM place is none of those → neuter it: aim only, never emit use.
            aim_at(c, act->arg_f[0], act->arg_f[1], act->arg_f[2]);
            c->command.use      = 0u;              // GATED: no purposeless placement
            c->command.has_move = 0u;
            c->action_value     = arb::VAL_LOOK;
            c->want             = Expectation{};
            std::snprintf(c->command.say, sizeof(c->command.say), "(placement is purpose-gated)");
            break;
        case kActionAttack:
            c->command.attack = 1u;
            c->action_value   = arb::VAL_FIGHT;
            c->want           = Expectation{};
            std::snprintf(c->command.say, sizeof(c->command.say), "Attacking!");
            break;
        case kActionSleep:
            c->command.use = 1u;                  // best-effort interact with a nearby bed
            c->action_value = arb::VAL_LOOK;      // sleeping yields to any real threat
            c->want         = Expectation{};
            std::snprintf(c->command.say, sizeof(c->command.say), "Going to sleep");
            break;
        case kActionCraft: {
            // FR-PHYRIAGER-11: craft the RESULT item the data-driven RecipePlanner chose this tick.
            // The planner (phyriager_brain.cpp) has ALREADY verified the inventory holds enough of
            // every ingredient (counted by fine item_id, summed across a tag's members) and that a
            // 3x3 table is present when the recipe needs one — so this can never fire a craft the
            // inventory cannot satisfy. That ends bug 2: the old path here selected the recipe from
            // the coarse caps bitmask, where "≥1 wood-family item" set the PLANKS bit even with only
            // logs, mis-firing a 4-plank crafting_table craft. We now craft by RESULT id
            // (RawCommand.craft_item) — the mod's RecipeManager picks ingredients + handles tags.
            c->command.craft      = shm::recipe::NONE;        // superseded by craft_item when non-zero
            c->command.craft_item = c->plan_craft_item_id;
            c->command.has_move   = 0u; c->command.attack = 0u; c->command.use = 0u;
            c->action_value       = arb::VAL_MINE;            // deliberate progress act
            c->want               = Expectation{};            // count-driven progression (no caps-bit verdict)
            if (c->plan_craft_item_id != 0u)
                std::snprintf(c->command.say, sizeof(c->command.say),
                              "Crafting item #%u (counts ok)",
                              static_cast<unsigned>(c->plan_craft_item_id));
            else
                std::snprintf(c->command.say, sizeof(c->command.say), "Not enough to craft yet");
            break;   // falls through to ++seq / dirty (do NOT early-return)
        }
        case kActionChat:
        case kActionNone:
        default:
            return false;                          // no input-command mapping
    }

    ++c->command.seq;
    c->command_dirty = true;
    return true;
}

} // anonymous namespace

// ── Public: build the observation text from the raw grid ────────────────────────
void build_observation_from_raw(const shm::RawPerception& p, char* out, std::size_t cap) noexcept {
    if (!out || cap == 0) return;
    using RP = shm::RawPerception;
    const int COLS = RP::kVisCols, ROWS = RP::kVisRows;
    const int midR = ROWS / 2, midC = COLS / 2;
    auto ray     = [&](int r, int c) -> const RP::VisRay& { return p.vision[r * COLS + c]; };
    auto bearing = [&](int c) -> const char* {
        return (c < COLS / 3) ? "L" : (c >= 2 * COLS / 3 ? "R" : "F");
    };
    // Bearing of a heard sound relative to where the player FACES (F/R/L/B): the yaw to
    // face the sound minus the player's yaw. 'B' = behind — the blind spot sight misses.
    auto snd_bearing = [&](float dx, float dz) -> const char* {
        double rel = std::atan2(-static_cast<double>(dx), static_cast<double>(dz)) * 180.0 / kPi
                   - static_cast<double>(p.yaw);
        while (rel > 180.0)  rel -= 360.0;
        while (rel < -180.0) rel += 360.0;
        const double a = std::fabs(rel);
        return (a <= 45.0) ? "F" : (a >= 135.0) ? "B" : (rel > 0.0 ? "R" : "L");
    };

    // Straight-ahead surface (wall/open) + the most-open column of the current view.
    const RP::VisRay& aheadRay = ray(midR, midC);
    int openC = midC; float openD = -1.0f;
    for (int c = 0; c < COLS; ++c) { const float d = ray(midR, c).dist; if (d > openD) { openD = d; openC = c; } }

    // Nearest VISIBLE wood, leaves (→ a tree), and hazard (water/lava) across the view.
    float woodD = 1e9f; int woodC = midC; bool wood = false;
    float leafD = 1e9f; int leafC = midC; bool leaf = false;
    float hazD = 1e9f; int hazC = midC; const char* haz = nullptr;
    for (int r = 0; r < ROWS; ++r)
        for (int c = 0; c < COLS; ++c) {
            const auto& y = ray(r, c);
            if (y.cat == shm::block::LOG    && y.dist < woodD) { woodD = y.dist; woodC = c; wood = true; }
            if (y.cat == shm::block::LEAVES && y.dist < leafD) { leafD = y.dist; leafC = c; leaf = true; }
            if ((y.cat == shm::block::LAVA || y.cat == shm::block::WATER) && y.dist < hazD) {
                hazD = y.dist; hazC = c; haz = (y.cat == shm::block::LAVA) ? "lava" : "water";
            }
        }

    // Nearest VISIBLE mob (entities are visibility-filtered mod-side; no health/aggro telemetry).
    const char* mob = "none"; float mobD = 1e9f; bool approach = false;
    const int ec = p.entity_count > RP::kMaxEnt ? RP::kMaxEnt : static_cast<int>(p.entity_count);
    for (int i = 0; i < ec; ++i) {
        const auto& e = p.entities[i];
        const float d = e.dx * e.dx + e.dz * e.dz;
        if (d < mobD) { mobD = d; mob = ent_label(e.cat); approach = (e.flags & 1u) != 0u; }
    }

    char woodbuf[48];
    if (wood)      std::snprintf(woodbuf, sizeof(woodbuf), "see-wood:%s%.0f", bearing(woodC), static_cast<double>(woodD));
    else if (leaf) std::snprintf(woodbuf, sizeof(woodbuf), "see-leaves:%s%.0f(tree)", bearing(leafC), static_cast<double>(leafD));
    else           std::strncpy(woodbuf, "wood:none", sizeof(woodbuf));
    char hazbuf[40];
    if (haz) std::snprintf(hazbuf, sizeof(hazbuf), " %s:%s%.0f", haz, bearing(hazC), static_cast<double>(hazD));
    else     hazbuf[0] = '\0';
    char mobbuf[48];
    if (mobD < 1e8f) std::snprintf(mobbuf, sizeof(mobbuf), "%s@%.0f%s", mob,
                                   std::sqrt(static_cast<double>(mobD)), approach ? "!" : "");
    else std::strncpy(mobbuf, "none", sizeof(mobbuf));

    // The honest view: "ahead" = the centre ray (line of sight); "open" = clearest column.
    std::snprintf(out, cap,
        "biome:%s %s ahead:%.0f(%s) open:%s %s%s mob:%s hp:%.0f food:%u%s",
        p.biome[0] ? p.biome : "?",
        p.on_ground ? "onground" : "airborne",
        static_cast<double>(aheadRay.dist), block_label(static_cast<std::uint8_t>(aheadRay.cat)),
        bearing(openC), woodbuf, hazbuf, mobbuf,
        static_cast<double>(p.health), static_cast<unsigned>(p.food),
        p.in_water ? " inwater" : "");

    // Heard sounds (honest audition): what reached the ears, with direction relative to
    // facing (F/R/L/B). Placed early so danger (a creeper hiss BEHIND) survives truncation.
    const int sc = p.snd_count > RP::kMaxSnd ? RP::kMaxSnd : static_cast<int>(p.snd_count);
    if (sc > 0) {
        char heard[140]; int hk = 0, shown = 0; heard[0] = '\0';
        for (int i = 0; i < sc && shown < 4 && hk < static_cast<int>(sizeof(heard)) - 1; ++i) {
            const auto& s = p.sounds[i];
            char txt[24]; std::size_t k = 0;
            for (; k + 1 < sizeof(txt) && s.text[k]; ++k) txt[k] = (s.text[k] == ' ') ? '-' : s.text[k];
            txt[k] = '\0';
            if (!txt[0]) continue;
            if (heard[0] && std::strstr(heard, txt)) continue;   // dedup repeats (own footsteps etc.)
            const float d = std::sqrt(s.dx * s.dx + s.dz * s.dz);
            hk += std::snprintf(heard + hk, sizeof(heard) - static_cast<std::size_t>(hk),
                                "%s%s@%s%.0f%s", hk ? "," : "", txt, snd_bearing(s.dx, s.dz),
                                static_cast<double>(d), d < 4.0f ? "!" : "");
            ++shown;
        }
        const std::size_t lh = std::strlen(out);
        if (heard[0] && lh < cap) std::snprintf(out + lh, cap - lh, " heard:[%s]", heard);
    }

    // Honest HUD vitals the LLM needs for high-level decisions (the full RawVitals feeds
    // the reactive Vitals holon, not the prompt — distil, don't dump).
    const std::size_t l2 = std::strlen(out);
    if (l2 < cap) {
        const auto& v = p.vitals;
        std::snprintf(out + l2, cap - l2, " %s%s%s%s",
            (v.is_day == 0) ? "NIGHT " : "",   // tri-state: flag NIGHT only when honestly KNOWN (-1=unknown→no claim)
            v.on_fire ? "ONFIRE " : "",
            (v.air < 100) ? "DROWNING " : "",
            (v.fall_distance > 3.0f) ? "FALLING " : "");
    }
    // Inventory capabilities the agent holds (for the planner's goal gap-analysis).
    static const struct { std::int32_t bit; const char* name; } kCaps[] = {
        {shm::caps::PICKAXE,"pickaxe"}, {shm::caps::AXE,"axe"}, {shm::caps::SWORD,"sword"},
        {shm::caps::SHOVEL,"shovel"},   {shm::caps::FOOD,"food"}, {shm::caps::LOGS,"logs"},
        {shm::caps::PLANKS,"planks"},   {shm::caps::CRAFTING_TABLE,"table"},
        {shm::caps::FURNACE,"furnace"}, {shm::caps::BED,"bed"},
    };
    char have[80]; int hn = 0; have[0] = '\0';
    for (const auto& c : kCaps)
        if ((p.vitals.caps & c.bit) && hn < static_cast<int>(sizeof(have)) - 1)
            hn += std::snprintf(have + hn, sizeof(have) - static_cast<size_t>(hn),
                                "%s%s", hn ? "," : "", c.name);
    const std::size_t l3 = std::strlen(out);
    if (have[0] && l3 < cap) std::snprintf(out + l3, cap - l3, " have:[%s]", have);
}

// ── Public: active-vision memory (FR-PHYRIAGER-3) ─────────────────────────────
// Scan the FOV fan for `target_cat` and remember the closest hit in world-space.
// target_cat == 0 → only decay the TTL (not in a gathering phase).
// Special rule for LOG: prefer the trunk (LOG) over leaves (LEAVES) as an approach hint —
// chopping leaves yields nothing; this was the original bug that parked the agent.
void update_seen_resource(ShmBrainCtx& c, std::uint8_t target_cat) noexcept {
    // TTL decay — applies regardless of target_cat (memory expires while crafting).
    if (c.seen_resource_ttl > 0 && --c.seen_resource_ttl == 0) c.has_seen_resource = false;
    if (!c.have_perception || target_cat == 0u) return;

    const shm::RawPerception& p = c.perception;
    using RP = shm::RawPerception;
    const int COLS = RP::kVisCols, ROWS = RP::kVisRows;

    int bestR = -1, bestC = -1; float bestD = 1e9f;

    if (target_cat == shm::block::LOG) {
        // LOG: prefer the trunk; leaves are only a "there's a tree here → approach" fallback.
        float logD = 1e9f; int logR = -1, logC = -1;
        float leafD = 1e9f; int leafR = -1, leafC = -1;
        for (int r = 0; r < ROWS; ++r)
            for (int col = 0; col < COLS; ++col) {
                const auto& y = p.vision[r * COLS + col];
                if      (y.cat == shm::block::LOG    && y.dist < logD)  { logD  = y.dist; logR  = r; logC  = col; }
                else if (y.cat == shm::block::LEAVES && y.dist < leafD) { leafD = y.dist; leafR = r; leafC = col; }
            }
        if      (logR  >= 0) { bestR = logR;  bestC = logC;  bestD = logD;  }   // trunk wins
        else if (leafR >= 0) { bestR = leafR; bestC = leafC; bestD = leafD; }   // approach hint
    } else {
        // Generic: find the nearest block of exactly target_cat (e.g. STONE).
        for (int r = 0; r < ROWS; ++r)
            for (int col = 0; col < COLS; ++col) {
                const auto& y = p.vision[r * COLS + col];
                if (static_cast<std::uint8_t>(y.cat) == target_cat && y.dist < bestD)
                    { bestD = y.dist; bestR = r; bestC = col; }
            }
    }

    if (bestR < 0) return;   // target not in view this tick — let the memory decay

    // World position of the seen block: ray direction for cell (bestR,bestC) × hit distance.
    const double pa = (static_cast<double>(p.pitch) + RP::kVisHalfV * (2.0 * bestR / (ROWS - 1) - 1.0)) * kPi / 180.0;
    const double ya = (static_cast<double>(p.yaw)   + RP::kVisHalfH * (2.0 * bestC / (COLS - 1) - 1.0)) * kPi / 180.0;
    const double cp = std::cos(pa);
    c.seen_resource_x   = p.px + static_cast<float>(-cp * std::sin(ya) * bestD);
    c.seen_resource_z   = p.pz + static_cast<float>( cp * std::cos(ya) * bestD);
    c.has_seen_resource = true;
    c.seen_resource_ttl = 160;   // ~8 s at the 20 Hz brain loop
}

// ── Public: assemble the DataTap ────────────────────────────────────────────────
DataTap make_shm_datatap(ShmBrainCtx& ctx) noexcept {
    DataTap t{};
    t.read_player_state  = &shm_read_player_state;
    t.drain_chat         = &shm_drain_chat;
    t.assemble_inventory = &shm_assemble_inventory;
    t.assemble_entities  = &shm_assemble_entities;
    t.emit_action        = &shm_emit_action;
    t.ctx                = &ctx;
    return t;
}

// ── FR-PHYRIAGER-3 narration helpers (transparency, principle 8b) ─────────────────
// Declared in ShmDataTap.hpp; tested in voyager_brain_test.cpp.

bool narrate_goal_transition(char* say_buf, std::size_t say_cap,
                              char* prev_goal, std::size_t prev_cap,
                              const char* new_goal) noexcept
{
    if (!say_buf || say_cap == 0 || !prev_goal || prev_cap == 0 || !new_goal) return false;
    if (std::strcmp(prev_goal, new_goal) == 0) return false;   // same rung — no event

    // Goal changed → announce and update the tracker.
    std::snprintf(say_buf, say_cap, "Goal: %s", new_goal);
    std::strncpy(prev_goal, new_goal, prev_cap - 1u);
    prev_goal[prev_cap - 1u] = '\0';
    return true;
}

bool narrate_verdict(char* say_buf, std::size_t say_cap,
                     Verdict verdict, const char* last_outcome) noexcept
{
    if (!say_buf || say_cap == 0) return false;
    const char* outcome = (last_outcome && last_outcome[0] != '\0') ? last_outcome : "?";
    switch (verdict) {
        case Verdict::Success:
            // UTF-8 CHECK MARK U+2713 (✓). MC chat handles UTF-8 from the brain's char[64].
            std::snprintf(say_buf, say_cap, "%s \xe2\x9c\x93", outcome);
            return true;
        case Verdict::Fail:
            std::snprintf(say_buf, say_cap, "%s — re-acquiring", outcome);
            return true;
        default:   // Pending — no-op
            return false;
    }
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
