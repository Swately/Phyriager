// F:/phyriager/native/src/voyager_jni.cpp
// Phyriager — JNI bridge: Minecraft (Fabric mod, in-JVM) → Phyriad Voyager agent.
//
// Standalone successor to the Holonium voyager_jni spike: same perception-first design
// (VOYAGER_AGENT_DESIGN §8 + G:/phyriad/docs/planning/VOYAGER_BRIDGE_HANDOFF.md), but
// its own mod + its own dll (libphyriager_bridge.dll), independent of Holonium.
//
// The Fabric tick hook pushes the player's game state into the agent and calls tick();
// the C++ agent (qwen3:14b via Ollama) perceives through the frozen DataTap seam, plans,
// and emits the GameActions it WOULD take — drained + LOGGED here (not yet applied;
// action injection is Phase 2).
//
// JNI symbol names match the Java class swately.dev.phyriager.bridge.VoyagerBridge.
// Links phyriad_voyager_agent_lib from G:/phyriad (see native/CMakeLists.txt).
#include <jni.h>

#include <voyager/BridgeDataTap.hpp>
#include <voyager/VoyagerPlannerLogic.hpp>
#include <voyager/ToolCatalog.hpp>
#include <voyager/pods/GameStatePods.hpp>
#include <voyager/pods/ActionPods.hpp>

#include <phyriad/tools/ToolRegistry.hpp>

#include <cstdio>
#include <cstring>
#include <new>

using namespace phyriad::voyager;

namespace {

struct VoyagerBridge {
    BridgeChannels      channels;
    VoyagerPlannerLogic planner;
};

const char* action_kind_name(uint8_t k) noexcept {
    switch (k) {
        case kActionPlaceBlock: return "place_block";
        case kActionBreakBlock: return "break_block";
        case kActionMoveTo:     return "move_to";
        case kActionLookAt:     return "look_at";
        case kActionAttack:     return "attack_entity";
        case kActionCraft:      return "craft_item";
        case kActionChat:       return "chat";
        case kActionSleep:      return "sleep";
        default:                return "none";
    }
}

} // namespace

extern "C" {

// VoyagerBridge.create() → handle (0 on failure). Inits channels, registers tool
// SCHEMAS (ctx=nullptr → dispatch inert in bridge mode; the planner translates action
// tool_calls to GameActions and emits them via the seam), wires the bridge DataTap,
// and starts the Ollama async worker.
JNIEXPORT jlong JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_create(JNIEnv*, jclass) {
    auto* vb = new (std::nothrow) VoyagerBridge{};
    if (!vb) return 0;
    if (!bridge_channels_init(vb->channels)) { delete vb; return 0; }

    // Perception-first: register ONLY the 8 action tools. Perception is given inline
    // (PlayerState + inventory_summary in the prompt); the agent acts, it does not query.
    register_voyager_action_tools(phyriad::tools::ToolRegistry::instance(), nullptr);
    vb->planner.set_datatap(make_bridge_datatap(vb->channels));
    vb->planner.init();   // starts the Ollama worker (world_ == null → no re-register)

    std::fprintf(stderr, "[phyriager] VoyagerBridge created: %u action tools, model=%s\n",
                 phyriad::tools::ToolRegistry::instance().registered_count(),
                 VoyagerPlannerLogic::kDefaultModel);
    return reinterpret_cast<jlong>(vb);
}

// publishPlayer(...) — push one PlayerState snapshot into the seam (called each tick).
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_publishPlayer(
    JNIEnv* env, jclass, jlong h,
    jfloat x, jfloat y, jfloat z, jfloat health, jfloat hunger,
    jint biome_id, jlong world_time, jlong game_tick, jstring inv_summary) {
    auto* vb = reinterpret_cast<VoyagerBridge*>(h);
    if (!vb) return;

    PlayerState ps{};
    ps.pos_x = x; ps.pos_y = y; ps.pos_z = z;
    ps.health = health; ps.hunger = hunger;
    ps.biome_id   = static_cast<uint32_t>(biome_id);
    ps.world_time = static_cast<int64_t>(world_time);
    ps.game_tick  = static_cast<uint64_t>(game_tick);
    if (inv_summary) {
        const char* s = env->GetStringUTFChars(inv_summary, nullptr);
        if (s) {
            std::strncpy(ps.inventory_summary, s, sizeof(ps.inventory_summary) - 1u);
            env->ReleaseStringUTFChars(inv_summary, s);
        }
    }
    (void)bridge_publish_player(vb->channels, ps);

    // DIAG: confirm the Java → dll perception path on the very first publish.
    static bool s_first_pub = true;
    if (s_first_pub) {
        s_first_pub = false;
        std::fprintf(stderr,
            "[phyriager] first publishPlayer: pos=(%.1f, %.1f, %.1f) health=%.1f food=%.1f "
            "game_tick=%lld\n",
            (double)x, (double)y, (double)z, (double)health, (double)hunger,
            (long long)game_tick);
    }
}

// publishObservation(handle, text) — push a surroundings description into the agent's
// perception. Rides the chat channel as an "ENV" event; the planner drains it and
// includes it in the prompt (sensors, Phase 2-bases).
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_publishObservation(
    JNIEnv* env, jclass, jlong h, jstring text) {
    auto* vb = reinterpret_cast<VoyagerBridge*>(h);
    if (!vb || text == nullptr) return;
    const char* s = env->GetStringUTFChars(text, nullptr);
    if (s == nullptr) return;

    ChatRingEvent ev{};
    std::strncpy(ev.sender, "ENV", sizeof(ev.sender) - 1u);
    ev.sender_len = 3u;
    std::strncpy(ev.message, s, sizeof(ev.message) - 1u);
    env->ReleaseStringUTFChars(text, s);

    (void)bridge_publish_chat(vb->channels, ev);
}

// tick() — run one agent tick (perceive + plan). Does NOT drain actions; the Java
// side drains via drainActions() and APPLIES them (Phase 2.5).
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_tick(JNIEnv*, jclass, jlong h) {
    auto* vb = reinterpret_cast<VoyagerBridge*>(h);
    if (!vb) return;

    vb->planner.tick();

    // DIAG heartbeat (once/sec): tick firing? planner perceived + planned
    // (plan_request_id>0)? waiting on Ollama (dispatch_state==1)?
    static uint64_t s_hb = 0;
    if ((s_hb++ % 20u) == 0u) {
        std::fprintf(stderr,
            "[phyriager] hb: tick=%llu dispatch_state=%u plan_request_id=%llu last_player_tick=%llu\n",
            (unsigned long long)vb->planner.tick_counter,
            (unsigned)vb->planner.dispatch_state_,
            (unsigned long long)vb->planner.plan_request_id,
            (unsigned long long)vb->planner.last_player_tick);
    }
}

// drainActions(handle, ByteBuffer out, cap) — drain up to `cap` GameActions into the
// direct buffer (native 32 B GameAction layout), log them, and return the count. The
// Java side reads the buffer and applies the actions to the game (Phase 2.5).
JNIEXPORT jint JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_drainActions(
    JNIEnv* env, jclass, jlong h, jobject out_buf, jint cap) {
    auto* vb = reinterpret_cast<VoyagerBridge*>(h);
    if (!vb || cap <= 0 || out_buf == nullptr) return 0;
    auto* out = static_cast<GameAction*>(env->GetDirectBufferAddress(out_buf));
    if (out == nullptr) return 0;

    const uint32_t want = (cap > 64) ? 64u : static_cast<uint32_t>(cap);
    const uint32_t n = bridge_drain_actions(vb->channels, out, want);   // writes into the JVM buffer
    for (uint32_t i = 0; i < n; ++i) {
        std::fprintf(stderr,
            "[phyriager] ACTION %s  arg_i=%d  arg_f=(%.2f, %.2f, %.2f)  req=%llu\n",
            action_kind_name(out[i].action_kind), out[i].arg_i,
            (double)out[i].arg_f[0], (double)out[i].arg_f[1], (double)out[i].arg_f[2],
            (unsigned long long)out[i].request_id);
    }
    return static_cast<jint>(n);
}

// destroy(handle) — join the Ollama worker and free the bridge.
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_destroy(JNIEnv*, jclass, jlong h) {
    auto* vb = reinterpret_cast<VoyagerBridge*>(h);
    if (!vb) return;
    VoyagerOllamaClientShutdown::shutdown_async_worker();
    delete vb;
    std::fprintf(stderr, "[phyriager] VoyagerBridge destroyed.\n");
}

} // extern "C"
