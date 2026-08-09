// apps/voyager_agent/tests/voyager_substrate_test.cpp
// WAVE 1b — the batched perception bump (substrate for the maintenance loops MP-1..MP-5).
//
// Proves the ADDITIVE v3 contract WITHOUT Minecraft (the live populate-honestly check is the
// supervisor's coordinated relaunch). The four loop-substrate fields all append after sounds[],
// so every PRE-EXISTING field keeps its offset — the static_asserts below are that proof.
//   T0  ABI: sizeof(RawPerception)==2904, kChannelVersion==4, nested-struct sizes (compile gate too).
//   T1  Additive: every pre-existing field offset is UNCHANGED; the new fields sit after sounds[].
//   T2  Back-compat shape: a zero-initialised snapshot reads all new fields as zero/default
//       (interact_count 0, is_container_open 0, gear empty, container empty) — gate 2 of the handoff.
//   T3  Round-trip: the honest data the loops read survives the struct — own gear + durability (MP-2),
//       Ent BABY|BREEDABLE flags (MP-1b), a ripe-wheat interactable maturity 7 (MP-1b), an OPEN-chest
//       slot (MP-3).
#include "voyager/ShmChannels.hpp"

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <type_traits>

using namespace phyriad::voyager;
using RP = shm::RawPerception;

// ── Compile-time ABI guards (gate 1): the contract is exactly the pinned v4 layout. ──
static_assert(sizeof(RP) == 3928, "ABI v6: RawPerception must be 3928 bytes (v4 fan 2904 + chat_count + chat[4] of {sender[20],text[236]} = +1024; every prior offset unchanged)");
static_assert(shm::kChannelVersion == 6u, "ABI v6: kChannelVersion must be 6 (addressed-chat ingress + public-speech egress)");
static_assert(sizeof(RP::GearSlot) == 4 && sizeof(RP::Interact) == 16 && sizeof(RP::ContainerSlot) == 4,
              "ABI v4: nested perception struct sizes pinned (only vision[] element COUNT changed)");
static_assert(RP::kVisCols == 21 && RP::kVisRows == 11 && RP::kVisRays == 231,
              "ABI v4: FOV fan v2 is 21×11 = 231 rays");

// ── Layout proof: offsets ≤ vision are UNCHANGED from v3; everything after shifts +1408. ──
static_assert(offsetof(RP, game_tick)    == 0,    "unchanged: game_tick offset");
static_assert(offsetof(RP, vitals)       == 60,   "unchanged: vitals offset");
static_assert(offsetof(RP, entity_count) == 136,  "unchanged: entity_count offset");
static_assert(offsetof(RP, entities)     == 140,  "unchanged: entities offset");
static_assert(offsetof(RP, inv)          == 400,  "unchanged: inv offset");
static_assert(offsetof(RP, vision)       == 528,  "unchanged: vision start offset (fan grew in place)");
// ── Everything after vision[231] (ends @2375) shifts +1408 vs v3. ──
static_assert(offsetof(RP, snd_count)    == 2376, "v4: snd_count after vision[231] (v3 968 + 1408)");
static_assert(offsetof(RP, sounds)       == 2380, "v4: sounds after snd_count (v3 972 + 1408)");
static_assert(offsetof(RP, gear)              == 2636, "v4: gear[] (v3 1228 + 1408)");
static_assert(offsetof(RP, interact_count)    == 2656, "v4: interact_count (v3 1248 + 1408)");
static_assert(offsetof(RP, interactables)     == 2660, "v4: interactables[] (v3 1252 + 1408)");
static_assert(offsetof(RP, is_container_open) == 2788, "v4: is_container_open (v3 1380 + 1408)");
static_assert(offsetof(RP, container)         == 2792, "v4: container[] last (v3 1384 + 1408)");

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}
} // namespace

int main() {
    std::puts("=== voyager_substrate_test (ABI v4 — FOV fan v2 + open_screen) ===");

    // ── T0: the ABI break, runtime-mirrored (the static_asserts above are the build gate). ──
    check(sizeof(RP) == 3928,            "T0: sizeof(RawPerception) == 3928 (ABI v6: v4 fan + chat[4] tail)");
    check(shm::kChannelVersion == 6u,    "T0: kChannelVersion == 6 (ABI v6 addressed-chat ingress + public-speech egress)");
    check(RP::kGearSlots == 5 && RP::kMaxInteract == 8 && RP::kMaxContainer == 27,
          "T0: capacities pinned (gear 5, interact 8, container 27)");

    // ── T2: back-compat shape — a zeroed snapshot reads every new field as zero/default. ──
    {
        RP p; std::memset(&p, 0, sizeof(p));
        bool gear_empty = true, cont_empty = true;
        for (int i = 0; i < RP::kGearSlots; ++i)
            if (p.gear[i].item_id != 0 || p.gear[i].durability_pct != 0) gear_empty = false;
        for (int i = 0; i < RP::kMaxContainer; ++i)
            if (p.container[i].item_id != 0 || p.container[i].count != 0) cont_empty = false;
        check(p.interact_count == 0,    "T2: zeroed snapshot → interact_count == 0 (nothing in reach)");
        check(p.is_container_open == 0, "T2: zeroed snapshot → is_container_open == 0 (no chest open)");
        check(gear_empty,               "T2: zeroed snapshot → gear[] all empty (item_id 0)");
        check(cont_empty,               "T2: zeroed snapshot → container[] all empty");
    }

    // ── T3: round-trip — the honest loop-substrate data the loops read survives the struct. ──
    {
        RP p; std::memset(&p, 0, sizeof(p));

        // MP-2: the agent holds a 73%-durability iron pickaxe in the main hand; helmet worn full.
        p.gear[shm::gear::MAINHAND] = { /*item_id*/ 1234, /*dura%*/ 73, shm::gear::MAINHAND };
        p.gear[shm::gear::HELMET]   = { /*item_id*/ 567,  /*dura%*/ 255 /*N/A*/, shm::gear::HELMET };
        check(p.gear[0].slot_kind == shm::gear::MAINHAND && p.gear[0].durability_pct == 73,
              "T3: gear[MAINHAND] carries item_id + durability% (MP-2 equipment loop)");
        check(p.gear[1].durability_pct == 255, "T3: a non-damageable worn item reads durability_pct 255 (N/A)");

        // MP-1b: a seen baby+breedable cow (visual cues) in the first entity slot.
        p.entity_count = 1;
        p.entities[0].cat   = static_cast<std::uint8_t>(shm::ent::PASSIVE);
        p.entities[0].flags = shm::entflag::BABY | shm::entflag::BREEDABLE;
        check((p.entities[0].flags & shm::entflag::BABY) && (p.entities[0].flags & shm::entflag::BREEDABLE),
              "T3: Ent.flags carries BABY|BREEDABLE (MP-1b husbandry)");

        // MP-1b: a ripe wheat within reach — interactables[] with maturity 7.
        p.interact_count = 1;
        p.interactables[0] = { /*dx*/ 1.0f, /*dy*/ 0.0f, /*dz*/ 0.5f,
                               shm::interact::CROP, /*state=age*/ 7, /*pad*/ 0 };
        check(p.interactables[0].kind == shm::interact::CROP && p.interactables[0].state == 7,
              "T3: a ripe wheat shows in interactables with maturity 7 (MP-1b harvest)");

        // MP-3: an open chest holding 12 oak planks in slot 0.
        p.is_container_open = 1;
        p.container[0] = { /*item_id*/ 42, /*count*/ 12 };
        check(p.is_container_open == 1 && p.container[0].item_id == 42 && p.container[0].count == 12,
              "T3: an OPEN chest shows its contents in container[] (MP-3 storage)");
    }

    if (failures == 0) { std::puts("\nvoyager_substrate_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_substrate_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
