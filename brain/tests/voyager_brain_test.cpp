// apps/voyager_agent/tests/voyager_brain_test.cpp
// voyager_brain_test — validates the external brain's SHM DataTap backend in isolation
// (no SHM transport, no Ollama): the perception analysis (build_observation_from_raw),
// the seam reads (player/inventory/entities/observation), and the emit_action path that
// turns a GameAction into a RawCommand — including the explore fallback for a degenerate
// move_to target. The SHM transport itself is covered by voyager_shm_test.
// FR-PHYRIAGER-1 (Q7 tests): watchdog Fail, verified Success, creeper nuance, CapGained.
// FR-PHYRIAGER-4 (Q7 tests): route-around, forgetting, structural honesty, boxed-in, open-terrain.
#include "voyager/ShmDataTap.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/ReflexHolon.hpp"
#include "voyager/VerifierHolon.hpp"
#include "voyager/PerceptionCortex.hpp"
#include "voyager/pods/ActionPods.hpp"

#include <cmath>
#include <cstdio>
#include <cstring>

using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else       { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Fill a representative perception: player in a desert, a LOG at the grid centre,
// water underfoot, one hostile mob, one inventory stack.
void fill_perception(shm::RawPerception& p) {
    std::memset(&p, 0, sizeof(p));
    p.game_tick = 5000u;
    p.px = 10.0f; p.py = 64.0f; p.pz = -3.0f;
    p.yaw = 90.0f; p.pitch = 0.0f;
    p.health = 18.0f; p.food = 17u; p.on_ground = 1u;
    std::strncpy(p.biome, "desert", sizeof(p.biome) - 1u);
    // Honest sight: an open view with a tree trunk visible at the centre ray (~8 m ahead).
    for (int i = 0; i < shm::RawPerception::kVisRays; ++i) {
        p.vision[i].dist = 32.0f; p.vision[i].cat = shm::block::AIR;
    }
    const int midC = shm::RawPerception::kVisCols / 2, midR = shm::RawPerception::kVisRows / 2;
    p.vision[midR * shm::RawPerception::kVisCols + midC].dist = 8.0f;
    p.vision[midR * shm::RawPerception::kVisCols + midC].cat  = shm::block::LOG;
    p.entity_count = 1u;
    p.entities[0].cat = static_cast<std::uint8_t>(shm::ent::HOSTILE);
    p.entities[0].dx = 3.0f; p.entities[0].dz = 4.0f; p.entities[0].flags = 1u;  // approaching
    p.inv_count = 1u;
    p.inv[0].item_cat = 3u; p.inv[0].count = 5u;
    // Honest HUD vitals (daytime, full air; holds a pickaxe + food + logs). LOGS is set so the
    // per-kind emit tests below see the post-wood phase (the wood-phase locomotion override that
    // redirects break_block→gather is off), exercising each action's raw mapping.
    p.vitals.is_day = 1;
    p.vitals.air = 300;
    p.vitals.caps = shm::caps::PICKAXE | shm::caps::FOOD | shm::caps::LOGS;
}
} // namespace

int main() {
    std::puts("=== voyager_brain_test (SHM DataTap backend + emit translation) ===");

    ShmBrainCtx ctx;
    fill_perception(ctx.perception);
    ctx.have_perception = true;

    DataTap tap = make_shm_datatap(ctx);
    check(tap.read_player_state && tap.drain_chat && tap.assemble_inventory &&
          tap.assemble_entities && tap.emit_action && tap.ctx == &ctx,
          "make_shm_datatap wires all five fns + ctx");

    // ── read_player_state ──────────────────────────────────────────────────────
    PlayerState ps{};
    check(tap.read_player_state(tap.ctx, &ps), "read_player_state returns true");
    check(ps.pos_x == 10.0f && ps.pos_y == 64.0f && ps.pos_z == -3.0f,
          "read_player_state: position from RawPerception");
    check(ps.health == 18.0f && ps.hunger == 17.0f && ps.game_tick == 5000u,
          "read_player_state: health/food/tick from RawPerception");

    // ── observation analysis ───────────────────────────────────────────────────
    char obs[200];
    build_observation_from_raw(ctx.perception, obs, sizeof(obs));
    std::printf("  observation: %s\n", obs);
    check(std::strstr(obs, "see-wood") != nullptr, "observation: SEES the visible LOG (line-of-sight)");
    check(std::strstr(obs, "desert") != nullptr, "observation: carries the biome name");
    check(std::strstr(obs, "hostile") != nullptr, "observation: reports the nearby hostile mob");
    check(std::strstr(obs, "pickaxe") != nullptr, "observation: lists honest inventory capabilities (have:[…])");
    check(std::strstr(obs, "NIGHT") == nullptr && std::strstr(obs, "DROWNING") == nullptr,
          "observation: daytime + full air → no false NIGHT/DROWNING vitals");

    // ── audition: a heard sound surfaces in the observation with a bearing ─────────
    ctx.perception.snd_count   = 1u;
    ctx.perception.sounds[0].dx = 0.0f; ctx.perception.sounds[0].dz = -5.0f;
    std::strncpy(ctx.perception.sounds[0].text, "Cow moos", sizeof(ctx.perception.sounds[0].text) - 1u);
    char obs2[256];
    build_observation_from_raw(ctx.perception, obs2, sizeof(obs2));
    std::printf("  observation(+sound): %s\n", obs2);
    check(std::strstr(obs2, "heard:[") != nullptr, "observation: heard sound surfaces (honest audition)");
    check(std::strstr(obs2, "Cow-moos") != nullptr, "observation: subtitle text carried (spaces→dashes)");
    ctx.perception.snd_count = 0u;   // reset so the later seam checks are unaffected

    // ── drain_chat surfaces the observation as one ENV event ───────────────────
    ChatRingEvent ev[4];
    const uint32_t n = tap.drain_chat(tap.ctx, ev, 4u);
    check(n == 1u, "drain_chat returns one ENV event");
    check(std::strcmp(ev[0].sender, "ENV") == 0 && std::strstr(ev[0].message, "see-wood") != nullptr,
          "drain_chat: ENV sender + observation message");

    // ── inventory + entities assemble ──────────────────────────────────────────
    InventoryChunk inv[3];
    check(tap.assemble_inventory(tap.ctx, inv), "assemble_inventory returns true");
    check(inv[0].chunk_count == 3u && inv[0].item_id[0] == 3u && inv[0].count[0] == 5u,
          "assemble_inventory: first stack from RawPerception.inv");
    EntityChunk ents[4];
    check(tap.assemble_entities(tap.ctx, ents) == 1u, "assemble_entities returns one chunk");
    check(ents[0].entity_count == 1u && ents[0].entries[0].entity_type == shm::ent::HOSTILE,
          "assemble_entities: hostile entity, position rebased to world coords");
    check(std::fabs(ents[0].entries[0].x - 13.0f) < 0.01f, "assemble_entities: dx+px = world x");

    // ── active-vision memory: a visible LOG is remembered as a world-space target ──
    ctx.gather_block_cat = shm::block::LOG;
    ctx.gather_item_cat  = shm::item::WOOD;
    update_seen_resource(ctx, shm::block::LOG);
    check(ctx.has_seen_resource, "update_seen_resource: a visible LOG is remembered");

    // ── emit_action: move_to → navigate to the REMEMBERED wood (brain owns the coords) ─
    GameAction move{};
    move.action_kind = kActionMoveTo;
    move.arg_f[0] = 100.0f; move.arg_f[1] = 64.0f; move.arg_f[2] = -50.0f;   // LLM coords ignored
    check(tap.emit_action(tap.ctx, &move), "emit_action(move_to) returns true");
    check(ctx.command.has_move == 1u &&
          ctx.command.move_x == ctx.seen_resource_x && ctx.command.move_z == ctx.seen_resource_z,
          "emit_action(move_to): navigates to the remembered resource, not the LLM's coords");
    check(ctx.command_dirty && ctx.command.seq == 1u, "emit_action: marks dirty + bumps seq");

    // ── emit_action: no wood seen or remembered → brain-driven committed explore leg ──
    // Clear the visible LOG and forget the memory → no concrete nav target; emit_action
    // then drives a 60-block explore waypoint instead of trusting the LLM's coords.
    for (int i = 0; i < shm::RawPerception::kVisRays; ++i)
        if (ctx.perception.vision[i].cat == shm::block::LOG) ctx.perception.vision[i].cat = shm::block::AIR;
    ctx.has_seen_resource = false;
    ctx.command_dirty = false;
    GameAction explore{};
    explore.action_kind = kActionMoveTo;   // no log in view → brain explores
    check(tap.emit_action(tap.ctx, &explore), "emit_action(move_to, no tree) returns true");
    check(ctx.command.has_move == 1u &&
          (std::fabs(ctx.command.move_x - ctx.perception.px) > 1.0f ||
           std::fabs(ctx.command.move_z - ctx.perception.pz) > 1.0f),
          "emit_action: explore waypoint is a real destination away from the player");
    check(ctx.has_explore,
          "emit_action: sight-guided explore commits to a waypoint toward open terrain");

    // ── emit_action: look_at → yaw/pitch ───────────────────────────────────────
    GameAction look{};
    look.action_kind = kActionLookAt;
    look.arg_f[0] = 15.0f;   // pitch
    look.arg_f[1] = 90.0f;   // yaw
    check(tap.emit_action(tap.ctx, &look), "emit_action(look_at) returns true");
    check(ctx.command.pitch == 15.0f && ctx.command.yaw == 90.0f,
          "emit_action(look_at): camera orientation into RawCommand");

    // ── emit_action: break_block → attack + stop moving ────────────────────────
    // Not in any gathering phase here (gather_block_cat=0) — exercising the raw break_block
    // mapping that the brain uses for non-gather manual digging (gather phases redirect via
    // the break_block→move_to override before this branch is reached).
    ctx.gather_block_cat = 0u;
    GameAction brk{};
    brk.action_kind = kActionBreakBlock;
    brk.arg_f[0] = 12.0f; brk.arg_f[1] = 64.0f; brk.arg_f[2] = -3.0f;
    check(tap.emit_action(tap.ctx, &brk), "emit_action(break_block) returns true");
    check(ctx.command.attack == 1u && ctx.command.has_move == 0u,
          "emit_action(break_block): attack held, walk-toward cleared");

    // ── FR-PHYRIAGER-11 Q7: craft action tests (data-driven craft-by-RESULT — bug-2 fix) ────────
    // emit_action's kActionCraft no longer selects a recipe from the coarse caps bitmask (the
    // bug-2 path, where "≥1 wood-family item" set the PLANKS bit even with only logs and mis-fired
    // a 4-plank crafting_table craft). It now writes the RESULT item the RecipePlanner chose this
    // tick (ctx.plan_craft_item_id) into RawCommand.craft_item — and the planner only sets that
    // after counting that the inventory holds enough of every ingredient.
    // Test 1 — plan_craft_item_id set → command.craft_item == it, command.craft == NONE (superseded),
    //          want is None (count-driven progression), seq bumped.
    {
        ShmBrainCtx cc{}; fill_perception(cc.perception);
        cc.have_perception = true;
        cc.plan_craft_item_id = 320u;    // e.g. crafting_table — planner already verified the 4 planks
        DataTap tt = make_shm_datatap(cc);
        const uint64_t seq_before = cc.command.seq;
        GameAction craft{}; craft.action_kind = kActionCraft;
        check(tt.emit_action(tt.ctx, &craft),
              "emit_action(craft): returns true (a command IS emitted)");
        check(cc.command.craft_item == 320u,
              "emit_action(craft): command.craft_item == the planner's chosen result id");
        check(cc.command.craft == shm::recipe::NONE,
              "emit_action(craft): command.craft == NONE (craft_item supersedes the legacy enum)");
        check(cc.want.kind == ExpectKind::None,
              "emit_action(craft): want is None (count-driven progression, no caps-bit verdict)");
        check(cc.command.seq == seq_before + 1u,
              "emit_action(craft): seq bumped (command emitted)");
    }

    // Test 2 — plan_craft_item_id == 0 (planner found counts insufficient): a command is still
    //          emitted but it crafts NOTHING — never the old caps-bit bogus recipe (the bug-2 fix).
    {
        ShmBrainCtx cc{}; fill_perception(cc.perception);
        cc.have_perception = true;
        cc.plan_craft_item_id = 0u;      // nothing craftable yet
        DataTap tt = make_shm_datatap(cc);
        GameAction craft{}; craft.action_kind = kActionCraft;
        check(tt.emit_action(tt.ctx, &craft),
              "emit_action(craft, nothing due): returns true");
        check(cc.command.craft_item == 0u && cc.command.craft == shm::recipe::NONE,
              "emit_action(craft, nothing due): crafts NOTHING (no bogus caps-bit recipe — bug-2 fix)");
    }

    // Test 3 — every non-craft branch leaves BOTH command.craft and command.craft_item == 0.
    {
        ShmBrainCtx cc{}; fill_perception(cc.perception);
        cc.have_perception = true;
        cc.plan_craft_item_id = 895u;    // oak_planks
        DataTap tt = make_shm_datatap(cc);
        GameAction craft{}; craft.action_kind = kActionCraft;
        tt.emit_action(tt.ctx, &craft);
        check(cc.command.craft_item != 0u, "emit_action(craft): craft_item set (pre-condition for test 3)");
        // Now emit a non-craft action — the reset at the top of emit_action must clear it.
        GameAction look{}; look.action_kind = kActionLookAt; look.arg_f[0] = 0.0f; look.arg_f[1] = 0.0f;
        tt.emit_action(tt.ctx, &look);
        check(cc.command.craft == 0u && cc.command.craft_item == 0u,
              "emit_action(non-craft after craft): craft + craft_item reset to 0 (no stale)");
    }

    // ── weighted arbitration: life > goal > nuisance (the equilibrium a player strikes) ──
    // Chopping at the trunk is stamped VAL_CHOP; a brief LAND stuck is only URG_STUCK (below
    // it) → endure & keep chopping; drowning is URG_DROWN_CRIT (above it) → surface, override.
    ctx.seen_resource_x = ctx.perception.px + 1.0f;   // ~1.4 m → standing at the trunk
    ctx.seen_resource_z = ctx.perception.pz + 1.0f;
    ctx.has_seen_resource = true;
    ctx.gather_block_cat  = shm::block::LOG;
    ctx.gather_item_cat   = shm::item::WOOD;
    // FR-PHYRIAGER-10: the chop-aim strikes an on-target ray WITHIN reach — put a LOG ray close.
    {
        const int mC = shm::RawPerception::kVisCols / 2, mR = shm::RawPerception::kVisRows / 2;
        auto& ray = ctx.perception.vision[mR * shm::RawPerception::kVisCols + mC];
        ray.cat = shm::block::LOG; ray.dist = 3.0f; ray.block_id = 639u;
    }
    GameAction atWood{}; atWood.action_kind = kActionMoveTo;
    check(tap.emit_action(tap.ctx, &atWood), "emit_action(at wood) returns true");
    check(ctx.command.attack == 1u && ctx.command.has_move == 0u,
          "emit_action: CHOPS when standing at the trunk");
    check(ctx.action_value == arb::VAL_CHOP, "emit_action: chopping is stamped VAL_CHOP");
    check(ctx.want.kind == ExpectKind::InvCategoryDelta && ctx.want.cat == shm::item::WOOD,
          "emit_action: chop declares InvCategoryDelta(WOOD) — matches the Java item contract");

    // ── Foundation B1b retire: the SPEED-based stuck trigger + blind 120° spin are GONE.
    // "Stuck" is now a pathfinding verdict (NavResult::Unreachable) handled by the Recovery
    // maneuver toolkit — so land no-progress no longer raises a reflex Stuck override.
    AgentBlackboard ab{}; ReflexState rs{};
    shm::RawPerception sp{}; sp.vitals.air = 300;          // on land, full air, never moves
    for (int i = 0; i < 35; ++i) reflex_tick(sp, ab, rs, /*intends_move=*/true);
    check(!ab.has_override && ab.threat == Threat::None,
          "reflex (B1b): land no-progress no longer raises Stuck (Recovery toolkit owns it)");

    // Standing still ON PURPOSE (chopping → intends_move=false) is also never an override.
    AgentBlackboard ab2{}; ReflexState rs2{};
    shm::RawPerception sp2{}; sp2.vitals.air = 300;
    for (int i = 0; i < 60; ++i) reflex_tick(sp2, ab2, rs2, /*intends_move=*/false);
    check(!ab2.has_override, "reflex: intentional stillness (chopping) is never an override");

    // Submerged with little air → Drowning, urgency outranks even chopping (life > goal).
    AgentBlackboard ab3{}; ReflexState rs3{};
    shm::RawPerception sp3{}; sp3.in_water = 1u; sp3.vitals.air = 40;
    reflex_tick(sp3, ab3, rs3, /*intends_move=*/true);
    check(ab3.has_override && ab3.threat == Threat::Drowning, "reflex: low air underwater raises Drowning");
    check(ab3.threat_urgency > arb::VAL_CHOP, "arbitration: drowning OVERRIDES chopping (life > goal)");

    // ── FR-PHYRIAGER-3 slice-1: STONE perception + generic gather ─────────────────

    // Test FR3-A — block::STONE is labelled "stone" in the observation (block_label coverage).
    {
        shm::RawPerception tp{};
        std::memset(&tp, 0, sizeof(tp));
        tp.px = 0.0f; tp.py = 64.0f; tp.pz = 0.0f;
        tp.on_ground = 1u; tp.health = 20.0f; tp.food = 20u;
        std::strncpy(tp.biome, "mountains", sizeof(tp.biome) - 1u);
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i)
            { tp.vision[i].dist = 32.0f; tp.vision[i].cat = shm::block::AIR; }
        const int mC = shm::RawPerception::kVisCols / 2, mR = shm::RawPerception::kVisRows / 2;
        tp.vision[mR * shm::RawPerception::kVisCols + mC].dist = 4.0f;
        tp.vision[mR * shm::RawPerception::kVisCols + mC].cat  = shm::block::STONE;
        char obs_s[200];
        build_observation_from_raw(tp, obs_s, sizeof(obs_s));
        check(std::strstr(obs_s, "stone") != nullptr,
              "FR3-A: observation labels block::STONE as 'stone' (block_label coverage)");
    }

    // Test FR3-B — update_seen_resource finds STONE in the FOV fan.
    {
        ShmBrainCtx sc{};
        shm::RawPerception tp{};
        std::memset(&tp, 0, sizeof(tp));
        tp.px = 0.0f; tp.py = 64.0f; tp.pz = 0.0f;
        tp.yaw = 0.0f; tp.pitch = 0.0f;
        tp.on_ground = 1u;
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i)
            { tp.vision[i].dist = 32.0f; tp.vision[i].cat = shm::block::AIR; }
        const int mC2 = shm::RawPerception::kVisCols / 2, mR2 = shm::RawPerception::kVisRows / 2;
        tp.vision[mR2 * shm::RawPerception::kVisCols + mC2].dist = 6.0f;
        tp.vision[mR2 * shm::RawPerception::kVisCols + mC2].cat  = shm::block::STONE;
        sc.perception = tp; sc.have_perception = true;
        update_seen_resource(sc, shm::block::STONE);
        check(sc.has_seen_resource, "FR3-B: update_seen_resource(STONE) sets has_seen_resource");
        check(sc.seen_resource_ttl > 0, "FR3-B: seen_resource_ttl armed after sighting STONE");
    }

    // Test FR3-C — break_block is redirected to the gather/attack path in the STONE phase.
    {
        ShmBrainCtx sc{};
        shm::RawPerception tp{};
        std::memset(&tp, 0, sizeof(tp));
        tp.px = 0.0f; tp.py = 64.0f; tp.pz = 0.0f;
        tp.on_ground = 1u; tp.health = 20.0f; tp.food = 20u;
        tp.vitals.air = 300;
        tp.vitals.caps = shm::caps::LOGS | shm::caps::PLANKS
                       | shm::caps::CRAFTING_TABLE | shm::caps::PICKAXE;
        // FR-PHYRIAGER-10: the chop-aim needs an on-target (STONE) ray WITHIN attack reach.
        {
            const int mC = shm::RawPerception::kVisCols / 2, mR = shm::RawPerception::kVisRows / 2;
            auto& ray = tp.vision[mR * shm::RawPerception::kVisCols + mC];
            ray.cat = shm::block::STONE; ray.dist = 3.0f; ray.block_id = 0u;
        }
        sc.perception = tp; sc.have_perception = true;
        sc.gather_block_cat = shm::block::STONE;   // brain says: mine stone this tick
        sc.gather_item_cat  = shm::item::STONE;
        sc.seen_resource_x  = 1.0f; sc.seen_resource_z = 1.0f;   // ~1.4 m → within reach
        sc.has_seen_resource = true;
        DataTap tt2 = make_shm_datatap(sc);
        GameAction brk2{}; brk2.action_kind = kActionBreakBlock;
        brk2.arg_f[0] = 5.0f; brk2.arg_f[1] = 64.0f; brk2.arg_f[2] = 5.0f;   // LLM random coords
        check(tt2.emit_action(tt2.ctx, &brk2),
              "FR3-C: emit_action(break_block) returns true in STONE gather phase");
        check(sc.command.attack == 1u && sc.command.has_move == 0u,
              "FR3-C: break_block redirected to attack-at-stone (brain-owned gather override)");
        check(sc.want.kind == ExpectKind::InvCategoryDelta
              && sc.want.cat == static_cast<std::uint16_t>(shm::item::STONE),
              "FR3-C: chop/mine expectation is InvCategoryDelta(item::STONE)");
    }

    // Test FR3-D — LOG/LEAVES preference still works (backward-compat: approach hint).
    {
        ShmBrainCtx sc2{};
        shm::RawPerception tp2{};
        std::memset(&tp2, 0, sizeof(tp2));
        tp2.px = 0.0f; tp2.py = 64.0f; tp2.pz = 0.0f;
        tp2.yaw = 0.0f; tp2.pitch = 0.0f;
        tp2.on_ground = 1u;
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i)
            { tp2.vision[i].dist = 32.0f; tp2.vision[i].cat = shm::block::AIR; }
        const int mC3 = shm::RawPerception::kVisCols / 2, mR3 = shm::RawPerception::kVisRows / 2;
        // Only LEAVES visible — no trunk yet.
        tp2.vision[mR3 * shm::RawPerception::kVisCols + mC3].dist = 10.0f;
        tp2.vision[mR3 * shm::RawPerception::kVisCols + mC3].cat  = shm::block::LEAVES;
        sc2.perception = tp2; sc2.have_perception = true;
        update_seen_resource(sc2, shm::block::LOG);
        check(sc2.has_seen_resource,
              "FR3-D: update_seen_resource(LOG) uses LEAVES as approach hint when no trunk in view");
    }

    // ── FR-PHYRIAGER-1 Q7: Verifier holon tests ────────────────────────────────────
    // Test 1 — Watchdog FAIL: expectation set, no inventory change, tick past kWatchdogTicks
    {
        shm::RawPerception vp{};
        std::memset(&vp, 0, sizeof(vp));
        vp.game_tick = 0u;
        vp.inv_count = 0u;   // no logs
        vp.vitals.air = 300;

        AgentBlackboard vbb{};
        VerifierState   vst{};
        // Set an InvCategoryDelta expectation for logs (item_cat=3, amount=1).
        vbb.expectation = { ExpectKind::InvCategoryDelta, shm::item::WOOD, 1.0f, 0.0f, 0.0f };
        verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Pending, "verifier Q7-1a: pending on first tick (no inv change yet)");

        // Advance game_tick past the watchdog (>100 ticks) with no inventory change.
        vp.game_tick = 101u;
        verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Fail, "verifier Q7-1b: watchdog Fail after kWatchdogTicks with no change");
        check(std::strstr(vbb.last_outcome, "FAIL") != nullptr, "verifier Q7-1c: last_outcome contains FAIL");
    }

    // Test 2 — Verified SUCCESS: same expectation, then inventory rises.
    {
        shm::RawPerception vp{};
        std::memset(&vp, 0, sizeof(vp));
        vp.game_tick = 1000u;
        vp.inv_count = 0u;
        vp.vitals.air = 300;

        AgentBlackboard vbb{};
        VerifierState   vst{};
        vbb.expectation = { ExpectKind::InvCategoryDelta, shm::item::WOOD, 1.0f, 0.0f, 0.0f };
        verify_tick(vp, vbb, vst);   // baseline = 0 logs
        check(vbb.verdict == Verdict::Pending, "verifier Q7-2a: pending with no logs (baseline captured)");

        // Player now holds 2 wood items (the chopped logs entered the inventory).
        vp.inv_count = 1u;
        vp.inv[0].item_cat = shm::item::WOOD; vp.inv[0].count = 2u;
        vp.game_tick = 1005u;
        verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Success, "verifier Q7-2b: Success when log count rises");
        check(std::strstr(vbb.last_outcome, "ok:") != nullptr, "verifier Q7-2c: last_outcome starts ok:");
    }

    // Test 3 — Creeper nuance: ground item present (ITEM entity) but inventory unchanged → NOT Success.
    {
        shm::RawPerception vp{};
        std::memset(&vp, 0, sizeof(vp));
        vp.game_tick = 2000u;
        vp.inv_count = 0u;   // inventory empty
        vp.vitals.air = 300;
        // A dropped log item is visible as an ITEM entity (creeper broke a tree nearby).
        vp.entity_count = 1u;
        vp.entities[0].cat = static_cast<std::uint8_t>(shm::ent::ITEM);
        vp.entities[0].dx = 2.0f; vp.entities[0].dz = 0.0f;

        AgentBlackboard vbb{};
        VerifierState   vst{};
        vbb.expectation = { ExpectKind::InvCategoryDelta, shm::item::WOOD, 1.0f, 0.0f, 0.0f };
        verify_tick(vp, vbb, vst);   // ground item is visible, inventory is empty
        check(vbb.verdict != Verdict::Success,
              "verifier Q7-3: ground item (ITEM entity) does NOT count as inventory Success");
        check(vbb.verdict == Verdict::Pending, "verifier Q7-3b: still Pending (watchdog not elapsed)");
    }

    // Test 4 — Generality: CapGained(caps::LOGS) flips Pending→Success when vitals.caps |= LOGS.
    {
        shm::RawPerception vp{};
        std::memset(&vp, 0, sizeof(vp));
        vp.game_tick = 3000u;
        vp.vitals.caps = 0;          // LOGS bit not set yet
        vp.vitals.air = 300;

        AgentBlackboard vbb{};
        VerifierState   vst{};
        vbb.expectation = { ExpectKind::CapGained,
                            static_cast<std::uint16_t>(shm::caps::LOGS), 1.0f, 0.0f, 0.0f };
        verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Pending, "verifier Q7-4a: CapGained Pending when LOGS bit absent");

        // Now the mod sets the LOGS cap bit (logs obtained).
        vp.vitals.caps = shm::caps::LOGS;
        vp.game_tick = 3005u;
        verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Success, "verifier Q7-4b: CapGained Success when LOGS bit appears");
        check(std::strstr(vbb.last_outcome, "ok:") != nullptr, "verifier Q7-4c: CapGained last_outcome is ok:");
    }

    // Test 5 — Verdict CONSUME / re-arm: after a Success the verifier re-baselines to the
    // current value, so a continued identical action (chop the next tree) measures its OWN
    // delta — it does NOT auto-"succeed" again just because the 1st log is still in inventory.
    {
        shm::RawPerception vp{}; std::memset(&vp, 0, sizeof(vp));
        vp.vitals.air = 300;
        AgentBlackboard vbb{}; VerifierState vst{};
        vbb.expectation = { ExpectKind::InvCategoryDelta, shm::item::WOOD, 1.0f, 0.0f, 0.0f };

        // 0 wood → gain 1 → Success (consumes: baseline re-armed to 1).
        vp.game_tick = 10u; verify_tick(vp, vbb, vst);               // baseline 0
        vp.inv_count = 1u; vp.inv[0].item_cat = shm::item::WOOD; vp.inv[0].count = 1u;
        vp.game_tick = 12u; verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Success, "verifier Q7-5a: Success on the first +1 wood");

        // Inventory still 1 wood (next chop not done yet): must be Pending after the consume,
        // NOT a stale instant Success against the now-satisfied old baseline.
        vp.game_tick = 14u; verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Pending, "verifier Q7-5b: consume re-arms (no stale repeat success)");

        // The next chop yields wood #2 → Success on its own +1 delta.
        vp.inv[0].count = 2u;
        vp.game_tick = 16u; verify_tick(vp, vbb, vst);
        check(vbb.verdict == Verdict::Success, "verifier Q7-5c: Success again on the next +1 delta");
    }

    // ── FR-PHYRIAGER-4 Q7: Perception cortex tests ─────────────────────────────────

    // Test FR4-1 — Route-around: a peril deposit between agent and goal →
    // best_heading routes around it (chosen direction is NOT straight into the peril).
    // Setup: agent at (0.5, 64, 0.5), goal east (+X). Deposit LAVA at grid cell (3,0)
    // which is 3 blocks due east. The east direction samples that cell → high cost.
    // The NE or SE direction samples a clean cell → lower cost.
    {
        PerceptionCortex cx1;
        // Seed the origin by ingesting a zero perception (all rays miss → no auto-deposits).
        shm::RawPerception rp1{}; std::memset(&rp1, 0, sizeof(rp1));
        rp1.px = 0.5f; rp1.py = 64.0f; rp1.pz = 0.5f;
        // vision rays default to dist=0.0f (< kRayMax=96) with cat=AIR — that's a "hit" at 0
        // distance which would deposit seen but no peril. Set them all to kRayMax (open) so
        // the ingest deposits nothing automatically.
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i) {
            rp1.vision[i].dist = static_cast<float>(shm::RawPerception::kRayMax);
            rp1.vision[i].cat  = shm::block::AIR;
        }
        cx1.ingest(rp1);   // captures ox_=0, oz_=0; no peril deposited from open rays
        // Manually deposit a peril wall due east (grid cell (3,0)) — simulates LAVA there.
        cx1.deposit_peril(3u, 0u, 6.0f);

        // The east cell must show peril.
        check(cx1.peril_at(3u, 0u) > 1.0f, "FR4-1a: peril deposited at the east grid cell");

        // best_heading toward goal east (+X, +0 Z):
        const CortexHeading h1 = cx1.best_heading(1.0f, 0.0f);
        // The chosen heading must have a lateral component (not purely east).
        // Purely east = dir_x==1.0, dir_z==0.0. Any detour gives dir_z != 0 OR dir_x < 0.99.
        check(!(h1.dir_x > 0.99f && std::fabs(h1.dir_z) < 0.01f),
              "FR4-1b: route-around — heading detours away from the peril wall");
    }

    // Test FR4-2 — Forgetting: after N decay ticks with no re-ingest the peril fades to ~0.
    {
        PerceptionCortex cx2;
        cx2.deposit_peril(10u, 10u, 1.0f);
        check(cx2.peril_at(10u, 10u) > 0.5f, "FR4-2a: peril is fresh (> 0.5 before decay)");
        // decay_lambda = 0.95; 0.95^90 ≈ 0.010; 0.95^100 ≈ 0.006 < 0.01
        for (int i = 0; i < 100; ++i) cx2.decay();
        check(cx2.peril_at(10u, 10u) < 0.01f,
              "FR4-2b: forgetting — peril decays below 0.01 after 100 ticks with no re-ingest");
    }

    // Test FR4-3 — Structural honesty (visible-only gate): ingest only takes RawPerception;
    // a cortex with an all-open perception deposits NO peril/seen (no hits → nothing perceived).
    {
        PerceptionCortex cx3;
        shm::RawPerception rp3{}; std::memset(&rp3, 0, sizeof(rp3));
        rp3.px = 5.0f; rp3.py = 64.0f; rp3.pz = 5.0f;
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i) {
            rp3.vision[i].dist = static_cast<float>(shm::RawPerception::kRayMax);
            rp3.vision[i].cat  = shm::block::AIR;
        }
        cx3.ingest(rp3);   // compiles: only RawPerception, no world handle possible
        // All open rays → no deposits
        check(cx3.peril_at(5u, 5u) < 0.01f && cx3.seen_at(5u, 5u) < 0.01f,
              "FR4-3: structural honesty — all-open perception deposits nothing (visible-only)");
    }

    // Test FR4-4 — Boxed-in: surround agent cell with peril in all 8 compass directions →
    // best_heading().boxed_in is true (no low-cost direction).
    // Lookahead = 3 blocks.  Cells: N=(0,3), NE=(2,2), E=(3,0), SE=(2,62), S=(0,61),
    //             SW=(62,62), W=(61,0), NW=(62,2).  All seeded at origin ox_=0, oz_=0.
    {
        PerceptionCortex cx4;
        shm::RawPerception rp4{}; std::memset(&rp4, 0, sizeof(rp4));
        rp4.px = 0.5f; rp4.py = 64.0f; rp4.pz = 0.5f;
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i) {
            rp4.vision[i].dist = static_cast<float>(shm::RawPerception::kRayMax);
            rp4.vision[i].cat  = shm::block::AIR;
        }
        cx4.ingest(rp4);   // captures ox_=0, oz_=0
        // Deposit heavy peril in all 8 look-ahead cells.
        cx4.deposit_peril(0u,  3u,  8.0f);   // N
        cx4.deposit_peril(2u,  2u,  8.0f);   // NE
        cx4.deposit_peril(3u,  0u,  8.0f);   // E
        cx4.deposit_peril(2u,  62u, 8.0f);   // SE  (−2 ≡ 62 mod 64)
        cx4.deposit_peril(0u,  61u, 8.0f);   // S   (−3 ≡ 61 mod 64)
        cx4.deposit_peril(62u, 62u, 8.0f);   // SW
        cx4.deposit_peril(61u, 0u,  8.0f);   // W
        cx4.deposit_peril(62u, 2u,  8.0f);   // NW
        const CortexHeading h4 = cx4.best_heading(1.0f, 0.0f);   // goal east
        check(h4.boxed_in, "FR4-4: boxed-in — all 8 directions have high peril cost");
    }

    // Test FR4-5 — Open terrain: no peril, goal to NE → heading reduces distance to goal.
    // With no peril the NE direction has the highest dot product with goal (1,1)/√2 → picked.
    {
        PerceptionCortex cx5;
        // No ingest, no deposits → all cells peril=0, seen=0, ox_=0, oz_=0.
        const CortexHeading h5 = cx5.best_heading(1.0f, 1.0f);   // goal NE
        // NE direction: dir_x=0.707, dir_z=0.707 — both clearly positive.
        check(h5.dir_x > 0.5f && h5.dir_z > 0.5f,
              "FR4-5: open terrain — NE goal chosen when no peril (heading reduces distance to goal)");
        check(!h5.boxed_in,
              "FR4-5b: open terrain — not boxed in with no peril");
    }

    // ── FR-PHYRIAGER-3 principle 8b: narration helpers ────────────────────────────────

    // Test N1 — narrate_goal_transition: fires on change, silent on repeat.
    {
        char say_buf[64] = {};
        char prev[64]    = {};
        // First call: prev is empty, new goal → transition fires.
        const bool changed = narrate_goal_transition(say_buf, sizeof(say_buf),
                                                      prev, sizeof(prev),
                                                      "GET WOOD: break a tree");
        check(changed, "narrate_goal_transition: first call returns true (prev was empty)");
        check(std::strstr(say_buf, "Goal:") != nullptr,
              "narrate_goal_transition: say contains 'Goal:'");
        check(std::strcmp(prev, "GET WOOD: break a tree") == 0,
              "narrate_goal_transition: prev_goal updated to the new rung");
        // Same call: goal unchanged → returns false, say untouched.
        say_buf[0] = '\0';
        const bool unchanged = narrate_goal_transition(say_buf, sizeof(say_buf),
                                                        prev, sizeof(prev),
                                                        "GET WOOD: break a tree");
        check(!unchanged,  "narrate_goal_transition: same goal → returns false");
        check(say_buf[0] == '\0', "narrate_goal_transition: say unchanged when goal is the same");
    }

    // Test N2 — narrate_verdict: Success / Fail emit say; Pending is silent.
    {
        char say_buf[64] = {};
        // Success → outcome + check mark.
        bool ok = narrate_verdict(say_buf, sizeof(say_buf), Verdict::Success, "ok:+2");
        check(ok, "narrate_verdict: returns true for Success");
        check(std::strstr(say_buf, "ok:+2") != nullptr,
              "narrate_verdict(Success): say contains the outcome text");
        // Fail → outcome + re-acquiring.
        std::memset(say_buf, 0, sizeof(say_buf));
        ok = narrate_verdict(say_buf, sizeof(say_buf), Verdict::Fail, "FAIL:no-change");
        check(ok, "narrate_verdict: returns true for Fail");
        check(std::strstr(say_buf, "FAIL:no-change") != nullptr,
              "narrate_verdict(Fail): say contains the outcome text");
        check(std::strstr(say_buf, "re-acquiring") != nullptr,
              "narrate_verdict(Fail): say contains 're-acquiring'");
        // Pending → no-op.
        std::memset(say_buf, 0, sizeof(say_buf));
        ok = narrate_verdict(say_buf, sizeof(say_buf), Verdict::Pending, "");
        check(!ok,           "narrate_verdict: returns false for Pending");
        check(say_buf[0] == '\0', "narrate_verdict(Pending): say is untouched");
    }

    // Test N3 — cortex routing say: blocked ahead → "Routing around hazard";
    //           boxed_in → "Boxed in — digging out"; open → "Exploring for resources".
    {
        ShmBrainCtx sc{};
        fill_perception(sc.perception);
        sc.have_perception   = true;
        sc.gather_block_cat  = 0u;    // no gather phase → forces explore branch in emit_action
        sc.has_seen_resource = false;
        sc.gather_item_cat   = 0u;
        // Wipe LOG from perception so we land in the explore (not chop) branch.
        for (int i = 0; i < shm::RawPerception::kVisRays; ++i) {
            if (sc.perception.vision[i].cat == shm::block::LOG)
                sc.perception.vision[i].cat = shm::block::AIR;
        }
        // Set a close obstacle straight ahead (aheadDist < 4).
        const int mC = shm::RawPerception::kVisCols / 2, mR = shm::RawPerception::kVisRows / 2;
        sc.perception.vision[mR * shm::RawPerception::kVisCols + mC].dist = 2.0f;
        sc.perception.vision[mR * shm::RawPerception::kVisCols + mC].cat  = shm::block::SOLID;
        sc.cortex_heading.dir_x   = 0.5f; sc.cortex_heading.dir_z = 0.5f;
        sc.cortex_heading.boxed_in = false;
        DataTap ttc = make_shm_datatap(sc);
        GameAction exA{}; exA.action_kind = kActionMoveTo;
        ttc.emit_action(ttc.ctx, &exA);
        check(std::strstr(sc.command.say, "Routing around hazard") != nullptr,
              "cortex routing: blocked ahead (aheadDist < 4) → say 'Routing around hazard'");
        // Boxed-in case: all peril, no open direction.
        sc.cortex_heading.boxed_in = true;
        sc.has_explore = false;   // force re-pick so boxed_in condition is evaluated
        ttc.emit_action(ttc.ctx, &exA);
        check(std::strstr(sc.command.say, "Boxed in") != nullptr,
              "cortex routing: boxed_in=true → say 'Boxed in — digging out'");
        // Open terrain: clear ahead + not boxed_in → "Exploring for resources".
        sc.cortex_heading.boxed_in = false;
        sc.perception.vision[mR * shm::RawPerception::kVisCols + mC].dist = 32.0f;
        sc.perception.vision[mR * shm::RawPerception::kVisCols + mC].cat  = shm::block::AIR;
        sc.has_explore = false;   // force re-pick again
        ttc.emit_action(ttc.ctx, &exA);
        check(std::strstr(sc.command.say, "Exploring") != nullptr,
              "cortex routing: open terrain + not boxed → say 'Exploring for resources'");
    }

    if (failures == 0) {
        std::puts("\nvoyager_brain_test: all checks PASS — the SHM brain seam + emit translation work.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_brain_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
