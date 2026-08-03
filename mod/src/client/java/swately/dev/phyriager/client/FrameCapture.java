package swately.dev.phyriager.client;

import com.mojang.blaze3d.platform.NativeImage;
import net.fabricmc.fabric.api.client.rendering.v1.level.LevelRenderContext;
import net.fabricmc.fabric.api.client.rendering.v1.level.LevelRenderEvents;
import net.minecraft.client.Minecraft;
import net.minecraft.client.Screenshot;
import swately.dev.phyriager.Voyager;
import swately.dev.phyriager.bridge.VoyagerBridge;

import java.nio.ByteBuffer;

/**
 * FR-PHYRIAGER-5b — Vista-2 frame capture.
 *
 * <p>Hooks {@link LevelRenderEvents#END_MAIN} (post-world, pre-HUD; javap-confirmed) and
 * uses {@link Screenshot#takeScreenshot(com.mojang.blaze3d.pipeline.RenderTarget,
 * java.util.function.Consumer)} (javap-confirmed) to obtain the player's rendered world
 * view as a {@link NativeImage}. The image is resampled to 384×216 RGB (16:9 SCOUT) and
 * published into the phyriager.frame.v1 SHM region so the brain's FrameTap can consume it.
 *
 * <p>Honesty: captures what the player ACTUALLY sees — the main render target's colour
 * texture, post-world, pre-HUD, at the player's 16:9 aspect and FOV (raised to 100 while
 * the agent is active, like a human widening their FOV). No ground-truth labels, no X-ray.
 * Capturing square (1:1) was "mole vision": it crushed the widescreen view and lost the
 * peripheral horizontal detail a human sees.
 *
 * <p>FR-VLMGAMMA: the captured pixels are brightened to max-gamma parity (see {@link #GAMMA})
 * before publishing — the honest equivalent of a player maxing the brightness slider so dim
 * caves are readable. It only lifts the intensity of the already-rendered view; it reveals no
 * geometry outside it (no X-ray). The SHM contract (resolution / channel count / format) is
 * unchanged — only the PIXEL INTENSITIES change.
 *
 * <p>API notes (all javap-verified against
 * {@code /c/Users/Swately/.gradle/caches/fabric-loom/26.1.2/minecraft-client.jar}
 * and the fabric-api-0.150.0+26.1.2 bundle):
 * <ul>
 *   <li>{@code LevelRenderEvents.END_MAIN} — fires end-of-world render, before HUD.</li>
 *   <li>{@code Screenshot.takeScreenshot(RenderTarget, Consumer<NativeImage>)} — async GPU
 *       readback; callback delivers a top-down ARGB image (format confirmed via local var
 *       name {@code argb} in {@code lambda$takeScreenshot$1}).</li>
 *   <li>{@code NativeImage.getWidth()} / {@code getHeight()} — public int.</li>
 *   <li>{@code NativeImage.getPixel(x, y)} — public int, ARGB (0xAARRGGBB).</li>
 *   <li>{@code NativeImage.isClosed()} / {@code close()} — lifecycle management.</li>
 *   <li>{@code Minecraft.getMainRenderTarget()} — {@code RenderTarget} with public
 *       {@code width}, {@code height} fields.</li>
 * </ul>
 *
 * <p>Threading: {@link LevelRenderEvents#END_MAIN} fires on the render thread.
 * {@link Screenshot#takeScreenshot} delivers its callback asynchronously (typically on the
 * render thread of a later frame, once the GPU copy completes). The {@link #shmFrameBuffer}
 * is volatile; the seqlock ({@link VoyagerBridge#beginFrame}/{@link VoyagerBridge#endFrame})
 * guards pixel writes from the async callback.
 */
public final class FrameCapture {

    /** Capture at roughly 5 Hz: one screenshot every 12 render frames (~60 fps assumed). */
    private static final int CAPTURE_INTERVAL = 12;

    // SCOUT output resolution — 16:9 widescreen. MUST match frame::kW / frame::kH in
    // ShmChannels.hpp (these Java constants do NOT include the C++ header — keep in sync).
    private static final int OUT_W = 384, OUT_H = 216;

    // INSPECT output resolution — 16:9 widescreen. MUST match frame_hi::kW / frame_hi::kH.
    private static final int OUT_W_HI = 768, OUT_H_HI = 432;

    /**
     * Agent field-of-view (degrees). A human widens their FOV to see more peripherally;
     * 110 = "Quake Pro", the MAX a human can set in MC — the operator runs at this, so the
     * agent must NOT see less. Operator-tunable. Do NOT exceed 110 (beyond that is fish-eye,
     * not honest human vision — see the honesty note in the FR).
     */
    private static final int AGENT_FOV = 110;

    /**
     * FR-VLMGAMMA — max-gamma parity brightening of the captured frame.
     *
     * <p>A human maxes the in-game brightness/gamma slider and reads dim caves; so brightening
     * the captured pixels to that level is PARITY, not cheating (no X-ray — it only lifts the
     * intensity of what the camera already rendered). Default-gamma capture leaves a dim cave
     * near-black (luma ~10–20) → the brain's VLM worker trips its {@code luma < 40 → skip VLM}
     * gate → no underground scene description. We lift those pixels so the VLM gets a usable image.
     *
     * <p>The curve is the standard gamma decode {@code out = 255·(in/255)^(1/γ)}: monotonic, with
     * {@code 0→0} and {@code 255→255}, so shadows/midtones brighten while already-lit scenes are
     * NOT blown out (only a true 255 maps to 255 — no large saturated regions, no clamping needed).
     * {@code γ ≈ 2.2} (operator-tunable in 2.0–2.4): a cave pixel at 15 lifts to ~70 (well above the
     * 40 gate), a midtone 128 to ~186, a bright 200 to ~228.
     *
     * <p>Efficiency: a 256-entry lookup table is built ONCE at class load (no per-frame heap); the
     * per-pixel path is three array indexings. Applied identically to SCOUT and INSPECT (both flow
     * through {@link #writeRgbScaled}), so the two streams stay consistent.
     */
    private static final double GAMMA = 2.2;
    private static final byte[] GAMMA_LUT = new byte[256];
    static {
        for (int i = 0; i < 256; i++) {
            int v = (int) Math.round(255.0 * Math.pow(i / 255.0, 1.0 / GAMMA));
            if (v < 0)        v = 0;
            else if (v > 255) v = 255;
            GAMMA_LUT[i] = (byte) v;
        }
    }

    private static int     renderFrameCount  = 0;
    private static boolean captureInFlight   = false;  // SCOUT capture in flight
    private static boolean captureHiInFlight = false;  // INSPECT capture in flight

    /**
     * The player's FOV before the agent raised it — restored on stop so normal play is
     * untouched. null while the agent has not (re)applied AGENT_FOV.
     */
    private static Integer savedFov = null;

    /**
     * Cached DirectByteBuffer for the SCOUT region (frame.v1, 384×216×3 = 248832 B).
     * Volatile so the render-thread callback sees the server-thread assignment.
     */
    private static volatile ByteBuffer shmFrameBuffer   = null;

    /**
     * Cached DirectByteBuffer for the INSPECT region (framehi.v1, 768×432×3 = 995328 B).
     * Volatile for the same cross-thread visibility reason as shmFrameBuffer.
     */
    private static volatile ByteBuffer shmFrameHiBuffer = null;

    private FrameCapture() {}

    /** Register the render-end hook. Call once from {@link PhyriagerClient#onInitializeClient()}. */
    public static void register() {
        LevelRenderEvents.END_MAIN.register(FrameCapture::onEndMain);
    }

    // ── Render-thread hook ────────────────────────────────────────────────────────

    private static void onEndMain(LevelRenderContext ctx) {
        if (!Voyager.active) {
            // Self-clean: agent stopped or not yet started — reset state so the next
            // start picks up fresh buffers (server can't call client code directly).
            if (shmFrameBuffer != null || shmFrameHiBuffer != null) {
                shmFrameBuffer   = null;
                shmFrameHiBuffer = null;
                captureInFlight   = false;
                captureHiInFlight = false;
                renderFrameCount  = 0;
            }
            // Restore the player's original FOV so normal play is untouched.
            if (savedFov != null) {
                final Minecraft mc = Minecraft.getInstance();
                if (mc != null && mc.options != null) mc.options.fov().set(savedFov);
                savedFov = null;
            }
            return;
        }

        final long handle = Voyager.getHandle();
        if (handle == 0L) return;

        final Minecraft mc = Minecraft.getInstance();
        if (mc.level == null) return;

        // FOV: raise to AGENT_FOV once on the active rising edge (save the player's value
        // to restore on stop). mc.options.fov() is OptionInstance<Integer> (javap-confirmed).
        // A human widens FOV to see more peripherally — honest, not X-ray.
        if (savedFov == null && mc.options != null) {
            savedFov = mc.options.fov().get();
            mc.options.fov().set(AGENT_FOV);
        }

        // ── SCOUT: lazy-init + periodic 384×216 (16:9) capture ────────────────────
        // Lazy init: obtain the SCOUT DirectByteBuffer on the render thread.
        ByteBuffer fb = shmFrameBuffer;
        if (fb == null) {
            fb = VoyagerBridge.frameBuffer(handle);
            if (fb != null) shmFrameBuffer = fb;  // visible to callbacks via volatile
        }

        if (fb != null && !captureInFlight && (++renderFrameCount % CAPTURE_INTERVAL == 0)) {
            final long gameTick = mc.level.getGameTime();
            captureInFlight = true;
            // Screenshot.takeScreenshot(RenderTarget, Consumer<NativeImage>):
            //   Async GPU→CPU copy; callback fires when the GPU copy completes.
            //   Delivers a top-down ARGB NativeImage; we must close() it when done.
            final ByteBuffer scoutFb = fb;   // capture for lambda
            Screenshot.takeScreenshot(mc.gameRenderer.mainRenderTarget(), (NativeImage img) -> {
                try {
                    if (!Voyager.active || img.isClosed()) return;
                    final long cbHandle = Voyager.getHandle();
                    final ByteBuffer cbFb = shmFrameBuffer;
                    if (cbHandle == 0L || cbFb == null) return;
                    VoyagerBridge.beginFrame(cbHandle);
                    try {
                        writeRgbScaled(img, cbFb, OUT_W, OUT_H);
                    } finally {
                        VoyagerBridge.endFrame(cbHandle, gameTick, OUT_W, OUT_H);
                    }
                } finally {
                    if (!img.isClosed()) img.close();
                    captureInFlight = false;
                }
            });
        }

        // ── INSPECT: on-demand 768×432 (16:9) capture when brain sets inspect==1 ──
        // D-2/D-12: hi-res buffer is paid for only when the brain explicitly requests it.
        // The brain orchestrates stop + yaw; the mod is a thin flag-reader.
        if (!Voyager.cmdInspect || captureHiInFlight) return;

        // Lazy init: obtain the INSPECT DirectByteBuffer on the render thread.
        ByteBuffer fbHi = shmFrameHiBuffer;
        if (fbHi == null) {
            fbHi = VoyagerBridge.frameHiBuffer(handle);
            if (fbHi == null) return;   // framehi.v1 not yet created by server
            shmFrameHiBuffer = fbHi;
        }

        final long gameTick = mc.level.getGameTime();
        captureHiInFlight = true;
        Screenshot.takeScreenshot(mc.gameRenderer.mainRenderTarget(), (NativeImage img) -> {
            try {
                if (!Voyager.active || img.isClosed()) return;
                final long cbHandle = Voyager.getHandle();
                final ByteBuffer cbFbHi = shmFrameHiBuffer;
                if (cbHandle == 0L || cbFbHi == null) return;
                // Bracket with seqlock — same pattern as SCOUT.
                VoyagerBridge.beginFrameHi(cbHandle);
                try {
                    writeRgbScaled(img, cbFbHi, OUT_W_HI, OUT_H_HI);
                } finally {
                    VoyagerBridge.endFrameHi(cbHandle, gameTick, OUT_W_HI, OUT_H_HI);
                }
            } finally {
                if (!img.isClosed()) img.close();
                captureHiInFlight = false;
            }
        });
    }

    /**
     * Nearest-neighbour resample {@code src} → {@code outW}×{@code outH} RGB bytes into
     * {@code dst}. Shared by SCOUT (384×216) and INSPECT (768×432) — the only difference is
     * the target resolution, so the same resample path serves both. It samples across the
     * FULL source frame, so a non-square 16:9 target works with no logic change (it maps the
     * widescreen render straight through, no aspect crush).
     *
     * <p>Source pixels: {@link NativeImage#getPixel(int, int)} returns ARGB (0xAARRGGBB),
     * confirmed by the {@code argb} local-variable name in
     * {@code Screenshot.lambda$takeScreenshot$1}.
     *
     * <p>Destination format: row-major RGB, matching {@code FramePayload.px[y*outW*3 + x*3]}.
     * {@code flip_v=0} (top-down): MC's screenshot already flips from GL bottom-up.
     */
    private static void writeRgbScaled(NativeImage src, ByteBuffer dst, int outW, int outH) {
        final int srcW = src.getWidth(), srcH = src.getHeight();
        // Avoid divide-by-zero on degenerate inputs.
        if (srcW <= 0 || srcH <= 0) return;

        dst.clear();
        for (int dy = 0; dy < outH; dy++) {
            // Nearest-neighbour row mapping
            final int sy = Math.min(dy * srcH / outH, srcH - 1);
            for (int dx = 0; dx < outW; dx++) {
                final int sx   = Math.min(dx * srcW / outW, srcW - 1);
                final int argb = src.getPixel(sx, sy);   // 0xAARRGGBB
                // FR-VLMGAMMA: lift each channel through the max-gamma LUT before publishing, so
                // dim caves are readable to the VLM (parity with a max-brightness player). The same
                // curve on all three channels = a pure brightness boost; channel order is irrelevant.
                dst.put(GAMMA_LUT[(argb >> 16) & 0xFF]);  // R
                dst.put(GAMMA_LUT[(argb >>  8) & 0xFF]);  // G
                dst.put(GAMMA_LUT[ argb        & 0xFF]);  // B
            }
        }
        // dst.flip() not needed: native begin/endFrame{Hi} use the payload buffer
        // as a raw byte array, not a ByteBuffer position-based reader.
    }
}
// Made with my soul - Swately <3
