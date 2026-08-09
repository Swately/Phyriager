// F:/phyriager/native/src/phyriager_grifo.cpp
// Phyriager — thin grifo adapter (grifo step 3): Minecraft (Fabric mod) <-> SHM.
//
// Successor to voyager_jni.cpp. The agent NO LONGER runs in the JVM: it lives in the
// external phyriager_brain.exe. This dll only moves DATA across the two SHM grifo
// regions (G:/phyriad/apps/voyager_agent/include/voyager/ShmChannels.hpp):
//   - CREATES phyriager.perception.v1 (RawPerception) — the mod writes the raw world.
//   - OPENS   phyriager.command.v1    (RawCommand)    — the mod reads the brain's input.
//
// No planner, no Ollama, no agent lib — header-only deps (ShmChannels + ipc/ShmRegion).
// The brain hot-restarts in ~1s without closing Minecraft; only Minecraft ships data.
//
// Contract: G:/phyriad/docs/planning/PHYRIAGER_GRIFO_HANDOFF.md.
// JNI symbol names match swately.dev.phyriager.bridge.VoyagerBridge.
#include <jni.h>

#include <voyager/ShmChannels.hpp>

#include <chrono>
#include <cstdint>
#include <cstring>
#include <new>

using namespace phyriad::voyager;

namespace {

// Wall-clock capture timestamp in epoch-nanoseconds (FrameHeader.stamp_ns, ABI v4).
inline std::uint64_t epoch_ns() noexcept {
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count());
}

struct GrifoBridge {
    shm::PerceptionRegion perc;              // CREATE — mod writes
    shm::CommandRegion    cmd;               // OPEN   — mod reads (brain may start later)
    shm::FrameRegion      frame;             // CREATE — mod writes SCOUT frames (FR-PHYRIAGER-5b)
    shm::FrameHiRegion    frame_hi;          // CREATE — mod writes INSPECT frames (FR-PHYRIAGER-6)
    shm::LocalMapRegion   localmap;          // CREATE — mod writes the honest 3-D local map (FR-WORLDMODEL B0)
    bool                  cmd_open      = false;
    bool                  frame_open    = false;
    bool                  frame_hi_open = false;
    bool                  localmap_open = false;
    std::uint64_t         last_cmd_seq  = 0;
    std::uint8_t          last_cmd_hb   = 0;   // RawCommand.heartbeat @31 — brain liveness, bumped
                                               // every brain tick; distinct from seq (= new DECISION).
};

// Lazily open the command region (the brain CREATES it; it may come up after the mod).
bool ensure_cmd_open(GrifoBridge* gb) noexcept {
    if (gb->cmd_open) return true;
    auto c = shm::CommandRegion::open(shm::kCommandName, shm::kCommandMagic, shm::kChannelVersion);
    if (!c) return false;
    gb->cmd = std::move(*c);
    gb->cmd_open = true;
    return true;
}

} // namespace

extern "C" {

// create() -> handle (0 on failure). Creates the perception region (mod is the producer);
// tries once to open the command region (OK if the brain is not up yet — poll retries).
JNIEXPORT jlong JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_create(JNIEnv*, jclass) {
    auto* gb = new (std::nothrow) GrifoBridge{};
    if (!gb) return 0;

    auto p = shm::PerceptionRegion::create(shm::kPerceptionName, shm::kPerceptionMagic,
                                           shm::kChannelVersion);
    if (!p) { delete gb; return 0; }
    gb->perc = std::move(*p);

    (void)ensure_cmd_open(gb);   // best-effort; lazy-retried in pollCommand

    std::fprintf(stderr,
        "[phyriager-grifo] created perception grifo '%s'; command %s\n",
        shm::kPerceptionName, gb->cmd_open ? "connected" : "waiting for brain");
    return reinterpret_cast<jlong>(gb);
}

// publishPerception(...) — write one raw world snapshot into the perception grifo.
// ents:   direct ByteBuffer, 16-byte stride {float dx,dy,dz; u8 cat; u8 flags; u16 pad}.
// inv:    direct ByteBuffer, 8-byte stride  {u16 item_cat; u16 count; u16 item_id; u16 _pad}.
//         FR-PHYRIAGER-11: the Inv struct grew 4→8 bytes (item_id = fine item identity); the
//         memcpy below uses sizeof(shm::RawPerception::Inv) so it copies the new stride verbatim.
// vision: direct ByteBuffer, 8-byte stride  {float dist; u16 cat; u16 block_id} × kVisRays (FOV
//         fan). FR-PHYRIAGER-10: the last 2 bytes are now block_id (fine identity, was _pad);
//         the memcpy of sizeof(p.vision) below copies all 8 bytes/ray verbatim — no change needed.
// vitals: direct ByteBuffer, the flat RawVitals (honest HUD).
// snd:    direct ByteBuffer, 32-byte stride {float dx,dz; char text[24]} × sndCount (heard sounds).
// WAVE 1b (v3) additive substrate fields:
// gear:   direct ByteBuffer, 4-byte stride {u16 item_id; u8 durability_pct; u8 slot_kind} ×
//         kGearSlots (the agent's own held tool + worn armour — own HUD, always present). MP-2.
// inter:  direct ByteBuffer, 16-byte stride {float dx,dy,dz; u8 kind; u8 state; u16 _pad} ×
//         interactCount (nearest SEEN interaction targets within reach). MP-1b/3/5.
// cont:   direct ByteBuffer, 4-byte stride {u16 item_id; u16 count} × kMaxContainer; valid only
//         while containerOpen != 0 (Java zeroes it when no chest/barrel is open). MP-3.
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_publishPerception(
    JNIEnv* env, jclass, jlong h,
    jfloat x, jfloat y, jfloat z, jfloat yaw, jfloat pitch,
    jfloat health, jint food, jint onGround, jint inWater,
    jlong gameTick, jstring biome,
    jobject entsBuf, jint entCount,
    jobject invBuf, jint invCount, jobject visionBuf, jobject vitalsBuf,
    jobject sndBuf, jint sndCount,
    jobject gearBuf, jobject interBuf, jint interCount,
    jobject contBuf, jint containerOpen,
    jobject chatBuf, jint chatCount,
    jint openScreen) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb) return;

    const auto* ents   = entsBuf   ? env->GetDirectBufferAddress(entsBuf) : nullptr;
    const auto* inv    = invBuf    ? env->GetDirectBufferAddress(invBuf)  : nullptr;
    const auto* vision = visionBuf ? env->GetDirectBufferAddress(visionBuf) : nullptr;
    const auto* vitals = vitalsBuf ? env->GetDirectBufferAddress(vitalsBuf) : nullptr;
    const auto* snd    = sndBuf    ? env->GetDirectBufferAddress(sndBuf)    : nullptr;
    const auto* gear   = gearBuf   ? env->GetDirectBufferAddress(gearBuf)   : nullptr;
    const auto* inter  = interBuf  ? env->GetDirectBufferAddress(interBuf)  : nullptr;
    const auto* cont   = contBuf   ? env->GetDirectBufferAddress(contBuf)   : nullptr;
    const auto* chat   = chatBuf   ? env->GetDirectBufferAddress(chatBuf)   : nullptr;

    int ec = entCount < 0 ? 0 : (entCount > shm::RawPerception::kMaxEnt ? shm::RawPerception::kMaxEnt : entCount);
    int ic = invCount < 0 ? 0 : (invCount > shm::RawPerception::kMaxInv ? shm::RawPerception::kMaxInv : invCount);
    int snc = sndCount < 0 ? 0 : (sndCount > shm::RawPerception::kMaxSnd ? shm::RawPerception::kMaxSnd : sndCount);
    int itc = interCount < 0 ? 0 : (interCount > shm::RawPerception::kMaxInteract
                                        ? shm::RawPerception::kMaxInteract : interCount);

    {
        auto g = gb->perc.begin_write();
        shm::RawPerception& p = gb->perc.payload();
        p.game_tick = static_cast<std::uint64_t>(gameTick);
        p.px = x; p.py = y; p.pz = z;
        p.yaw = yaw; p.pitch = pitch;
        p.health = health;
        p.food      = static_cast<std::uint8_t>(food      < 0 ? 0 : (food      > 255 ? 255 : food));
        p.on_ground = static_cast<std::uint8_t>(onGround ? 1 : 0);
        p.in_water  = static_cast<std::uint8_t>(inWater  ? 1 : 0);

        if (biome) {
            const char* s = env->GetStringUTFChars(biome, nullptr);
            if (s) {
                std::strncpy(p.biome, s, sizeof(p.biome) - 1u);
                p.biome[sizeof(p.biome) - 1u] = '\0';
                env->ReleaseStringUTFChars(biome, s);
            }
        }

        p.entity_count = static_cast<std::uint8_t>(ec);
        if (ents && ec > 0)
            std::memcpy(p.entities, ents, static_cast<size_t>(ec) * sizeof(shm::RawPerception::Ent));
        p.inv_count = static_cast<std::uint8_t>(ic);
        if (inv && ic > 0)
            std::memcpy(p.inv, inv, static_cast<size_t>(ic) * sizeof(shm::RawPerception::Inv));
        if (vision) std::memcpy(p.vision, vision, sizeof(p.vision)); // FOV sight fan (what I see)
        if (vitals) std::memcpy(&p.vitals, vitals, sizeof(p.vitals)); // honest HUD / proprioception
        p.snd_count = static_cast<std::uint8_t>(snc);
        if (snd && snc > 0)                                          // honest audition (what I hear)
            std::memcpy(p.sounds, snd, static_cast<size_t>(snc) * sizeof(shm::RawPerception::Snd));

        // WAVE 1b (v3) substrate fields — additive, all honest:
        // MP-2 gear: fixed kGearSlots, always present (own HUD); the Java buffer is exactly sizeof(p.gear).
        if (gear) std::memcpy(p.gear, gear, sizeof(p.gear));
        // MP-1b/3/5 interactables: only the itc SEEN-in-reach targets the mod found this snapshot.
        p.interact_count = static_cast<std::uint8_t>(itc);
        if (inter && itc > 0)
            std::memcpy(p.interactables, inter, static_cast<size_t>(itc) * sizeof(shm::RawPerception::Interact));
        // MP-3 opened-container contents: honest — Java zeroes the buffer unless a chest/barrel is open.
        p.is_container_open = static_cast<std::uint8_t>(containerOpen ? 1 : 0);

        // ABI v6 — ADDRESSED chat. The Java gate already dropped every line that was not
        // addressed with the activation token, so whatever arrives here IS a request aimed at
        // the agent. Zero the tail so a shorter drain never leaves a previous tick's message
        // readable — a stale question answered a minute later reads as the agent hallucinating.
        {
            const int cc = chatCount < 0 ? 0
                         : (chatCount > shm::RawPerception::kMaxChat
                                ? shm::RawPerception::kMaxChat : chatCount);
            p.chat_count = static_cast<std::uint8_t>(cc);
            if (chat && cc > 0) {
                std::memcpy(p.chat, chat, sizeof(shm::RawPerception::Chat) * static_cast<std::size_t>(cc));
            }
            for (int i = cc; i < shm::RawPerception::kMaxChat; ++i) {
                std::memset(&p.chat[i], 0, sizeof(shm::RawPerception::Chat));
            }
        }
        if (cont) std::memcpy(p.container, cont, sizeof(p.container));
        // ABI v4: open_screen — the GUI the client is showing (0=none/1=crafting/2=furnace/3=inventory/
        // 4=chest/5=other). Written into offset 35, the old v3 _pad0 byte (renamed to open_screen in
        // ShmChannels.hpp at Ola 3 — same offset, no size change).
        p.open_screen = static_cast<std::uint8_t>(openScreen & 0xFF);
    }   // begin_write guard releases here (seq even → consistent)

    static bool s_first = true;
    if (s_first) {
        s_first = false;
        std::fprintf(stderr,
            "[phyriager-grifo] first publishPerception: pos=(%.1f,%.1f,%.1f) ents=%d inv=%d tick=%lld\n",
            (double)x, (double)y, (double)z, ec, ic, (long long)gameTick);
    }
}

// pollCommand(handle, out) -> 1 if a NEW command was copied into `out` (a direct
// ByteBuffer of >= sizeof(RawCommand) = 120 B at ABI v5, incl. the menu channel @112),
// 0 if none / unchanged / brain not up. The memcpy below is sizeof-based (offset-agnostic).
JNIEXPORT jint JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_pollCommand(
    JNIEnv* env, jclass, jlong h, jobject outBuf) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !outBuf) return 0;
    if (!ensure_cmd_open(gb)) return 0;

    shm::RawCommand tmp{};
    if (!gb->cmd.try_read_consistent(&tmp)) return 0;
    // FRESH = a new DECISION (seq) or a new LIVENESS beat (heartbeat @31, bumped every brain tick).
    // Filtering on seq alone hid the ~20 Hz republish from the mod, so the client's dead-man saw the
    // command go stale 2 s after the last decision and released every held input (the flickering
    // sneak, measured 2026-08-08). A v3/v4 brain writes heartbeat=0 → constant → seq-only, as before.
    if (tmp.seq == gb->last_cmd_seq && tmp.heartbeat == gb->last_cmd_hb) return 0;
    gb->last_cmd_seq = tmp.seq;
    gb->last_cmd_hb  = tmp.heartbeat;

    auto* out = static_cast<shm::RawCommand*>(env->GetDirectBufferAddress(outBuf));
    if (!out) return 0;
    std::memcpy(out, &tmp, sizeof(shm::RawCommand));
    return 1;
}

// destroy(handle) — RAII unmaps both regions (owner unlinks perception on POSIX).
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_destroy(JNIEnv*, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb) return;
    delete gb;
    std::fprintf(stderr, "[phyriager-grifo] destroyed.\n");
}

// ── FR-PHYRIAGER-5b — frame region (Vista-2 capture) ─────────────────────────

// createFrameRegion(handle) -> 1 on success, 0 on failure.
// Creates phyriager.frame.v1 (ShmRegion<FrameHeader,FramePayload>) — the mod is
// the writer (it captures frames); the brain opens the region via FrameTap::open().
// Idempotent: returns 1 silently if the region is already open.
JNIEXPORT jint JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_createFrameRegion(JNIEnv*, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb) return 0;
    if (gb->frame_open) return 1;   // idempotent

    auto f = shm::FrameRegion::create(shm::kFrameName, shm::kFrameMagic, shm::kFrameVersion);
    if (!f) {
        std::fprintf(stderr, "[phyriager-grifo] createFrameRegion: FAILED to create '%s'\n",
                     shm::kFrameName);
        return 0;
    }
    gb->frame = std::move(*f);
    gb->frame_open = true;

    // Initialise static header fields (dims, format). game_tick and stamp_ns are
    // updated per-frame in endFrame. flip_v = 0 because Screenshot.takeScreenshot
    // delivers a top-down image (MC already flips from GL bottom-up).
    gb->frame.header().w        = shm::frame::kW;
    gb->frame.header().h        = shm::frame::kH;
    gb->frame.header().channels = shm::frame::kC;
    gb->frame.header().flip_v   = 0u;

    std::fprintf(stderr, "[phyriager-grifo] frame.v1 region created ('%s', %u×%u×%u, %zu B)\n",
                 shm::kFrameName, shm::frame::kW, shm::frame::kH, shm::frame::kC,
                 shm::frame::kBytes);
    return 1;
}

// frameBuffer(handle) -> DirectByteBuffer wrapping the frame payload (frame::kBytes bytes).
// Java writes RGB pixels into this buffer; beginFrame/endFrame bracket each write.
// Returns null when the frame region is not open.
JNIEXPORT jobject JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_frameBuffer(JNIEnv* env, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->frame_open) return nullptr;
    void* payloadPtr = &gb->frame.payload();
    return env->NewDirectByteBuffer(payloadPtr, static_cast<jlong>(shm::frame::kBytes));
}

// beginFrame(handle) — open the seqlock write window (seq: even → odd).
// Call BEFORE writing pixels into frameBuffer(); readers skip odd-seq frames.
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_beginFrame(JNIEnv*, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->frame_open) return;
    // Bump seq from even to odd: readers observe seq odd → skip this frame while we write.
    gb->frame.header().seq.fetch_add(1u, std::memory_order_acq_rel);
}

// endFrame(handle, gameTick, w, h) — close the seqlock write window (seq: odd → even).
// Also writes per-frame metadata. Call AFTER all pixel writes to frameBuffer() are done.
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_endFrame(JNIEnv*, jclass, jlong h,
        jlong gameTick, jint w, jint hh) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->frame_open) return;
    // Update per-frame metadata inside the write window.
    gb->frame.header().game_tick = static_cast<std::uint64_t>(gameTick);
    gb->frame.header().stamp_ns  = epoch_ns();   // ABI v4: wall-clock capture time (was never set → 0)
    // Honour whatever size the capture produced (may differ from kW/kH during startup).
    if (w  > 0) gb->frame.header().w = static_cast<std::uint32_t>(w);
    if (hh > 0) gb->frame.header().h = static_cast<std::uint32_t>(hh);
    // Bump seq from odd back to even: releases all writes (pixel + metadata) to readers.
    gb->frame.header().seq.fetch_add(1u, std::memory_order_acq_rel);
}

// ── FR-PHYRIAGER-6 — hi-res INSPECT frame region (framehi.v1, 768×432×3, 16:9) ──

// createFrameHiRegion(handle) -> 1 on success, 0 on failure.
// Creates phyriager.framehi.v1 (ShmRegion<FrameHeader,FrameHiPayload>) — the mod is
// the writer on-demand; the brain opens the region via a second FrameTap.
// Idempotent: returns 1 silently if the region is already open.
JNIEXPORT jint JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_createFrameHiRegion(JNIEnv*, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb) return 0;
    if (gb->frame_hi_open) return 1;   // idempotent

    auto f = shm::FrameHiRegion::create(shm::kFrameHiName, shm::kFrameHiMagic,
                                         shm::kFrameHiVersion);
    if (!f) {
        std::fprintf(stderr, "[phyriager-grifo] createFrameHiRegion: FAILED to create '%s'\n",
                     shm::kFrameHiName);
        return 0;
    }
    gb->frame_hi = std::move(*f);
    gb->frame_hi_open = true;

    // Initialise static header fields. flip_v = 0: Screenshot.takeScreenshot delivers
    // top-down images (same as SCOUT frame.v1).
    gb->frame_hi.header().w        = shm::frame_hi::kW;
    gb->frame_hi.header().h        = shm::frame_hi::kH;
    gb->frame_hi.header().channels = shm::frame_hi::kC;
    gb->frame_hi.header().flip_v   = 0u;

    std::fprintf(stderr,
        "[phyriager-grifo] framehi.v1 region created ('%s', %u×%u×%u, %zu B)\n",
        shm::kFrameHiName, shm::frame_hi::kW, shm::frame_hi::kH, shm::frame_hi::kC,
        shm::frame_hi::kBytes);
    return 1;
}

// frameHiBuffer(handle) -> DirectByteBuffer wrapping the hi-res frame payload
// (frame_hi::kBytes = 995328 bytes for 768×432×3). Java writes RGB pixels into this buffer.
// Returns null when the frame_hi region is not open.
JNIEXPORT jobject JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_frameHiBuffer(JNIEnv* env, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->frame_hi_open) return nullptr;
    void* payloadPtr = &gb->frame_hi.payload();
    return env->NewDirectByteBuffer(payloadPtr,
                                     static_cast<jlong>(shm::frame_hi::kBytes));
}

// beginFrameHi(handle) — open the seqlock write window (seq: even → odd).
// Call BEFORE writing pixels into frameHiBuffer(); readers skip odd-seq frames.
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_beginFrameHi(JNIEnv*, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->frame_hi_open) return;
    gb->frame_hi.header().seq.fetch_add(1u, std::memory_order_acq_rel);
}

// endFrameHi(handle, gameTick, w, h) — close the seqlock write window (seq: odd → even)
// and stamp per-frame metadata. Call AFTER all pixel writes to frameHiBuffer() are done.
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_endFrameHi(JNIEnv*, jclass, jlong h,
        jlong gameTick, jint w, jint hh) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->frame_hi_open) return;
    gb->frame_hi.header().game_tick = static_cast<std::uint64_t>(gameTick);
    gb->frame_hi.header().stamp_ns  = epoch_ns();   // ABI v4: wall-clock capture time (was never set → 0)
    if (w  > 0) gb->frame_hi.header().w = static_cast<std::uint32_t>(w);
    if (hh > 0) gb->frame_hi.header().h = static_cast<std::uint32_t>(hh);
    gb->frame_hi.header().seq.fetch_add(1u, std::memory_order_acq_rel);
}

// ── FR-WORLDMODEL B0 — honest 3-D local map region (localmap.v1) ──────────────
// Mirrors the perception write path: the mod CREATES this region (it is the producer)
// and publishes one filled snapshot per call (begin_write guard = one seqlock window).
// The brain OPENS it via shm::LocalMapRegion::open() and reads with try_read_consistent.

// createLocalMapRegion(handle) -> 1 on success, 0 on failure.
// Creates phyriager.localmap.v1 (ShmRegion<LocalMapHeader,LocalMapPayload>).
// Idempotent: returns 1 silently if the region is already open.
JNIEXPORT jint JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_createLocalMapRegion(JNIEnv*, jclass, jlong h) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb) return 0;
    if (gb->localmap_open) return 1;   // idempotent

    auto m = shm::LocalMapRegion::create(shm::kLocalMapName, shm::kLocalMapMagic,
                                         shm::kLocalMapVersion);
    if (!m) {
        std::fprintf(stderr, "[phyriager-grifo] createLocalMapRegion: FAILED to create '%s'\n",
                     shm::kLocalMapName);
        return 0;
    }
    gb->localmap = std::move(*m);
    gb->localmap_open = true;

    std::fprintf(stderr,
        "[phyriager-grifo] localmap.v1 region created ('%s', side=%d, %zu cells)\n",
        shm::kLocalMapName, shm::localmap::kSide, shm::localmap::kCells);
    return 1;
}

// publishLocalMap(handle, originX,Y,Z, eyeYaw, eyePitch, activeR, gameTick, cells, light) —
// write one filled local-map snapshot. Per the pinned contract, ALL per-snapshot data lives
// in the PAYLOAD (origin/eye/active_r/game_tick + the cell cube + the light cube), so it travels
// seqlock-consistent with the cells (origin from a later frame must not pair with cells from an
// earlier one). `cells` and `light` are direct ByteBuffers of EXACTLY localmap::kCells bytes each
// (49³ = 117649, not a multiple of 8 — we memcpy into payload.cell/.light with the kCells length,
// never sizeof). FR-HONESTVISION (localmap.v2): light[idx] is the game's 0..15 light for cell[idx]
// (0 where UNKNOWN). The metadata + both cubes publish under one seqlock window (begin_write guard).
JNIEXPORT void JNICALL
Java_swately_dev_phyriager_bridge_VoyagerBridge_publishLocalMap(
    JNIEnv* env, jclass, jlong h,
    jint originX, jint originY, jint originZ,
    jfloat eyeYaw, jfloat eyePitch, jint activeR, jlong gameTick,
    jobject cellsBuf, jobject lightBuf) {
    auto* gb = reinterpret_cast<GrifoBridge*>(h);
    if (!gb || !gb->localmap_open) return;
    const auto* cells = cellsBuf ? env->GetDirectBufferAddress(cellsBuf) : nullptr;
    const auto* light = lightBuf ? env->GetDirectBufferAddress(lightBuf) : nullptr;

    {
        auto g = gb->localmap.begin_write();
        shm::LocalMapPayload& pl = gb->localmap.payload();
        pl.origin_x  = originX;
        pl.origin_y  = originY;
        pl.origin_z  = originZ;
        pl.eye_yaw   = eyeYaw;
        pl.eye_pitch = eyePitch;
        pl.active_r  = static_cast<std::uint32_t>(activeR < 0 ? 0 : activeR);
        pl.game_tick = static_cast<std::uint64_t>(gameTick);
        if (cells)
            std::memcpy(pl.cell, cells, shm::localmap::kCells);
        if (light)                                              // FR-HONESTVISION: the numeric light cube
            std::memcpy(pl.light, light, shm::localmap::kCells);
    }   // begin_write guard releases here (seq even → consistent)
}

} // extern "C"
// Made with my soul - Swately <3
