// apps/voyager_agent/tests/voyager_bridge_test.cpp
// voyager_bridge_test — in-repo verification of the bridge-mode DataTap backend
// (VOYAGER_AGENT_DESIGN §8, Phase 1a). NO Minecraft, NO Ollama, NO JNI.
//
// A fake game writer publishes canned perception PODs through the SAME
// architecture::Publisher rings the Fabric mod will eventually fill, and drains the
// action ring the agent emits into. This freezes the channel contract the Java side
// must produce. Exercises every DataTap function pointer over the real transport:
//   - read_player_state: no-data → false; latest-wins after publish
//   - drain_chat: stream drain (count + content), empty re-drain → 0
//   - assemble_inventory: 3 sequence-matched chunks; latest-known after a partial
//   - assemble_entities: partial scan (1..4 chunks) of the newest sequence
//   - emit_action: agent publishes → Java surrogate drains, fields round-trip
#include "voyager/BridgeDataTap.hpp"
#include "voyager/pods/GameStatePods.hpp"
#include "voyager/pods/ActionPods.hpp"

#include <cstdio>
#include <cstring>

using namespace phyriad;
using namespace phyriad::voyager;

namespace {

int failures = 0;

void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else       { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Build an InventoryChunk for (index, sequence) with a recognisable payload.
InventoryChunk make_inv_chunk(std::uint8_t index, std::uint32_t seq, std::uint8_t first_item) {
    InventoryChunk c{};
    c.chunk_index = index;
    c.chunk_count = 3u;
    c.sequence    = seq;
    c.item_id[0]  = first_item;
    c.count[0]    = 64u;
    return c;
}

EntityChunk make_ent_chunk(std::uint8_t index, std::uint32_t seq, std::uint8_t count,
                           float x0) {
    EntityChunk c{};
    c.chunk_index  = index;
    c.entity_count = count;
    c.sequence     = seq;
    if (count > 0u) { c.entries[0].x = x0; c.entries[0].entity_type = 42u;
                      c.entries[0].health_pct = 100u; }
    return c;
}

} // namespace

int main() {
    std::puts("=== voyager_bridge_test (Phase 1a) ===");

    BridgeChannels ch;
    check(bridge_channels_init(ch), "bridge_channels_init succeeds");

    DataTap tap = make_bridge_datatap(ch);
    check(tap.read_player_state  != nullptr, "tap.read_player_state wired");
    check(tap.drain_chat         != nullptr, "tap.drain_chat wired");
    check(tap.assemble_inventory != nullptr, "tap.assemble_inventory wired");
    check(tap.assemble_entities  != nullptr, "tap.assemble_entities wired");
    check(tap.emit_action        != nullptr, "tap.emit_action wired");
    check(tap.ctx == &ch,                    "tap.ctx points at BridgeChannels");

    // ── T1: read_player_state before any publish → false ──────────────────────
    {
        PlayerState ps{};
        check(!tap.read_player_state(tap.ctx, &ps),
              "read_player_state returns false before any publish");
    }

    // ── T2: publish a player → read returns it, fields round-trip ──────────────
    {
        PlayerState w{};
        w.pos_x = 10.5f; w.pos_y = 64.0f; w.pos_z = -3.25f;
        w.health = 18.0f; w.hunger = 17.0f;
        w.biome_id = 7u; w.world_time = 6000; w.game_tick = 42u;
        std::strncpy(w.inventory_summary, "{\"log\":4}", sizeof(w.inventory_summary) - 1u);
        check(bridge_publish_player(ch, w), "fake writer publishes PlayerState");

        PlayerState ps{};
        check(tap.read_player_state(tap.ctx, &ps), "read_player_state true after publish");
        check(ps.pos_x == 10.5f && ps.pos_z == -3.25f, "PlayerState coords round-trip");
        check(ps.health == 18.0f && ps.game_tick == 42u, "PlayerState health/tick round-trip");
        check(std::strcmp(ps.inventory_summary, "{\"log\":4}") == 0,
              "PlayerState inventory_summary round-trips");
    }

    // ── T3: latest-wins — two publishes, read keeps the newest ─────────────────
    {
        PlayerState a{}; a.game_tick = 100u; a.pos_x = 1.0f;
        PlayerState b{}; b.game_tick = 101u; b.pos_x = 2.0f;
        bridge_publish_player(ch, a);
        bridge_publish_player(ch, b);
        PlayerState ps{};
        check(tap.read_player_state(tap.ctx, &ps), "read after double-publish true");
        check(ps.game_tick == 101u && ps.pos_x == 2.0f, "latest-wins: newest snapshot kept");
    }

    // ── T4: chat stream — drain count + content, then empty → 0 ────────────────
    {
        ChatRingEvent e1{}; e1.tick = 5u; std::strncpy(e1.sender, "Swately", 31);
        std::strncpy(e1.message, "hello agent", 207);
        ChatRingEvent e2{}; e2.tick = 6u; std::strncpy(e2.sender, "Server", 31);
        std::strncpy(e2.message, "good luck", 207);
        check(bridge_publish_chat(ch, e1) && bridge_publish_chat(ch, e2),
              "fake writer publishes 2 chat events");

        ChatRingEvent out[8]{};
        const std::uint32_t n = tap.drain_chat(tap.ctx, out, 8u);
        check(n == 2u, "drain_chat returns 2 events");
        check(std::strcmp(out[0].message, "hello agent") == 0, "chat[0] content round-trips");
        check(std::strcmp(out[1].sender, "Server") == 0, "chat[1] sender round-trips");

        const std::uint32_t n2 = tap.drain_chat(tap.ctx, out, 8u);
        check(n2 == 0u, "drain_chat returns 0 on empty re-drain (stream semantics)");
    }

    // ── T5: inventory — 3 sequence-matched chunks assemble ─────────────────────
    {
        InventoryChunk set[3] = {
            make_inv_chunk(0u, 7u, /*first_item=*/3u),
            make_inv_chunk(1u, 7u, 5u),
            make_inv_chunk(2u, 7u, 1u),
        };
        check(bridge_publish_inventory(ch, set), "fake writer publishes 3 inventory chunks (seq 7)");

        InventoryChunk got[3]{};
        check(tap.assemble_inventory(tap.ctx, got), "assemble_inventory true for complete set");
        check(got[0].chunk_index == 0u && got[1].chunk_index == 1u && got[2].chunk_index == 2u,
              "assembled chunks ordered by chunk_index");
        check(got[0].sequence == 7u && got[1].sequence == 7u && got[2].sequence == 7u,
              "assembled chunks share sequence 7");
        check(got[0].item_id[0] == 3u && got[2].item_id[0] == 1u,
              "inventory payload round-trips");
    }

    // ── T6: inventory latest-known — a partial publish keeps last complete set ─
    {
        InventoryChunk partial = make_inv_chunk(0u, 8u, 9u);  // only chunk 0 of seq 8
        bridge_publish_inventory(ch, &partial);               // publishes 1 chunk (n=1 path)
        InventoryChunk got[3]{};
        check(tap.assemble_inventory(tap.ctx, got),
              "assemble_inventory still true after incomplete newer publish");
        check(got[0].sequence == 7u, "latest-known: returns last COMPLETE set (seq 7), not partial seq 8");
    }

    // ── T7: entities — partial scan (2 chunks) of newest sequence ──────────────
    {
        EntityChunk escan[2] = {
            make_ent_chunk(0u, 3u, /*count=*/4u, /*x0=*/5.0f),
            make_ent_chunk(1u, 3u, 2u, 9.0f),
        };
        check(bridge_publish_entities(ch, escan, 2u), "fake writer publishes 2 entity chunks (seq 3)");

        EntityChunk got[4]{};
        const std::uint32_t cnt = tap.assemble_entities(tap.ctx, got);
        check(cnt == 2u, "assemble_entities returns 2 chunks");
        check(got[0].chunk_index == 0u && got[1].chunk_index == 1u, "entity chunks ordered by index");
        check(got[0].entries[0].x == 5.0f && got[0].entity_count == 4u, "entity payload round-trips");
    }

    // ── T8: action out — agent emits, Java surrogate drains ────────────────────
    {
        GameAction act{};
        act.action_kind = kActionBreakBlock;
        act.flags       = 0x2u;
        act.arg_f[0] = 12.0f; act.arg_f[1] = 64.0f; act.arg_f[2] = 7.0f;
        act.request_id  = 0xABCDEF01u;
        check(tap.emit_action(tap.ctx, &act), "emit_action publishes a GameAction");

        GameAction out[8]{};
        const std::uint32_t n = bridge_drain_actions(ch, out, 8u);
        check(n == 1u, "Java surrogate drains 1 action");
        check(out[0].action_kind == kActionBreakBlock, "drained action_kind round-trips");
        check(out[0].arg_f[0] == 12.0f && out[0].arg_f[2] == 7.0f, "drained action coords round-trip");
        check(out[0].request_id == 0xABCDEF01u, "drained action request_id round-trips");
    }

    if (failures == 0) {
        std::puts("\nvoyager_bridge_test: all checks PASS — bridge channel contract frozen.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_bridge_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
