// apps/voyager_agent/tests/voyager_shm_test.cpp
// voyager_shm_test — validates the Phyriager "grifo": the cross-process SHM data tap
// (RawPerception mod->brain, RawCommand brain->mod) via ipc::ShmRegion's seqlock.
//
// Same-process create+open round-trip here (no Minecraft, no second process) — this
// exercises CreateFileMapping/MapViewOfFile (Windows) + the begin_write /
// try_read_consistent seqlock, which is the exact mechanism the dll (writer) and the
// external brain (reader) use across processes.
#include "voyager/ShmChannels.hpp"
#include "voyager/ShmDataTap.hpp"          // drop-collect preemption seam (emit_action)
#include "voyager/pods/ActionPods.hpp"     // GameAction + kAction* for the emit path

#include <cstdio>
#include <cstring>

using namespace phyriad::voyager::shm;
using namespace phyriad::voyager;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else       { std::fprintf(stdout, "PASS: %s\n", what); }
}
} // namespace

int main() {
    std::puts("=== voyager_shm_test (the Phyriager grifo) ===");

    // ── Perception channel: mod (producer) -> brain (consumer) ─────────────────
    auto prod = PerceptionRegion::create(kPerceptionName, kPerceptionMagic, kChannelVersion);
    check(prod.has_value(), "perception: create (mod side)");
    auto cons = PerceptionRegion::open(kPerceptionName, kPerceptionMagic, kChannelVersion);
    check(cons.has_value(), "perception: open (brain side)");

    if (prod.has_value()) {
        auto g = prod->begin_write();
        RawPerception& p = prod->payload();
        p.game_tick = 1234u;
        p.px = 10.5f; p.py = 64.0f; p.pz = -3.25f;
        p.yaw = 90.0f; p.health = 18.0f; p.food = 17u;
        p.on_ground = 1u; p.in_water = 0u;
        std::strncpy(p.biome, "desert", sizeof(p.biome) - 1u);
        p.vision[0].cat = block::LOG;       // a visible log in the FOV sight fan
        p.vision[0].dist = 8.0f;
        p.entity_count = 1u;
        p.entities[0].cat = static_cast<std::uint8_t>(ent::HOSTILE);
        p.entities[0].dx = 3.0f; p.entities[0].flags = 1u;
        p.vitals.is_day = 1; p.vitals.air = 300; p.vitals.caps = caps::PICKAXE;
        p.inv_count = 1u;
        p.inv[0].item_cat = 3u; p.inv[0].count = 5u;
    }

    RawPerception snap{};
    check(cons.has_value() && cons->try_read_consistent(&snap),
          "perception: try_read_consistent");
    check(snap.game_tick == 1234u && snap.px == 10.5f && snap.pz == -3.25f,
          "perception: player fields round-trip");
    check(snap.health == 18.0f && snap.food == 17u, "perception: health/food round-trip");
    check(std::strcmp(snap.biome, "desert") == 0, "perception: biome round-trips");
    check(snap.vision[0].cat == block::LOG && snap.vision[0].dist == 8.0f,
          "perception: FOV sight fan round-trips");
    check(snap.entity_count == 1u && snap.entities[0].cat == ent::HOSTILE &&
          snap.entities[0].dx == 3.0f && snap.entities[0].flags == 1u,
          "perception: visible entities round-trip");
    check(snap.vitals.is_day == 1 && snap.vitals.air == 300 && snap.vitals.caps == caps::PICKAXE,
          "perception: HUD vitals round-trip");
    check(snap.inv_count == 1u && snap.inv[0].count == 5u, "perception: inventory round-trips");

    // ── Command channel: brain (producer) -> mod (consumer) ────────────────────
    auto brain = CommandRegion::create(kCommandName, kCommandMagic, kChannelVersion);
    check(brain.has_value(), "command: create (brain side)");
    auto mod = CommandRegion::open(kCommandName, kCommandMagic, kChannelVersion);
    check(mod.has_value(), "command: open (mod side)");

    if (brain.has_value()) {
        auto g = brain->begin_write();
        RawCommand& c = brain->payload();
        c.seq = 7u;
        c.walk = 1u; c.jump = 0u; c.attack = 1u;
        c.yaw = 135.0f; c.pitch = 10.0f;
        c.has_move = 1u; c.move_x = 100.0f; c.move_z = -50.0f;
    }

    RawCommand csnap{};
    check(mod.has_value() && mod->try_read_consistent(&csnap), "command: try_read_consistent");
    check(csnap.seq == 7u && csnap.walk == 1u && csnap.attack == 1u && csnap.jump == 0u,
          "command: key states round-trip");
    check(csnap.has_move == 1u && csnap.move_x == 100.0f && csnap.move_z == -50.0f,
          "command: move target round-trips");
    check(csnap.yaw == 135.0f && csnap.pitch == 10.0f, "command: look round-trips");

    // ── ShmDataTap drop-collect PREEMPTION (auditor findings a/b/c) ─────────────
    // The PRIORITY drop-collect pre-empt in shm_emit_action walks the agent onto a dropped
    // item before the LLM's action. Regressions it must not have: (a) hijacking for an
    // elevated/sunken drop it can never walk to; (b) hijacking forever with no give-up; and
    // it must (4) preserve the verifier's InvCategoryDelta expectation during an active gather.
    // Drive the real seam (make_shm_datatap → emit_action) with crafted perceptions.
    std::puts("\n--- drop-collect preemption (FIX 1 vertical gate / FIX 2 give-up / FIX 4 expectation) ---");

    // Place ONE ITEM drop at (dx,dy,dz) relative to a fixed origin at this game_tick; preserves
    // ctx.drop_collect (commitment/blacklist) across calls so multi-tick give-up can be exercised.
    auto set_drop = [](ShmBrainCtx& c, float dx, float dy, float dz, std::uint64_t tick,
                       std::uint8_t gather_cat, std::uint16_t gather_item) {
        c.have_perception = true;
        c.perception.game_tick = tick;
        c.perception.px = 0.0f; c.perception.py = 64.0f; c.perception.pz = 0.0f;
        c.perception.entity_count = 1u;
        c.perception.entities[0] = {};
        c.perception.entities[0].cat = static_cast<std::uint8_t>(ent::ITEM);
        c.perception.entities[0].dx = dx; c.perception.entities[0].dy = dy; c.perception.entities[0].dz = dz;
        c.gather_block_cat = gather_cat;
        c.gather_item_cat  = gather_item;
        c.command.say[0]   = '\0';     // clear so we can detect whether emit_action pre-empted
        c.command.has_move = 0u; c.command.attack = 0u;
    };
    auto is_collecting = [](const ShmBrainCtx& c) {
        return std::strncmp(c.command.say, "Collecting drop", 15) == 0;
    };
    GameAction look{}; look.action_kind = kActionLookAt;   // benign fallthrough → say "Looking around"

    // (i) FIX 1 — a drop 2 m away but 6 m UP (on the canopy) is NOT walk-collectable → no hijack.
    {
        ShmBrainCtx ctx{}; DataTap tap = make_shm_datatap(ctx);
        set_drop(ctx, 2.0f, 6.0f, 0.0f, 1000u, block::LOG, item::WOOD);
        tap.emit_action(tap.ctx, &look);
        check(!is_collecting(ctx), "drop-collect: elevated drop (dy=+6) does NOT pre-empt (FIX 1)");
    }
    // Contrast: the SAME drop at dy=0 DOES pre-empt, steers, and (FIX 4) keeps the expectation.
    {
        ShmBrainCtx ctx{}; DataTap tap = make_shm_datatap(ctx);
        set_drop(ctx, 2.0f, 0.0f, 0.0f, 1000u, block::LOG, item::WOOD);
        tap.emit_action(tap.ctx, &look);
        check(is_collecting(ctx), "drop-collect: same drop at dy=0 DOES pre-empt (walk-collectable)");
        check(ctx.command.has_move == 1u && ctx.command.attack == 0u,
              "drop-collect: pre-empt steers onto the drop (has_move=1, attack=0)");
        check(ctx.want.kind == ExpectKind::InvCategoryDelta && ctx.want.cat == item::WOOD,
              "drop-collect: FIX 4 keeps InvCategoryDelta(WOOD) during an active gather");
    }
    // FIX 4 other branch: a stray drop with NO gather phase pre-empts but zeroes the expectation.
    {
        ShmBrainCtx ctx{}; DataTap tap = make_shm_datatap(ctx);
        set_drop(ctx, 2.5f, 0.0f, 0.0f, 3000u, /*gather_cat=*/0u, /*gather_item=*/0u);
        tap.emit_action(tap.ctx, &look);
        check(is_collecting(ctx), "drop-collect: stray drop (not gathering) still pre-empts");
        check(ctx.want.kind == ExpectKind::None,
              "drop-collect: FIX 4 zeroes want when NOT gathering (pure navigation)");
    }
    // (ii)+(iii) FIX 2 — a reachable in-band drop that never gets closer is blacklisted (~40 ticks)
    // and the pre-empt released; the blacklist then expires (~600 ticks) so it is collectable again.
    {
        ShmBrainCtx ctx{}; DataTap tap = make_shm_datatap(ctx);
        set_drop(ctx, 2.5f, 0.0f, 0.0f, 2000u, block::LOG, item::WOOD);   // d^2=6.25, in band
        tap.emit_action(tap.ctx, &look);
        check(is_collecting(ctx), "drop-collect: reachable in-band drop pre-empts (commit)");

        std::uint64_t release_tick = 0u;
        for (std::uint64_t t = 2001u; t <= 2060u; ++t) {
            set_drop(ctx, 2.5f, 0.0f, 0.0f, t, block::LOG, item::WOOD);   // same drop, held distance
            tap.emit_action(tap.ctx, &look);
            if (!is_collecting(ctx)) { release_tick = t; break; }
        }
        check(release_tick != 0u && (release_tick - 2000u) <= 41u,
              "drop-collect: FIX 2 non-closing drop blacklisted after ~40 ticks → pre-empt released");

        // Still blacklisted a few ticks later → must stay released (no re-hijack).
        set_drop(ctx, 2.5f, 0.0f, 0.0f, release_tick + 5u, block::LOG, item::WOOD);
        tap.emit_action(tap.ctx, &look);
        check(!is_collecting(ctx), "drop-collect: blacklisted drop stays released (no re-hijack)");

        // Past the ~600-tick expiry → the blacklist lapses and the drop is collectable again.
        set_drop(ctx, 2.5f, 0.0f, 0.0f, release_tick + 601u, block::LOG, item::WOOD);
        tap.emit_action(tap.ctx, &look);
        check(is_collecting(ctx), "drop-collect: blacklist expires (~600 ticks) → drop collectable again");
    }

    if (failures == 0) {
        std::puts("\nvoyager_shm_test: all checks PASS — the grifo (cross-process SHM tap) works.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_shm_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
