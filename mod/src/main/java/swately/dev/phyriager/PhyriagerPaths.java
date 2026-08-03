package swately.dev.phyriager;

import net.fabricmc.loader.api.FabricLoader;

import java.nio.file.Files;
import java.nio.file.Path;

/**
 * Project-root resolution for the mod — the Java twin of {@code brain/include/voyager/ProjectPaths.hpp}
 * and {@code tools/phyriager_paths.py}, with the same contract and the same reason.
 *
 * <p><b>Why this exists (2026-08-02):</b> the mod's defaults were absolute paths on the author's
 * machine ({@code G:/phyriad/phyriager_mod/native/build/...}). They break the moment the project
 * moves disks, and in a public release they are meaningless to everyone else. Deriving the root
 * removes the class of failure rather than relocating it to another drive letter.
 *
 * <p><b>Resolution order</b> (matching the other two implementations):
 * <ol>
 *   <li>{@code -Dphyriager.root=<dir>} — the explicit override always wins.</li>
 *   <li>{@code $PHYRIAGER_ROOT} — the same variable the brain and the Python tools honour, so one
 *       setting configures all three.</li>
 *   <li>Walk UP from the launcher's game directory looking for the {@code brain/data} marker. This
 *       catches the common layout where the instance lives inside the checkout.</li>
 *   <li>{@code <game dir>/phyriager} — a declared fallback. {@link #resolved()} reports whether the
 *       root was actually found, so callers can say so instead of failing obscurely later.</li>
 * </ol>
 *
 * <p>Everything here runs once, at mod init (cold path).
 */
public final class PhyriagerPaths {
    private PhyriagerPaths() {}

    /** How many directory levels above the game dir are searched for the marker. */
    private static final int MAX_WALK_UP = 8;

    /**
     * The version of the harvested data TABLES in {@link #dataDir()} — deliberately NOT the game
     * version. As of 2026-08-02 the game target is 26.2 but the tables on disk are still the
     * 26.1.2 harvest. Must stay in step with {@code PHYRIAGER_DATA_VERSION} in ProjectPaths.hpp and
     * {@code DATA_VERSION} in tools/phyriager_paths.py: the mod and the brain load the SAME tables
     * so their indices coincide, and a mismatch means one side names a different block than the
     * other while both look internally consistent.
     */
    public static final String DATA_VERSION = "26.1.2";

    private static Path root;
    private static boolean resolved;

    private static synchronized void init() {
        if (root != null) return;

        final String prop = System.getProperty("phyriager.root");
        if (prop != null && !prop.isBlank()) { root = Path.of(prop); resolved = true; return; }

        final String env = System.getenv("PHYRIAGER_ROOT");
        if (env != null && !env.isBlank()) { root = Path.of(env); resolved = true; return; }

        Path cur = FabricLoader.getInstance().getGameDir().toAbsolutePath().normalize();
        for (int i = 0; i < MAX_WALK_UP && cur != null; i++) {
            if (Files.isDirectory(cur.resolve("brain").resolve("data"))) {
                root = cur; resolved = true; return;
            }
            cur = cur.getParent();
        }

        root = FabricLoader.getInstance().getGameDir().resolve("phyriager").toAbsolutePath().normalize();
        resolved = false;
    }

    /** The project root. Never null. */
    public static Path root() { init(); return root; }

    /** False when {@link #root()} is the declared fallback rather than a located root. */
    public static boolean resolved() { init(); return resolved; }

    /** {@code <root>/<first>/<more...>} */
    public static Path resolve(String first, String... more) { return root().resolve(Path.of(first, more)); }

    /**
     * The native bridge library, with the platform's own naming.
     * Override with {@code -Dphyriager.bridge.dll=<path>}.
     */
    public static String bridgeLibrary() {
        final String override = System.getProperty("phyriager.bridge.dll");
        if (override != null && !override.isBlank()) return override;
        final String os = System.getProperty("os.name", "").toLowerCase();
        final String name = os.contains("win") ? "libphyriager_bridge.dll"
                          : os.contains("mac") ? "libphyriager_bridge.dylib"
                          : "libphyriager_bridge.so";
        return resolve("mod", "native", "build", name).toString();
    }

    /** {@code <root>/brain/data} — the tables the mod and the brain BOTH load, so indices coincide. */
    public static Path dataDir() { return resolve("brain", "data"); }

    /** {@code <root>/supervisor} — the build-phase side channel's base directory. */
    public static Path supervisorDir() { return resolve("supervisor"); }
}

// Made with my soul - Swately <3
