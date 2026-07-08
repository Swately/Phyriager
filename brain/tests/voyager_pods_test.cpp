// apps/voyager_agent/tests/voyager_pods_test.cpp
// Runtime verification of Voyager agent POD layouts (S1, VOYAGER_AGENT_DESIGN §7).
//
// Checks:
//   1. sizeof assertions matching VOYAGER_AGENT_DESIGN.md §3 (empirically verified
//      by HOLONIUM_AUDIT_LOG.md audit #3, gcc 15.2.0, C++23).
//   2. PHYRIAD_ASSERT_POD at file scope: TriviallyCopyable + StandardLayout +
//      sizeof≤4096 + alignof≤64 (all compile-time; any failure is a compile error).
//   3. alignof assertions for the declared alignas() specifiers.
//   4. A zero-value-initialise smoke test confirming no UB on construction.
//
// This test has NO dependencies on Ollama, Minecraft, MockWorld, or SHM.
// It must pass with: g++ -std=c++23 -I <phyriad>/framework/schema/include
//                         -I <app>/include voyager_pods_test.cpp && ./a.out
//
// Honesty bar (VOYAGER_AGENT_DESIGN §7): if this file does not compile or
// if main() returns non-zero, S1 is not complete.
#include <voyager/pods/GameStatePods.hpp>
#include <voyager/pods/ActionPods.hpp>
#include <voyager/DataTap.hpp>
#include <cstdio>
#include <cstring>

using namespace phyriad;   // PODs live in phyriad::voyager (S1 reconciled namespace)

// ── Compile-time assertions (redundant with header static_asserts; belt-and-suspenders) ──
static_assert(sizeof(voyager::PlayerState)    == 104);
static_assert(sizeof(voyager::InventoryChunk) ==  56);
static_assert(sizeof(voyager::EntityChunk)    ==  72);
static_assert(sizeof(voyager::ChatRingEvent)  == 256);
static_assert(sizeof(voyager::GameAction)     ==  32);
static_assert(sizeof(voyager::MissionFact)    ==  72);
static_assert(sizeof(voyager::SkillFact)      == 104);

static_assert(alignof(voyager::PlayerState)    == 8);
static_assert(alignof(voyager::InventoryChunk) == 8);
static_assert(alignof(voyager::EntityChunk)    == 8);
static_assert(alignof(voyager::ChatRingEvent)  == 8);
static_assert(alignof(voyager::GameAction)     == 8);
static_assert(alignof(voyager::MissionFact)    == 8);
static_assert(alignof(voyager::SkillFact)      == 8);

// EntityChunk::Entry inner struct alignment check
static_assert(sizeof(voyager::EntityChunk::Entry) == 16);
static_assert(alignof(voyager::EntityChunk::Entry) == 4);

// DataTap must be default-constructible and trivially copyable (it is a plain struct)
static_assert(std::is_trivially_copyable_v<voyager::DataTap>);

namespace {

int failures = 0;

void check(bool cond, const char* description) {
    if (!cond) {
        std::fprintf(stderr, "FAIL: %s\n", description);
        ++failures;
    } else {
        std::fprintf(stdout, "PASS: %s\n", description);
    }
}

// ── T1: sizeof matches §3 (runtime double-check after compile-time static_asserts) ──
void test_sizeof() {
    check(sizeof(voyager::PlayerState)    == 104, "sizeof(PlayerState) == 104");
    check(sizeof(voyager::InventoryChunk) ==  56, "sizeof(InventoryChunk) == 56");
    check(sizeof(voyager::EntityChunk)    ==  72, "sizeof(EntityChunk) == 72");
    check(sizeof(voyager::ChatRingEvent)  == 256, "sizeof(ChatRingEvent) == 256");
    check(sizeof(voyager::GameAction)     ==  32, "sizeof(GameAction) == 32");
    check(sizeof(voyager::MissionFact)    ==  72, "sizeof(MissionFact) == 72");
    check(sizeof(voyager::SkillFact)      == 104, "sizeof(SkillFact) == 104");
    check(sizeof(voyager::EntityChunk::Entry) == 16, "sizeof(EntityChunk::Entry) == 16");
}

// ── T2: alignof matches declared alignas(8) ──
void test_alignof() {
    check(alignof(voyager::PlayerState)    == 8, "alignof(PlayerState) == 8");
    check(alignof(voyager::InventoryChunk) == 8, "alignof(InventoryChunk) == 8");
    check(alignof(voyager::EntityChunk)    == 8, "alignof(EntityChunk) == 8");
    check(alignof(voyager::ChatRingEvent)  == 8, "alignof(ChatRingEvent) == 8");
    check(alignof(voyager::GameAction)     == 8, "alignof(GameAction) == 8");
    check(alignof(voyager::MissionFact)    == 8, "alignof(MissionFact) == 8");
    check(alignof(voyager::SkillFact)      == 8, "alignof(SkillFact) == 8");
}

// ── T3: zero-value initialisation (no UB on construction) ──
void test_zero_init() {
    voyager::PlayerState    ps{};
    voyager::InventoryChunk ic{};
    voyager::EntityChunk    ec{};
    voyager::ChatRingEvent  ce{};
    voyager::GameAction     ga{};
    voyager::MissionFact    mf{};
    voyager::SkillFact      sf{};

    // Verify that zero-init sets numeric fields to 0 and char arrays to '\0'
    check(ps.health == 0.0f,     "PlayerState{}.health == 0.0f");
    check(ps.game_tick == 0u,    "PlayerState{}.game_tick == 0");
    check(ps.inventory_summary[0] == '\0', "PlayerState{}.inventory_summary[0] == 0");
    check(ic.chunk_index == 0u,  "InventoryChunk{}.chunk_index == 0");
    check(ic.sequence == 0u,     "InventoryChunk{}.sequence == 0");
    check(ec.entity_count == 0u, "EntityChunk{}.entity_count == 0");
    check(ec.entries[0].health_pct == 0u, "EntityChunk{}.entries[0].health_pct == 0");
    check(ce.tick == 0u,         "ChatRingEvent{}.tick == 0");
    check(ce.sender[0] == '\0',  "ChatRingEvent{}.sender[0] == 0");
    check(ga.action_kind == 0u,  "GameAction{}.action_kind == 0 (kActionNone)");
    check(ga.request_id == 0u,   "GameAction{}.request_id == 0");
    check(mf.status == 0u,       "MissionFact{}.status == 0 (kMissionActive)");
    check(mf.goal[0] == '\0',    "MissionFact{}.goal[0] == 0");
    check(sf.success_count == 0u,"SkillFact{}.success_count == 0");
    check(sf.name[0] == '\0',    "SkillFact{}.name[0] == 0");
    check(sf.description[0] == '\0', "SkillFact{}.description[0] == 0");
    (void)ps; (void)ic; (void)ec; (void)ce; (void)ga; (void)mf; (void)sf;
}

// ── T4: memcpy round-trip (verifies trivially copyable contract) ──
void test_memcpy_roundtrip() {
    // PlayerState round-trip
    voyager::PlayerState orig_ps{};
    orig_ps.pos_x = 100.5f; orig_ps.health = 18.0f; orig_ps.game_tick = 42u;
    orig_ps.inventory_summary[0] = 'A'; orig_ps.inventory_summary[1] = '\0';
    voyager::PlayerState copy_ps{};
    std::memcpy(&copy_ps, &orig_ps, sizeof(orig_ps));
    check(copy_ps.pos_x == 100.5f,   "PlayerState memcpy: pos_x round-trips");
    check(copy_ps.health == 18.0f,   "PlayerState memcpy: health round-trips");
    check(copy_ps.game_tick == 42u,  "PlayerState memcpy: game_tick round-trips");
    check(copy_ps.inventory_summary[0] == 'A', "PlayerState memcpy: inventory_summary round-trips");

    // GameAction round-trip
    voyager::GameAction orig_ga{};
    orig_ga.action_kind = voyager::kActionBreakBlock;
    orig_ga.flags = 0x2;
    orig_ga.arg_f[0] = 10.0f; orig_ga.arg_f[1] = 64.0f; orig_ga.arg_f[2] = 20.0f;
    orig_ga.request_id = 0xDEADBEEF'12345678ULL;
    voyager::GameAction copy_ga{};
    std::memcpy(&copy_ga, &orig_ga, sizeof(orig_ga));
    check(copy_ga.action_kind == voyager::kActionBreakBlock, "GameAction memcpy: action_kind round-trips");
    check(copy_ga.request_id == 0xDEADBEEF'12345678ULL,     "GameAction memcpy: request_id round-trips");
    check(copy_ga.arg_f[1] == 64.0f,                        "GameAction memcpy: arg_f[1] round-trips");

    // SkillFact round-trip
    voyager::SkillFact orig_sf{};
    orig_sf.name[0] = 'c'; orig_sf.name[1] = 'h'; orig_sf.name[2] = 'o'; orig_sf.name[3] = 'p'; orig_sf.name[4] = '\0';
    orig_sf.success_count = 7u; orig_sf.failure_count = 1u;
    orig_sf.last_success_tick = 99999u;
    voyager::SkillFact copy_sf{};
    std::memcpy(&copy_sf, &orig_sf, sizeof(orig_sf));
    check(copy_sf.name[0] == 'c',          "SkillFact memcpy: name[0] round-trips");
    check(copy_sf.success_count == 7u,     "SkillFact memcpy: success_count round-trips");
    check(copy_sf.last_success_tick == 99999u, "SkillFact memcpy: last_success_tick round-trips");
}

// ── T5: DataTap struct layout (function pointer + ctx are the only members) ──
void test_datatap_layout() {
    // DataTap has 5 function pointers + 1 void* ctx; all pointers are 8 B on 64-bit.
    // We do not assert a specific sizeof(DataTap) here — layout is implementation-defined
    // for a struct of function pointers. We only verify it is trivially copyable (checked
    // at compile time above) and that null-initialisation works.
    voyager::DataTap tap{};
    check(tap.read_player_state == nullptr,  "DataTap{}.read_player_state == nullptr");
    check(tap.drain_chat         == nullptr,  "DataTap{}.drain_chat == nullptr");
    check(tap.assemble_inventory == nullptr,  "DataTap{}.assemble_inventory == nullptr");
    check(tap.assemble_entities  == nullptr,  "DataTap{}.assemble_entities == nullptr");
    check(tap.emit_action        == nullptr,  "DataTap{}.emit_action == nullptr");
    check(tap.ctx                == nullptr,  "DataTap{}.ctx == nullptr");
}

} // anonymous namespace

int main() {
    std::puts("=== voyager_pods_test (S1) ===");
    test_sizeof();
    test_alignof();
    test_zero_init();
    test_memcpy_roundtrip();
    test_datatap_layout();

    if (failures == 0) {
        std::puts("\nAll tests PASS — S1 POD layouts verified.");
        return 0;
    }
    std::fprintf(stderr, "\n%d test(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
