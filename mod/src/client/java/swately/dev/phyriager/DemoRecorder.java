// mod/src/main/java/swately/dev/phyriager/DemoRecorder.java
// DEMO RECORDER — the operator's "record my movements" idea, adapted HONESTLY.
//
// A demo is a SPECIFICATION + TEST ORACLE, never an input-replay track. While recording, the mod
// writes ONE per-tick row of the OPERATOR's OWN play (his own inputs + proprioception + block events)
// to <root>/demos/<name>.jsonl. Nothing is fed back into the agent — this is a tooling dump in
// the same class as {@link Voyager#dumpFuels} (a version-exact, honest snapshot written to disk for
// later analysis); it widens NO perception channel the brain sees.
//
// Row schema (one JSON object per server tick while recording, for the recorded player only):
//   { "tick": <gameTime>, "rel": <ticks since record start>,
//     "px","py","pz": <player position>, "yaw","pitch": <look>,
//     "keys": { "fwd","back","left","right","jump","sneak","sprint": bool },
//     "on_ground": bool, "in_water": bool, "vx","vy","vz": <delta movement>,
//     "events": [ { "ev":"break|place", "x","y","z": <cell>, "block": "<registry_path>" }, ... ] }
//
// Recording happens while Voyager is INACTIVE (the human is at the controls) — the keys are read from
// the player's own last client input packet (ServerPlayer#getLastClientInput), so they are literally
// the operator's held keys, not the agent's. Block break/place events are captured via Fabric events
// and drained into the row for the tick they occurred.
package swately.dev.phyriager;

import net.fabricmc.fabric.api.event.player.PlayerBlockBreakEvents;
import net.fabricmc.fabric.api.event.player.UseBlockCallback;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.client.Minecraft;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.world.InteractionHand;
import net.minecraft.world.InteractionResult;
import net.minecraft.world.entity.player.Input;
import net.minecraft.world.item.BlockItem;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.Vec3;

import java.io.BufferedWriter;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.UUID;

/**
 * Records the operator's own play to a per-tick JSONL demo (a specification / test oracle, not a
 * replay track). Extend the {@code /phyriager} command with {@code record <name>} and {@code record
 * stop}; drive {@link #tick(LocalPlayer, long)} from the client tick.
 */
public final class DemoRecorder {
    private DemoRecorder() {}

    // Output directory (overridable, same pattern as Voyager's table dumps).
    static final String DEMO_DIR = System.getProperty("phyriager.demodir",
            PhyriagerPaths.resolve("demos").toString());

    private static volatile boolean recording = false;
    private static BufferedWriter   writer     = null;
    private static UUID             recPlayer  = null;
    private static long             startTick  = 0L;
    private static String           demoName   = "";
    private static long             rows       = 0L;

    // Block events captured since the last tick flush (one writer thread = the server tick; the Fabric
    // event callbacks also run on the server thread, so a plain ArrayList is safe here — no locking).
    private static final List<String> pendingEvents = new ArrayList<>(8);
    private static boolean eventsWired = false;

    /** Register the block break/place capture callbacks ONCE (cold path, from Voyager.register()). */
    public static void init() {
        if (eventsWired) return;
        eventsWired = true;

        // Block BROKEN by the recorded player → enqueue for this tick's row.
        PlayerBlockBreakEvents.AFTER.register((level, player, pos, state, blockEntity) -> {
            if (!recording || recPlayer == null || player == null) return;
            if (!player.getUUID().equals(recPlayer)) return;
            enqueueEvent("break", pos, blockName(state));
        });

        // Block PLACED: the operator right-clicks a block face holding a BlockItem → record the cell
        // that would receive it (clicked cell + face). Honest: it is the operator's place INTENT + pos;
        // we do not mutate the world or the result (PASS lets vanilla place it normally).
        UseBlockCallback.EVENT.register((player, world, hand, hit) -> {
            if (recording && recPlayer != null && player != null
                    && player.getUUID().equals(recPlayer) && hand == InteractionHand.MAIN_HAND) {
                final ItemStack held = player.getItemInHand(hand);
                if (held.getItem() instanceof BlockItem bi && hit instanceof BlockHitResult bhr) {
                    final Direction face = bhr.getDirection();
                    final BlockPos cell = bhr.getBlockPos().relative(face);
                    enqueueEvent("place", cell,
                            BuiltInRegistries.ITEM.getKey(bi).getPath());
                }
            }
            return InteractionResult.PASS;   // never alter play — pure observation
        });
    }

    private static void enqueueEvent(String ev, BlockPos pos, String block) {
        pendingEvents.add(String.format(Locale.ROOT,
                "{\"ev\":\"%s\",\"x\":%d,\"y\":%d,\"z\":%d,\"block\":\"%s\"}",
                ev, pos.getX(), pos.getY(), pos.getZ(), block));
    }

    private static String blockName(BlockState st) {
        return BuiltInRegistries.BLOCK.getKey(st.getBlock()).getPath();
    }

    /** Begin recording {@code player}'s play to demos/{@code name}.jsonl. Returns a status string. */
    public static synchronized String start(String name, LocalPlayer player) {
        if (recording) return "already recording '" + demoName + "' — /phyriager record stop first";
        final String safe = name.replaceAll("[^A-Za-z0-9_.-]", "_");
        try {
            final Path dir = Path.of(DEMO_DIR);
            Files.createDirectories(dir);
            final Path out = dir.resolve(safe + ".jsonl");
            writer = Files.newBufferedWriter(out, StandardCharsets.UTF_8,
                    StandardOpenOption.CREATE, StandardOpenOption.TRUNCATE_EXISTING, StandardOpenOption.WRITE);
            // A header row so the file self-describes (schema + who/when) — skippable by readers.
            writer.write(String.format(Locale.ROOT,
                    "{\"_demo\":\"%s\",\"_schema\":\"per-tick operator play (spec/oracle, not replay)\","
                    + "\"_player\":\"%s\",\"_start_tick\":%d}%n",
                    safe, player.getUUID(), player.level().getGameTime()));
            recPlayer  = player.getUUID();
            startTick  = player.level().getGameTime();
            demoName   = safe;
            rows       = 0L;
            pendingEvents.clear();
            recording  = true;
            Phyriager.LOGGER.info("[Phyriager] demo recording STARTED → {}/{}.jsonl (player {})",
                    DEMO_DIR, safe, recPlayer);
            return "recording '" + safe + "' → " + DEMO_DIR + "/" + safe + ".jsonl";
        } catch (Throwable t) {
            recording = false; closeQuietly();
            Phyriager.LOGGER.warn("[Phyriager] demo record start FAILED ({}: {})",
                    t.getClass().getSimpleName(), t.getMessage());
            return "record FAILED: " + t.getMessage();
        }
    }

    /** Stop recording + flush/close. Returns a status string (row count). */
    public static synchronized String stop() {
        if (!recording) return "not recording";
        recording = false;
        final long n = rows;
        closeQuietly();
        Phyriager.LOGGER.info("[Phyriager] demo recording STOPPED — {} rows written to {}.jsonl",
                n, demoName);
        return "stopped '" + demoName + "' — " + n + " tick rows written";
    }

    private static void closeQuietly() {
        if (writer != null) { try { writer.flush(); writer.close(); } catch (IOException ignored) {} writer = null; }
        recPlayer = null;
    }

    /** Per-tick capture: write one row for the recorded player. No-op unless recording that player. */
    public static void tick(LocalPlayer p, long gameTick) {
        if (!recording || writer == null || recPlayer == null || p == null) return;
        if (!p.getUUID().equals(recPlayer)) return;
        try {
            final Vec3 v = p.getDeltaMovement();
            // SERVERBOT P3: on the client the operator's held keys are read DIRECTLY from the local
            // input state instead of the reconstructed packet ServerPlayer#getLastClientInput
            // returned. Same `Input` record, one hop closer to the source.
            final Input in = p.input.keyPresses;
            final StringBuilder sb = new StringBuilder(256);
            sb.append('{');
            sb.append("\"tick\":").append(gameTick);
            sb.append(",\"rel\":").append(gameTick - startTick);
            sb.append(String.format(Locale.ROOT, ",\"px\":%.3f,\"py\":%.3f,\"pz\":%.3f",
                    p.getX(), p.getY(), p.getZ()));
            sb.append(String.format(Locale.ROOT, ",\"yaw\":%.2f,\"pitch\":%.2f", p.getYRot(), p.getXRot()));
            sb.append(String.format(Locale.ROOT,
                    ",\"keys\":{\"fwd\":%b,\"back\":%b,\"left\":%b,\"right\":%b,\"jump\":%b,\"sneak\":%b,\"sprint\":%b}",
                    in.forward(), in.backward(), in.left(), in.right(), in.jump(), in.shift(), in.sprint()));
            sb.append(String.format(Locale.ROOT, ",\"on_ground\":%b,\"in_water\":%b",
                    p.onGround(), p.isInWater()));
            sb.append(String.format(Locale.ROOT, ",\"vx\":%.4f,\"vy\":%.4f,\"vz\":%.4f", v.x, v.y, v.z));
            sb.append(",\"events\":[");
            for (int i = 0; i < pendingEvents.size(); i++) {
                if (i > 0) sb.append(',');
                sb.append(pendingEvents.get(i));
            }
            sb.append("]}");
            writer.write(sb.toString());
            writer.write('\n');
            pendingEvents.clear();
            if ((++rows % 200L) == 0L) writer.flush();   // periodic durability without per-tick fsync cost
        } catch (Throwable t) {
            // Never let a recorder hiccup disturb play — stop cleanly + warn.
            Phyriager.LOGGER.warn("[Phyriager] demo tick write FAILED ({}: {}) — stopping recorder",
                    t.getClass().getSimpleName(), t.getMessage());
            stop();
        }
    }

    /** Server-tick entry: resolve the recorded player and capture its row. Safe to call every server
     *  tick REGARDLESS of whether the agent is active (recording the human's own play). No-op when not
     *  recording or the recorded player is offline. */
    /** Client-tick entry: capture the local player's row. Safe to call every client tick. */
    public static void tickClient(Minecraft mc) {
        if (!recording) return;
        final LocalPlayer p = mc.player;
        if (p == null || mc.level == null) return;
        tick(p, mc.level.getGameTime());
    }

    public static boolean isRecording() { return recording; }
}
