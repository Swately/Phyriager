// apps/voyager_agent/tests/voyager_shm_test.cpp
// voyager_shm_test — validates the Phyriager "grifo": the cross-process SHM data tap
// (RawPerception mod->brain, RawCommand brain->mod) via ipc::ShmRegion's seqlock.
//
// Same-process create+open round-trip here (no Minecraft, no second process) — this
// exercises CreateFileMapping/MapViewOfFile (Windows) + the begin_write /
// try_read_consistent seqlock, which is the exact mechanism the dll (writer) and the
// external brain (reader) use across processes.
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstring>

using namespace phyriad::voyager::shm;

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

    if (failures == 0) {
        std::puts("\nvoyager_shm_test: all checks PASS — the grifo (cross-process SHM tap) works.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_shm_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
