package swately.dev.phyriager;

import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;

/**
 * Honest audition sink. The game renders every sound that has a subtitle through
 * {@code SubtitleOverlay.onPlaySound}; a client mixin forwards each one here (its subtitle
 * text + world position). On each perception publish (server tick) the most recent sounds
 * are drained into the grifo, so the external brain "hears" what a player would hear —
 * mob calls, footsteps, water, breaking, hisses, explosions — including from BEHIND, the
 * blind spot the FOV sight fan cannot cover.
 *
 * Lives in the MAIN source set so the server-tick publish ({@link Voyager}) can drain it,
 * while the client mixin (client set, which depends on main) records into it. On a dedicated
 * server the mixin never loads, so the ring stays empty — correct: no client, no audio.
 *
 * Cross-thread: {@link #record} runs on the client/sound thread, {@link #drainInto} on the
 * server tick — both are {@code synchronized} on this class. Newest-first, capped ring
 * (mirrors {@code RawPerception::kMaxSnd}); when it overflows the oldest sound is dropped.
 */
public final class PhyriagerSound {
    public static final int CAP  = 8;    // mirror voyager/ShmChannels.hpp RawPerception::kMaxSnd
    public static final int TEXT = 24;   // bytes per subtitle (Snd.text[24]); 23 + NUL

    private static final String[] text = new String[CAP];
    private static final double[] sx   = new double[CAP];
    private static final double[] sz   = new double[CAP];
    private static int count = 0;        // valid entries [0..CAP], newest at index 0

    private PhyriagerSound() {}

    /** Record one heard sound. Newest goes to index 0; the oldest is dropped on overflow. */
    public static synchronized void record(String subtitle, double x, double z) {
        if (subtitle == null || subtitle.isEmpty()) return;
        for (int i = Math.min(count, CAP - 1); i > 0; i--) {
            text[i] = text[i - 1]; sx[i] = sx[i - 1]; sz[i] = sz[i - 1];
        }
        text[0] = subtitle; sx[0] = x; sz[0] = z;
        if (count < CAP) count++;
    }

    /**
     * Drain the buffered sounds into {@code buf} (32-byte stride {float dx,dz; char text[24]})
     * as world-XZ deltas from the player at ({@code px},{@code pz}); resets the ring. Returns
     * the number of sounds written (newest first), {@code 0..CAP}.
     */
    public static synchronized int drainInto(ByteBuffer buf, double px, double pz) {
        final int nn = count;
        for (int i = 0; i < nn; i++) {
            final int base = i * 32;
            buf.putFloat(base,     (float) (sx[i] - px));
            buf.putFloat(base + 4, (float) (sz[i] - pz));
            final byte[] b = text[i].getBytes(StandardCharsets.UTF_8);
            final int m = Math.min(b.length, TEXT - 1);
            for (int k = 0; k < m; k++)    buf.put(base + 8 + k, b[k]);
            for (int k = m; k < TEXT; k++) buf.put(base + 8 + k, (byte) 0);
            text[i] = null;
        }
        count = 0;
        return nn;
    }
}
