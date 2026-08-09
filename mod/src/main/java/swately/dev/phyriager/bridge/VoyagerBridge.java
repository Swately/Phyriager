package swately.dev.phyriager.bridge;

/**
 * JNI binding to the Phyriager grifo adapter (libphyriager_bridge.dll). The native
 * symbol names match this class (Java_swately_dev_phyriager_bridge_VoyagerBridge_*).
 *
 * Grifo step 3: the agent runs in the external phyriager_brain.exe; this dll is a thin
 * SHM adapter. The mod WRITES raw perception and READS the brain's command each tick.
 *
 * Native side: F:/phyriager/native/src/phyriager_grifo.cpp.
 * Contract:    G:/phyriad/docs/planning/PHYRIAGER_GRIFO_HANDOFF.md.
 */
public final class VoyagerBridge {
    private VoyagerBridge() {}

    private static volatile boolean loaded = false;

    /** Load the native bridge dll. Idempotent; returns true on success. */
    public static synchronized boolean tryLoad(String dllPath) {
        if (loaded) return true;
        try {
            System.load(dllPath);
            loaded = true;
        } catch (Throwable t) {
            loaded = false;
        }
        return loaded;
    }

    public static boolean isLoaded() { return loaded; }

    /** Create the grifo adapter: CREATE the perception region, OPEN the command region
     *  (the brain may start later — poll retries). Returns a native handle, or 0. */
    public static native long create();

    /**
     * Write one raw world snapshot into the perception grifo.
     *   ents:   direct ByteBuffer, 16-byte stride {float dx,dy,dz; u8 cat; u8 flags; u16 _pad}.
     *           WAVE 1b: flags bits — bit0 approaching, bit1 baby, bit2 breedable (entflag::*).
     *   inv:    direct ByteBuffer, 8-byte stride  {u16 item_cat; u16 count; u16 item_id; u16 _pad}
     *           (FR-PHYRIAGER-11: item_id = fine item-table identity; the native copies sizeof(Inv)).
     *   WAVE 1b (v3) additive substrate buffers:
     *   gear:   direct ByteBuffer, 4-byte stride {u16 item_id; u8 durability_pct; u8 slot_kind} ×
     *           kGearSlots (5) — the agent's own held tool + worn armour (own HUD, always filled). MP-2.
     *   interactables: direct ByteBuffer, 16-byte stride {float dx,dy,dz; u8 kind; u8 state; u16 _pad} ×
     *           kMaxInteract (8); only interactCount entries valid (nearest SEEN-in-reach targets). MP-1b/3/5.
     *   container: direct ByteBuffer, 4-byte stride {u16 item_id; u16 count} × kMaxContainer (27);
     *           valid only when containerOpen != 0 (zeroed by the mod otherwise — honest). MP-3.
     *   ABI v4:
     *   vision: FAN v2 — the buffer is now VIS_RAYS = 21×11 = 231 rays × 8 B = 1848 B (was 55×8 = 440).
     *           The native copies sizeof(RawPerception::vision); once the C++ header grows kVisRays to
     *           231 (Ola 3) the whole fan flows. Until then a v3 dll copies only the first 55 rays.
     *   openScreen: which GUI the CLIENT is showing this tick (0=none / 1=crafting / 2=furnace /
     *           3=inventory / 4=chest / 5=other). Written into RawPerception offset 35 (the v3 _pad0,
     *           renamed open_screen in the v4 header). "A human always sees their own open screen."
     */
    public static native void publishPerception(long handle,
            float x, float y, float z, float yaw, float pitch, float health,
            int food, int onGround, int inWater, long gameTick, String biome,
            java.nio.ByteBuffer ents, int entCount,
            java.nio.ByteBuffer inv, int invCount, java.nio.ByteBuffer vision,
            java.nio.ByteBuffer vitals, java.nio.ByteBuffer sounds, int soundCount,
            java.nio.ByteBuffer gear,
            java.nio.ByteBuffer interactables, int interactCount,
            java.nio.ByteBuffer container, int containerOpen,
            java.nio.ByteBuffer chat, int chatCount,
            int openScreen);

    /**
     * Read the brain's latest command. Returns 1 and copies a {@code sizeof(RawCommand)}-byte
     * RawCommand into {@code out} (a direct ByteBuffer of AT LEAST that size — currently 120 B
     * since ABI v5's menu channel) if a NEW command is available; 0 otherwise (no new command, or
     * the brain is not up yet). The native side memcpys exactly sizeof(RawCommand), buffer MUST be ≥ that.
     * Layout: seq@0 walk@8 jump@9 attack@10 use@11 yaw@12 pitch@16 move_x@20 move_z@24
     *         has_move@28 sneak@29 sprint@30 say[64]@32 craft(u16)@96 inspect(u8)@98 _pad_c0@99
     *         craft_item(u16)@100 hold_slot@102 map_range@103 smelt_item(u16)@104 curate@106 drop@108
     *         hold_item@110 menu_op@112 menu_slot@113 menu_button@114 menu_click@115 menu_arg@116 → sizeof 120
     */
    public static native int pollCommand(long handle, java.nio.ByteBuffer out);

    /** Unmap both regions and free the adapter. */
    public static native void destroy(long handle);

    // ── FR-PHYRIAGER-5b — frame region (Vista-2 capture) ─────────────────────────

    /**
     * Create phyriager.frame.v1 — the mod is the writer (writes captured frames);
     * the brain opens the region via FrameTap::open(). Idempotent. Returns 1 on success.
     * Must be called after {@link #create()} succeeds, from the server or client thread.
     */
    public static native int createFrameRegion(long handle);

    /**
     * Return a DirectByteBuffer (frame::kBytes = 248832 bytes, 384×216×3) wrapping the SHM
     * frame payload. Java writes RGB pixels directly into this buffer. Call once; reuse.
     * Returns null when the frame region is not open.
     */
    public static native java.nio.ByteBuffer frameBuffer(long handle);

    /**
     * Open the seqlock write window (seq: even → odd). Call BEFORE writing pixels into
     * {@link #frameBuffer(long)}. Readers skip odd-seq frames, so partial writes are safe.
     */
    public static native void beginFrame(long handle);

    /**
     * Close the seqlock write window (seq: odd → even) and write per-frame metadata (incl. ABI v4
     * FrameHeader.stamp_ns = wall-clock epoch-ns at capture — previously left 0).
     * Call AFTER all pixel writes to {@link #frameBuffer(long)} are complete.
     * The acq_rel fence makes the pixel writes visible to readers that observe the new seq.
     *
     * @param handle   grifo handle (from {@link #create()})
     * @param gameTick MC game tick at capture (from {@code mc.level.getGameTime()})
     * @param w        actual frame width  in pixels (pass 0 to keep kW = 384)
     * @param h        actual frame height in pixels (pass 0 to keep kH = 216)
     */
    public static native void endFrame(long handle, long gameTick, int w, int h);

    // ── FR-PHYRIAGER-6 — hi-res INSPECT frame region (framehi.v1, 768×432×3, 16:9) ──

    /**
     * Create phyriager.framehi.v1 — the mod is the on-demand writer (writes one INSPECT
     * capture when RawCommand.inspect==1); the brain opens the region via a second FrameTap.
     * Idempotent. Returns 1 on success. Call alongside {@link #createFrameRegion(long)}.
     */
    public static native int createFrameHiRegion(long handle);

    /**
     * Return a DirectByteBuffer (frame_hi::kBytes = 995328 bytes, 768×432×3) wrapping the
     * SHM hi-res frame payload. Java writes 768×432 RGB pixels directly into this buffer.
     * Returns null when the frame_hi region is not open.
     */
    public static native java.nio.ByteBuffer frameHiBuffer(long handle);

    /**
     * Open the seqlock write window for the hi-res region (seq: even → odd).
     * Call BEFORE writing pixels into {@link #frameHiBuffer(long)}.
     */
    public static native void beginFrameHi(long handle);

    /**
     * Close the seqlock write window for the hi-res region (seq: odd → even) and stamp
     * per-frame metadata. Call AFTER all pixel writes to {@link #frameHiBuffer(long)}.
     *
     * @param handle   grifo handle
     * @param gameTick MC game tick at capture
     * @param w        actual frame width  (pass 0 to keep kW = 768)
     * @param h        actual frame height (pass 0 to keep kH = 432)
     */
    public static native void endFrameHi(long handle, long gameTick, int w, int h);

    // ── FR-WORLDMODEL B0 — honest 3-D local map region (localmap.v1) ──────────────

    /**
     * Create phyriager.localmap.v1 — the mod is the writer (it publishes the honest, LoS-culled
     * 3-D surface the agent can SEE); the brain opens the region via {@code LocalMapRegion::open()}.
     * Idempotent. Returns 1 on success. Call alongside {@link #createFrameRegion(long)}.
     */
    public static native int createLocalMapRegion(long handle);

    /**
     * Publish one filled local-map snapshot (header scalars + the cell cube) under a single
     * seqlock window. {@code cells} is a direct ByteBuffer of EXACTLY
     * {@code localmap::kCells = 49³ = 117649} bytes (the cube is indexed
     * {@code ((ly*kSide + lz)*kSide + lx)}; cell byte = block category in the low 7 bits,
     * {@code | 0x80} when walkable, {@code 0} = UNKNOWN/occluded/dark/out-of-range).
     *
     * @param handle    grifo handle (from {@link #create()})
     * @param originX   world X of local cell (0,0,0) = playerCell.x − kRMax
     * @param originY   world Y of local cell (0,0,0) = playerCell.y − kRMax
     * @param originZ   world Z of local cell (0,0,0) = playerCell.z − kRMax
     * @param eyeYaw    player look yaw at fill time (brain context)
     * @param eyePitch  player look pitch at fill time
     * @param activeR   the radius actually filled this snapshot (≤ kRMax)
     * @param gameTick  MC game tick at fill
     * @param cells     direct ByteBuffer of localmap::kCells bytes (the filled geometry cube)
     * @param light     direct ByteBuffer of localmap::kCells bytes — FR-HONESTVISION: the per-cell
     *                  NUMERIC light 0..15 (getMaxLocalRawBrightness), same index as {@code cells};
     *                  0 where the cell is UNKNOWN. Published into localmap.v2's {@code light[]} cube.
     */
    public static native void publishLocalMap(long handle,
            int originX, int originY, int originZ,
            float eyeYaw, float eyePitch, int activeR, long gameTick,
            java.nio.ByteBuffer cells, java.nio.ByteBuffer light);
}
// Made with my soul - Swately <3
