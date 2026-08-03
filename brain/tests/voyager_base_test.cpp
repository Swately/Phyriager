// apps/voyager_agent/tests/voyager_base_test.cpp
// MP-3 · BASE/STORAGE unit tests (PHYRIAGER_MP3_BASE_STORAGE_HANDOFF validation gates a–e).
//
// Builds synthetic RawPerception fixtures (inv_count fullness + interactables + open container +
// light) and verifies the pure decision function base_decide():
//   (a) inventory full + chest reachable        → Deposit the DUMP item (not the tool)
//   (b) full + no chest reachable + has a chest  → PlaceChest
//   (c) at base, dim + has torches               → PlaceTorch
//   (d) open chest holds torches, low on torches → Withdraw
//   (e) inventory roomy, lit base                → None
// plus: base_sync() reuses LandmarkMemory (LmKind::Base) to fill BaseState; fullness hysteresis; the
// exported base_goals()[] registry is well-formed. Zero-alloc by a global operator-new counter (D-2).
//
// W1b dependency: reads interactables[] (CHEST) + is_container_open/container[] — fixtures populate them.
#include "voyager/ItemIds.hpp"
#include "voyager/Base.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/LandmarkMemory.hpp"

#include <cstdio>
#include <cstdlib>

// ── zero-alloc instrumentation ─────────────────────────────────────────────────────────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; void* p = std::malloc(n?n:1); return p; }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace sh = phyriad::voyager::shm;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Fine item-table ids (mirror Base.cpp / item_table_26.1.2.json).
const std::uint16_t kCobble   = item_ids::id_by_name("cobblestone");   // dump
const std::uint16_t kTorch    = item_ids::id_by_name("torch");
const std::uint16_t kChest    = item_ids::id_by_name("chest");
const std::uint16_t kIronPick = item_ids::id_by_name("iron_pickaxe");   // a tool to KEEP
const std::uint16_t kBread    = item_ids::id_by_name("bread");   // food to KEEP

sh::RawPerception make_perception() {
    sh::RawPerception p{};
    p.health = 20.0f; p.food = 20u;
    p.px = 0.0f; p.py = 64.0f; p.pz = 0.0f;
    p.inv_count = 0u;
    p.interact_count = 0u;
    p.is_container_open = 0u;
    p.vitals.light_level = 15;
    return p;
}
void set_inv(sh::RawPerception& p, int slot, std::uint16_t id, std::uint16_t count = 1u) {
    p.inv[slot].item_id = id; p.inv[slot].count = count;
}
void set_interact(sh::RawPerception& p, int idx, std::uint8_t kind, float dx, float dy, float dz) {
    p.interactables[idx].dx = dx; p.interactables[idx].dy = dy; p.interactables[idx].dz = dz;
    p.interactables[idx].kind = kind; p.interactables[idx].state = 0u;
    if (idx + 1 > p.interact_count) p.interact_count = static_cast<std::uint8_t>(idx + 1);
}
void set_container(sh::RawPerception& p, int slot, std::uint16_t id, std::uint16_t count) {
    p.is_container_open = 1u;
    p.container[slot].item_id = id; p.container[slot].count = count;
}
// A BaseState pinned at the agent's spawn (0,64,0) — "at base".
BaseState base_here() {
    BaseState st; st.has_base = true; st.base_x = 0.f; st.base_y = 64.f; st.base_z = 0.f;
    return st;
}

}  // namespace

// ── (a) inventory full + chest reachable → Deposit the DUMP item (keep the tool) ─────────────────
static void test_deposit() {
    std::puts("--- (a) full + chest reachable → Deposit dump item ---");
    sh::RawPerception p = make_perception();
    p.inv_count = 15u;                          // near-full
    set_inv(p, 0, kIronPick);                   // a tool → must be KEPT
    set_inv(p, 1, kCobble, 64u);                // cobblestone → the dump item
    set_interact(p, 0, sh::interact::CHEST, 2.0f, 0.0f, 0.0f);
    BaseState st;
    const BaseDecision d = base_decide(p, st);
    std::printf("  (a) act=%d slot=%u urg=%.1f tgt=(%.1f,%.1f,%.1f)\n", static_cast<int>(d.act),
                d.slot, static_cast<double>(d.urgency),
                static_cast<double>(d.tx), static_cast<double>(d.ty), static_cast<double>(d.tz));
    check(d.act == BaseAct::Deposit,            "(a) act == Deposit");
    check(d.slot == 1u,                         "(a) deposits the cobble slot (1), NOT the tool (0)");
    check(p.inv[d.slot].item_id == kCobble,     "(a) the offloaded slot is the dump item");
    check(d.urgency == base_urg::FULL,          "(a) urgency == FULL");
    check(st.offloading,                        "(a) offloading latch set");
}

// ── (b) full + no chest reachable + has a chest item → PlaceChest ────────────────────────────────
static void test_place_chest() {
    std::puts("--- (b) full + no chest + has chest → PlaceChest ---");
    sh::RawPerception p = make_perception();
    p.inv_count = 15u;
    set_inv(p, 0, kChest, 2u);                  // a chest to place; no interactables nearby
    BaseState st;
    const BaseDecision d = base_decide(p, st);
    std::printf("  (b) act=%d slot=%u urg=%.1f\n", static_cast<int>(d.act), d.slot,
                static_cast<double>(d.urgency));
    check(d.act == BaseAct::PlaceChest,         "(b) act == PlaceChest");
    check(d.slot == 0u,                         "(b) slot == the chest item slot");
    check(d.urgency == base_urg::FULL,          "(b) urgency == FULL");
}

// ── (c) at base, dim + has torches → PlaceTorch ──────────────────────────────────────────────────
static void test_place_torch() {
    std::puts("--- (c) at base, dark + has torches → PlaceTorch ---");
    sh::RawPerception p = make_perception();
    p.inv_count = 5u;                           // roomy
    p.vitals.light_level = 3;                   // dark (<= kDarkLight)
    set_inv(p, 0, kTorch, 16u);
    BaseState st = base_here();                 // standing at base
    const BaseDecision d = base_decide(p, st);
    std::printf("  (c) act=%d slot=%u urg=%.1f\n", static_cast<int>(d.act), d.slot,
                static_cast<double>(d.urgency));
    check(d.act == BaseAct::PlaceTorch,         "(c) act == PlaceTorch");
    check(d.slot == 0u,                         "(c) slot == the torch slot");
    check(d.urgency == base_urg::LIGHT,         "(c) urgency == LIGHT");
}

// ── (d) open chest holds torches, low on torches → Withdraw ──────────────────────────────────────
static void test_withdraw() {
    std::puts("--- (d) open chest has torches, low stock → Withdraw ---");
    sh::RawPerception p = make_perception();
    p.inv_count = 5u;                           // roomy (no offload)
    set_container(p, 3, kTorch, 32u);           // an OPEN chest with torches in slot 3
    BaseState st;                               // no base → near_base false → PlaceTorch suppressed
    const BaseDecision d = base_decide(p, st);
    std::printf("  (d) act=%d slot=%u urg=%.1f\n", static_cast<int>(d.act), d.slot,
                static_cast<double>(d.urgency));
    check(d.act == BaseAct::Withdraw,           "(d) act == Withdraw");
    check(d.slot == 3u,                         "(d) slot == the OPEN-container slot to take from");
    check(d.urgency == base_urg::RESTOCK,       "(d) urgency == RESTOCK");
}

// ── (e) inventory roomy, lit base → None ─────────────────────────────────────────────────────────
static void test_none() {
    std::puts("--- (e) roomy + lit base → None ---");
    sh::RawPerception p = make_perception();
    p.inv_count = 5u;
    p.vitals.light_level = 15;                  // lit
    BaseState st = base_here();
    const BaseDecision d = base_decide(p, st);
    std::printf("  (e) act=%d urg=%.1f\n", static_cast<int>(d.act), static_cast<double>(d.urgency));
    check(d.act == BaseAct::None,               "(e) act == None");
    check(d.urgency == 0.0f,                    "(e) urgency == 0");
    check(d.slot == 0xFFu,                      "(e) slot stays 0xFF");
}

// ── ReturnToBase: full, far from base, nothing to deposit/place here → head to base ──────────────
static void test_return_to_base() {
    std::puts("--- full + far from base + can't store → ReturnToBase ---");
    sh::RawPerception p = make_perception();
    p.inv_count = 15u;                          // full
    p.px = 500.0f; p.pz = 500.0f;               // far from base (0,0)
    set_inv(p, 0, kBread);                      // a keeper; no dump item, no chest item
    BaseState st = base_here();
    const BaseDecision d = base_decide(p, st);
    std::printf("  return act=%d urg=%.1f tgt=(%.0f,%.0f,%.0f)\n", static_cast<int>(d.act),
                static_cast<double>(d.urgency), static_cast<double>(d.tx),
                static_cast<double>(d.ty), static_cast<double>(d.tz));
    check(d.act == BaseAct::ReturnToBase,       "full + far + no local storage → ReturnToBase");
    check(d.tx == 0.0f && d.tz == 0.0f,         "ReturnToBase target == the base coord");
}

// ── fullness hysteresis: latch holds from 15 down to 11, releases at <= kRoomyCount(10) ──────────
static void test_hysteresis() {
    std::puts("--- fullness hysteresis ---");
    sh::RawPerception p = make_perception();
    set_inv(p, 1, kCobble, 64u);
    set_interact(p, 0, sh::interact::CHEST, 2.0f, 0.0f, 0.0f);
    BaseState st;

    p.inv_count = 15u;
    const BaseDecision d1 = base_decide(p, st);
    check(d1.act == BaseAct::Deposit && st.offloading, "hys: 15 slots → Deposit (latch set)");

    p.inv_count = 12u;   // above roomy(10), below full(14) → latch holds, keep clearing
    const BaseDecision d2 = base_decide(p, st);
    check(d2.act == BaseAct::Deposit,                  "hys: 12 slots with latch → still Deposit");

    p.inv_count = 9u;    // <= kRoomyCount → release
    const BaseDecision d3 = base_decide(p, st);
    check(d3.act == BaseAct::None && !st.offloading,   "hys: 9 slots → latch released, None");
}

// ── base_sync(): reuse LandmarkMemory (LmKind::Base) to fill BaseState ───────────────────────────
static void test_base_sync() {
    std::puts("--- base_sync reuses LandmarkMemory ---");
    LandmarkMemory mem;
    Landmark lm{};
    lm.x = 100; lm.y = 64; lm.z = 200; lm.kind = LmKind::Base;
    lm.flags = lmflag::PINNED; lm.ref_id = 0u;
    mem.upsert(lm, /*now_tick*/100u);

    BaseState st;
    base_sync(st, mem, 100.0f, 64.0f, 200.0f);
    std::printf("  base_sync has_base=%d base=(%.0f,%.0f,%.0f)\n", st.has_base,
                static_cast<double>(st.base_x), static_cast<double>(st.base_y),
                static_cast<double>(st.base_z));
    check(st.has_base,                          "base_sync: found the pinned Base landmark");
    check(st.base_x == 100.0f && st.base_y == 64.0f && st.base_z == 200.0f,
                                                "base_sync: BaseState carries the base coord");

    BaseState st2;
    base_sync(st2, LandmarkMemory{}, 0.0f, 0.0f, 0.0f);   // empty placebook → no base
    check(!st2.has_base,                        "base_sync: empty placebook → has_base false");
}

// ── exported registry is well-formed (the supervisor concatenates it) ────────────────────────────
static void test_registry() {
    std::puts("--- base_goals()[] registry ---");
    check(kBaseGoalCount == 4,                          "registry: 4 standing goals");
    bool table = false, furnace = false, chest = false, light = false;
    for (int i = 0; i < kBaseGoalCount; ++i) {
        const auto& g = base_goals()[i];
        if (g.kind == MaintainKind::BaseInfra && g.item == 320u)  table = true;
        if (g.kind == MaintainKind::BaseInfra && g.item == 534u)  furnace = true;
        if (g.kind == MaintainKind::BaseInfra && g.item == 229u)  chest = true;
        if (g.kind == MaintainKind::Light && g.item == kTorch && g.min_count == base_th::kTorchStock)
            light = true;
    }
    check(table && furnace && chest,            "registry: table + furnace + chest BaseInfra goals");
    check(light,                                "registry: Light goal keeps kTorchStock torches");
}

// ── zero-alloc: no heap across every branch (D-2, measured) ──────────────────────────────────────
static void test_zero_alloc() {
    std::puts("--- zero-alloc across all branches ---");
    sh::RawPerception dep = make_perception(); dep.inv_count = 15u; set_inv(dep, 1, kCobble, 64u); set_interact(dep, 0, sh::interact::CHEST, 2.f, 0.f, 0.f);
    sh::RawPerception pc  = make_perception(); pc.inv_count = 15u;  set_inv(pc, 0, kChest, 2u);
    sh::RawPerception tor = make_perception(); tor.inv_count = 5u;  tor.vitals.light_level = 3; set_inv(tor, 0, kTorch, 16u);
    sh::RawPerception wd  = make_perception(); wd.inv_count = 5u;   set_container(wd, 3, kTorch, 32u);
    sh::RawPerception nn  = make_perception(); nn.inv_count = 5u;
    BaseState s_dep, s_pc, s_tor = base_here(), s_wd, s_nn = base_here();

    g_count = true; g_allocs = 0;
    volatile int sink = 0;
    sink += static_cast<int>(base_decide(dep, s_dep).act);
    sink += static_cast<int>(base_decide(pc,  s_pc).act);
    sink += static_cast<int>(base_decide(tor, s_tor).act);
    sink += static_cast<int>(base_decide(wd,  s_wd).act);
    sink += static_cast<int>(base_decide(nn,  s_nn).act);
    g_count = false;
    (void)sink;
    std::printf("  allocations across 5 decide() calls = %zu\n", g_allocs);
    check(g_allocs == 0, "zero heap allocations in base_decide (D-2)");
}

int main() {
    // G-12: symbolic item ids resolve BY NAME at runtime, so a test that reads them must
    // resolve first — otherwise every id is kUnresolved and the assertions below are vacuous.
    item_ids::resolve_from_default_table();
    std::puts("=== voyager_base_test (MP-3 · BASE/STORAGE — chests, home, lighting) ===");

    test_deposit();
    test_place_chest();
    test_place_torch();
    test_withdraw();
    test_none();
    test_return_to_base();
    test_hysteresis();
    test_base_sync();
    test_registry();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_base_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_base_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
