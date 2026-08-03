// apps/voyager_agent/tests/voyager_drops_test.cpp
// FR-PHYRIAGER-9 — outcome-aware verification (public drop tables) unit tests.
//
// T1 — the baked coarse table answers known queries: LOG→WOOD 1.0 (no tool); STONE→STONE 1.0
//      gated on a pickaxe; LEAVES→a rare (~5%) non-wood drop.
// T2 — load() reads the real JSON: provenance (_count) + refined numbers agree with the bake.
// T3 — DETERMINISTIC break with no drop + no pickaxe → "needs-tool", NOT an aim failure.
// T4 — PROBABILISTIC break does not fail on a dropless attempt (it counts vs the rate).
// T5 — COLLECTION window: a visible ent::ITEM keeps the verdict Pending (the drop is being
//      picked up) instead of a premature fail; a real deterministic miss still fails.
//
// No Ollama, no SHM transport, no Minecraft — pure logic over RawPerception PODs.
#include "voyager/ProjectPaths.hpp"   // derived paths — no drive letters
#include "voyager/DropKnowledge.hpp"
#include "voyager/VerifierHolon.hpp"
#include "voyager/AgentBlackboard.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstdlib>   // std::getenv
#include <cstring>
#include <cmath>

using namespace phyriad::voyager;
namespace bc = phyriad::voyager::shm::block;
namespace ic = phyriad::voyager::shm::item;
namespace cp = phyriad::voyager::shm::caps;

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// A blank perception with N items of `cat` in the inventory and an optional ITEM entity.
shm::RawPerception perc_with(std::uint16_t inv_cat, std::uint16_t inv_count,
                             std::uint64_t gtick, bool item_entity = false,
                             float item_dx = 3.0f) {
    shm::RawPerception p{};
    std::memset(&p, 0, sizeof(p));
    p.game_tick = gtick;
    p.vitals.air = 300;
    if (inv_count > 0u) {
        p.inv_count = 1u;
        p.inv[0].item_cat = inv_cat; p.inv[0].count = inv_count;
    }
    if (item_entity) {
        p.entity_count = 1u;
        p.entities[0].cat = static_cast<std::uint8_t>(shm::ent::ITEM);
        p.entities[0].dx = item_dx; p.entities[0].dz = 0.0f;
    }
    return p;
}
} // namespace

// T1 — baked coarse table queries (no file needed).
static void test_T1_baked_queries() {
    DropKnowledge dk;   // constructor bakes the verified coarse table

    const DropExpectation log = dk.expected_drops(bc::LOG, /*caps=*/0);
    check(log.item_cat == ic::WOOD,        "T1a: LOG → item_cat WOOD");
    check(std::fabs(log.base_chance - 1.0f) < 1e-3f, "T1b: LOG → base_chance 1.0 (deterministic)");
    check(!log.needs_tool && log.expects_item, "T1c: LOG → no tool needed, a drop is expected");

    const DropExpectation stone0 = dk.expected_drops(bc::STONE, /*caps=*/0);
    check(stone0.item_cat == ic::STONE,    "T1d: STONE → item_cat STONE");
    check(stone0.needs_tool,               "T1e: STONE → needs a tool (pickaxe gate)");
    check(!stone0.has_tool && !stone0.expects_item,
          "T1f: STONE without a pickaxe → has_tool=false, NO drop expected");

    const DropExpectation stoneP = dk.expected_drops(bc::STONE, /*caps=*/cp::PICKAXE);
    check(stoneP.has_tool && stoneP.expects_item,
          "T1g: STONE WITH a pickaxe → drop expected");

    const DropExpectation leaves = dk.expected_drops(bc::LEAVES, /*caps=*/0);
    check(leaves.item_cat != ic::WOOD,     "T1h: LEAVES primary drop is NOT wood (sapling, not log)");
    check(leaves.base_chance > 0.0f && leaves.base_chance < 0.5f,
          "T1i: LEAVES → low (~5%) probabilistic chance");
    std::printf("  T1 LEAVES base_chance=%.3f (expected ~0.05); expected_attempts=%u\n",
                static_cast<double>(leaves.base_chance),
                DropKnowledge::expected_attempts(leaves.base_chance));
}

// T2 — load() from the real JSON: provenance + refined values agree.
static void test_T2_load_provenance() {
    DropKnowledge dk;
    const char* env = std::getenv("PHYRIAGER_DROPS_JSON");
    const char* path = env ? env : paths::temp_data_file("block_drops");
    const bool ok = dk.load(path);
    if (!ok) {
        std::printf("  T2: data file not found at '%s' — baked table still valid (honest degrade)\n", path);
        check(dk.expected_drops(bc::LOG, 0).item_cat == ic::WOOD,
              "T2a: baked LOG→WOOD holds without the file");
        return;
    }
    // VERSION-PINNED PROVENANCE. This is a content fact about the harvested jar, not a logic
    // invariant, so it legitimately changes with the game version and MUST be re-measured (never
    // guessed) on a bump. Measured: 26.1.2 -> 1085, 26.2 -> 1113 loot tables.
    check(dk.source_count() == 1113u, "T2a: provenance — _count == 1113 loot tables (26.2)");
    check(dk.expected_drops(bc::LOG, 0).item_cat == ic::WOOD,
          "T2b: refined LOG→WOOD 1.0 from the file");
    check(dk.expected_drops(bc::STONE, cp::PICKAXE).item_cat == ic::STONE,
          "T2c: refined STONE→STONE (cobblestone) from the file");
    const DropExpectation lv = dk.expected_drops(bc::LEAVES, 0);
    check(lv.base_chance > 0.0f && lv.base_chance < 0.5f,
          "T2d: refined LEAVES probabilistic chance from the file");
    std::printf("  T2 loaded %u tables; LEAVES chance=%.3f\n",
                dk.source_count(), static_cast<double>(lv.base_chance));
}

// T3 — deterministic break, no drop, no pickaxe → "needs-tool" (not a puntería fail).
static void test_T3_needs_tool() {
    DropKnowledge dk;
    AgentBlackboard bb{}; VerifierState st{};
    bb.expectation = { ExpectKind::InvCategoryDelta, ic::STONE, 1.0f, 0.0f, 0.0f };

    OutcomeContext octx{};
    octx.enabled = true;
    octx.expect  = dk.expected_drops(bc::STONE, /*caps=*/0);   // no pickaxe held
    octx.item_seen_nearby = false;

    // Break stone with bare hands → no stone enters the inventory (ever).
    shm::RawPerception p = perc_with(ic::STONE, 0, /*gtick=*/0);
    verify_tick(p, bb, st, &octx);
    check(bb.verdict == Verdict::Fail, "T3a: stone without a pickaxe → Fail (no drop is possible)");
    check(std::strstr(bb.last_outcome, "needs-tool") != nullptr,
          "T3b: the reason is 'needs-tool' (get a pickaxe) — NOT 'no-change'/aim failure");
    std::printf("  T3 last_outcome='%s'\n", bb.last_outcome);
}

// T4 — probabilistic break does NOT penalize a dropless attempt.
static void test_T4_probabilistic_no_penalty() {
    DropKnowledge dk;
    AgentBlackboard bb{}; VerifierState st{};
    // Expect the rare LEAVES drop (OTHER), matching the table's primary probabilistic item.
    const DropExpectation lv = dk.expected_drops(bc::LEAVES, 0);
    bb.expectation = { ExpectKind::InvCategoryDelta, lv.item_cat, 1.0f, 0.0f, 0.0f };

    OutcomeContext octx{};
    octx.enabled = true;
    octx.expect  = lv;
    octx.item_seen_nearby = false;

    // First tick: baseline + within the break window → Pending, not Fail.
    shm::RawPerception p0 = perc_with(lv.item_cat, 0, /*gtick=*/0);
    verify_tick(p0, bb, st, &octx);
    check(bb.verdict == Verdict::Pending, "T4a: probabilistic — a fresh attempt is Pending, not Fail");

    // One full break window elapses with no drop → counts as ONE attempt, still Pending.
    shm::RawPerception p1 = perc_with(lv.item_cat, 0, /*gtick=*/120);
    verify_tick(p1, bb, st, &octx);
    check(bb.verdict == Verdict::Pending,
          "T4b: a dropless probabilistic attempt does NOT fail (it is expected)");
    check(st.attempts == 1u, "T4c: the attempt was counted (cost-aware, not brute-force)");
    check(std::strstr(bb.last_outcome, "prob") != nullptr,
          "T4d: last_outcome reports the probabilistic attempt count vs the expected rate");
    std::printf("  T4 last_outcome='%s' attempts=%u\n", bb.last_outcome, st.attempts);
}

// T5 — collection window: a visible drop keeps it Pending; a real miss fails.
static void test_T5_collection_window() {
    DropKnowledge dk;
    const DropExpectation logE = dk.expected_drops(bc::LOG, 0);   // deterministic WOOD 1.0

    // (i) Drop is visible nearby → Pending "collecting" even well past the blind watchdog.
    {
        AgentBlackboard bb{}; VerifierState st{};
        bb.expectation = { ExpectKind::InvCategoryDelta, ic::WOOD, 1.0f, 0.0f, 0.0f };
        OutcomeContext octx{}; octx.enabled = true; octx.expect = logE;
        // baseline tick
        shm::RawPerception p0 = perc_with(ic::WOOD, 0, 0, /*item*/true, /*dx*/3.0f);
        octx.item_seen_nearby = true;
        verify_tick(p0, bb, st, &octx);
        // far past kWatchdogTicks (100) AND past kCollectWindowTicks (150), drop still visible
        shm::RawPerception p1 = perc_with(ic::WOOD, 0, 300, /*item*/true, /*dx*/3.0f);
        verify_tick(p1, bb, st, &octx);
        check(bb.verdict == Verdict::Pending,
              "T5a: a visible drop keeps the verdict Pending (no premature fail while collecting)");
        check(std::strstr(bb.last_outcome, "collecting") != nullptr,
              "T5b: last_outcome says 'collecting' (the honest fall+pickup window)");
    }

    // (ii) No drop ever appears + window elapsed → genuine deterministic miss → Fail "no-drop".
    {
        AgentBlackboard bb{}; VerifierState st{};
        bb.expectation = { ExpectKind::InvCategoryDelta, ic::WOOD, 1.0f, 0.0f, 0.0f };
        OutcomeContext octx{}; octx.enabled = true; octx.expect = logE; octx.item_seen_nearby = false;
        shm::RawPerception p0 = perc_with(ic::WOOD, 0, 0);
        verify_tick(p0, bb, st, &octx);
        shm::RawPerception p1 = perc_with(ic::WOOD, 0, 200);   // past kCollectWindowTicks, no item seen
        verify_tick(p1, bb, st, &octx);
        check(bb.verdict == Verdict::Fail, "T5c: deterministic, correct tool, NO drop in window → Fail");
        check(std::strstr(bb.last_outcome, "no-drop") != nullptr,
              "T5d: the reason is 'no-drop' (a genuine miss) — distinct from 'needs-tool'");
        std::printf("  T5 miss last_outcome='%s'\n", bb.last_outcome);
    }

    // (iii) Success path unchanged: the item lands in inventory → Success.
    {
        AgentBlackboard bb{}; VerifierState st{};
        bb.expectation = { ExpectKind::InvCategoryDelta, ic::WOOD, 1.0f, 0.0f, 0.0f };
        OutcomeContext octx{}; octx.enabled = true; octx.expect = logE;
        shm::RawPerception p0 = perc_with(ic::WOOD, 0, 0);
        verify_tick(p0, bb, st, &octx);
        shm::RawPerception p1 = perc_with(ic::WOOD, 2, 30);    // 2 wood now in inventory
        verify_tick(p1, bb, st, &octx);
        check(bb.verdict == Verdict::Success, "T5e: wood entered inventory → Success (outcome achieved)");
    }
}

// T6 — back-compat: nullptr octx → the FR-1 reactive watchdog is unchanged.
static void test_T6_fr1_backcompat() {
    AgentBlackboard bb{}; VerifierState st{};
    bb.expectation = { ExpectKind::InvCategoryDelta, ic::WOOD, 1.0f, 0.0f, 0.0f };
    shm::RawPerception p0 = perc_with(ic::WOOD, 0, 0);
    verify_tick(p0, bb, st, nullptr);
    check(bb.verdict == Verdict::Pending, "T6a: FR-1 path — Pending before the watchdog");
    shm::RawPerception p1 = perc_with(ic::WOOD, 0, 200);
    verify_tick(p1, bb, st, nullptr);
    check(bb.verdict == Verdict::Fail && std::strstr(bb.last_outcome, "no-change") != nullptr,
          "T6b: FR-1 path — blind watchdog still yields 'FAIL:no-change' (back-compat)");
}

int main() {
    std::puts("=== voyager_drops_test (FR-PHYRIAGER-9 outcome-aware verification) ===");
    test_T1_baked_queries();
    test_T2_load_provenance();
    test_T3_needs_tool();
    test_T4_probabilistic_no_penalty();
    test_T5_collection_window();
    test_T6_fr1_backcompat();
    if (failures == 0) {
        std::puts("\nvoyager_drops_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_drops_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
