// apps/voyager_agent/src/BridgeDataTap.cpp
// Bridge-mode DataTap backend implementation (VOYAGER_AGENT_DESIGN §8, Phase 1a).
//
// The 5 captureless DataTap function pointers (dogma 9) operate on a BridgeChannels*
// passed as ctx. Hot path is allocation-free: drains into stack buffers sized to the
// ring capacity, publishes via one try_send. Only bridge_channels_init() allocates
// (the rings — cold path, called once).
#include "voyager/BridgeDataTap.hpp"

#include <utility>   // std::move

namespace phyriad::voyager {

namespace {

// ── DataTap function pointers (captureless; ctx = BridgeChannels*) ──────────────

bool bt_read_player_state(void* ctx, PlayerState* out) noexcept {
    auto* ch = static_cast<BridgeChannels*>(ctx);
    if (ch == nullptr || out == nullptr) return false;
    // Drain everything available; keep the newest (latest-wins snapshot).
    PlayerState tmp[kPlayerCap];
    const std::size_t n = ch->player_sub.drain(tmp, kPlayerCap);
    if (n > 0) {
        ch->last_player = tmp[n - 1];
        ch->have_player = true;
    }
    if (!ch->have_player) return false;   // no snapshot has ever arrived
    *out = ch->last_player;
    return true;
}

std::uint32_t bt_drain_chat(void* ctx, ChatRingEvent* out, std::uint32_t cap) noexcept {
    auto* ch = static_cast<BridgeChannels*>(ctx);
    if (ch == nullptr || out == nullptr || cap == 0u) return 0u;
    // Pure stream: drain up to cap, no caching.
    return static_cast<std::uint32_t>(ch->chat_sub.drain(out, cap));
}

bool bt_assemble_inventory(void* ctx, InventoryChunk chunks[3]) noexcept {
    auto* ch = static_cast<BridgeChannels*>(ctx);
    if (ch == nullptr || chunks == nullptr) return false;

    // Drain all available chunks (ring holds at most kInvCap), then find the newest
    // sequence for which all 3 chunk indices (0,1,2) are present.
    InventoryChunk tmp[kInvCap];
    const std::size_t n = ch->inv_sub.drain(tmp, kInvCap);

    bool           found = false;
    std::uint32_t  best  = 0u;
    InventoryChunk c0{}, c1{}, c2{};
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t seq = tmp[i].sequence;
        bool h0 = false, h1 = false, h2 = false;
        InventoryChunk t0{}, t1{}, t2{};
        for (std::size_t j = 0; j < n; ++j) {
            if (tmp[j].sequence != seq) continue;
            if      (tmp[j].chunk_index == 0u) { h0 = true; t0 = tmp[j]; }
            else if (tmp[j].chunk_index == 1u) { h1 = true; t1 = tmp[j]; }
            else if (tmp[j].chunk_index == 2u) { h2 = true; t2 = tmp[j]; }
        }
        if (h0 && h1 && h2 && (!found || seq >= best)) {
            found = true; best = seq; c0 = t0; c1 = t1; c2 = t2;
        }
    }
    if (found) {
        ch->last_inv[0] = c0; ch->last_inv[1] = c1; ch->last_inv[2] = c2;
        ch->have_inv = true;
    }
    if (!ch->have_inv) return false;   // never assembled a complete set yet
    chunks[0] = ch->last_inv[0];
    chunks[1] = ch->last_inv[1];
    chunks[2] = ch->last_inv[2];
    return true;
}

std::uint32_t bt_assemble_entities(void* ctx, EntityChunk chunks[4]) noexcept {
    auto* ch = static_cast<BridgeChannels*>(ctx);
    if (ch == nullptr || chunks == nullptr) return 0u;

    // Drain all available chunks (ring holds at most kEntCap), then collect the
    // chunks of the newest sequence (partial scans are valid — 1..4 chunks).
    EntityChunk tmp[kEntCap];
    const std::size_t n = ch->ent_sub.drain(tmp, kEntCap);
    if (n > 0) {
        std::uint32_t best = 0u;
        bool any = false;
        for (std::size_t i = 0; i < n; ++i) {
            if (!any || tmp[i].sequence > best) { best = tmp[i].sequence; any = true; }
        }
        EntityChunk   set[4]{};
        std::uint32_t cnt = 0u;
        for (std::uint8_t idx = 0u; idx < 4u && cnt < 4u; ++idx) {
            for (std::size_t j = 0; j < n; ++j) {
                if (tmp[j].sequence == best && tmp[j].chunk_index == idx) {
                    set[cnt++] = tmp[j];
                    break;
                }
            }
        }
        if (cnt > 0u) {
            for (std::uint32_t k = 0u; k < cnt; ++k) ch->last_ent[k] = set[k];
            ch->last_ent_count = cnt;
            ch->have_ent = true;
        }
    }
    if (!ch->have_ent) return 0u;   // no scan has ever arrived
    for (std::uint32_t k = 0u; k < ch->last_ent_count; ++k) chunks[k] = ch->last_ent[k];
    return ch->last_ent_count;
}

bool bt_emit_action(void* ctx, const GameAction* act) noexcept {
    auto* ch = static_cast<BridgeChannels*>(ctx);
    if (ch == nullptr || act == nullptr) return false;
    // Publisher::publish never refuses (evicts oldest on overflow, bumps the drop
    // counter) — so this returns false only if the action channel is uninitialised.
    // Overflow is observable via act_pub.drops_since_create(), not via a false here.
    return ch->act_pub.publish(*act);
}

} // anonymous namespace

// ── Lifecycle ───────────────────────────────────────────────────────────────────

bool bridge_channels_init(BridgeChannels& ch) noexcept {
    // Perception channels: create the publisher (the Java/JNI writer's end) then
    // attach the subscriber (the agent's reading end). Each subscriber attach must
    // follow its publisher's create_named (the registry lookup needs the entry).
    {
        auto p = architecture::Publisher<PlayerState, kPlayerCap>::create_named(kPlayerChannel);
        if (!p) return false;
        ch.player_pub = std::move(*p);
        auto s = architecture::Subscriber<PlayerState, kPlayerCap>::attach_named(kPlayerChannel);
        if (!s) return false;
        ch.player_sub = std::move(*s);
    }
    {
        auto p = architecture::Publisher<ChatRingEvent, kChatCap>::create_named(kChatChannel);
        if (!p) return false;
        ch.chat_pub = std::move(*p);
        auto s = architecture::Subscriber<ChatRingEvent, kChatCap>::attach_named(kChatChannel);
        if (!s) return false;
        ch.chat_sub = std::move(*s);
    }
    {
        auto p = architecture::Publisher<InventoryChunk, kInvCap>::create_named(kInvChannel);
        if (!p) return false;
        ch.inv_pub = std::move(*p);
        auto s = architecture::Subscriber<InventoryChunk, kInvCap>::attach_named(kInvChannel);
        if (!s) return false;
        ch.inv_sub = std::move(*s);
    }
    {
        auto p = architecture::Publisher<EntityChunk, kEntCap>::create_named(kEntChannel);
        if (!p) return false;
        ch.ent_pub = std::move(*p);
        auto s = architecture::Subscriber<EntityChunk, kEntCap>::attach_named(kEntChannel);
        if (!s) return false;
        ch.ent_sub = std::move(*s);
    }
    // Action channel: the agent publishes; the Java/JNI side drains.
    {
        auto p = architecture::Publisher<GameAction, kActCap>::create_named(kActChannel);
        if (!p) return false;
        ch.act_pub = std::move(*p);
        auto s = architecture::Subscriber<GameAction, kActCap>::attach_named(kActChannel);
        if (!s) return false;
        ch.act_sub = std::move(*s);
    }
    return true;
}

DataTap make_bridge_datatap(BridgeChannels& ch) noexcept {
    DataTap t{};
    t.read_player_state  = &bt_read_player_state;
    t.drain_chat         = &bt_drain_chat;
    t.assemble_inventory = &bt_assemble_inventory;
    t.assemble_entities  = &bt_assemble_entities;
    t.emit_action        = &bt_emit_action;
    t.ctx                = &ch;
    return t;
}

// ── Writer-side surrogate ─────────────────────────────────────────────────────

bool bridge_publish_player(BridgeChannels& ch, const PlayerState& ps) noexcept {
    return ch.player_pub.publish(ps);
}

bool bridge_publish_chat(BridgeChannels& ch, const ChatRingEvent& ev) noexcept {
    return ch.chat_pub.publish(ev);
}

bool bridge_publish_inventory(BridgeChannels& ch, const InventoryChunk chunks[3]) noexcept {
    if (chunks == nullptr) return false;
    bool ok = true;
    for (int i = 0; i < 3; ++i) ok = ch.inv_pub.publish(chunks[i]) && ok;
    return ok;
}

bool bridge_publish_entities(BridgeChannels& ch, const EntityChunk* chunks,
                             std::uint32_t n) noexcept {
    if (chunks == nullptr) return false;
    bool ok = true;
    for (std::uint32_t i = 0u; i < n; ++i) ok = ch.ent_pub.publish(chunks[i]) && ok;
    return ok;
}

std::uint32_t bridge_drain_actions(BridgeChannels& ch, GameAction* out,
                                   std::uint32_t cap) noexcept {
    if (out == nullptr || cap == 0u) return 0u;
    return static_cast<std::uint32_t>(ch.act_sub.drain(out, cap));
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
