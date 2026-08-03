// phyriager_mod/src/main/java/swately/dev/phyriager/SupervisorCommands.java
// SUPERVISOR COMMAND CHANNEL (build-phase tooling, operator-authorized 2026-07-08).
//
// A FILE-BASED side channel that lets an EXTERNAL supervisor LLM inject vanilla
// Minecraft server commands (/tp, /kill, /advancement, /difficulty, /locate, /time …)
// into the RUNNING singleplayer game. It is DELIBERATELY SEPARATE from the agent's
// perception/actuation grifo (Voyager / VoyagerBridge): nothing the brain does can
// reach this channel, and nothing here touches the brain (the FIREWALL).
//
// Wire protocol (JSON Lines, one object per line):
//   IN   <base>/COMMANDS.jsonl        {"id":N,"cmd":"tp @p 100 80 100"}
//   OUT  <base>/COMMAND_RESULTS.jsonl {"id":N,"cmd":"…","ok":true,"result":"<feedback>"}
//   GATE <base>/SUPERVISOR_MODE.enabled   (poller is DEAD unless this file exists)
//
// Each command runs as a SERVER command via the integrated server's own dispatcher at
// server-console permission (level 4) — createCommandSourceStack() — so there is NO
// player-input path. Polled on the SERVER thread (~1 Hz, END_SERVER_TICK, 20-tick
// modulus) because command dispatch MUST happen on the server thread.
//
// Honesty frontier: the enable-file gate is the kill switch. A real (honest) run
// DELETES <base>/SUPERVISOR_MODE.enabled → this poller reads nothing, executes
// nothing → the channel is provably dead. See docs/PERCEPTION_CONTRACT.md.
package swately.dev.phyriager;

import net.fabricmc.fabric.api.event.lifecycle.v1.ServerTickEvents;
import net.minecraft.commands.CommandResultCallback;
import net.minecraft.commands.CommandSource;
import net.minecraft.commands.CommandSourceStack;
import net.minecraft.network.chat.Component;
import net.minecraft.server.MinecraftServer;

import com.google.gson.Gson;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.List;

/**
 * External-supervisor command injection over a file side channel.
 *
 * <p>Registered from {@link Phyriager#onInitialize()} alongside {@link Voyager}, but on
 * a wholly independent path: this class never reads the grifo, the bridge DLL, or any
 * brain state, and the brain never reads these files. That separation is the FIREWALL —
 * the reason a supervisor can move the world without the agent being able to.
 */
public final class SupervisorCommands {
    private SupervisorCommands() {}

    /** Poll cadence: 20 server ticks ≈ 1 s at 20 tps (~1 Hz). */
    static final int POLL_EVERY = 20;
    /** Feedback text captured per command is truncated to this many chars in the result. */
    static final int RESULT_CAP = 300;

    // ── Config: base dir via -Dphyriager_supervisor.path=… or $PHYRIAGER_SUPERVISOR_PATH,
    //    defaulting to <root>/supervisor. Resolved once at class init (cold path). ──
    static final Path DIR      = resolveBase();
    static final Path ENABLE   = DIR.resolve("SUPERVISOR_MODE.enabled");
    static final Path COMMANDS = DIR.resolve("COMMANDS.jsonl");
    static final Path RESULTS  = DIR.resolve("COMMAND_RESULTS.jsonl");

    static final Gson GSON = new Gson();

    // ── Mutable poller state (server-thread only — no cross-thread access, no locks) ──
    static int     tickCounter   = 0;
    static long    lastId        = -1L;   // highest command id already executed (persisted via results file)
    static int     processedLines = 0;    // COMMANDS.jsonl lines already parsed THIS session (append-only opt)
    static boolean primed        = false; // whether lastId was seeded from the results file
    static boolean loggedActive  = false; // one-shot "channel armed" log when the gate first appears

    /** Resolve the side-channel base dir (system property → env → default). */
    static Path resolveBase() {
        String p = System.getProperty("phyriager_supervisor.path");
        if (p == null || p.isBlank()) p = System.getenv("PHYRIAGER_SUPERVISOR_PATH");
        if (p == null || p.isBlank()) return PhyriagerPaths.supervisorDir();
        return Path.of(p);
    }

    /** Wire the ~1 Hz server-thread poll. Called once from the mod initializer. */
    public static void register() {
        ServerTickEvents.END_SERVER_TICK.register(SupervisorCommands::onServerTick);
        Phyriager.LOGGER.info("[Phyriager] supervisor command channel registered (gated on {}). "
                + "IN={} OUT={}", ENABLE, COMMANDS, RESULTS);
    }

    /**
     * Server-thread poll. GATED on the enable-file: if it is absent the poller does
     * nothing (the channel is dead — the honest-run kill switch). When present, seed
     * {@link #lastId} once from the results file (so a game restart never re-executes an
     * already-run command) then execute every NEW line in COMMANDS.jsonl.
     */
    static void onServerTick(MinecraftServer server) {
        if ((tickCounter++ % POLL_EVERY) != 0) return;   // ~1 Hz

        // FIREWALL / kill switch: no marker → channel is dead.
        if (!Files.exists(ENABLE)) {
            loggedActive = false;   // re-arm the one-shot log if the operator toggles the gate off/on
            return;
        }
        if (!loggedActive) {
            loggedActive = true;
            Phyriager.LOGGER.info("[Phyriager] supervisor channel ARMED — marker present ({}). "
                    + "Delete it for an honest run.", ENABLE);
        }

        if (!primed) { seedLastIdFromResults(); primed = true; }
        poll(server);
    }

    /**
     * Seed {@link #lastId} from the highest id present in COMMAND_RESULTS.jsonl, so that
     * on a game restart we do NOT re-execute commands whose results were already written.
     * Any read/parse failure leaves lastId at -1 (nothing executed yet) — worst case is a
     * re-run of prior commands, which the operator can avoid by clearing the files.
     */
    static void seedLastIdFromResults() {
        if (!Files.exists(RESULTS)) return;
        try {
            final List<String> lines = Files.readAllLines(RESULTS, StandardCharsets.UTF_8);
            long max = -1L;
            for (final String line : lines) {
                final String s = line.trim();
                if (s.isEmpty()) continue;
                try {
                    final JsonObject o = JsonParser.parseString(s).getAsJsonObject();
                    if (o.has("id")) max = Math.max(max, o.get("id").getAsLong());
                } catch (Throwable ignore) { /* skip a malformed result line */ }
            }
            lastId = max;
            Phyriager.LOGGER.info("[Phyriager] supervisor channel seeded lastId={} from {}", lastId, RESULTS);
        } catch (IOException e) {
            Phyriager.LOGGER.warn("[Phyriager] supervisor channel could not read {} ({}) — lastId stays {}",
                    RESULTS, e.getMessage(), lastId);
        }
    }

    /** Read COMMANDS.jsonl and execute every line whose id is greater than {@link #lastId}. */
    static void poll(MinecraftServer server) {
        if (!Files.exists(COMMANDS)) return;
        final List<String> lines;
        try {
            lines = Files.readAllLines(COMMANDS, StandardCharsets.UTF_8);
        } catch (IOException e) {
            Phyriager.LOGGER.warn("[Phyriager] supervisor channel read failed on {} ({})", COMMANDS, e.getMessage());
            return;
        }
        // Append-only optimisation: skip lines already parsed this session. If the file
        // shrank (truncated / rotated), restart from the top (the id > lastId guard still
        // prevents re-execution).
        if (lines.size() < processedLines) processedLines = 0;

        for (int i = processedLines; i < lines.size(); i++) {
            processedLines = i + 1;
            final String s = lines.get(i).trim();
            if (s.isEmpty()) continue;

            final long id;
            final String cmd;
            try {
                final JsonObject o = JsonParser.parseString(s).getAsJsonObject();
                id  = o.get("id").getAsLong();
                cmd = o.get("cmd").getAsString();
            } catch (Throwable t) {
                Phyriager.LOGGER.warn("[Phyriager] supervisor channel skipping malformed line: {}", s);
                continue;
            }
            if (id <= lastId) continue;   // already executed (restart-safe dedup)

            executeAndRecord(server, id, cmd);
            lastId = id;
        }
    }

    /**
     * Execute one command as the SERVER (permission level 4, no player-input path) and append
     * a result line. Feedback is captured via a private {@link CommandSource} sink; success/failure
     * come from the command dispatcher's {@link CommandResultCallback}. Any throw is captured and
     * recorded as {@code ok:false} (a bad command never destabilises the server tick).
     */
    static void executeAndRecord(MinecraftServer server, long id, String cmd) {
        final StringBuilder fb = new StringBuilder(64);
        final boolean[] ok   = { false };
        final int[]     code = { 0 };

        // Capture the command's chat feedback (both success + failure feedback route here).
        final CommandSource capture = new CommandSource() {
            @Override public void sendSystemMessage(Component msg) {
                final String t = msg.getString();
                if (fb.length() > 0) fb.append(" | ");
                fb.append(t);
            }
            @Override public boolean acceptsSuccess()      { return true; }
            @Override public boolean acceptsFailure()      { return true; }
            @Override public boolean shouldInformAdmins()  { return false; }
        };
        final CommandResultCallback cb = (success, result) -> { ok[0] = success; code[0] = result; };

        String feedback;
        try {
            // createCommandSourceStack() = the integrated server's own console source at
            // permission level 4 (max) — the same authority the server console runs with.
            final String bare = cmd.startsWith("/") ? cmd.substring(1) : cmd;
            final CommandSourceStack src = server.createCommandSourceStack()
                    .withSource(capture)
                    .withCallback(cb);
            server.getCommands().performPrefixedCommand(src, bare);
            feedback = fb.length() > 0 ? fb.toString()
                                       : (ok[0] ? "(ok, result=" + code[0] + ")" : "(no feedback)");
        } catch (Throwable t) {
            ok[0] = false;
            feedback = "EXCEPTION: " + t.getClass().getSimpleName()
                     + (t.getMessage() != null ? ": " + t.getMessage() : "");
        }
        if (feedback.length() > RESULT_CAP) feedback = feedback.substring(0, RESULT_CAP) + "…";

        Phyriager.LOGGER.info("[Phyriager] supervisor cmd id={} ok={} cmd=<{}> result=<{}>",
                id, ok[0], cmd, feedback);
        writeResult(id, cmd, ok[0], feedback);
    }

    /** Append one {@code {"id","cmd","ok","result"}} JSON line to COMMAND_RESULTS.jsonl. */
    static void writeResult(long id, String cmd, boolean ok, String result) {
        final JsonObject o = new JsonObject();
        o.addProperty("id", id);
        o.addProperty("cmd", cmd);
        o.addProperty("ok", ok);
        o.addProperty("result", result);
        final String line = GSON.toJson(o) + "\n";
        try {
            if (DIR != null) Files.createDirectories(DIR);
            Files.writeString(RESULTS, line, StandardCharsets.UTF_8,
                    StandardOpenOption.CREATE, StandardOpenOption.APPEND);
        } catch (IOException e) {
            Phyriager.LOGGER.warn("[Phyriager] supervisor channel could not append result id={} ({})",
                    id, e.getMessage());
        }
    }
}
// Made with my soul - Swately <3
