// phyriager_mod/src/main/java/swately/dev/phyriager/Voyager.java
// Server-side Fabric mod class for the Phyriager agent: registers the server
// lifecycle + tick + command hooks and reads/acts on Minecraft world state (player,
// entities, inventory, blocks, crafting) — the in-JVM counterpart to the VoyagerBridge
// SHM grifo that the external brain drives.
package swately.dev.phyriager;

import net.fabricmc.fabric.api.client.command.v2.ClientCommandRegistrationCallback;
import net.fabricmc.fabric.api.client.command.v2.ClientCommands;
import net.fabricmc.fabric.api.client.command.v2.FabricClientCommandSource;
import net.fabricmc.fabric.api.event.lifecycle.v1.ServerLifecycleEvents;
import net.fabricmc.fabric.api.client.event.lifecycle.v1.ClientTickEvents;
import static swately.dev.phyriager.PhyriagerPaths.DATA_VERSION;
import net.minecraft.commands.CommandSourceStack;
import net.minecraft.commands.Commands;
import net.minecraft.core.BlockPos;
import net.minecraft.core.Direction;
import net.minecraft.core.registries.BuiltInRegistries;
import net.minecraft.network.chat.Component;
import net.minecraft.server.MinecraftServer;
import net.minecraft.world.level.Level;
import net.minecraft.world.entity.player.Player;
import net.minecraft.tags.BlockTags;
import net.minecraft.tags.FluidTags;
import net.minecraft.world.InteractionHand;
import net.minecraft.world.entity.Entity;
import net.minecraft.world.entity.EquipmentSlot;
import net.minecraft.world.entity.LivingEntity;
import net.minecraft.world.entity.MobCategory;
import net.minecraft.world.entity.animal.Animal;
import net.minecraft.world.entity.item.ItemEntity;
import net.minecraft.world.entity.monster.Creeper;
import net.minecraft.world.entity.monster.Monster;
import net.minecraft.world.entity.player.Player;
import net.minecraft.client.Minecraft;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.world.inventory.AbstractContainerMenu;
import net.minecraft.world.inventory.ContainerInput;
import net.minecraft.world.inventory.AbstractCraftingMenu;
import net.minecraft.world.inventory.ChestMenu;
import net.minecraft.world.inventory.ContainerLevelAccess;
import net.minecraft.world.inventory.CraftingMenu;
import net.minecraft.world.inventory.RecipeBookMenu;
import net.minecraft.resources.Identifier;
import net.minecraft.world.item.BlockItem;
import net.minecraft.world.item.Item;
import net.minecraft.world.item.ItemStack;
import net.minecraft.world.item.Items;
import net.minecraft.world.item.context.BlockPlaceContext;
import net.minecraft.world.level.block.BarrelBlock;
import net.minecraft.world.level.block.BedBlock;
import net.minecraft.world.level.block.ChestBlock;
import net.minecraft.world.level.block.CropBlock;
import net.minecraft.world.level.block.state.properties.BlockStateProperties;
import net.minecraft.world.level.block.state.properties.IntegerProperty;
import net.minecraft.world.level.block.state.properties.Property;
import net.minecraft.world.item.crafting.CraftingInput;
import net.minecraft.world.item.crafting.CraftingRecipe;
import net.minecraft.world.item.crafting.Ingredient;
import net.minecraft.world.item.crafting.PlacementInfo;
import net.minecraft.world.item.crafting.Recipe;
import net.minecraft.world.item.crafting.RecipeHolder;
import net.minecraft.world.item.crafting.RecipeType;
import net.minecraft.world.item.crafting.ShapedRecipe;
import net.minecraft.world.item.crafting.SingleRecipeInput;
import net.minecraft.world.item.crafting.display.SlotDisplayContext;
import net.minecraft.tags.ItemTags;
import net.minecraft.world.level.ClipContext;
import net.minecraft.world.level.block.Blocks;
import net.minecraft.world.level.block.entity.AbstractFurnaceBlockEntity;
import net.minecraft.world.level.block.entity.FuelValues;
import net.minecraft.world.level.block.state.BlockState;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.HitResult;
import net.minecraft.world.phys.Vec3;
import swately.dev.phyriager.bridge.VoyagerBridge;

import com.google.gson.Gson;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

import java.io.Reader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Optional;
import java.util.TreeMap;
import java.util.UUID;

/**
 * /phyriager start|stop — the Minecraft side of the Phyriager grifo (steps 2+3).
 *
 * Each server tick the mod writes the player's RAW surroundings (category grid +
 * entities + inventory) into the perception grifo, and reads the external brain's
 * command back. The agent itself lives in phyriager_brain.exe.
 *
 * The brain's command is decoded into shared state ({@link #targetX} etc.) and applied
 * CLIENT-side as REAL input (PhyriagerClient): the game's own controller walks the
 * player with full physics — no position hacks. While active the agent drives the
 * player; while inactive the mod touches NO input (normal play is untouched).
 */
public final class Voyager {
    private Voyager() {}

    // Derived from the project root, with the platform's own library naming; override with
    // -Dphyriager.bridge.dll=… (see PhyriagerPaths for the resolution order).
    static final String DLL = PhyriagerPaths.bridgeLibrary();

    // AUTOSTART (2026-08-07): the autonomous client-relaunch loop (PhyriagerClient task + Quick
    // Play) joins the world with nobody at the keyboard to type /phyriager start — the 00:54
    // relaunch joined, nothing started the agent, the grifo never existed, and the bot drowned
    // blind in 17 s. When this marker file exists the mod runs the same start path once a player
    // is in-world. ONE-SHOT per process: an operator /phyriager stop is never overridden — delete
    // the marker for a purely human client session.
    static final Path AUTOSTART_MARKER = PhyriagerPaths.resolve("state", "AUTOSTART.enabled");
    private static boolean autoStartTried = false;

    static long handle = 0L;
    static UUID playerId = null;
    static int  pubTick  = 0;     // throttles the perception scan

    // ── Grifo perception layout (mirror of voyager/ShmChannels.hpp) ──────────────
    // ABI version (espejo Java of shm::kChannelVersion). v4 = this batch: FAN v2 (231-ray vision),
    // open_screen perception field (@35, the v3 _pad0), and the RawCommand action channel jump/sneak/
    // sprint (pad bytes @9/@29/@30). The SHM version GATE itself lives in the C++ header (Ola 3 bumps
    // shm::kChannelVersion 3→4 + the native create/open pick it up) — a v3 brain then REFUSES to attach
    // the v4 grifo (correct + expected). This constant mirrors that intent Java-side; see
    // docs/reference/PHYRIAGER_ABI_V4.md for the full byte-by-byte v4 contract.
    static final int CHANNEL_VERSION_ABI = 4;
    static final int MAX_ENT = 16, MAX_INV = 16, MAX_SND = 8;   // MAX_SND mirrors kMaxSnd
    // WAVE 1b (v3) substrate capacities (mirror RawPerception::kGearSlots/kMaxInteract/kMaxContainer).
    static final int GEAR_SLOTS = 5, MAX_INTERACT = 8, MAX_CONTAINER = 27;
    // Honest interaction perception: scan a small box around the player + LoS-cull, keep what is
    // within reach (parity with the survival break/use reach ~4.5 from the eye — no superhuman range).
    static final int    INTERACT_BOX_R   = 4;     // scan half-extent in blocks (dx,dz ∈ [-R,R])
    static final double INTERACT_REACH   = 4.6;   // eye→block-center reach gate (blocks)
    // FOV sight fan — what the player SEES (line-of-sight raycasts in the look direction).
    // FAN v2 (ABI v4, ratified 2026-07-10): 21×11 = 231 rays, ±55° on BOTH axes. Denser than v1
    // (11×5 = 55, ±55°H×±35°V) which left 3–5 block holes at distance (ores fell between rays →
    // invisible). Row-major (idx = r*VIS_COLS + c): row 0 = top, col 0 = left, centre = straight ahead.
    static final int VIS_COLS = 21, VIS_ROWS = 11, VIS_RAYS = VIS_COLS * VIS_ROWS;  // 231
    static final double VIS_HALF_H = 55.0, VIS_HALF_V = 55.0;  // ± degrees H / V (v2: V widened 35→55)
    static final double RAY_MAX = 96.0;                 // ray range ≈ render distance (see far trees)
    // FR-PHYRIAGER-10: within this distance the mod fills VisRay.block_id (fine identity);
    // beyond it a player sees a coloured mass they cannot read → block_id = 0 (honest acuity).
    // MUST mirror RawPerception.kVisDiscernDist in ShmChannels.hpp.
    static final double VIS_DISCERN_DIST = 24.0;
    static final double SIGHT_RANGE = 48.0;             // how far you can make out an entity
    static final double FOV_COS = 0.40;                 // ~±66° visibility cone (peripheral incl.)
    static final int VITALS_BYTES = 19 * 4;             // RawVitals: 19 × 4-byte flat fields
    static final int PUBLISH_EVERY = 4;                 // scan every 4 ticks (~5 Hz)

    // Inventory capability bits (mirror voyager/ShmChannels.hpp `caps`).
    static final int CAP_PICKAXE = 1, CAP_AXE = 1 << 1, CAP_SWORD = 1 << 2, CAP_SHOVEL = 1 << 3,
                     CAP_FOOD = 1 << 4, CAP_LOGS = 1 << 5, CAP_PLANKS = 1 << 6,
                     CAP_TABLE = 1 << 7, CAP_FURNACE = 1 << 8, CAP_BED = 1 << 9;

    // FR-PHYRIAGER-10: canonical block table (single source the mod + brain both load, so the
    // indices coincide). registry_path → index in the "index" array of block_table_<ver>.json.
    // Loaded once at register() (cold path). Path overridable by -Dphyriager.blocktable=…
    // (same pattern as the DLL property). Empty → block_id always 0 (graceful, coarse cat stays).
    static final String BLOCK_TABLE = System.getProperty("phyriager.blocktable",
            PhyriagerPaths.dataDir().resolve("block_table_" + DATA_VERSION + ".json").toString());
    static final Map<String, Integer> blockTable = new HashMap<>(2048);

    // FR-PHYRIAGER-11: canonical item table — the SINGLE SOURCE the mod + brain both load so
    // indices coincide. Loaded once at register() (cold path), overridable by -Dphyriager.itemtable=…
    // Two views: itemTable name→index (fills inv.item_id) and itemNames index→name (resolves the
    // brain's craft_item index → Item). Empty/unloaded → item_id = 0 and craft-by-result disabled
    // (graceful degrade; the coarse item_cat is unaffected).
    static final String ITEM_TABLE = System.getProperty("phyriager.itemtable",
            PhyriagerPaths.dataDir().resolve("item_table_" + DATA_VERSION + ".json").toString());
    static final Map<String, Integer> itemTable = new HashMap<>(2048);
    static final List<String>         itemNames = new ArrayList<>(2048);

    // Block categories (block::* in ShmChannels.hpp)
    static final byte AIR=0, SOLID=1, LOG=2, LEAVES=3, WATER=4, LAVA=5, ORE=6, SAND=7,
                      STONE=10;  // stone / cobblestone / deepslate / andesite / diorite / granite
    // Entity categories (ent::* in ShmChannels.hpp)
    static final short E_UNKNOWN=0, E_PASSIVE=1, E_HOSTILE=2, E_CREEPER=3, E_PLAYER=4, E_ITEM=5, E_WATER=6;
    // Entity perception flags (entflag::* in ShmChannels.hpp): all visual cues a player reads off the model.
    static final int E_FLAG_APPROACH = 1, E_FLAG_BABY = 1 << 1, E_FLAG_BREEDABLE = 1 << 2;
    // WAVE 1b interact kinds (interact::* in ShmChannels.hpp)
    static final byte IK_NONE=0, IK_TILLABLE=1, IK_CROP=2, IK_CHEST=3, IK_FURNACE=4,
                      IK_TABLE=5, IK_ANVIL=6, IK_ENCHTABLE=7, IK_BED=8;
    // WAVE 1b gear slot kinds (gear::* in ShmChannels.hpp) — also the gear[] index.
    static final int GK_MAINHAND=0, GK_HELMET=1, GK_CHEST=2, GK_LEGS=3, GK_BOOTS=4;

    static final ByteBuffer entBuf   = ByteBuffer.allocateDirect(MAX_ENT * 16).order(ByteOrder.LITTLE_ENDIAN);
    static final ByteBuffer invBuf   = ByteBuffer.allocateDirect(MAX_INV * 8).order(ByteOrder.LITTLE_ENDIAN);  // FR-11: Inv grew 4→8 (item_cat,count,item_id,_pad)
    static final ByteBuffer visBuf   = ByteBuffer.allocateDirect(VIS_RAYS * 8).order(ByteOrder.LITTLE_ENDIAN);
    static final ByteBuffer vitalsBuf = ByteBuffer.allocateDirect(VITALS_BYTES).order(ByteOrder.LITTLE_ENDIAN);
    static final ByteBuffer sndBuf   = ByteBuffer.allocateDirect(MAX_SND * 32).order(ByteOrder.LITTLE_ENDIAN);  // heard sounds {dx,dz,text[24]}
    // RawCommand is 120 B since ABI v5 (menu channel menu_op@112..menu_arg@116 + _pad@118; was 112 in v4).
    // The native pollCommand memcpys sizeof(RawCommand), so this buffer MUST equal it or the copy overruns
    // (it was 104→112→120; a buffer smaller than the struct is a latent heap overrun — keep in LOCKSTEP with
    // ShmChannels.hpp static_assert(sizeof(RawCommand)==120) + kChannelVersion=5).
    static final ByteBuffer cmdBuf   = ByteBuffer.allocateDirect(360).order(ByteOrder.LITTLE_ENDIAN);  // RawCommand (…v5 menu@112-119 + ABI v6 say_mode@120 / say_public[236]@124 — the MOUTH)
    // ── WAVE 1b (v3) substrate buffers (mirror the new RawPerception fields) ──────
    static final ByteBuffer gearBuf  = ByteBuffer.allocateDirect(GEAR_SLOTS * 4).order(ByteOrder.LITTLE_ENDIAN);     // {u16 item_id; u8 dura%; u8 slot_kind}
    static final ByteBuffer interBuf = ByteBuffer.allocateDirect(MAX_INTERACT * 16).order(ByteOrder.LITTLE_ENDIAN);  // {f32 dx,dy,dz; u8 kind; u8 state; u16 _pad}
    static final ByteBuffer contBuf  = ByteBuffer.allocateDirect(MAX_CONTAINER * 4).order(ByteOrder.LITTLE_ENDIAN);  // {u16 item_id; u16 count}
    // ABI v6 — ADDRESSED chat: {char sender[20]; char text[236]} per entry (256 B), kMaxChat=4.
    static final ByteBuffer chatBuf  = ByteBuffer.allocateDirect(
            PhyriagerChat.MAX * PhyriagerChat.ENTRY_BYTES).order(ByteOrder.LITTLE_ENDIAN);
    static final byte[]     ZERO_CONTAINER = new byte[MAX_CONTAINER * 4];   // honest clear when no chest is open
    // Reusable scratch for the nearest-N interactable selection (no per-snapshot heap — D-2).
    static final int[]    itKind  = new int[MAX_INTERACT];
    static final int[]    itState = new int[MAX_INTERACT];
    static final float[]  itDx    = new float[MAX_INTERACT];
    static final float[]  itDy    = new float[MAX_INTERACT];
    static final float[]  itDz    = new float[MAX_INTERACT];
    static final double[] itD2    = new double[MAX_INTERACT];
    static final BlockPos.MutableBlockPos itAux = new BlockPos.MutableBlockPos();  // above-check, keeps the scan cursor intact

    // ── FR-WORLDMODEL B0 — honest 3-D local map (mirror localmap:: in ShmChannels.hpp) ──
    static final int  LM_RMAX  = 24;                       // max radius (must match localmap::kRMax)
    static final int  LM_SIDE  = 2 * LM_RMAX + 1;          // 49 cells per axis
    static final int  LM_CELLS = LM_SIDE * LM_SIDE * LM_SIDE;   // 117649 (NOT a multiple of 8 — see publishLocalMap)
    static final byte LM_WALKABLE = (byte) 0x80;           // high bit: stand-here flag (localmap::kWalkable)
    static final int  LM_CAT_MASK = 0x7F;                  // low 7 bits: block::* category (localmap::kCatMask)
    static final int  LUMA_MIN = 4;                        // luma gate the sight-fan uses (entity vis: brightness < 4 = too dark)
    static final int  LOCALMAP_SLOW_EVERY = 8;             // wide-R (explore) refresh divisor; small R fills every tick
    // The cell cube is a flat byte buffer Java fills then hands to the native bridge (which memcpys
    // exactly LM_CELLS bytes into the SHM payload). No order() needed — single bytes. Reused across
    // ticks (D-2: no per-tick alloc); zeroed each fill via a one-shot bulk copy of ZERO_CELLS.
    static final ByteBuffer lmBuf      = ByteBuffer.allocateDirect(LM_CELLS);
    // FR-HONESTVISION: per-cell NUMERIC light (0..15 getMaxLocalRawBrightness), same index as lmBuf.
    // Filled in parallel with lmBuf; published as localmap.v2's light[] cube. 0 where cell is UNKNOWN.
    static final ByteBuffer lmLightBuf = ByteBuffer.allocateDirect(LM_CELLS);
    static final byte[]     ZERO_CELLS = new byte[LM_CELLS];   // all-zero source for the per-fill clear
    static int lmTick = 0;                                 // free-running counter driving the wide-R rate

    // ── FR-WORLDMODEL B2/B0 — brain command fields decoded from RawCommand (set in applyCommand) ──
    // map_range: the requested ACTIVE localmap radius (0 = paused → don't fill); read on the server tick.
    public static volatile int mapRange   = 0;
    // hold_slot: the hotbar slot the brain wants held BEFORE mine/attack, or -1 = leave as-is. Applied
    // server-side (authoritative for the drop) and mirrored client-side (so the client mines with it).
    public static volatile int holdSlotReq = -1;

    // ── FR-WORLDMODEL A.2 — one-shot fuel-table dump (the game's COMPLETE FuelValues) ──
    // Written once per server start to the brain's data dir; overridable by -Dphyriager.fuelsout=…
    static final String FUELS_OUT = System.getProperty("phyriager.fuelsout",
            PhyriagerPaths.dataDir().resolve("fuels_" + DATA_VERSION + ".json").toString());
    static volatile boolean fuelsDumped = false;

    // ── Shared agent → input state (written here, read on the client tick) ───────
    public static volatile boolean active    = false;
    public static volatile double  targetX   = 0.0;
    public static volatile double  targetZ   = 0.0;
    public static volatile boolean hasTarget = false;
    public static volatile float   lookYaw   = 0.0f;
    public static volatile float   lookPitch = 0.0f;
    public static volatile boolean hasLook   = false;
    public static volatile boolean cmdAttack = false;
    public static volatile boolean cmdUse    = false;
    // ── ABI v4 action channel (RawCommand pad bytes, MOVEMENT_CATALOG P1/S4) — brain → client input ──
    // cmdJump: RawCommand.jump @9 (contracted since v1, previously IGNORED) — hold the jump key while 1.
    public static volatile boolean cmdJump   = false;
    // cmdSneak: RawCommand._pad[3] @29 (v4) — hold the sneak key (shift) while 1.
    public static volatile boolean cmdSneak  = false;
    // cmdSprint: RawCommand._pad[3] @30 (v4), 2-bit — 0=client heuristic (default), 1=force ON, 2=veto OFF.
    public static volatile int     cmdSprint = 0;
    // openScreen: what GUI the CLIENT is showing this tick (perception ABI v4, TIER-A — "a human always
    // sees their own open screen"). Written by the client tick (PhyriagerClient reads mc.screen), read
    // by the server tick into RawPerception (offset 35, the v3 _pad0 → v4 open_screen). Enum below.
    //   0=NONE  1=CRAFTING  2=FURNACE  3=INVENTORY  4=CHEST/container  5=OTHER
    public static volatile int     openScreen = 0;
    public static final int OS_NONE=0, OS_CRAFTING=1, OS_FURNACE=2, OS_INVENTORY=3, OS_CHEST=4, OS_OTHER=5,
                           OS_DEATH=6;   // mirror of shm::screen::DEATH — the agent must know it is dead
    // ABI v5 — menu-verb ids (mirror of shm::menu_op::*). Atomic GUI actuation; the SEQUENCE lives brain-side.
    public static final int MENU_NONE=0, MENU_RESPAWN=1, MENU_CLICK=2, MENU_CLOSE=3, MENU_MOVE_ITEM=4;
    /** Last brain command sequence number — exposed to the client tick for de-dupe (e.g. PLACE).
     *  Written server-side in applyCommand; read client-side in PhyriagerClient. Volatile is
     *  sufficient: only one writer (server tick) and one reader (client tick). */
    public static volatile long    cmdSeq    = 0L;
    /** LIVENESS, not identity: incremented once per applyCommand, i.e. once per FRESH payload the
     *  brain published (seq change OR heartbeat beat @31). The client's dead-man watches THIS —
     *  watching cmdSeq made a brain that was alive but not deciding look dead after 2 s, and every
     *  held input (sneak included, at a ledge) was released on that cycle. */
    public static volatile long    cmdApplies = 0L;
    private static long lastLoggedSeq = Long.MIN_VALUE;  // the per-command log line is per DECISION,
                                                         // not per heartbeat (20 Hz would flood it)
    static String lastSay = "";        // last narration shown in chat (de-dupe)
    static long   lastCraftSeq = -1L; // last command seq for which tryCraft ran (de-dupe, FR-PHYRIAGER-2)
    // INV-C de-dupe counters (one pulse per brain command seq, mirroring craft/smelt).
    static long   lastHotbarSeq = -1L; // last seq for which ensureHotbar fired (curate-hotbar pulse)
    static long   lastDropSeq   = -1L; // last seq for which dropStack fired (drop-item pulse)
    static long   lastMenuSeq    = -1L; // ABI v5: last seq for which applyMenuVerb fired (menu-verb pulse)
    // Pre-allocated scratch buffer for single-item curate calls so applyCommand avoids allocation.
    private static final int[] kCurateBuf = new int[9];

    /** FR-PHYRIAGER-5b: expose the grifo handle to client-side capture (FrameCapture). */
    public static long getHandle() { return handle; }

    /**
     * FR-PHYRIAGER-6 INSPECT: 1 = brain requested a hi-res capture this tick; 0 = SCOUT normal.
     * Written by the server tick thread (applyCommand); read by the render thread (FrameCapture).
     * Declared volatile for safe cross-thread visibility without locking.
     */
    public static volatile boolean cmdInspect = false;

    // ── Multi-tick VISIBLE craft FSM (handoff #0) ────────────────────────────────
    // The 3×3 table craft used to OPEN + place + take + CLOSE the CraftingMenu inside ONE
    // server tick, so the open-screen packet and the close packet flushed together and the
    // client never rendered the open menu (a sub-frame flash). The craft now spans ticks:
    // armCraft3x3 opens the real menu NOW (client sees the GUI pop), stepCraftFsm dwells →
    // fills the grid → takes the result → closes. Mechanics unchanged + organic.
    private enum CraftStage { IDLE, OPEN, PLACE, TAKE }
    private static CraftStage craftStage = CraftStage.IDLE;
    private static int        craftTimer = 0;             // ticks left in the current stage
    private static RecipeHolder<CraftingRecipe> craftHolder = null;
    private static BlockPos   craftTablePos = null;
    private static final int  OPEN_DWELL  = 12;  // ~0.6 s @20 Hz: empty grid visible after open
    private static final int  PLACE_DWELL = 16;  // ~0.8 s: filled grid + result visible
    private static final int  TAKE_DWELL  = 8;   // ~0.4 s: result-taken shown before close
    private static int        craftFsmTicks = 0;         // ticks the FSM has held the menu (lifetime watchdog)
    private static final int  CRAFT_FSM_MAX = 200;       // ~10 s @20 Hz hard cap: force-close a wedged menu
                                                         // (normal craft ≈36 t: OPEN+PLACE+TAKE dwells)

    // ── FR-SMELT — REAL furnace cook FSM (honest: no instant/free smelt) ─────────────
    // When the brain sets RawCommand.smelt_item, trySmeltByResult loads a REAL furnace block (input
    // slot 0 + cheapest fuel slot 1) and arms COOKING. The furnace block-entity ticks itself (the
    // server ticks placed furnaces) over the real cook time (~200 ticks/item); stepSmeltFsm polls the
    // output slot (2) each tick and collects the result into the player inventory when it appears —
    // then returns to IDLE so the brain can re-issue the next ore. The agent is pinned at the furnace
    // while it cooks (a player waits for the burn). No conjured ingots; fuel + input are really consumed.
    private enum SmeltStage { IDLE, COOKING }
    private static SmeltStage smeltStage = SmeltStage.IDLE;
    private static BlockPos   furnacePos = null;
    private static int        smeltTimer = 0;             // safety ticks before giving up (stuck / out of fuel)
    private static long       lastSmeltSeq = -1L;         // de-dupe: one trySmelt per command seq
    private static final int  SMELT_TIMEOUT = 600;        // ~30 s @20 Hz (one cook ≈200 t + margin)

    public static void register() {
        loadBlockTable();   // FR-PHYRIAGER-10: cold path — load the canonical block table once.
        loadItemTable();    // FR-PHYRIAGER-11: cold path — load the canonical item table once.
        DemoRecorder.init();// DEMO RECORDER: register the block break/place capture callbacks once.

        // CLIENT commands (SERVERBOT P3). These register into the CLIENT's own dispatcher, so
        // `/phyriager start` exists on the player's machine and never travels to the server — the
        // remote server neither knows nor needs to know the command. The previous
        // CommandRegistrationCallback registered server-side, which on a dedicated server meant
        // registering into a dispatcher we do not share: the command was simply absent in-game.
        ClientCommandRegistrationCallback.EVENT.register((dispatcher, registry) ->
            dispatcher.register(
                ClientCommands.literal("phyriager")
                    .then(ClientCommands.literal("start").executes(ctx -> start(ctx.getSource())))
                    .then(ClientCommands.literal("stop").executes(ctx -> stop(ctx.getSource())))
                    // DEMO RECORDER: /phyriager record <name>  ·  /phyriager record stop
                    // Records the OPERATOR's own per-tick play to demos/<name>.jsonl (spec/oracle, not
                    // a replay). Runs while the agent is INACTIVE — his own inputs, no perception widen.
                    .then(ClientCommands.literal("record")
                        .then(ClientCommands.literal("stop").executes(ctx -> recordStop(ctx.getSource())))
                        .then(ClientCommands.argument("name", com.mojang.brigadier.arguments.StringArgumentType.word())
                            .executes(ctx -> recordStart(ctx.getSource(),
                                com.mojang.brigadier.arguments.StringArgumentType.getString(ctx, "name")))))));

        ClientTickEvents.END_CLIENT_TICK.register(Voyager::onClientTick);

        // FR-WORLDMODEL A.2 — the runtime FuelValues dump is GONE from here. It required
        // Level.fuelValues() on a started SERVER, which a client does not have. It was build-time
        // data masquerading as a runtime hook; it belongs in the offline extractor set alongside the
        // other harvested tables (SERVERBOT S3c). Until that lands the brain uses the harvested
        // fuels_<ver>.json, which is where it read from anyway.
    }

    /**
     * FR-PHYRIAGER-10: load the canonical block table (the "index" array of
     * block_table_&lt;ver&gt;.json) into {@link #blockTable} (registry_path → index). This is the
     * SINGLE SOURCE the brain loads identically, so the indices the mod writes into
     * VisRay.block_id match the brain's lookup. Cold path, runs once. On any failure the map
     * stays empty → block_id is always 0 (honest degrade; the coarse cat is unaffected).
     */
    static void loadBlockTable() {
        try (Reader r = Files.newBufferedReader(Path.of(BLOCK_TABLE), StandardCharsets.UTF_8)) {
            final JsonObject root = JsonParser.parseReader(r).getAsJsonObject();
            final JsonArray index = root.getAsJsonArray("index");
            for (int i = 0; i < index.size(); i++) {
                blockTable.put(index.get(i).getAsString(), i);
            }
            Phyriager.LOGGER.info("[Phyriager] block table loaded: {} entries from {}",
                    blockTable.size(), BLOCK_TABLE);
        } catch (Throwable t) {
            Phyriager.LOGGER.warn("[Phyriager] block table NOT loaded ({}: {}) — VisRay.block_id "
                    + "will be 0 (coarse cat still published). Set -Dphyriager.blocktable=path.",
                    t.getClass().getSimpleName(), t.getMessage());
        }
    }

    /**
     * FR-PHYRIAGER-11: load the canonical item table (the "index" array of
     * item_table_&lt;ver&gt;.json) into {@link #itemNames} (index → name) and {@link #itemTable}
     * (name → index). Same single-source pattern as {@link #loadBlockTable}. itemNames resolves
     * the brain's {@code craft_item} index → registry name → Item; itemTable fills
     * {@code inv.item_id}. Cold path, runs once. On failure both stay empty → item_id is 0 and
     * craft-by-result is a no-op (honest degrade; coarse item_cat unaffected).
     */
    static void loadItemTable() {
        try (Reader r = Files.newBufferedReader(Path.of(ITEM_TABLE), StandardCharsets.UTF_8)) {
            final JsonObject root = JsonParser.parseReader(r).getAsJsonObject();
            final JsonArray index = root.getAsJsonArray("index");
            for (int i = 0; i < index.size(); i++) {
                final String nm = index.get(i).getAsString();
                itemNames.add(nm);
                itemTable.put(nm, i);
            }
            Phyriager.LOGGER.info("[Phyriager] item table loaded: {} entries from {}",
                    itemTable.size(), ITEM_TABLE);
        } catch (Throwable t) {
            Phyriager.LOGGER.warn("[Phyriager] item table NOT loaded ({}: {}) — inv.item_id will be 0 "
                    + "and craft-by-result disabled. Set -Dphyriager.itemtable=path.",
                    t.getClass().getSimpleName(), t.getMessage());
        }
    }

    /**
     * FR-WORLDMODEL A.2: dump the game's COMPLETE runtime fuel table to {@link #FUELS_OUT} as
     * {@code { "_source": "...", "fuels": { "<item>": <burn_ticks>, ... } }} (namespace stripped).
     * This is the most honest, version-exact fuel source — the game's own {@link FuelValues}
     * (the same class the furnace reads), not a hand-curated wiki list. The brain's world graph
     * loads it. Runs once per server start (the first point {@code level.fuelValues()} exists);
     * any failure logs a warning and is non-fatal (the brain falls back to no-fuel-data honestly).
     */
    static void dumpFuels(MinecraftServer server) {
        if (fuelsDumped) return;
        try {
            final FuelValues fv = server.overworld().fuelValues();
            final TreeMap<String, Integer> sorted = new TreeMap<>();
            for (final Item item : fv.fuelItems()) {
                final int ticks = fv.burnDuration(new ItemStack(item));
                if (ticks <= 0) continue;                       // not actually a fuel (defensive)
                sorted.put(BuiltInRegistries.ITEM.getKey(item).getPath(), ticks);   // strip "minecraft:"
            }

            final JsonObject root = new JsonObject();
            root.addProperty("_source",
                "Minecraft 26.1.2 runtime FuelValues (Level.fuelValues()) — dumped by the Phyriager mod");
            final JsonObject fuels = new JsonObject();
            for (final Map.Entry<String, Integer> e : sorted.entrySet())
                fuels.addProperty(e.getKey(), e.getValue());
            root.add("fuels", fuels);

            final Gson gson = new GsonBuilder().setPrettyPrinting().create();
            final Path out = Path.of(FUELS_OUT);
            if (out.getParent() != null) Files.createDirectories(out.getParent());
            Files.writeString(out, gson.toJson(root), StandardCharsets.UTF_8);

            fuelsDumped = true;
            Phyriager.LOGGER.info("[Phyriager] fuel table dumped: {} fuels → {} (coal={}, oak_planks={}, lava_bucket={})",
                sorted.size(), FUELS_OUT,
                sorted.getOrDefault("coal", -1),
                sorted.getOrDefault("oak_planks", -1),
                sorted.getOrDefault("lava_bucket", -1));
        } catch (Throwable t) {
            Phyriager.LOGGER.warn("[Phyriager] fuel dump FAILED ({}: {}) — {} not written. "
                    + "Set -Dphyriager.fuelsout=path.",
                    t.getClass().getSimpleName(), t.getMessage(), FUELS_OUT);
        }
    }

    /**
     * The start sequence shared by /phyriager start and AUTOSTART: load the bridge dll, create
     * the grifo + frame/localmap regions, bind the player, flip {@link #active}. Region-creation
     * failures degrade loudly via the log (as before); only the two fatal steps report back.
     * @return {@code null} on success, else the failure line for the caller's own channel.
     */
    static String startCore(Player player) {
        if (!VoyagerBridge.isLoaded() && !VoyagerBridge.tryLoad(DLL)) {
            return "bridge dll not loaded: " + DLL;
        }
        if (handle == 0L) handle = VoyagerBridge.create();
        if (handle == 0L) {
            return "grifo create failed (perception region?)";
        }
        playerId = player.getUUID();

        // FR-PHYRIAGER-5b: create the SCOUT frame.v1 SHM region (256×256 continuous).
        // FrameCapture lazily caches the DirectByteBuffer on its first render callback.
        if (VoyagerBridge.createFrameRegion(handle) != 0) {
            Phyriager.LOGGER.info("[Phyriager] frame.v1 region created — SCOUT 256² ready");
        } else {
            Phyriager.LOGGER.warn("[Phyriager] frame.v1 region failed — SCOUT will not capture");
        }

        // FR-PHYRIAGER-6: create the INSPECT framehi.v1 SHM region (512×512 on-demand).
        // FrameCapture lazily caches its DirectByteBuffer the same way as SCOUT.
        if (VoyagerBridge.createFrameHiRegion(handle) != 0) {
            Phyriager.LOGGER.info("[Phyriager] framehi.v1 region created — INSPECT 512² ready");
        } else {
            Phyriager.LOGGER.warn("[Phyriager] framehi.v1 region failed — INSPECT will not capture");
        }

        // FR-WORLDMODEL B0: create the honest 3-D localmap.v1 SHM region (49³ cube). The
        // server tick LoS-fills only the active sub-cube the brain requests via map_range.
        if (VoyagerBridge.createLocalMapRegion(handle) != 0) {
            Phyriager.LOGGER.info("[Phyriager] localmap.v1 region created — honest 3-D map ready (R≤{})", LM_RMAX);
        } else {
            Phyriager.LOGGER.warn("[Phyriager] localmap.v1 region failed — the agent gets no 3-D map");
        }

        active = true;
        return null;
    }

    static int start(FabricClientCommandSource src) {
        try {
            final String err = startCore(src.getPlayer());
            if (err != null) {
                src.sendError(Component.literal("[Phyriager] " + err));
                return 0;
            }
            src.sendFeedback(Component.literal(
                "[Phyriager] active — the agent now CONTROLS this player (start "
                + "phyriager_brain.exe). Use /phyriager stop to take back control."));
            return 1;
        } catch (Throwable t) {
            src.sendError(Component.literal("[Phyriager] start error: " + t));
            return 0;
        }
    }

    static int stop(FabricClientCommandSource src) {
        active = false;
        hasTarget = false; hasLook = false; cmdAttack = false; cmdUse = false;
        craftStage = CraftStage.IDLE; craftHolder = null; craftTablePos = null;  // drop any in-flight craft
        smeltStage = SmeltStage.IDLE; furnacePos = null;  // FR-SMELT: drop any in-flight cook
        lastCraftSeq = -1L; lastSmeltSeq = -1L; cmdSeq = 0L;  // reset de-dupe counters on stop
        lastHotbarSeq = -1L; lastDropSeq = -1L;               // INV-C: reset hotbar/drop de-dupe
        lastMenuSeq = -1L;                                    // ABI v5: reset menu-verb de-dupe
        mapRange = 0; holdSlotReq = -1;  // FR-WORLDMODEL: stop filling the map / forcing the held slot
        // FR-PHYRIAGER-5b: FrameCapture self-cleans on next render tick when it sees
        // !Voyager.active. We cannot call client-only code from this server-side class.
        if (handle != 0L) {
            VoyagerBridge.destroy(handle);
            handle = 0L;
        }
        playerId = null;
        src.sendFeedback(Component.literal("[Phyriager] stopped — you have control."));
        return 1;
    }

    /** DEMO RECORDER: /phyriager record <name> — begin recording the operator's own play. */
    static int recordStart(FabricClientCommandSource src, String name) {
        try {
            final net.minecraft.client.player.LocalPlayer player = src.getPlayer();
            final String msg = DemoRecorder.start(name, player);
            src.sendFeedback(Component.literal("[Phyriager] " + msg));
            return 1;
        } catch (Throwable t) {
            src.sendError(Component.literal("[Phyriager] record error: " + t));
            return 0;
        }
    }

    /** DEMO RECORDER: /phyriager record stop — flush + close the current demo. */
    static int recordStop(FabricClientCommandSource src) {
        final String msg = DemoRecorder.stop();
        src.sendFeedback(Component.literal("[Phyriager] " + msg));
        return 1;
    }

    /**
     * The agent tick. Was {@code onServerTick(MinecraftServer)} driven by
     * {@code ServerTickEvents.END_SERVER_TICK}; since SERVERBOT P3 it runs on the CLIENT tick,
     * because Phyriager plays as a client connected to a dedicated server and that server event
     * never fires without an integrated server.
     *
     * <p>The player is now {@code mc.player} — the local player — rather than a lookup by UUID in
     * the server's player list. That is not merely a different way to reach the same object: it is
     * the honesty frontier moving from simulated to enforced. A client only holds what the server
     * chose to send it.
     */
    static void onClientTick(net.minecraft.client.Minecraft mc) {
        // DEMO RECORDER: capture the operator's OWN play — this runs REGARDLESS of `active` (the human
        // is at the controls while recording), so it must precede the agent-active early-return below.
        if (DemoRecorder.isRecording()) DemoRecorder.tickClient(mc);

        // AUTOSTART: marker-gated, one-shot per process, only once a player exists (in-world —
        // the death screen counts, so a bot that relogged dead still respawns). See the marker
        // field's comment for the why. Latched BEFORE the attempt so a failing start never re-fires.
        if (!active && !autoStartTried && mc.player != null && Files.exists(AUTOSTART_MARKER)) {
            autoStartTried = true;
            try {
                final String err = startCore(mc.player);
                if (err == null) {
                    Phyriager.LOGGER.info("[Phyriager] AUTOSTART — agent active ({})", AUTOSTART_MARKER);
                } else {
                    Phyriager.LOGGER.warn("[Phyriager] AUTOSTART failed: {}", err);
                }
            } catch (Throwable t) {
                Phyriager.LOGGER.warn("[Phyriager] AUTOSTART error: {}", t.toString());
            }
        }

        if (!active || handle == 0L) return;
        final Player p = mc.player;
        if (p == null) return;

        // Read the brain's latest command every tick (cheap) → shared input state + log.
        if (VoyagerBridge.pollCommand(handle, cmdBuf) > 0) applyCommand(p);

        // Advance the multi-tick VISIBLE craft (handoff #0): runs every tick while a 3×3 craft
        // is in flight and pins the player at the table (overrides the brain's move/attack/use).
        stepCraftFsm(mc.player);

        // FR-SMELT: advance the REAL furnace cook — pins the player at the furnace while it burns and
        // collects the ingot into the inventory when the cook finishes (no instant smelt).
        stepSmeltFsm(mc.player);

        // FR-WORLDMODEL B0: publish the honest LoS-culled 3-D local map at the brain-requested
        // ACTIVE radius + a DYNAMIC rate (its own schedule, independent of the perception throttle
        // below): small R (combat ≈6) → fill every tick for fast reaction; large R (explore ≈20-24)
        // → fill every Nth tick (a slightly stale wide map is fine while moving slowly). map_range 0
        // = paused → write nothing. The LoS-cull cost is paid per active-R, so it stays bounded.
        final int lmR = mapRange;   // already clamped to LM_RMAX in applyCommand
        if (lmR > 0) {
            final boolean fillNow = (lmR <= 8) || ((lmTick % LOCALMAP_SLOW_EVERY) == 0);
            lmTick++;
            if (fillNow) fillAndPublishLocalMap(p, (Level) p.level(), lmR);
        }

        // Publish the raw surroundings on a throttle (the brain plans ~1 Hz).
        if ((pubTick++ % PUBLISH_EVERY) != 0) return;

        final Level lvl = (Level) p.level();
        final BlockPos feet = p.blockPosition();

        // VISIBLE entities only — inside the FOV cone, unobstructed line-of-sight, lit
        // enough, within sight range. Honest: a player cannot see mobs through walls or in
        // the dark, nor read their health/aggro. (Pack: float dx,dy,dz; u8 cat; u8 flags; u16 pad.)
        final Vec3 eye  = p.getEyePosition();
        final Vec3 look = p.getLookAngle();
        final boolean isDay = isDaytime(lvl);
        int ec = 0;
        for (final Entity e : lvl.getEntities(p, p.getBoundingBox().inflate(SIGHT_RANGE))) {
            if (ec >= MAX_ENT) break;
            final Vec3 epos = e.getEyePosition();
            final Vec3 toE  = epos.subtract(eye);
            final double dist = toE.length();
            if (dist < 0.1 || dist > SIGHT_RANGE) continue;
            final Vec3 dir = toE.scale(1.0 / dist);
            if (look.dot(dir) < FOV_COS) continue;                         // outside the FOV cone
            final BlockHitResult los = lvl.clip(new ClipContext(
                eye, epos, ClipContext.Block.COLLIDER, ClipContext.Fluid.NONE, p));
            if (los.getType() != HitResult.Type.MISS
                    && eye.distanceTo(los.getLocation()) < dist - 0.5) continue;     // blocked by terrain
            if (!isDay && lvl.getMaxLocalRawBrightness(e.blockPosition()) < 4) continue;  // too dark to see
            final boolean approaching = e.getDeltaMovement().dot(dir) < -0.03;
            final int base = ec * 16;
            entBuf.putFloat(base,     (float) (e.getX() - p.getX()));
            entBuf.putFloat(base + 4, (float) (e.getY() - p.getY()));
            entBuf.putFloat(base + 8, (float) (e.getZ() - p.getZ()));
            entBuf.put(base + 12, (byte) entCategory(e));
            entBuf.put(base + 13, entFlags(e, approaching));   // WAVE 1b: + baby / breedable bits
            entBuf.putShort(base + 14, (short) 0);
            ec++;
        }

        // Inventory: coarse category + count + FINE item_id (FR-PHYRIAGER-11). The agent knows its
        // own inventory 100% (it is on the HUD) → no discern gate, always fill item_id. 8-byte stride
        // {u16 item_cat; u16 count; u16 item_id; u16 _pad} mirrors RawPerception::Inv in ShmChannels.hpp.
        // FR-WORLDMODEL B2: inv[0..8] = the HOTBAR, SLOT-INDEXED (slot k → inv[k]; an empty slot is an
        // all-zero entry, item_id 0) so the brain can map an item to its REAL hotbar slot for hold_slot
        // tool selection — a fully compacted fill loses that mapping. Main inventory (slots 9+) follows,
        // compacted. FR-11 inventory counting is unaffected (empty entries have item_id 0, count 0).
        int ic = 0;
        final var inv = p.getInventory();
        final int n = inv.getContainerSize();
        for (int slot = 0; slot < 9 && ic < MAX_INV; slot++) {       // hotbar: slot-indexed, keep empties
            final ItemStack st = (slot < n) ? inv.getItem(slot) : ItemStack.EMPTY;
            final int base = ic * 8;
            if (st.isEmpty()) {
                invBuf.putShort(base, (short) 0);     invBuf.putShort(base + 2, (short) 0);
                invBuf.putShort(base + 4, (short) 0); invBuf.putShort(base + 6, (short) 0);
            } else {
                final String iname = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
                invBuf.putShort(base,     itemCategory(st));
                invBuf.putShort(base + 2, (short) Math.min(st.getCount(), 0x7fff));
                invBuf.putShort(base + 4, (short) (itemTable.getOrDefault(iname, 0) & 0xFFFF));
                // BRIDGE (obstacle course 6): _pad@6 now carries the PLACEABLE truth bit — the
                // mod owns physics truth: exactly vanilla BlockItem. Old brains read 0 harmlessly.
                invBuf.putShort(base + 6, (short) ((st.getItem() instanceof net.minecraft.world.item.BlockItem) ? 1 : 0));
            }
            ic++;
        }
        for (int slot = 9; slot < n && ic < MAX_INV; slot++) {       // main inventory: compacted
            final ItemStack st = inv.getItem(slot);
            if (st.isEmpty()) continue;
            final int base = ic * 8;
            final String iname = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
            invBuf.putShort(base,     itemCategory(st));
            invBuf.putShort(base + 2, (short) Math.min(st.getCount(), 0x7fff));
            invBuf.putShort(base + 4, (short) (itemTable.getOrDefault(iname, 0) & 0xFFFF));
            invBuf.putShort(base + 6, (short) ((st.getItem() instanceof net.minecraft.world.item.BlockItem) ? 1 : 0));
            ic++;
        }

        // Honesty fix (2026-08-07, leak #1): biome is GATED like time-of-day two lines away — a
        // vanilla player without F3 reads the biome from what they SEE (sky, surface). Under sky →
        // known; sealed underground → empty (unknown). The old ungated publish was a live leak
        // against the doctrine (found by the nav-stack survey).
        String biome = "";
        if (lvl.canSeeSky(feet)) {
            biome = lvl.getBiome(feet).getRegisteredName();      // "minecraft:desert"
            final int colon = biome.indexOf(':');
            if (colon >= 0) biome = biome.substring(colon + 1);  // → "desert"
        }

        castVision(p, lvl);          // the FOV sight fan: depth + surface per direction
        packVitals(p, lvl, feet);    // honest HUD / proprioception
        final int snc = PhyriagerSound.drainInto(sndBuf, p.getX(), p.getZ());  // honest audition

        // WAVE 1b (v3) substrate fields — all honest (own HUD, SEEN-in-reach, opened containers only).
        packGear(p);                                       // MP-2: own held tool + worn armour + durability
        final int itc     = scanInteractables(p, lvl, eye);// MP-1b/3/5: SEEN-in-reach interaction targets
        final int contOpen = packContainer(p) ? 1 : 0;     // MP-3: opened-chest/barrel contents (else zeroed)

        VoyagerBridge.publishPerception(handle,
            (float) p.getX(), (float) p.getY(), (float) p.getZ(),
            p.getYRot(), p.getXRot(),
            p.getHealth(), p.getFoodData().getFoodLevel(),
            p.onGround() ? 1 : 0, p.isInWater() ? 1 : 0,
            lvl.getGameTime(), biome,
            entBuf, ec, invBuf, ic, visBuf, vitalsBuf, sndBuf, snc,
            gearBuf, interBuf, itc, contBuf, contOpen, chatBuf, PhyriagerChat.drainInto(chatBuf),
            openScreen);   // ABI v4: what GUI the client shows (RawPerception offset 35, v3 _pad0)
    }

    // ── PUBLIC SPEECH (ABI v6) ───────────────────────────────────────────────────────────
    private static long lastSpokeSeq  = -1L;   // one line per brain decision, never per tick
    private static long lastSpokeMs   = 0L;    // rate limit floor
    private static String lastSpokeText = "";
    /** Minimum gap between two public lines. A conversational agent that can out-type a human
     *  is indistinguishable from a spam bot, and a server will treat it as one. */
    private static final long SPEAK_MIN_GAP_MS = 1500L;
    private static final int  SPEAK_MAX_CHARS  = 200;   // MC caps a chat message at 256

    /**
     * Send the brain's public line to the SERVER, if it commanded one this decision.
     *
     * Three refusals live here rather than in the brain, because they are mechanism and not
     * judgement (PHYRIAGER_CANON §2 — the mod owns no decision logic, but it does own its own
     * safety interlocks):
     *   1. never a line starting with '/' — that is a COMMAND, and an agent that can be talked
     *      into typing one has no security model at all;
     *   2. never faster than SPEAK_MIN_GAP_MS, and never the same text twice in a row;
     *   3. never longer than SPEAK_MAX_CHARS (truncated, not dropped — a cut reply still answers).
     */
    private static void speakIfCommanded(long seq) {
        if ((cmdBuf.get(120) & 0xFF) != 1) return;            // say_mode != SPEAK
        if (seq == lastSpokeSeq) return;                       // one line per decision

        final byte[] sb = new byte[236];
        for (int i = 0; i < 236; i++) sb[i] = cmdBuf.get(124 + i);
        int n = 0; while (n < 236 && sb[n] != 0) n++;
        String line = new String(sb, 0, n, java.nio.charset.StandardCharsets.UTF_8).trim();
        if (line.isEmpty()) return;

        if (line.startsWith("/")) {
            Phyriager.LOGGER.warn("[Phyriager] [speak] REFUSED a line starting with '/' — "
                                + "the mouth never types commands: {}", line);
            lastSpokeSeq = seq;                                // consume it; do not retry
            return;
        }
        final long now = System.currentTimeMillis();
        if (now - lastSpokeMs < SPEAK_MIN_GAP_MS) return;      // too soon — try again next tick
        if (line.equals(lastSpokeText)) { lastSpokeSeq = seq; return; }
        if (line.length() > SPEAK_MAX_CHARS) line = line.substring(0, SPEAK_MAX_CHARS);

        final Minecraft mc = Minecraft.getInstance();
        if (mc.getConnection() == null) return;                // not connected — nothing to say into
        mc.getConnection().sendChat(line);
        lastSpokeSeq = seq; lastSpokeMs = now; lastSpokeText = line;
        Phyriager.LOGGER.info("[Phyriager] [speak] {}", line);
    }

    /** Decode the RawCommand in cmdBuf into shared input state (+ log it). */
    static void applyCommand(Player p) {
        // Layout (mirrors ShmChannels.hpp RawCommand, sizeof=112):
        //   seq u64@0  walk@8  jump@9  attack@10  use@11  yaw f@12  pitch f@16
        //   move_x f@20  move_z f@24  has_move@28  _pad[3]@29  say[64]@32
        //   ABI v4 (action channel, reuses _pad[3], sizeof UNCHANGED — MOVEMENT_CATALOG S4):
        //     jump    @9  now HONORED (held jump key; was decoded-but-ignored)
        //     sneak   @29 u8  (bit0 = hold sneak)
        //     sprint  @30 u8  2-bit: 00 client heuristic (default) / 01 force ON / 10 veto OFF
        //     @31         RESERVED (jump-pulse-by-seq, MOVEMENT_CATALOG S4e / P2 — not decoded here)
        //   craft u16@96  inspect u8@98  _pad_c0@99  craft_item u16@100
        //   hold_slot u8@102 [0x40=pickaxe, 0x80|slot=select, 0x20=curate-hotbar, 0x10=hold-item-by-id]
        //   map_range u8@103  smelt_item u16@104
        //   curate_item u16@106 (INV-C lateral: item_id to move to hotbar when hold_slot bit 0x20)
        //   drop_item   u16@108 (INV-C lateral: item_id to drop one stack; 0=none)
        //   hold_item   u16@110 (BUILD-B lateral: item_id to hold in hand when hold_slot bit 0x10; 0=none)
        //   ABI v5 (menu channel, MENU_PRIMITIVE_MASTER_PLAN — appended after hold_item@110):
        //     menu_op u8@112 (0 none/1 respawn/2 click/3 close)  menu_slot u8@113  menu_button u8@114
        //     menu_click u8@115 (ContainerInput ordinal)  menu_arg u16@116  _pad@118
        //   →  sizeof==120 (v5; every v4 offset unchanged)
        final long  seq     = cmdBuf.getLong(0);
        cmdSeq = seq;   // BUILD-C: expose to client tick for PLACE de-dupe
        ++cmdApplies;   // liveness: this call means a FRESH payload arrived (decision or heartbeat)
        final byte  hasMove = cmdBuf.get(28);
        final float yaw     = cmdBuf.getFloat(12);
        final float pitch   = cmdBuf.getFloat(16);
        final float mx      = cmdBuf.getFloat(20);
        final float mz      = cmdBuf.getFloat(24);
        if (hasMove != 0) {
            targetX = mx; targetZ = mz; hasTarget = true;
            // Walking faces the target — EXCEPT a mining-on-the-move (a descend / branch dig): then the
            // brain OWNS the vertical aim (look down to cut the staircase) while still heading to the
            // target. attack set + a move ⇒ honour the brain's dig pitch (the client uses lookPitch).
            if (cmdBuf.get(10) != 0) { lookPitch = pitch; hasLook = true; }
            else                     { hasLook = false; }
        } else {
            hasTarget = false;
            lookYaw = yaw; lookPitch = pitch; hasLook = true;
        }
        cmdAttack = cmdBuf.get(10) != 0;
        cmdUse    = cmdBuf.get(11) != 0;
        // ABI v4 action channel (MOVEMENT_CATALOG S4): jump@9 now honored; sneak@29; sprint@30 (2-bit).
        // Reuses RawCommand._pad[3] — sizeof(112) and every prior offset are intact. A v3 brain writes
        // these bytes as 0 → jump held only by the client auto-hop heuristic, no sneak, sprint heuristic.
        cmdJump   = cmdBuf.get(9)  != 0;
        cmdSneak  = cmdBuf.get(29) != 0;
        cmdSprint = cmdBuf.get(30) & 0x03;

        // Narration → chat (observability): the brain says what it is doing / sees.
        final byte[] sb = new byte[64];
        for (int i = 0; i < 64; i++) sb[i] = cmdBuf.get(32 + i);
        int slen = 0; while (slen < 64 && sb[slen] != 0) slen++;
        final String say = new String(sb, 0, slen, java.nio.charset.StandardCharsets.UTF_8);
        if (!say.isEmpty() && !say.equals(lastSay)) {
            lastSay = say;
            p.sendSystemMessage(Component.literal("§a[Phyriager]§r " + say));
        }

        // ── ABI v6 — PUBLIC SPEECH (the MOUTH). say[] above is narration: sendSystemMessage
        // paints it in the bot's OWN client log and nobody else ever sees it. This is the
        // channel that actually reaches other players, and it is deliberately separate so
        // internal narration can never become public by accident.
        speakIfCommanded(seq);

        // Craft, executed once per command seq (gate mirrors the lastSay de-dupe above).
        //   craft_item u16 @100 (FR-PHYRIAGER-11): craft-by-RESULT — an item-table index; if set it
        //     SUPERSEDES the enum and we find+run a recipe producing that item via the RecipeManager.
        //   craft      u16 @96  (FR-PHYRIAGER-2): the legacy recipe:: enum path (used when craft_item==0).
        final int craftItem = cmdBuf.getShort(100) & 0xFFFF;
        final int craftId   = cmdBuf.getShort(96)  & 0xFFFF;
        if ((craftItem != 0 || craftId != 0) && seq != lastCraftSeq) {
            lastCraftSeq = seq;
            // Skip if a visible craft is still in flight (the multi-tick FSM owns the menu);
            // the brain re-asks on the next command. 2×2 crafts run synchronously (IDLE stays).
            if (craftStage == CraftStage.IDLE) {
                if (craftItem != 0) tryCraftByResult(p, craftItem);   // FR-11 supersedes the enum
                else                tryCraft(p, craftId);             // legacy recipe:: enum
            }
        }

        // FR-SMELT — smelt_item u16 @104: SMELT-by-RESULT. Mirrors the craft gate (once per command
        // seq, only when no craft/cook is already in flight). The brain sends the item-table id of the
        // result ingot; trySmeltByResult loads a REAL furnace and arms the cook FSM (no instant smelt).
        final int smeltItem = cmdBuf.getShort(104) & 0xFFFF;
        if (smeltItem != 0 && seq != lastSmeltSeq) {
            lastSmeltSeq = seq;
            if (smeltStage == SmeltStage.IDLE && craftStage == CraftStage.IDLE) {
                trySmeltByResult(p, smeltItem);
            }
        }

        // FR-PHYRIAGER-6 INSPECT: extract the hi-res capture flag at offset 98.
        // The render thread reads this via the volatile cmdInspect field (no lock needed:
        // volatile ensures cross-thread visibility for a single boolean flag).
        cmdInspect = (cmdBuf.get(98) & 0xFF) != 0;

        // FR-WORLDMODEL B2 — hold_slot @102: force-hold a hotbar tool BEFORE mine/attack so the
        // drop is computed with the right tool (bare hand on stone = 0% → pickaxe = 100%). The DROP
        // is decided SERVER-side from p.getMainHandItem() (= selectedSlot), so we set it here; the
        // client mirror (PhyriagerClient via holdSlotReq) keeps the client mining with it too.
        //   0 = no forced selection (default — old brain writes 0, behaviour kept).
        //   (0x80 | slot) = select hotbar slot = hold_slot & 0x0F (clamped to 0..8).
        final int holdRaw    = cmdBuf.get(102) & 0xFF;
        final int holdItemId = cmdBuf.getShort(110) & 0xFFFF;   // BUILD-B @110: item id to hold (bit 0x10)
        if ((holdRaw & 0x40) != 0) {
            // 0x40 = ensure the BEST pickaxe is in hand for mining — swap it in from ANYWHERE in the
            // inventory (not just the hotbar), so mined items pushing it out never leave the agent
            // bare-handing an ore (0% drop) and stranded.
            ensurePickaxeInHand(p);
            holdSlotReq = p.getInventory().getSelectedSlot();
        } else if ((holdRaw & 0x10) != 0) {
            // BUILD-B — 0x10 = hold THIS item by id (hold_item @110): swap the build block / activation
            // item into the held slot from ANYWHERE in the inventory before a Place/Activate use.
            ensureHeldSlot(p, holdItemId);
            holdSlotReq = p.getInventory().getSelectedSlot();
        } else if ((holdRaw & 0x80) != 0) {
            final int slot = Math.min(holdRaw & 0x0F, 8);
            holdSlotReq = slot;
            if (p.getInventory().getSelectedSlot() != slot) p.getInventory().setSelectedSlot(slot);
        } else {
            holdSlotReq = -1;
        }

        // FR-WORLDMODEL B0 — map_range @103: the ACTIVE localmap radius the brain wants filled this
        // command (0 = paused → the server tick writes nothing; else R, clamped to LM_RMAX).
        mapRange = Math.min(cmdBuf.get(103) & 0xFF, LM_RMAX);

        // INV-C — curate-hotbar pulse (hold_slot bit 0x20 + curate_item @106).
        // The brain sets bit 0x20 and writes the item_id to move into any hotbar slot. One item per
        // command seq; idempotent. The brain cycles through wantIds[] in consecutive seqs (INV-B).
        final int curateItemId = cmdBuf.getShort(106) & 0xFFFF;
        if ((holdRaw & 0x20) != 0 && curateItemId != 0 && seq != lastHotbarSeq) {
            lastHotbarSeq = seq;
            kCurateBuf[0] = curateItemId;
            ensureHotbar(p, kCurateBuf, 1);
        }

        // INV-C — drop-item pulse (drop_item @108, non-zero).
        // One stack dropped per brain command seq; de-duped like craft/smelt. No hold_slot bit needed
        // (the item_id alone is the signal; 0 = none). Used by the load-management drive (INV-B).
        final int dropItemId = cmdBuf.getShort(108) & 0xFFFF;
        if (dropItemId != 0 && seq != lastDropSeq) {
            lastDropSeq = seq;
            dropStack(p, dropItemId);
        }

        // ── ABI v5 — MENU VERB (MENU_PRIMITIVE_MASTER_PLAN §3.2): the atomic GUI-actuation surface.
        //   menu_op@112 (0 none / 1 respawn / 2 click / 3 close), menu_slot@113, menu_button@114,
        //   menu_click@115 (ContainerInput ordinal), menu_arg u16@116. De-duped once per command seq
        //   like craft/smelt/drop — the brain emits menu_op ONLY on a MotionScript pulse edge, so one
        //   seq-bump == one click; lastMenuSeq guards a re-poll of the same command.
        final int menuOp = cmdBuf.get(112) & 0xFF;
        if (menuOp != 0 && seq != lastMenuSeq) {
            lastMenuSeq = seq;
            final int menuSlot   = cmdBuf.get(113) & 0xFF;
            final int menuButton = cmdBuf.get(114) & 0xFF;
            final int menuClick  = cmdBuf.get(115) & 0xFF;
            final int menuArg    = cmdBuf.getShort(116) & 0xFFFF;
            applyMenuVerb(menuOp, menuSlot, menuButton, menuClick, menuArg);
        }

        // One line per DECISION. The brain republishes at ~20 Hz for liveness (heartbeat @31); logging
        // every republish would bury the client log under 20 identical lines a second.
        if (seq != lastLoggedSeq) {
            lastLoggedSeq = seq;
            Phyriager.LOGGER.info("[Phyriager] brain seq={} move={} target=({},{}) atk={} use={} say={} craft={} inspect={} hold={} mapR={} curate={} drop={} holdItem={}",
                seq, hasMove, mx, mz, cmdBuf.get(10), cmdBuf.get(11), say, craftId, cmdInspect ? 1 : 0, holdSlotReq, mapRange, curateItemId, dropItemId, holdItemId);
        }
    }

    /** ABI v5 — execute ONE atomic menu verb against the CURRENTLY-OPEN menu (MENU_PRIMITIVE_MASTER_PLAN
     *  §3.2). The brain names a slot; we resolve the live container id. Menu clicks go through mc.gameMode
     *  (NOT keybinds), so they sidestep the keyUse PLACE de-dupe and the dead-man key release entirely.
     *  De-dupe is the caller's (one call per command seq). menu_arg is reserved for SWAP (unused until the
     *  chest routine). The mod owns NO decision logic here (PHYRIAGER_CANON §2) — the SEQUENCE lives in the
     *  brain's MotionScript scripts; this only executes the atomic verb. */
    static void applyMenuVerb(int op, int slot, int button, int click, int arg) {
        final Minecraft mc = Minecraft.getInstance();
        final LocalPlayer lp = mc.player;
        if (lp == null) return;
        switch (op) {
            case MENU_RESPAWN -> {
                // Exactly what the DeathScreen "Respawn" button calls (LocalPlayer.respawn()): honest player
                // parity, no fragile widget lookup. Harmless server-side if already alive.
                lp.respawn();
                Phyriager.LOGGER.info("[Phyriager] menu: RESPAWN");
            }
            case MENU_CLICK -> {
                final AbstractContainerMenu menu = lp.containerMenu;
                if (menu == null || mc.gameMode == null) return;
                final ContainerInput[] kinds = ContainerInput.values();
                final ContainerInput ci = (click >= 0 && click < kinds.length) ? kinds[click] : ContainerInput.PICKUP;
                mc.gameMode.handleContainerInput(menu.containerId, slot, button, ci, lp);
                Phyriager.LOGGER.info("[Phyriager] menu: CLICK slot={} btn={} type={} (menu {})", slot, button, ci, menu.containerId);
            }
            case MENU_CLOSE -> {
                lp.closeContainer();
                Phyriager.LOGGER.info("[Phyriager] menu: CLOSE");
            }
            case MENU_MOVE_ITEM -> {
                // ABI v5 (MENU_PRIMITIVE P3): the brain names an ITEM (arg = canonical item-table id);
                // resolve the FIRST menu slot holding it and execute the given click there. A slot
                // LOOKUP, not decision logic (same precedent as ensureHeldSlot) — the SEQUENCE stays in
                // the brain's routines; a routine cannot address items whose slot varies without this.
                final AbstractContainerMenu menu = lp.containerMenu;
                if (menu == null || mc.gameMode == null) return;
                int found = -1;
                for (int i = 0; i < menu.slots.size(); i++) {
                    final ItemStack st = menu.slots.get(i).getItem();
                    if (st.isEmpty()) continue;
                    final String nm = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
                    if (itemTable.getOrDefault(nm, 0) == arg) { found = i; break; }
                }
                if (found < 0) {
                    Phyriager.LOGGER.info("[Phyriager] menu: MOVE_ITEM item_id={} not present in menu {} (no-op)",
                            arg, menu.containerId);
                    return;
                }
                final ContainerInput[] kinds = ContainerInput.values();
                final ContainerInput ci = (click >= 0 && click < kinds.length) ? kinds[click] : ContainerInput.PICKUP;
                mc.gameMode.handleContainerInput(menu.containerId, found, button, ci, lp);
                Phyriager.LOGGER.info("[Phyriager] menu: MOVE_ITEM item_id={} -> slot {} btn={} type={} (menu {})",
                        arg, found, button, ci, menu.containerId);
            }
            default -> Phyriager.LOGGER.warn("[Phyriager] menu: unknown op {}", op);
        }
    }

    /** Ensure the BEST pickaxe (highest mining tier, then most remaining durability) is in the held
     *  hotbar slot — swapped in from ANYWHERE in the inventory. No-op if already holding one, or none
     *  is owned. Keeps the agent mining when collected items bump the pickaxe out of the hotbar. */
    static void ensurePickaxeInHand(Player p) {
        final var inv = p.getInventory();
        final int sel = inv.getSelectedSlot();
        if (isPickaxe(inv.getItem(sel))) return;            // already holding a pickaxe
        int bestSlot = -1, bestRank = Integer.MIN_VALUE;
        for (int i = 0; i < 36; i++) {                      // main inventory (hotbar 0..8 + 9..35)
            final ItemStack st = inv.getItem(i);
            if (!isPickaxe(st)) continue;
            final int r = pickaxeRank(st);
            if (r > bestRank) { bestRank = r; bestSlot = i; }
        }
        if (bestSlot < 0 || bestSlot == sel) return;        // none owned, or already in the held slot
        final ItemStack pick = inv.getItem(bestSlot);
        final ItemStack prev = inv.getItem(sel);
        inv.setItem(sel, pick);
        inv.setItem(bestSlot, prev);                        // swap the best pickaxe into the held slot
        Phyriager.LOGGER.info("[Phyriager] equipped pickaxe '{}' into hand (slot {}<-{})",
            BuiltInRegistries.ITEM.getKey(pick.getItem()).getPath(), sel, bestSlot);
    }

    /**
     * BUILD-C: Ensure the item with the given item-table id (canonical index from
     * item_table_&lt;ver&gt;.json) is in the held hotbar slot — swapped in from ANYWHERE in the
     * inventory (hotbar 0..8 + main 9..35). No-op if already holding it, or if the item is not
     * owned. Generalises {@link #ensurePickaxeInHand} for arbitrary items (blocks, tools, etc.)
     * so the brain can request "hold THIS item" by id via the existing hold_slot path (BUILD-B
     * calls this for the block to place; ensurePickaxeInHand is kept for the 0x40 mining path).
     *
     * <p>Uses {@link #itemTable} (the canonical item table loaded at startup) for the id→slot
     * lookup — same single source the brain and mod share (D-16). Logs the swap for observability.
     *
     * @param p      the server player whose inventory is swapped
     * @param itemId canonical item-table index (0 = unknown/none → no-op)
     */
    static void ensureHeldSlot(Player p, int itemId) {
        if (itemId <= 0) return;
        final var inv = p.getInventory();
        final int sel = inv.getSelectedSlot();
        // Already holding the requested item?
        final ItemStack held = inv.getItem(sel);
        if (!held.isEmpty()) {
            final String heldName = BuiltInRegistries.ITEM.getKey(held.getItem()).getPath();
            if (itemTable.getOrDefault(heldName, 0) == itemId) return;
        }
        // Find it anywhere in the inventory (hotbar first for locality, then main pack).
        int foundSlot = -1;
        for (int i = 0; i < 36; i++) {
            final ItemStack st = inv.getItem(i);
            if (st.isEmpty()) continue;
            final String nm = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
            if (itemTable.getOrDefault(nm, 0) == itemId) { foundSlot = i; break; }
        }
        if (foundSlot < 0) return;                          // item not in inventory
        if (foundSlot == sel) return;                       // already in the held slot (shouldn't reach here, guard)
        // Swap item into the held slot (same pattern as ensurePickaxeInHand).
        final ItemStack item = inv.getItem(foundSlot);
        final ItemStack prev = inv.getItem(sel);
        inv.setItem(sel, item);
        inv.setItem(foundSlot, prev);
        holdSlotReq = sel;   // keep client mirror in lockstep
        Phyriager.LOGGER.info("[Phyriager] ensureHeldSlot: item_id={} '{}' swapped into hand (slot {}<-{})",
            itemId, BuiltInRegistries.ITEM.getKey(item.getItem()).getPath(), sel, foundSlot);
    }

    /**
     * INV-C: Move the wanted item_ids into hotbar slots 0..8, swapping from the main pack (9..35)
     * if needed. Generalises {@link #ensureHeldSlot}/{@link #ensurePickaxeInHand}: those each ensure
     * ONE item in the SELECTED slot; this ensures a LIST of items are ANYWHERE in the hotbar.
     *
     * <p>For each wantId (in order):
     * <ol>
     *   <li>If already in any hotbar slot (0..8) → skip (idempotent).</li>
     *   <li>Find it in the main pack (slots 9..35).</li>
     *   <li>Swap it into the first free hotbar slot, or the first slot whose current item is NOT in
     *       wantIds (i.e., not needed in the hotbar — safe to displace).</li>
     * </ol>
     * No-op for any wantId that is 0 or not in inventory. Does NOT change the selected slot.
     *
     * @param p       the server player
     * @param wantIds array of canonical item-table indices (0 = skip)
     * @param n       number of entries in wantIds to process (≤ wantIds.length)
     */
    static void ensureHotbar(Player p, int[] wantIds, int n) {
        final var inv = p.getInventory();
        for (int wi = 0; wi < n; wi++) {
            final int wantId = wantIds[wi];
            if (wantId == 0) continue;

            // Already in some hotbar slot? (idempotent)
            boolean inHotbar = false;
            for (int h = 0; h < 9; h++) {
                final ItemStack st = inv.getItem(h);
                if (st.isEmpty()) continue;
                final String nm = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
                if (itemTable.getOrDefault(nm, 0) == wantId) { inHotbar = true; break; }
            }
            if (inHotbar) continue;

            // Find it in the main pack (slots 9..35 only — hotbar is handled above).
            int srcSlot = -1;
            for (int j = 9; j < 36; j++) {
                final ItemStack st = inv.getItem(j);
                if (st.isEmpty()) continue;
                final String nm = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
                if (itemTable.getOrDefault(nm, 0) == wantId) { srcSlot = j; break; }
            }
            if (srcSlot < 0) continue;   // not in main pack

            // Target hotbar slot: prefer empty; else first slot whose item is NOT in wantIds.
            int dstSlot = -1;
            for (int h = 0; h < 9; h++) {
                if (inv.getItem(h).isEmpty()) { dstSlot = h; break; }
            }
            if (dstSlot < 0) {
                outer:
                for (int h = 0; h < 9; h++) {
                    final ItemStack st = inv.getItem(h);
                    if (st.isEmpty()) { dstSlot = h; break; }
                    final String nm = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
                    final int hId = itemTable.getOrDefault(nm, 0);
                    for (int k = 0; k < n; k++) {
                        if (hId == wantIds[k]) continue outer;  // wanted → don't displace
                    }
                    dstSlot = h; break;
                }
            }
            if (dstSlot < 0) continue;   // all hotbar slots are wanted items → nothing to displace

            // Swap: move wantId from srcSlot to dstSlot; displaced item goes back to srcSlot.
            final ItemStack fromMain   = inv.getItem(srcSlot);
            final ItemStack displaced  = inv.getItem(dstSlot);
            inv.setItem(dstSlot, fromMain);
            inv.setItem(srcSlot, displaced.isEmpty() ? ItemStack.EMPTY : displaced);
            Phyriager.LOGGER.info("[Phyriager] ensureHotbar: item_id={} '{}' → hotbar slot {} (from main slot {}; displaced='{}')",
                wantId,
                BuiltInRegistries.ITEM.getKey(fromMain.getItem()).getPath(),
                dstSlot, srcSlot,
                displaced.isEmpty() ? "empty" : BuiltInRegistries.ITEM.getKey(displaced.getItem()).getPath());
        }
    }

    /**
     * INV-C: Drop ONE stack of the item with the given item-table id — the load-management
     * discard primitive. Finds the first slot in the full inventory (0..35) holding an item
     * whose canonical name maps to {@code itemId}, removes it from the inventory, and spawns
     * it as an ItemEntity at the player's feet via {@code p.drop(ItemStack, false)} (no random
     * toss velocity — lands predictably nearby). No-op if the item is not in inventory.
     *
     * <p>Callers must ensure de-dupe (one drop per brain command seq): see {@link #lastDropSeq}.
     * This never drops tools/food/armour that the brain didn't ask to drop — the item_id is
     * the only selector (honesty: the brain decides what to discard).
     *
     * @param p      the server player
     * @param itemId canonical item-table index (0 = no-op)
     */
    static void dropStack(Player p, int itemId) {
        if (itemId <= 0) return;
        final var inv = p.getInventory();
        for (int i = 0; i < inv.getContainerSize(); i++) {
            final ItemStack st = inv.getItem(i);
            if (st.isEmpty()) continue;
            final String nm = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
            if (itemTable.getOrDefault(nm, 0) != itemId) continue;

            // Remove from inventory (copy first so we know what to spawn).
            final int count = st.getCount();
            final ItemStack toDrop = st.copy();
            inv.setItem(i, ItemStack.EMPTY);
            // Spawn ItemEntity at the player's feet (p.drop does NOT touch inventory, only spawns).
            p.drop(toDrop, false);
            Phyriager.LOGGER.info("[Phyriager] dropStack: dropped {}× item_id={} '{}' (slot {})",
                count, itemId, nm, i);
            return;   // one stack only per call (de-dupe is the caller's responsibility)
        }
        Phyriager.LOGGER.info("[Phyriager] dropStack: item_id={} not found in inventory (no-op)", itemId);
    }

    /** A pickaxe iff its registry path ends with "_pickaxe" (version-robust; no class import). */
    static boolean isPickaxe(ItemStack st) {
        if (st == null || st.isEmpty()) return false;
        return BuiltInRegistries.ITEM.getKey(st.getItem()).getPath().endsWith("_pickaxe");
    }

    /** Rank a pickaxe for "best in hand": mining tier first, then remaining durability. */
    static int pickaxeRank(ItemStack st) {
        final String path = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
        int tier = 0;                                       // wooden / golden = 0
        if (path.startsWith("netherite")) tier = 4;
        else if (path.startsWith("diamond")) tier = 3;
        else if (path.startsWith("iron")) tier = 2;
        else if (path.startsWith("stone")) tier = 1;
        final int durLeft = st.isDamageableItem() ? (st.getMaxDamage() - st.getDamageValue()) : 100000;
        return tier * 100000 + durLeft;
    }

    static boolean isDaytime(Level lvl) {
        return lvl.getSkyDarken() < 4;   // sky brightness: 0=full day .. ~11=night. Respects /time set
                                          // (getGameTime did NOT — that is world-age, not time-of-day).
    }

    /** Honest time-awareness: does the agent hold a CLOCK? (the only way to know the time underground). */
    static boolean hasClock(Player p) {
        final var inv = p.getInventory();
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++)
            if (inv.getItem(i).getItem() == Items.CLOCK) return true;
        return false;
    }

    // ── FOV sight fan (server-side raycast = the crosshair's clip) — what the player SEES ──
    /** Cast the FOV fan from the player's eyes (look-direction cone) into visBuf. */
    static void castVision(Player p, Level lvl) {
        final Vec3 eye = p.getEyePosition();
        final double yaw = Math.toRadians(p.getYRot());
        final double pitch = Math.toRadians(p.getXRot());
        int idx = 0;
        for (int r = 0; r < VIS_ROWS; r++) {
            final double pa = pitch + Math.toRadians(VIS_HALF_V * (2.0 * r / (VIS_ROWS - 1) - 1.0));
            for (int c = 0; c < VIS_COLS; c++) {
                final double ya = yaw + Math.toRadians(VIS_HALF_H * (2.0 * c / (VIS_COLS - 1) - 1.0));
                final double cp = Math.cos(pa);                 // MC look dir for (ya, pa)
                castVisionRay(p, lvl, eye, -cp * Math.sin(ya), -Math.sin(pa), cp * Math.cos(ya), idx++);
            }
        }
    }

    /**
     * Cast one fan ray up to RAY_MAX; write {float dist; u16 cat; u16 block_id} into visBuf.
     * FR-PHYRIAGER-10: block_id = the hit block's index in the canonical table, but ONLY when
     * the hit is within VIS_DISCERN_DIST (honest visual acuity — a far block is an unreadable
     * mass → 0). The coarse `cat` is always written. MISS / beyond-discern / unknown → 0.
     */
    static void castVisionRay(Player p, Level lvl, Vec3 eye,
                              double dx, double dy, double dz, int idx) {
        final Vec3 to = eye.add(dx * RAY_MAX, dy * RAY_MAX, dz * RAY_MAX);
        final BlockHitResult hit = lvl.clip(new ClipContext(
            eye, to, ClipContext.Block.COLLIDER, ClipContext.Fluid.ANY, p));
        final int base = idx * 8;
        int blockId = 0;
        if (hit.getType() == HitResult.Type.MISS) {
            visBuf.putFloat(base, (float) RAY_MAX);
            visBuf.putShort(base + 4, (short) 0);                       // AIR / open
        } else {
            final BlockPos bp  = hit.getBlockPos();
            final BlockState st = lvl.getBlockState(bp);               // one fetch → cat + identity
            final float dist   = (float) eye.distanceTo(hit.getLocation());
            visBuf.putFloat(base, dist);
            visBuf.putShort(base + 4, (short) (categoryOf(st) & 0xFF)); // coarse cat (always)
            if (dist <= (float) VIS_DISCERN_DIST) {                     // fine identity, gated by acuity
                final String path = BuiltInRegistries.BLOCK.getKey(st.getBlock()).getPath();
                blockId = blockTable.getOrDefault(path, 0);            // 0 = not in the table / unknown
            }
        }
        visBuf.putShort(base + 6, (short) (blockId & 0xFFFF));         // FR-10: fine block_id (was _pad)
    }

    // ── FR-WORLDMODEL B0/B2 — honest 3-D local map (LoS-culled, lit, ranged) ─────────────
    /**
     * Fill {@link #lmBuf} with the honest visible surface within radius {@code R} of the player and
     * publish it to localmap.v1. The cube is centred on the player's block: origin = playerCell −
     * kRMax, so the agent sits at local (kRMax,kRMax,kRMax); cell index = ((ly*kSide+lz)*kSide+lx).
     *
     * Each meaningful cell (a solid block, or a WALKABLE standing spot) is written ONLY if it passes
     * the honesty gate ({@link #seen}: an unobstructed line-of-sight ray from the eye). FR-HONESTVISION:
     * there is NO light gate — a cell fills regardless of its brightness (max-gamma parity); its true
     * 0..15 light is disclosed separately in {@link #lmLightBuf} (localmap.v2's light[] cube). Occluded /
     * behind-wall / out-of-range cells, and plain air, stay UNKNOWN(0). This is the honesty boundary —
     * NO X-ray dump of the chunk grid. The cell byte is the block::* category (low 7 bits) |
     * kWalkable(0x80) when the agent can STAND there (passable cell + passable head room + a solid
     * floor below — the mod knows the collision shapes).
     */
    static void fillAndPublishLocalMap(Player p, Level lvl, int R) {
        final BlockPos feet = p.blockPosition();
        final int ox = feet.getX() - LM_RMAX;
        final int oy = feet.getY() - LM_RMAX;
        final int oz = feet.getZ() - LM_RMAX;
        final Vec3 eye = p.getEyePosition();

        // Clear the WHOLE cube each fill (a one-shot bulk copy): cells outside the active R, occluded,
        // dark, or plain air must read UNKNOWN(0) — and R can SHRINK between fills (explore→combat),
        // so stale cells from a previously larger cube must not linger. Absolute puts below ignore
        // the buffer position, so the put(ZERO_CELLS) cursor advance is harmless.
        lmBuf.clear();
        lmBuf.put(ZERO_CELLS);
        lmLightBuf.clear();
        lmLightBuf.put(ZERO_CELLS);   // FR-HONESTVISION: UNKNOWN cells read light 0

        final int lo = LM_RMAX - R;     // inclusive local-offset bounds of the active sub-cube
        final int hi = LM_RMAX + R;
        final BlockPos.MutableBlockPos mp = new BlockPos.MutableBlockPos();
        for (int ly = lo; ly <= hi; ly++) {
            final int wy = oy + ly;
            for (int lz = lo; lz <= hi; lz++) {
                final int wz = oz + lz;
                for (int lx = lo; lx <= hi; lx++) {
                    final int wx = ox + lx;
                    final BlockState st = lvl.getBlockState(mp.set(wx, wy, wz));
                    final int cat = categoryOf(st) & LM_CAT_MASK;

                    // WALKABLE = the agent can stand here: this cell passable + head room (cell above
                    // passable) + a solid floor (cell below face-sturdy on top). Two-block-tall body.
                    boolean walkable = false;
                    final boolean cellPassable = st.getCollisionShape(lvl, mp).isEmpty();
                    if (cellPassable) {
                        final boolean head =
                            lvl.getBlockState(mp.set(wx, wy + 1, wz)).getCollisionShape(lvl, mp).isEmpty();
                        final boolean floor =
                            lvl.getBlockState(mp.set(wx, wy - 1, wz)).isFaceSturdy(lvl, mp, Direction.UP);
                        walkable = head && floor;
                        mp.set(wx, wy, wz);   // restore for the LoS test below
                    }

                    final byte cell = (byte) (cat | (walkable ? (LM_WALKABLE & 0xFF) : 0));
                    if (cell == 0) continue;  // plain air, not walkable → leave UNKNOWN

                    // TERRAIN DOCTRINE AMENDED (operator decision 2026-08-07, PATHFINDING_MASTER_PLAN
                    // §4 option c): the localmap is FULL LOADED-CHUNK TERRAIN — Baritone parity, no LoS
                    // cull. The research verified full-column reading is load-bearing in the field's
                    // best pathfinder ("pathThroughCachedOnly ... Never turn this on"). The LoS gate
                    // (`seen()`) remains the rule for the PERCEPTION streams (vision fan, entities,
                    // interactables, CAP_TABLE) — terrain is navigation substrate; percepts stay honest.
                    // FR-HONESTVISION's no-light-gate rule is unchanged (true light still disclosed).

                    final int idx = (ly * LM_SIDE + lz) * LM_SIDE + lx;
                    lmBuf.put(idx, cell);
                    // FR-HONESTVISION: disclose the TRUE numeric light (0..15) for this seen cell — the
                    // brain reasons on lighting by NUMBER, not by the LLM's binary frame brightness.
                    lmLightBuf.put(idx, (byte) lvl.getMaxLocalRawBrightness(mp));
                }
            }
        }

        VoyagerBridge.publishLocalMap(handle, ox, oy, oz,
            p.getYRot(), p.getXRot(), R, lvl.getGameTime(), lmBuf, lmLightBuf);
    }

    /**
     * The honesty boundary for one local-map cell: true iff the player can SEE it — an unobstructed
     * line-of-sight ray from the eye reaches the cell. NO X-ray: a cell behind a wall or beyond the
     * first surface is culled.
     *
     * FR-HONESTVISION: there is NO light gate here. A human maxes the brightness/gamma slider and
     * navigates dim/dark caves by their line-of-sight geometry, so disclosing LoS geometry regardless
     * of light is MAX-GAMMA PARITY, not cheating. The OLD {@code brightness < LUMA_MIN} cull was a
     * limitation of the LLM's frame analysis, not an honesty rule — it blinded the agent in caves it
     * could actually navigate. The true per-cell light is disclosed numerically in localmap.v2's
     * light[] cube instead (the brain reasons on the NUMBER).
     *
     * LoS: clip the SAME COLLIDER ray the FOV fan uses (fluids ignored — you see a few blocks into
     * clear water). For a cell with a collider (a solid/leaf surface) the ray must hit THIS cell
     * first (an occluding block in front → its blockpos differs → culled). For a passable cell (a
     * walkable air pocket / water) the ray must reach the cell's distance without a nearer collider.
     */
    static boolean seen(Level lvl, Player p, Vec3 eye,
                        boolean cellPassable, BlockPos cellPos) {
        final int wx = cellPos.getX(), wy = cellPos.getY(), wz = cellPos.getZ();
        final Vec3 center = new Vec3(wx + 0.5, wy + 0.5, wz + 0.5);
        final double distTarget = eye.distanceTo(center);
        if (distTarget < 0.75) return true;   // the player's own / adjacent cell — trivially seen
        final BlockHitResult hit = lvl.clip(new ClipContext(
            eye, center, ClipContext.Block.COLLIDER, ClipContext.Fluid.NONE, p));
        if (hit.getType() == HitResult.Type.MISS) return true;   // unobstructed to/past the cell
        if (cellPassable) {
            // Air/water cell: visible iff nothing solid blocked the ray before reaching it.
            return eye.distanceTo(hit.getLocation()) >= distTarget - 0.5;
        }
        // Solid/leaf cell: visible iff the first collider the ray meets IS this exact cell.
        final BlockPos bp = hit.getBlockPos();
        return bp.getX() == wx && bp.getY() == wy && bp.getZ() == wz;
    }

    // ── Honest HUD / proprioception (only what a player reads off their own screen) ──
    static void packVitals(Player p, Level lvl, BlockPos feet) {
        final Vec3 v = p.getDeltaMovement();
        final long tod = lvl.getGameTime() % 24000L;        // informational world-cycle position
        final boolean day = isDaytime(lvl);                 // is_day via getSkyDarken (respects /time set)
        // HONESTY (operator-vetoed): a player only knows the time when they can SEE THE SKY or hold a
        // CLOCK. Underground without a clock → time is UNKNOWN (-1). No omniscient clock = parity, not X-ray.
        final boolean knowsTime = lvl.canSeeSky(feet) || hasClock(p);
        final int isDayVal = knowsTime ? (day ? 1 : 0) : -1;   // 1=day / 0=night / -1=unknown
        final int todVal   = knowsTime ? (int) tod : -1;
        final ItemStack held = p.getMainHandItem();
        final int heldDur = held.isDamageableItem()
                ? (held.getMaxDamage() - held.getDamageValue()) : -1;
        int o = 0;
        vitalsBuf.putFloat(o, (float) v.x);                 o += 4;
        vitalsBuf.putFloat(o, (float) v.y);                 o += 4;
        vitalsBuf.putFloat(o, (float) v.z);                 o += 4;
        vitalsBuf.putFloat(o, (float) p.fallDistance);      o += 4;
        vitalsBuf.putInt(o, p.getAirSupply());              o += 4;
        vitalsBuf.putInt(o, p.getArmorValue());             o += 4;
        vitalsBuf.putInt(o, p.experienceLevel);             o += 4;
        vitalsBuf.putInt(o, p.isOnFire() ? 1 : 0);          o += 4;
        vitalsBuf.putInt(o, p.isSprinting() ? 1 : 0);       o += 4;
        vitalsBuf.putInt(o, p.isShiftKeyDown() ? 1 : 0);    o += 4;
        vitalsBuf.putInt(o, itemCategory(held));            o += 4;
        vitalsBuf.putInt(o, heldDur);                       o += 4;
        vitalsBuf.putInt(o, p.getInventory().getSelectedSlot()); o += 4;
        vitalsBuf.putInt(o, todVal);                        o += 4;   // time_of_day: -1 if not honestly known
        vitalsBuf.putInt(o, isDayVal);                      o += 4;   // is_day: 1/0/-1 (gated by sky/clock)
        vitalsBuf.putInt(o, lvl.getMaxLocalRawBrightness(feet)); o += 4;
        vitalsBuf.putInt(o, lvl.canSeeSky(feet) ? 1 : 0);   o += 4;
        vitalsBuf.putInt(o, lvl.isThundering() ? 2 : (lvl.isRaining() ? 1 : 0)); o += 4;
        vitalsBuf.putInt(o, computeCaps(p));                o += 4;
    }

    /** Coarse "what can I do" bitmask from the inventory, for the planner's gap-analysis. */
    static int computeCaps(Player p) {
        int c = 0;
        final var inv = p.getInventory();
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (st.isEmpty()) continue;
            final String name = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
            if (name.contains("pickaxe"))      c |= CAP_PICKAXE;
            else if (name.contains("axe"))     c |= CAP_AXE;
            if (name.contains("sword"))        c |= CAP_SWORD;
            if (name.contains("shovel"))       c |= CAP_SHOVEL;
            if (name.contains("log"))          c |= CAP_LOGS;
            if (name.contains("planks"))       c |= CAP_PLANKS;
            if (name.equals("crafting_table")) c |= CAP_TABLE;
            if (name.equals("furnace"))        c |= CAP_FURNACE;
            if (name.contains("bed"))          c |= CAP_BED;
            if (isFood(name))                  c |= CAP_FOOD;
        }
        // Also count a placed crafting_table block nearby.
        // The organic-craft facility (tryCraft case 3) PLACES the item as a block, consuming
        // it from inventory — so the item-loop above no longer sets CAP_TABLE.  A placed table
        // within reach is genuinely accessible (honest: same block the agent is standing at).
        // Honesty fix (2026-08-07, leak #2): the box scan gained the SAME seen() LoS gate the
        // interactables use — a table sealed inside a wall no longer sets the bit (found by the
        // nav-stack survey; the scan was the one percept reading through walls).
        if ((c & CAP_TABLE) == 0) {
            final Level lvl = (Level) p.level();
            final BlockPos tbl = findTableNear(lvl, p.blockPosition(), 4);
            if (tbl != null && seen(lvl, p, p.getEyePosition(), false, tbl)) c |= CAP_TABLE;
        }
        return c;
    }

    static boolean isFood(String n) {
        return n.contains("apple") || n.contains("bread") || n.contains("beef")
            || n.contains("porkchop") || n.contains("chicken") || n.contains("mutton")
            || n.contains("cod") || n.contains("salmon") || n.contains("carrot")
            || n.contains("potato") || n.contains("melon") || n.contains("berries")
            || n.contains("stew") || n.contains("cooked") || n.contains("steak");
    }

    // ── Mod-side category mapping (the minimal stable id → category) ─────────────
    static byte categoryOf(Level lvl, BlockPos pos) {
        return categoryOf(lvl.getBlockState(pos));
    }

    /** Coarse category from a BlockState (the vision raycast already has the state). */
    static byte categoryOf(BlockState st) {
        if (st.isAir()) return AIR;
        if (st.is(BlockTags.LOGS)) return LOG;
        if (st.is(BlockTags.LEAVES)) return LEAVES;
        final var fs = st.getFluidState();
        if (!fs.isEmpty()) return fs.is(FluidTags.LAVA) ? LAVA : WATER;
        final String name = BuiltInRegistries.BLOCK.getKey(st.getBlock()).getPath();
        if (name.endsWith("_ore")) return ORE;
        if (name.contains("sand") || name.equals("gravel")) return SAND;
        // Stone family (mirrored by block::STONE = 10 in ShmChannels.hpp — single source D-16).
        // BASE_STONE_OVERWORLD covers stone/granite/andesite/diorite/deepslate; cobblestone is
        // the mined form and is not in that tag so we also check name-contains.
        // Dirt/grass/netherrack and other non-stone solids continue to return SOLID.
        if (st.is(BlockTags.BASE_STONE_OVERWORLD)
                || name.contains("cobble")
                || name.equals("calcite")
                || name.equals("tuff")) return STONE;
        return SOLID;
    }

    static short entCategory(Entity e) {
        if (e instanceof Creeper)    return E_CREEPER;
        if (e instanceof Monster)    return E_HOSTILE;
        if (e instanceof Player)     return E_PLAYER;
        if (e instanceof ItemEntity) return E_ITEM;
        // Water mobs (squid/fish/dolphin/axolotl) + passive animals via the stable
        // MobCategory, which does not move between versions like the entity classes do.
        final MobCategory cat = e.getType().getCategory();
        if (cat == MobCategory.WATER_CREATURE || cat == MobCategory.WATER_AMBIENT
                || cat == MobCategory.UNDERGROUND_WATER_CREATURE || cat == MobCategory.AXOLOTLS)
            return E_WATER;
        if (cat == MobCategory.CREATURE) return E_PASSIVE;
        return E_UNKNOWN;
    }

    static int healthPct(Entity e) {
        if (e instanceof LivingEntity le && le.getMaxHealth() > 0.0f)
            return Math.max(0, Math.min(100, (int) (le.getHealth() / le.getMaxHealth() * 100.0f)));
        return 100;
    }

    static short itemCategory(ItemStack st) {
        final String n = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
        if (n.contains("log") || n.contains("plank") || n.contains("wood") || n.contains("stick")) return 1;
        if (n.contains("cobble") || n.contains("stone")) return 2;
        if (n.contains("pickaxe") || n.contains("axe") || n.contains("sword")
                || n.contains("shovel") || n.contains("hoe")) return 3;
        return 9;
    }

    // ── WAVE 1b (v3): entity perception flags (entflag::*) — visual cues, not telemetry ──
    /** Pack the Ent.flags byte: bit0 approaching (passed in), bit1 baby, bit2 breedable/in-love. */
    static byte entFlags(Entity e, boolean approaching) {
        int f = approaching ? E_FLAG_APPROACH : 0;
        if (e instanceof LivingEntity le && le.isBaby()) f |= E_FLAG_BABY;          // smaller model — you SEE it
        if (e instanceof Animal a && (a.isInLove() || a.canFallInLove()))           // hearts now / adult & off-cooldown
            f |= E_FLAG_BREEDABLE;
        return (byte) f;
    }

    // ── WAVE 1b (v3) MP-2: the agent's OWN gear (held tool + worn armour) — own HUD ──
    /** Fill gearBuf[5] from the player's equipment (mainhand + 4 armour). Always present (no discern gate). */
    static void packGear(Player p) {
        fillGearSlot(GK_MAINHAND, p.getItemBySlot(EquipmentSlot.MAINHAND), GK_MAINHAND);
        fillGearSlot(GK_HELMET,   p.getItemBySlot(EquipmentSlot.HEAD),     GK_HELMET);
        fillGearSlot(GK_CHEST,    p.getItemBySlot(EquipmentSlot.CHEST),    GK_CHEST);
        fillGearSlot(GK_LEGS,     p.getItemBySlot(EquipmentSlot.LEGS),     GK_LEGS);
        fillGearSlot(GK_BOOTS,    p.getItemBySlot(EquipmentSlot.FEET),     GK_BOOTS);
    }

    /** One gear slot → {u16 item_id; u8 durability_pct; u8 slot_kind}. Empty → item_id 0, dura 0. */
    static void fillGearSlot(int idx, ItemStack st, int kind) {
        final int base = idx * 4;
        if (st.isEmpty()) {
            gearBuf.putShort(base, (short) 0);
            gearBuf.put(base + 2, (byte) 0);
            gearBuf.put(base + 3, (byte) kind);
        } else {
            final String name = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
            gearBuf.putShort(base, (short) (itemTable.getOrDefault(name, 0) & 0xFFFF));
            gearBuf.put(base + 2, (byte) durabilityPct(st));
            gearBuf.put(base + 3, (byte) kind);
        }
    }

    /** Remaining durability as 0..100; 255 = non-damageable (N/A). Mirrors the player's HUD bar. */
    static int durabilityPct(ItemStack st) {
        if (!st.isDamageableItem()) return 255;
        final int max = st.getMaxDamage();
        if (max <= 0) return 255;
        final int remaining = max - st.getDamageValue();
        return Math.max(0, Math.min(100, (int) Math.round(remaining * 100.0 / max)));
    }

    // ── WAVE 1b (v3) MP-1b/3/5: nearest SEEN interaction targets within reach + LoS ──
    /**
     * Scan a small fixed box ({@link #INTERACT_BOX_R}) around the player, classify each block as an
     * interaction target ({@link #classifyInteract}), keep the nearest {@link #MAX_INTERACT} that are
     * WITHIN reach ({@link #INTERACT_REACH} from the eye) AND pass the honest LoS gate ({@link #seen} —
     * no X-ray), and write them into {@link #interBuf}. Returns the count. Zero-alloc selection via the
     * reusable itKind/itState/itDx.. scratch (D-2). HONEST: only what the player can SEE in reach.
     */
    static int scanInteractables(Player p, Level lvl, Vec3 eye) {
        int count = 0;
        final BlockPos feet = p.blockPosition();
        final double px = p.getX(), py = p.getY(), pz = p.getZ();
        final double reach2 = INTERACT_REACH * INTERACT_REACH;
        final BlockPos.MutableBlockPos mp = new BlockPos.MutableBlockPos();
        for (int dy = -3; dy <= 3; dy++) {
            final int wy = feet.getY() + dy;
            for (int dx = -INTERACT_BOX_R; dx <= INTERACT_BOX_R; dx++) {
                final int wx = feet.getX() + dx;
                for (int dz = -INTERACT_BOX_R; dz <= INTERACT_BOX_R; dz++) {
                    final int wz = feet.getZ() + dz;
                    final BlockState st = lvl.getBlockState(mp.set(wx, wy, wz));
                    if (st.isAir()) continue;
                    final int packed = classifyInteract(st, lvl, wx, wy, wz);   // hi byte kind, lo byte state; -1 none
                    if (packed < 0) continue;
                    final double cx = wx + 0.5, cy = wy + 0.5, cz = wz + 0.5;
                    final double ddx = cx - eye.x, ddy = cy - eye.y, ddz = cz - eye.z;
                    final double d2 = ddx * ddx + ddy * ddy + ddz * ddz;
                    if (d2 > reach2) continue;                                  // honest reach gate
                    final boolean passable = st.getCollisionShape(lvl, mp).isEmpty();
                    if (!seen(lvl, p, eye, passable, mp)) continue;             // honest LoS gate (no X-ray)
                    count = insertInteract(count, (byte) ((packed >> 8) & 0xFF), (byte) (packed & 0xFF),
                            (float) (cx - px), (float) (cy - py), (float) (cz - pz), d2);
                }
            }
        }
        for (int i = 0; i < count; i++) {
            final int base = i * 16;
            interBuf.putFloat(base,     itDx[i]);
            interBuf.putFloat(base + 4, itDy[i]);
            interBuf.putFloat(base + 8, itDz[i]);
            interBuf.put(base + 12, (byte) itKind[i]);
            interBuf.put(base + 13, (byte) itState[i]);
            interBuf.putShort(base + 14, (short) 0);
        }
        return count;
    }

    /** Keep-nearest-N: append while &lt; MAX_INTERACT, else replace the current farthest if closer. */
    static int insertInteract(int count, byte kind, byte state, float dx, float dy, float dz, double d2) {
        if (count < MAX_INTERACT) {
            itKind[count] = kind; itState[count] = state;
            itDx[count] = dx; itDy[count] = dy; itDz[count] = dz; itD2[count] = d2;
            return count + 1;
        }
        int worst = 0; double worstD = itD2[0];
        for (int i = 1; i < MAX_INTERACT; i++) if (itD2[i] > worstD) { worstD = itD2[i]; worst = i; }
        if (d2 < worstD) {
            itKind[worst] = kind; itState[worst] = state;
            itDx[worst] = dx; itDy[worst] = dy; itDz[worst] = dz; itD2[worst] = d2;
        }
        return count;
    }

    /**
     * Classify a block into an interact:: kind + kind-specific state, or -1 if it is not a target.
     * Returns (kind &lt;&lt; 8) | state. CROP state = age 0..7 (ripe wheat = 7); FURNACE state bit0 = lit.
     * TILLABLE_SOIL only qualifies when the block above is air/replaceable (actually plantable, MP-1b).
     */
    static int classifyInteract(BlockState st, Level lvl, int wx, int wy, int wz) {
        final var block = st.getBlock();
        if (block instanceof CropBlock) return (IK_CROP << 8) | (readAge(st) & 0xFF);  // wheat/carrot/potato/beetroot
        final String name = BuiltInRegistries.BLOCK.getKey(block).getPath();
        if (name.equals("furnace") || name.equals("blast_furnace") || name.equals("smoker")) {
            final boolean lit = st.hasProperty(BlockStateProperties.LIT) && st.getValue(BlockStateProperties.LIT);
            return (IK_FURNACE << 8) | (lit ? 1 : 0);
        }
        if (name.equals("crafting_table"))   return IK_TABLE << 8;
        if (name.equals("enchanting_table")) return IK_ENCHTABLE << 8;
        if (name.endsWith("anvil"))          return IK_ANVIL << 8;
        if (block instanceof ChestBlock || block instanceof BarrelBlock) return IK_CHEST << 8;
        if (block instanceof BedBlock)       return IK_BED << 8;
        if (name.equals("grass_block") || name.equals("dirt") || name.equals("coarse_dirt")
                || name.equals("dirt_path") || name.equals("rooted_dirt")) {
            final BlockState above = lvl.getBlockState(itAux.set(wx, wy + 1, wz));
            if (above.isAir() || above.canBeReplaced()) return IK_TILLABLE << 8;
        }
        return -1;
    }

    /** Read the "age" IntegerProperty (crop maturity) of a block state; 0 if it has none. */
    static int readAge(BlockState st) {
        for (final Property<?> prop : st.getProperties()) {
            if (prop instanceof IntegerProperty ip && prop.getName().equals("age")) return st.getValue(ip);
        }
        return 0;
    }

    // ── WAVE 1b (v3) MP-3: opened-container contents — HONEST: only while a chest/barrel is OPEN ──
    /**
     * Fill {@link #contBuf} with the contents of the chest/barrel the player CURRENTLY has open (the
     * first rowCount*9 slots of the live {@link ChestMenu}); zero it otherwise. Returns true iff a
     * container is open. No through-wall / unopened-container reads — the open menu IS the honesty gate.
     */
    static boolean packContainer(Player p) {
        contBuf.clear();
        contBuf.put(ZERO_CONTAINER);   // honest baseline: empty unless a container is open
        if (p.containerMenu instanceof ChestMenu cm) {
            final int slots = Math.min(cm.getRowCount() * 9, MAX_CONTAINER);
            for (int i = 0; i < slots; i++) {
                final ItemStack st = cm.getSlot(i).getItem();
                if (st.isEmpty()) continue;
                final String name = BuiltInRegistries.ITEM.getKey(st.getItem()).getPath();
                final int base = i * 4;
                contBuf.putShort(base,     (short) (itemTable.getOrDefault(name, 0) & 0xFFFF));
                contBuf.putShort(base + 2, (short) Math.min(st.getCount(), 0x7fff));
            }
            return true;
        }
        return false;
    }

    // ── FR-PHYRIAGER-2: Craft facility (recipe-execution) ────────────────────────
    // Recipe ids mirror namespace recipe in ShmChannels.hpp (SINGLE SOURCE contract).
    // HONESTY: Items flow through the REAL crafting MENU — ingredients are placed into
    // the crafting grid via the recipe-book placement API (AbstractCraftingMenu.handlePlacement),
    // and the result is taken via quickMoveStack (shift-click). This is the exact server-side
    // path executed when a real player clicks a recipe in the recipe book and takes the result.
    //   - 2×2 recipes (PLANKS=1, STICKS=2, CRAFTING_TABLE=3): use p.inventoryMenu (the player's
    //     built-in 2×2 grid, always open). handlePlacement pulls ingredients from inventory into
    //     craftSlots 1–4, result appears in slot 0; quickMoveStack(p,0) shift-takes it.
    //     Cleanup: craftSlots cleared via menu.removed(p) then menu re-opened.
    //   - 3×3 recipes (WOODEN_PICKAXE=4, STONE_PICKAXE=5, FURNACE=6): require a real
    //     CRAFTING_TABLE block near the player (placed via BlockItem.place if absent). The REAL
    //     table CraftingMenu is OPENED on the player via p.openMenu(getMenuProvider) — the client
    //     SEES the screen pop — then driven across several ticks by the craft FSM (armCraft3x3 /
    //     stepCraftFsm): OPEN → handlePlacement (fill grid) → quickMoveStack (take) → closeContainer.
    //     Multi-tick so the open is perceptible, not a single-tick flash (handoff #0).
    //   - Table placement still goes through BlockItem.place (already organic — unchanged).
    //   - NO ItemStack.split-to-remove, NO inv.add-of-result in the craft path.
    //
    // Mojmap APIs used (javap-confirmed):
    //   AbstractCraftingMenu.handlePlacement(boolean, boolean, RecipeHolder<?>, Level,
    //     Inventory): RecipeBookMenu.PostPlaceAction  — fills grid from inventory; NOTHING=ok,
    //     PLACE_GHOST_RECIPE=not enough ingredients.
    //   AbstractContainerMenu.quickMoveStack(Player, int): ItemStack  — shift-takes result slot 0.
    //   CraftingMenu(int syncId, Inventory): constructor without ContainerLevelAccess.
    //   CraftingMenu(int syncId, Inventory, ContainerLevelAccess): full constructor.
    //   CraftingMenu.removed(Player): returns grid items to inventory, clears result slot.
    //   RecipeManager.getRecipeFor(RecipeType<T>, I, Level): Optional<RecipeHolder<T>>  —
    //     used to find RecipeHolder via probe CraftingInput (copy()s of inventory items).
    //   ContainerLevelAccess.create(Level, BlockPos): ContainerLevelAccess.
    //   Player.inventoryMenu: InventoryMenu  — the always-open 2×2 crafting screen.
    // ── CRAFT / SMELT: DISABLED IN THE CLIENT PORT (SERVERBOT P3, 2026-08-06) ──────────────────
    // NOT a bug, and NOT silent. MC 26.x redesigned the client recipe system: a client holds
    // RecipeDisplayId / RecipeDisplayEntry via ClientRecipeBook, never the RecipeHolder this FSM was
    // written against, and menu.handlePlacement needs a ServerLevel a client does not have. Porting
    // it is a rewrite of recipe identification, not a call swap.
    //
    // It is deliberately left BROKEN AND LOUD rather than half-ported, for two reasons the operator
    // and I agreed on:
    //   1. Rewriting it blind -- with no working perception, no bot walking, no view to watch a menu
    //      open -- repeats the mistake that made the id corruption expensive: what cannot be observed
    //      cannot be diagnosed.
    //   2. This FSM should not live in the mod at all. mod/README.md and PHYRIAGER_CANON §2 both say
    //      the mod "owns NO decision logic"; CraftStage with its dwell timers is decision logic that
    //      crept in with the May 2026 menu-flash fix and was never registered as an exception.
    //      Translating it here would pay for the work twice.
    //
    // The honest failure path: the request is logged and refused, nothing is placed, and the brain's
    // outcome-aware verifier sees no inventory delta and reports the craft as failed -- which is true.
    private static long lastCraftRefusalLog = -10000L;

    private static void refuseCraft(String what) {
        final long now = System.currentTimeMillis();
        if (now - lastCraftRefusalLog > 5000L) {   // throttled: the brain may re-ask every tick
            lastCraftRefusalLog = now;
            Phyriager.LOGGER.warn("[Phyriager] {} REFUSED — crafting is disabled in the client port "
                    + "(SERVERBOT P3; see the banner in Voyager.java). Nothing was crafted.", what);
        }
    }

    static void tryCraft(Player p, int recipeId) {
        refuseCraft("craft (recipe enum)"); if (true) return;
        final var inv = p.getInventory();
        switch (recipeId) {
            case 1: { // PLANKS: 1 log -> 4 planks (2×2 grid, inventoryMenu)
                // Probe: build a 1×1 CraftingInput using a copy of one log to find the recipe.
                final ItemStack logProbe = peekOne(inv, st -> st.is(h -> h.is(ItemTags.LOGS)));
                if (logProbe.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft PLANKS: no logs in inventory (no-op)");
                    break;
                }
                final CraftingInput probe1 = CraftingInput.of(1, 1, List.of(logProbe));
                final Optional<RecipeHolder<CraftingRecipe>> opt1 =
                    recipeFor(p, probe1);
                if (opt1.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft PLANKS: no matching recipe (no-op)");
                    break;
                }
                final boolean ok1 = craftVia2x2Menu(p, opt1.get());
                Phyriager.LOGGER.info("[Phyriager] craft PLANKS: {}", ok1 ? "-> planks (menu)" : "FAILED (not enough ingredients)");
                break;
            }
            case 2: { // STICKS: 2 planks -> 4 sticks (2×2 grid, inventoryMenu)
                final ItemStack plk0 = peekOne(inv, st -> st.is(h -> h.is(ItemTags.PLANKS)));
                final ItemStack plk1 = peekOne(inv, st -> st.is(h -> h.is(ItemTags.PLANKS)));
                if (plk0.isEmpty() || plk1.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft STICKS: insufficient planks (no-op)");
                    break;
                }
                final CraftingInput probe2 = CraftingInput.of(1, 2, List.of(plk0, plk1));
                final Optional<RecipeHolder<CraftingRecipe>> opt2 = recipeFor(p, probe2);
                if (opt2.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft STICKS: no matching recipe (no-op)");
                    break;
                }
                final boolean ok2 = craftVia2x2Menu(p, opt2.get());
                Phyriager.LOGGER.info("[Phyriager] craft STICKS: {}", ok2 ? "-> sticks (menu)" : "FAILED (not enough ingredients)");
                break;
            }
            case 3: { // CRAFTING_TABLE: 4 planks -> 1 crafting_table (2×2 grid, inventoryMenu)
                // Probe: 2×2 four planks
                final List<ItemStack> plkProbes = peekN(inv, st -> st.is(h -> h.is(ItemTags.PLANKS)), 4);
                if (plkProbes.size() < 4) {
                    Phyriager.LOGGER.info("[Phyriager] craft CRAFTING_TABLE: insufficient planks (no-op)");
                    break;
                }
                final CraftingInput probe3 = CraftingInput.of(2, 2, plkProbes);
                final Optional<RecipeHolder<CraftingRecipe>> opt3 = recipeFor(p, probe3);
                if (opt3.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft CRAFTING_TABLE: no matching recipe (no-op)");
                    break;
                }
                final boolean ok3 = craftVia2x2Menu(p, opt3.get());
                Phyriager.LOGGER.info("[Phyriager] craft CRAFTING_TABLE: {}", ok3 ? "-> crafting_table (menu)" : "FAILED (not enough ingredients)");
                break;
            }
            case 4: { // WOODEN_PICKAXE: 3 planks + 2 sticks (3×3, crafting table required)
                final Level lvl4 = (Level) p.level();
                final BlockPos origin4 = p.blockPosition();
                BlockPos tablePos4 = findTableNear(lvl4, origin4, 4);
                if (tablePos4 == null) tablePos4 = placeTableNear(p);
                if (tablePos4 == null) {
                    Phyriager.LOGGER.info("[Phyriager] craft WOODEN_PICKAXE: no nearby crafting_table block and none could be placed (no-op)");
                    break;
                }
                // Auto-produce intermediates through the 2×2 menu (composite, each sub-craft is also menu-driven).
                ensureSticks(p, 2);
                ensurePlanks(p, 3);
                // Probe: row0 plank,plank,plank  row1 air,stick,air  row2 air,stick,air
                final List<ItemStack> wpProbes = peekN(inv, st -> st.is(h -> h.is(ItemTags.PLANKS)), 3);
                final List<ItemStack> wsProbes = peekN(inv, st -> st.getItem() == Items.STICK, 2);
                if (wpProbes.size() < 3 || wsProbes.size() < 2) {
                    Phyriager.LOGGER.info("[Phyriager] craft WOODEN_PICKAXE: need ~2 logs' worth of wood (no-op)");
                    break;
                }
                final CraftingInput probe4 = CraftingInput.of(3, 3, List.of(
                    wpProbes.get(0), wpProbes.get(1), wpProbes.get(2),
                    ItemStack.EMPTY, wsProbes.get(0), ItemStack.EMPTY,
                    ItemStack.EMPTY, wsProbes.get(1), ItemStack.EMPTY));
                final Optional<RecipeHolder<CraftingRecipe>> opt4 = recipeFor(p, probe4);
                if (opt4.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft WOODEN_PICKAXE: no matching recipe (no-op)");
                    break;
                }
                if (!armCraft3x3(p, opt4.get(), tablePos4, "WOODEN_PICKAXE"))
                    Phyriager.LOGGER.info("[Phyriager] craft WOODEN_PICKAXE: FAILED to open table menu (no-op)");
                break;
            }
            case 5: { // STONE_PICKAXE: 3 cobble + 2 sticks (3×3, crafting table required)
                final Level lvl5 = (Level) p.level();
                final BlockPos origin5 = p.blockPosition();
                BlockPos tablePos5 = findTableNear(lvl5, origin5, 4);
                if (tablePos5 == null) tablePos5 = placeTableNear(p);
                if (tablePos5 == null) {
                    Phyriager.LOGGER.info("[Phyriager] craft STONE_PICKAXE: no nearby crafting_table block and none could be placed (no-op)");
                    break;
                }
                ensureSticks(p, 2);
                final List<ItemStack> scProbes = peekN(inv, st -> st.getItem() == Items.COBBLESTONE, 3);
                final List<ItemStack> ssProbes = peekN(inv, st -> st.getItem() == Items.STICK, 2);
                if (scProbes.size() < 3 || ssProbes.size() < 2) {
                    Phyriager.LOGGER.info("[Phyriager] craft STONE_PICKAXE: need 3 cobble + sticks (no-op)");
                    break;
                }
                final CraftingInput probe5 = CraftingInput.of(3, 3, List.of(
                    scProbes.get(0), scProbes.get(1), scProbes.get(2),
                    ItemStack.EMPTY, ssProbes.get(0), ItemStack.EMPTY,
                    ItemStack.EMPTY, ssProbes.get(1), ItemStack.EMPTY));
                final Optional<RecipeHolder<CraftingRecipe>> opt5 = recipeFor(p, probe5);
                if (opt5.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft STONE_PICKAXE: no matching recipe (no-op)");
                    break;
                }
                if (!armCraft3x3(p, opt5.get(), tablePos5, "STONE_PICKAXE"))
                    Phyriager.LOGGER.info("[Phyriager] craft STONE_PICKAXE: FAILED to open table menu (no-op)");
                break;
            }
            case 6: { // FURNACE: 8 cobble (3×3, crafting table required)
                final Level lvl6 = (Level) p.level();
                final BlockPos origin6 = p.blockPosition();
                BlockPos tablePos6 = findTableNear(lvl6, origin6, 4);
                if (tablePos6 == null) tablePos6 = placeTableNear(p);
                if (tablePos6 == null) {
                    Phyriager.LOGGER.info("[Phyriager] craft FURNACE: no nearby crafting_table block and none could be placed (no-op)");
                    break;
                }
                final List<ItemStack> cbProbes = peekN(inv, st -> st.getItem() == Items.COBBLESTONE, 8);
                if (cbProbes.size() < 8) {
                    Phyriager.LOGGER.info("[Phyriager] craft FURNACE: insufficient cobblestone (no-op)");
                    break;
                }
                // Ring of 8: all cells except center (index 4 in a 3×3 flat list).
                final CraftingInput probe6 = CraftingInput.of(3, 3, List.of(
                    cbProbes.get(0), cbProbes.get(1), cbProbes.get(2),
                    cbProbes.get(3), ItemStack.EMPTY, cbProbes.get(4),
                    cbProbes.get(5), cbProbes.get(6), cbProbes.get(7)));
                final Optional<RecipeHolder<CraftingRecipe>> opt6 = recipeFor(p, probe6);
                if (opt6.isEmpty()) {
                    Phyriager.LOGGER.info("[Phyriager] craft FURNACE: no matching recipe (no-op)");
                    break;
                }
                if (!armCraft3x3(p, opt6.get(), tablePos6, "FURNACE"))
                    Phyriager.LOGGER.info("[Phyriager] craft FURNACE: FAILED to open table menu (no-op)");
                break;
            }
            default:
                Phyriager.LOGGER.warn("[Phyriager] tryCraft: unknown recipeId={}", recipeId);
                break;
        }
    }

    // ── FR-PHYRIAGER-11: craft-by-RESULT via the game's RecipeManager ────────────
    // craft_item (RawCommand @100) is an INDEX into the canonical item table. We resolve it to an
    // Item, enumerate the game's crafting recipes for one whose RESULT is that item AND whose
    // ingredients the CURRENT inventory satisfies (the recipe's own Ingredients handle variety/tags
    // natively: any #planks, any log), and execute it through the SAME organic menu path as the
    // recipe:: enum — 2×2 via the player inventory CraftingMenu, 3×3 via the real table (visible FSM).
    // Nothing is conjured: handlePlacement pulls real ingredients, quickMoveStack takes the result.
    //
    // Mojmap APIs (MC 26.1.2, javap-confirmed against minecraft-common.jar):
    //   RecipeManager.getRecipes(): Collection<RecipeHolder<?>>            — enumerate all recipes
    //   RecipeHolder.value(): Recipe<?>  (instanceof CraftingRecipe)       — filter to crafting
    //   Recipe.display(): List<RecipeDisplay>; RecipeDisplay.result(): SlotDisplay
    //   SlotDisplay.resolveForFirstStack(ContextMap): ItemStack            — the recipe's result item
    //   SlotDisplayContext.fromLevel(Level): ContextMap                    — the resolve context
    //   Recipe.placementInfo(): PlacementInfo {ingredients(): List<Ingredient>,
    //      slotsToIngredientIndex(): IntList, EMPTY_SLOT, isImpossibleToPlace()}
    //   Ingredient.test(ItemStack): boolean                               — tag/variety-aware match
    //   ShapedRecipe.getWidth()/getHeight()                               — 2×2 vs 3×3 grid fit
    //   Recipe.matches(CraftingInput, Level): boolean                     — final satisfiability
    //   Identifier.withDefaultNamespace(String); BuiltInRegistries.ITEM.getValue(Identifier): Item
    @SuppressWarnings("unchecked")
    static void tryCraftByResult(Player p, int itemIndex) {
        refuseCraft("craft-by-result"); if (true) return;
        // Re-arm guard (defence-in-depth with applyCommand's craftStage==IDLE gate): if a 3×3 craft
        // FSM is already in flight it OWNS the open menu — arming another craft here would re-call
        // openMenu mid-flight and orphan the first menu (the R0 freeze). Never re-enter while non-IDLE.
        if (craftStage != CraftStage.IDLE) {
            Phyriager.LOGGER.info("[Phyriager] tryCraftByResult: a craft is already in flight (stage {}) — skipping re-arm", craftStage);
            return;
        }
        if (itemIndex <= 0 || itemIndex >= itemNames.size()) {
            Phyriager.LOGGER.info("[Phyriager] craft_item={}: out of item-table range (no-op)", itemIndex);
            return;
        }
        final String name = itemNames.get(itemIndex);
        final Item target = BuiltInRegistries.ITEM.getValue(Identifier.withDefaultNamespace(name));
        if (target == Items.AIR) {
            Phyriager.LOGGER.info("[Phyriager] craft_item={} ('{}'): not a known item (no-op)", itemIndex, name);
            return;
        }
        final Level lvl = (Level) p.level();
        final var rm = lvl.getServer().getRecipeManager();
        final var ctxMap = SlotDisplayContext.fromLevel(lvl);
        final var inv = p.getInventory();

        int producing = 0;   // recipes whose result is the target
        for (final RecipeHolder<?> holder : rm.getRecipes()) {
            if (!(holder.value() instanceof CraftingRecipe cr)) continue;
            if (!producesTarget(cr, target, ctxMap)) continue;
            producing++;
            final RecipeHolder<CraftingRecipe> ch = (RecipeHolder<CraftingRecipe>) (RecipeHolder<?>) holder;
            if (fits2x2(cr)) {
                // craftVia2x2Menu's handlePlacement IS the satisfiability check (PLACE_GHOST →
                // false, no item loss). First candidate that succeeds wins.
                if (craftVia2x2Menu(p, ch)) {
                    Phyriager.LOGGER.info("[Phyriager] craft_item '{}' (2×2): -> crafted (menu)", name);
                    return;
                }
            } else {
                // 3×3 (table): pre-check satisfiability so we arm the visible FSM only when it
                // will succeed (avoids opening + flailing + closing on an unsatisfiable recipe).
                if (buildProbe(cr, inv, lvl) == null) continue;
                BlockPos tp = findTableNear(lvl, p.blockPosition(), 4);
                if (tp == null) tp = placeTableNear(p);
                if (tp == null) {
                    Phyriager.LOGGER.info("[Phyriager] craft_item '{}' (3×3): no table and none could be placed", name);
                    continue;
                }
                if (armCraft3x3(p, ch, tp, "craft_item:" + name)) return;   // FSM finishes it
            }
        }
        Phyriager.LOGGER.info("[Phyriager] craft_item '{}': {} ", name,
            producing == 0 ? "no crafting recipe produces it (no-op)"
                           : "recipe(s) exist but the inventory cannot satisfy any (no-op)");
    }

    /** True if any of the crafting recipe's result displays resolves to {@code target}. */
    private static boolean producesTarget(CraftingRecipe cr, Item target,
                                          net.minecraft.util.context.ContextMap ctxMap) {
        for (final var rd : cr.display()) {
            final ItemStack rs = rd.result().resolveForFirstStack(ctxMap);
            if (!rs.isEmpty() && rs.getItem() == target) return true;
        }
        return false;
    }

    // ── FR-SMELT: smelt-by-RESULT via a REAL furnace (raw ore → ingots) ──────────────
    // smelt_item (RawCommand @104) is an INDEX into the canonical item table (the SAME id the brain
    // sends; mirrors craft_item @100). We resolve it to an Item, find the SMELTING recipe producing it
    // and a held INPUT that smelts to it, ensure a furnace (find one in reach or place one from the
    // inventory), load the furnace's input slot (0) + the cheapest available fuel (slot 1), and arm the
    // cook FSM. The furnace block-entity ticks ITSELF (the server ticks placed furnaces) → a REAL cook
    // time (~200 t/item); stepSmeltFsm collects the output when it appears. Nothing is conjured — the
    // input + fuel are really consumed and the player WAITS for the burn (honesty parity, master-plan §0).
    //
    // Mojmap APIs (MC 26.1.2, mirror the craft path which is javap-confirmed):
    //   RecipeManager.getRecipeFor(RecipeType<T>, RecipeInput, Level): Optional<RecipeHolder<T>>
    //   RecipeType.SMELTING; SingleRecipeInput(ItemStack)               — the cooking input container
    //   Recipe.display() -> SlotDisplay.resolveForFirstStack(ContextMap) — the recipe's result item
    //   AbstractFurnaceBlockEntity (Container): getItem(0/1/2), setItem(slot, stack)  — input/fuel/output
    //   Level.fuelValues().burnDuration(ItemStack): int                 — the game's real fuel table
    static void trySmeltByResult(Player p, int itemIndex) {
        refuseCraft("smelt-by-result"); if (true) return;
        if (itemIndex <= 0 || itemIndex >= itemNames.size()) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item={}: out of item-table range (no-op)", itemIndex);
            return;
        }
        final String name = itemNames.get(itemIndex);
        final Item target = BuiltInRegistries.ITEM.getValue(Identifier.withDefaultNamespace(name));
        if (target == Items.AIR) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item={} ('{}'): not a known item (no-op)", itemIndex, name);
            return;
        }
        final Level lvl = (Level) p.level();
        final var rm = lvl.getServer().getRecipeManager();
        final var inv = p.getInventory();

        // 1) Find a held INPUT whose SMELTING recipe produces `target` (the recipe's own ingredient
        //    handles tag variety natively). Scan the inventory; first match wins.
        int inputSlot = -1;
        for (int i = 0; i < inv.getContainerSize(); i++) {
            final ItemStack st = inv.getItem(i);
            if (st.isEmpty()) continue;
            final var opt = rm.getRecipeFor(RecipeType.SMELTING, new SingleRecipeInput(st), lvl);
            if (opt.isEmpty()) continue;
            if (recipeProduces(opt.get().value(), target, lvl)) { inputSlot = i; break; }
        }
        if (inputSlot < 0) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item '{}': no held input smelts to it (no-op; brain mines the ore first)", name);
            return;
        }

        // 2) Find the cheapest FUEL in the inventory (least burn-time item that still burns), excluding
        //    the input slot so we never burn the very thing we want to smelt.
        final FuelValues fv = lvl.fuelValues();
        int fuelSlot = -1, fuelBurn = Integer.MAX_VALUE;
        for (int i = 0; i < inv.getContainerSize(); i++) {
            if (i == inputSlot) continue;
            final ItemStack st = inv.getItem(i);
            if (st.isEmpty()) continue;
            final int burn = fv.burnDuration(st);
            if (burn > 0 && burn < fuelBurn) { fuelBurn = burn; fuelSlot = i; }
        }
        if (fuelSlot < 0) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item '{}': no fuel in inventory (no-op; brain gathers fuel first)", name);
            return;
        }

        // 3) Ensure a furnace block: reuse one in reach, else place one the agent crafted.
        BlockPos fpos = findFurnaceNear(lvl, p.blockPosition(), 4);
        if (fpos == null) fpos = placeFurnaceNear(p);
        if (fpos == null) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item '{}': no furnace in reach and none could be placed (no-op)", name);
            return;
        }
        if (!(lvl.getBlockEntity(fpos) instanceof AbstractFurnaceBlockEntity furnace)) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item '{}': furnace block-entity missing at {} (no-op)", name, fpos);
            return;
        }

        // 4) Load the furnace: only when the input slot is free or already the same item (don't mix).
        final ItemStack curIn = furnace.getItem(0);
        if (!curIn.isEmpty() && curIn.getItem() != inv.getItem(inputSlot).getItem()) {
            Phyriager.LOGGER.info("[Phyriager] smelt_item '{}': furnace busy with another input (no-op)", name);
            return;
        }
        // Move ONE input into the furnace input slot (consume from the player).
        final ItemStack inStack = inv.getItem(inputSlot);
        if (curIn.isEmpty()) {
            final ItemStack one = inStack.copy(); one.setCount(1);
            furnace.setItem(0, one);
        } else {
            curIn.grow(1);
        }
        inStack.shrink(1);
        // Ensure fuel in the furnace fuel slot (insert one if empty; reuse existing burn otherwise).
        if (furnace.getItem(1).isEmpty()) {
            final ItemStack fuelStack = inv.getItem(fuelSlot);
            final ItemStack oneFuel = fuelStack.copy(); oneFuel.setCount(1);
            furnace.setItem(1, oneFuel);
            fuelStack.shrink(1);
        }
        furnace.setChanged();

        furnacePos = fpos;
        smeltStage = SmeltStage.COOKING;
        smeltTimer = SMELT_TIMEOUT;
        Phyriager.LOGGER.info("[Phyriager] smelt_item '{}': loaded furnace at {} (input+fuel) — COOKING (real cook time)", name, fpos);
    }

    /** True if {@code r}'s result display resolves to {@code target} (works for cooking recipes too). */
    private static boolean recipeProduces(Recipe<?> r, Item target, Level lvl) {
        final var ctxMap = SlotDisplayContext.fromLevel(lvl);
        for (final var rd : r.display()) {
            final ItemStack rs = rd.result().resolveForFirstStack(ctxMap);
            if (!rs.isEmpty() && rs.getItem() == target) return true;
        }
        return false;
    }

    /**
     * Advance the REAL furnace cook one server tick (called every tick from {@link #onServerTick}).
     * The furnace block-entity does the actual cooking on its own server tick; we only PIN the agent
     * near it (a player waits for the burn) and COLLECT the output into the inventory when it appears.
     * Returns to IDLE after one batch (the brain re-issues smelt_item for the next ore) or on timeout.
     */
    static void stepSmeltFsm(Player p) {
        // BODY REMOVED IN THE CLIENT PORT (SERVERBOT P3, 2026-08-06). The original server-side
        // implementation is intact in git history and is the reference for the rewrite. It cannot
        // compile against a client: it needs ServerLevel and RecipeHolder, neither of which a
        // client has. Unreachable today anyway -- the entry points refuse before reaching here.
        refuseCraft("craft menu internals");
    }

    /** Nearest furnace block within radius r of origin (mirror of {@link #findTableNear}). */
    private static BlockPos findFurnaceNear(Level lvl, BlockPos origin, int r) {
        BlockPos best = null;
        double bestDist = Double.MAX_VALUE;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                for (int dz = -r; dz <= r; dz++) {
                    final BlockPos candidate = origin.offset(dx, dy, dz);
                    if (lvl.getBlockState(candidate).getBlock() == Blocks.FURNACE) {
                        final double d = dx * dx + dy * dy + dz * dz;
                        if (d < bestDist) { bestDist = d; best = candidate; }
                    }
                }
            }
        }
        return best;
    }

    /** Place a furnace from the inventory at an adjacent spot (mirror of {@link #placeTableNear}). */
    private static BlockPos placeFurnaceNear(Player p) {
        final Level lvl = (Level) p.level();
        final BlockPos feet = p.blockPosition();
        final var inv = p.getInventory();
        int srcSlot = -1;
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty() && st.getItem() == Items.FURNACE) { srcSlot = i; break; }
        }
        if (srcSlot < 0) return null;

        final BlockPos[] candidates = { feet.north(), feet.south(), feet.west(), feet.east() };
        BlockPos spot = null;
        for (final BlockPos c : candidates) {
            final BlockState spotState  = lvl.getBlockState(c);
            final BlockState belowState = lvl.getBlockState(c.below());
            final boolean canPlace = spotState.isAir() || spotState.canBeReplaced();
            final boolean hasFloor = belowState.isSolid() || !belowState.isAir();
            if (canPlace && hasFloor) { spot = c; break; }
        }
        if (spot == null) return null;

        final int origSelected = inv.getSelectedSlot();
        int hotbarSlot = -1;
        for (int i = 0; i < 9; i++) if (inv.getItem(i).isEmpty()) { hotbarSlot = i; break; }
        if (hotbarSlot < 0) hotbarSlot = 0;

        final ItemStack displacedStack;
        if (srcSlot != hotbarSlot) {
            displacedStack = inv.getItem(hotbarSlot).copy();
            final ItemStack furnaceStack = inv.getItem(srcSlot).copy();
            inv.setItem(hotbarSlot, furnaceStack);
            inv.setItem(srcSlot, displacedStack.isEmpty() ? ItemStack.EMPTY : displacedStack);
        } else {
            displacedStack = ItemStack.EMPTY;
        }
        inv.setSelectedSlot(hotbarSlot);

        final BlockPos floorPos = spot.below();
        final Vec3 hitLoc = new Vec3(spot.getX() + 0.5, spot.getY(), spot.getZ() + 0.5);
        final BlockHitResult bhr = new BlockHitResult(hitLoc, Direction.UP, floorPos, false);
        final BlockPlaceContext ctx = new BlockPlaceContext(p, InteractionHand.MAIN_HAND,
            inv.getItem(hotbarSlot), bhr);
        final net.minecraft.world.InteractionResult result = ((BlockItem) Items.FURNACE).place(ctx);
        inv.setSelectedSlot(origSelected);

        if (result.consumesAction()) {
            Phyriager.LOGGER.info("[Phyriager] placeFurnaceNear: placed furnace at ({},{},{})",
                spot.getX(), spot.getY(), spot.getZ());
            return spot;
        }
        // Placement failed: undo the slot swap.
        if (srcSlot != hotbarSlot) {
            inv.setItem(srcSlot, inv.getItem(hotbarSlot));
            inv.setItem(hotbarSlot, displacedStack.isEmpty() ? ItemStack.EMPTY : displacedStack);
        }
        return null;
    }

    /** A crafting recipe fits the 2×2 grid (player inventory) iff shaped ≤2×2, else ≤4 ingredient slots. */
    private static boolean fits2x2(CraftingRecipe cr) {
        if (cr instanceof ShapedRecipe sr) return sr.getWidth() <= 2 && sr.getHeight() <= 2;
        final PlacementInfo pi = cr.placementInfo();
        return !pi.isImpossibleToPlace() && pi.slotsToIngredientIndex().size() <= 4;
    }

    /**
     * Build a probe {@link CraftingInput} from a COUNT-AWARE view of the inventory: for each grid
     * slot the recipe needs, claim a distinct available item the slot's {@link Ingredient} accepts
     * (tags/variety handled by {@code Ingredient.test}). Returns the input iff the inventory holds
     * enough AND {@code recipe.matches()} confirms it — i.e. the recipe is satisfiable RIGHT NOW —
     * else null. Non-mutating: operates on count-1 copies + a decrementing availability pool.
     */
    private static CraftingInput buildProbe(CraftingRecipe cr,
            net.minecraft.world.entity.player.Inventory inv, Level lvl) {
        final PlacementInfo pi = cr.placementInfo();
        if (pi.isImpossibleToPlace()) return null;
        final List<Ingredient> ingredients = pi.ingredients();
        final it.unimi.dsi.fastutil.ints.IntList slotMap = pi.slotsToIngredientIndex();
        final int slots = slotMap.size();

        final int w, h;
        if (cr instanceof ShapedRecipe sr) { w = sr.getWidth(); h = sr.getHeight(); }
        else if (slots <= 1) { w = 1; h = 1; }
        else if (slots <= 4) { w = 2; h = 2; }
        else if (slots <= 9) { w = 3; h = 3; }
        else return null;                         // larger than a 3×3 grid — not a hand/table craft
        if (slots > w * h) return null;           // defensive: slot map larger than the grid

        // Availability pool: full-count copies of every inventory stack (we decrement the COPIES).
        final List<ItemStack> pool = new ArrayList<>();
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty()) pool.add(st.copy());
        }

        final ItemStack[] grid = new ItemStack[w * h];
        java.util.Arrays.fill(grid, ItemStack.EMPTY);
        for (int sp = 0; sp < slots && sp < grid.length; sp++) {
            final int ingIdx = slotMap.getInt(sp);
            if (ingIdx == PlacementInfo.EMPTY_SLOT) continue;     // empty cell
            final ItemStack chosen = claimMatching(pool, ingredients.get(ingIdx));
            if (chosen.isEmpty()) return null;                    // not enough → not satisfiable
            grid[sp] = chosen;
        }
        final CraftingInput input = CraftingInput.of(w, h, java.util.Arrays.asList(grid));
        return cr.matches(input, lvl) ? input : null;
    }

    /** Claim 1 unit from the availability pool matching {@code ing} (decrement a copy); count-1 stack or EMPTY. */
    private static ItemStack claimMatching(List<ItemStack> pool, Ingredient ing) {
        for (final ItemStack st : pool) {
            if (st.getCount() > 0 && ing.test(st)) {
                final ItemStack one = st.copy();
                one.setCount(1);
                st.shrink(1);              // consume from the availability copy, not the real inventory
                return one;
            }
        }
        return ItemStack.EMPTY;
    }

    /**
     * Execute a 2×2 recipe through the player's built-in inventory crafting menu
     * ({@code p.inventoryMenu}) via the recipe-book placement API.
     *
     * Flow:
     *   1. Clear the 2×2 crafting grid via {@code inventoryMenu.removed(p)} so any prior
     *      items are returned to inventory before the new craft begins.
     *   2. Call {@code p.inventoryMenu.handlePlacement(false, false, holder, level, inv)}.
     *      This is the exact server-side path of a player clicking a recipe in the recipe book:
     *      it pulls real ingredient stacks from the inventory into craftSlots 1–4 and fires
     *      {@code slotsChanged} so the result slot (0) auto-populates.
     *   3. If the return value is {@code PLACE_GHOST_RECIPE}, the player lacks ingredients —
     *      clear the grid and return false (no item loss: handlePlacement only placed ghost items).
     *   4. If the return value is {@code NOTHING}, ingredients are in the grid and result is
     *      populated. Shift-take the result with {@code quickMoveStack(p, 0)}, which also
     *      consumes the ingredients from the grid (this is the standard crafting consumption path).
     *   5. Clear the grid via {@code inventoryMenu.removed(p)} to return any remainders
     *      (remainder items produced by recipes like milk buckets) to inventory.
     *
     * Mojmap APIs used (javap-confirmed):
     *   AbstractCraftingMenu.handlePlacement(boolean, boolean, RecipeHolder<?>, Level,
     *     Inventory): RecipeBookMenu.PostPlaceAction
     *   AbstractContainerMenu.quickMoveStack(Player, int): ItemStack
     *   AbstractCraftingMenu (via InventoryMenu).removed(Player) — inherited from CraftingMenu
     *     pattern; InventoryMenu.removed(Player) clears craftSlots + returns items to inventory.
     */
    @SuppressWarnings("unchecked")
    private static boolean craftVia2x2Menu(Player p,
                                           RecipeHolder<CraftingRecipe> holder) {
        // BODY REMOVED IN THE CLIENT PORT (SERVERBOT P3, 2026-08-06). The original server-side
        // implementation is intact in git history and is the reference for the rewrite. It cannot
        // compile against a client: it needs ServerLevel and RecipeHolder, neither of which a
        // client has. Unreachable today anyway -- the entry points refuse before reaching here.
        refuseCraft("craft menu internals");
        return false;
    }

    /**
     * Arm the multi-tick, client-VISIBLE 3×3 craft (handoff #0). The previous code opened the
     * table {@link CraftingMenu}, placed, took, and closed it all in ONE server tick, so the
     * {@code ClientboundOpenScreenPacket} and the close packet flushed together and the client
     * never rendered the open menu (a sub-frame flash). Here we OPEN the menu NOW — the client
     * sees the table screen pop — and {@link #stepCraftFsm} drives placement → take → close over
     * the following ticks. The mechanics are unchanged and organic: the real CraftingMenu from
     * the table block, recipe-book {@code handlePlacement}, shift-take via {@code quickMoveStack},
     * and a real {@code closeContainer}. Nothing is conjured.
     *
     * Returns true if the menu opened (the FSM is now armed); false if it could not open.
     *
     * Mojmap APIs (already javap-confirmed in this file's craft path):
     *   BlockState.getMenuProvider(Level, BlockPos): MenuProvider
     *   Player.openMenu(MenuProvider): OptionalInt   — sends the open-screen packet
     *   Player.containerMenu: AbstractContainerMenu        — the live menu after openMenu
     */
    private static boolean armCraft3x3(Player p,
                                       RecipeHolder<CraftingRecipe> holder,
                                       BlockPos tablePos, String what) {
        // BODY REMOVED IN THE CLIENT PORT (SERVERBOT P3, 2026-08-06). The original server-side
        // implementation is intact in git history and is the reference for the rewrite. It cannot
        // compile against a client: it needs ServerLevel and RecipeHolder, neither of which a
        // client has. Unreachable today anyway -- the entry points refuse before reaching here.
        refuseCraft("craft menu internals");
        return false;
    }

    /**
     * Advance the visible craft FSM one server tick (called every tick from {@link #onServerTick}).
     * While a craft is in flight the player is pinned at the table (no move/attack/use) so the open
     * {@link CraftingMenu} stays {@code stillValid} — the server auto-closes a menu whose
     * {@code stillValid} fails — and the interaction reads as a real, deliberate craft.
     *
     * Stages (each dwell lets the client render the step): OPEN (empty grid shown) → fill the grid
     * → PLACE (filled grid + result shown) → shift-take the result → TAKE (result-taken shown) →
     * close. If the menu vanishes mid-craft (operator closed it / table gone) it aborts cleanly.
     */
    // SERVERBOT P3: takes LocalPlayer, not Player. closeContainer() is protected on Player but
    // PUBLIC on LocalPlayer — the client is allowed to close its own screen. Six call sites
    // below resolve on that alone.
    static void stepCraftFsm(net.minecraft.client.player.LocalPlayer p) {
        // BODY REMOVED IN THE CLIENT PORT (SERVERBOT P3, 2026-08-06). The original server-side
        // implementation is intact in git history and is the reference for the rewrite. It cannot
        // compile against a client: it needs ServerLevel and RecipeHolder, neither of which a
        // client has. Unreachable today anyway -- the entry points refuse before reaching here.
        refuseCraft("craft menu internals");
    }

    /**
     * Probe the RecipeManager for a matching CRAFTING recipe using {@code input}.
     * The input is built from {@link #peekOne}/{@link #peekN} stack copies — inventory
     * is NOT modified. Returns the matching {@code RecipeHolder} or empty.
     */
    private static Optional<RecipeHolder<CraftingRecipe>> recipeFor(Player p,
                                                                     CraftingInput input) {
        final Level lvl = (Level) p.level();
        return lvl.getServer().getRecipeManager().getRecipeFor(RecipeType.CRAFTING, input, lvl);
    }

    /**
     * Composite facility: craft planks from logs (via the 2×2 menu) until the inventory holds
     * {@code need} planks, or runs out of logs. 1 log -> 4 planks per craft.
     * Each sub-craft goes through {@link #craftVia2x2Menu} — nothing is conjured.
     */
    private static void ensurePlanks(Player p, int need) {
        final net.minecraft.world.entity.player.Inventory inv = p.getInventory();
        while (countOf(inv, st -> st.is(h -> h.is(ItemTags.PLANKS))) < need) {
            final ItemStack logProbe = peekOne(inv, st -> st.is(h -> h.is(ItemTags.LOGS)));
            if (logProbe.isEmpty()) break;   // out of wood
            final CraftingInput ci = CraftingInput.of(1, 1, List.of(logProbe));
            final Optional<RecipeHolder<CraftingRecipe>> opt = recipeFor(p, ci);
            if (opt.isEmpty()) break;
            if (!craftVia2x2Menu(p, opt.get())) break;   // recipe failed (no ingredients)
        }
    }

    /**
     * Composite facility: craft sticks (from planks, themselves from logs) via the 2×2 menu
     * until the inventory holds {@code need} sticks, or runs out of wood.
     * 2 planks -> 4 sticks per craft. Each sub-craft goes through {@link #craftVia2x2Menu}.
     */
    private static void ensureSticks(Player p, int need) {
        final net.minecraft.world.entity.player.Inventory inv = p.getInventory();
        while (countOf(inv, st -> st.getItem() == Items.STICK) < need) {
            ensurePlanks(p, 2);
            final ItemStack pa = peekOne(inv, st -> st.is(h -> h.is(ItemTags.PLANKS)));
            final ItemStack pb = peekOne(inv, st -> st.is(h -> h.is(ItemTags.PLANKS)));
            if (pa.isEmpty() || pb.isEmpty()) break;
            final CraftingInput ci = CraftingInput.of(1, 2, List.of(pa, pb));
            final Optional<RecipeHolder<CraftingRecipe>> opt = recipeFor(p, ci);
            if (opt.isEmpty()) break;
            if (!craftVia2x2Menu(p, opt.get())) break;
        }
    }

    /**
     * Peek at (but do NOT remove) one item matching {@code pred} from the inventory.
     * Returns a count-1 COPY of the first matching stack, or {@link ItemStack#EMPTY}.
     * Used to build probe {@link CraftingInput}s for recipe lookup without touching inventory.
     */
    private static ItemStack peekOne(net.minecraft.world.entity.player.Inventory inv,
                                     java.util.function.Predicate<ItemStack> pred) {
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty() && pred.test(st)) {
                final ItemStack copy = st.copy();
                copy.setCount(1);
                return copy;
            }
        }
        return ItemStack.EMPTY;
    }

    /**
     * Peek at (but do NOT remove) up to {@code count} items matching {@code pred} from the
     * inventory, returning a list of count-1 copies. Each copy comes from a distinct matching
     * stack slot (one copy per slot, iterating in slot order). If the inventory has fewer than
     * {@code count} matching items the returned list will be shorter.
     * Used to build probe {@link CraftingInput}s for multi-ingredient recipes.
     */
    private static List<ItemStack> peekN(net.minecraft.world.entity.player.Inventory inv,
                                         java.util.function.Predicate<ItemStack> pred, int count) {
        final List<ItemStack> result = new ArrayList<>(count);
        final int n = inv.getContainerSize();
        for (int i = 0; i < n && result.size() < count; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty() && pred.test(st)) {
                // Take up to min(st.getCount(), remaining) copies from this slot.
                final int remaining = count - result.size();
                final int fromSlot = Math.min(st.getCount(), remaining);
                for (int j = 0; j < fromSlot; j++) {
                    final ItemStack copy = st.copy();
                    copy.setCount(1);
                    result.add(copy);
                }
            }
        }
        return result;
    }

    /**
     * Take exactly 1 item matching {@code pred} from the inventory (splits a stack of 1 from
     * the first matching slot) and return it. Returns {@link ItemStack#EMPTY} if not found.
     * Kept for any future non-menu ingredient operations; NOT used in the craft path.
     */
    private static ItemStack takeOne(net.minecraft.world.entity.player.Inventory inv,
                                     java.util.function.Predicate<ItemStack> pred) {
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty() && pred.test(st)) {
                return st.split(1);   // shrinks slot in-place, returns a count-1 copy
            }
        }
        return ItemStack.EMPTY;
    }

    /**
     * Scan a box of radius {@code r} (dx,dz in [-r,r], dy in [-2,2]) around {@code origin}
     * and return the nearest {@link BlockPos} whose block is {@link Blocks#CRAFTING_TABLE},
     * or {@code null} if none is found.
     * World API used: Level.getBlockState(BlockPos) (javap-confirmed).
     */
    private static BlockPos findTableNear(Level lvl, BlockPos origin, int r) {
        BlockPos best = null;
        double bestDist = Double.MAX_VALUE;
        for (int dy = -2; dy <= 2; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                for (int dz = -r; dz <= r; dz++) {
                    final BlockPos candidate = origin.offset(dx, dy, dz);
                    if (lvl.getBlockState(candidate).getBlock() == Blocks.CRAFTING_TABLE) {
                        final double d = dx * dx + dy * dy + dz * dz;
                        if (d < bestDist) { bestDist = d; best = candidate; }
                    }
                }
            }
        }
        return best;
    }

    /**
     * Attempt to place a crafting-table block from the player's inventory into the world
     * at a valid adjacent spot via the REAL block-placement API (BlockItem.place).
     *
     * Strategy:
     * 1. Find a crafting_table ItemStack in inventory; if absent, return null.
     * 2. Find a valid spot: an adjacent position whose block isAir()/canBeReplaced() with a
     *    solid block below (same floor check as before).
     * 3. Temporarily equip the table item in the player's main hand (saves + restores the
     *    original selection so the hotbar is not permanently altered).
     * 4. Build a BlockHitResult pointing at the TOP face of the floor block below the spot
     *    (i.e. the surface on which the table will rest), then construct a
     *    BlockPlaceContext(player, MAIN_HAND, tableStack, hitResult) and call
     *    ((BlockItem) tableItem).place(ctx). This is the exact path a player right-clicking
     *    takes: it consumes the item from the hand, calls block.playerWillDestroy etc.,
     *    fires block-place events, and sets the block via the proper setBlock path.
     * 5. Restore the original hotbar selection.
     * 6. Return the placed BlockPos if InteractionResult.consumesAction(), else null.
     *
     * Mojmap APIs used (javap-confirmed):
     *   BlockPlaceContext(Player, InteractionHand, ItemStack, BlockHitResult)
     *   BlockItem.place(BlockPlaceContext): InteractionResult
     *   InteractionResult.consumesAction(): boolean
     *   Inventory.getSelectedSlot(), Inventory.setSelectedSlot(int)
     *   LivingEntity.setItemInHand(InteractionHand, ItemStack)
     *   BlockHitResult(Vec3 location, Direction face, BlockPos pos, boolean inside)
     */
    private static BlockPos placeTableNear(Player p) {
        final Level lvl = (Level) p.level();
        final BlockPos feet = p.blockPosition();
        final var inv = p.getInventory();
        // 1. Find a crafting_table item slot.
        int tableSlot = -1;
        final int n = inv.getContainerSize();
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty() && st.getItem() == Items.CRAFTING_TABLE) { tableSlot = i; break; }
        }
        if (tableSlot < 0) return null;

        // 2. Find a valid adjacent spot (N, S, W, E).
        final BlockPos[] candidates = {
            feet.north(), feet.south(), feet.west(), feet.east()
        };
        BlockPos spot = null;
        for (final BlockPos c : candidates) {
            final BlockState spotState  = lvl.getBlockState(c);
            final BlockState belowState = lvl.getBlockState(c.below());
            final boolean canPlace = spotState.isAir() || spotState.canBeReplaced();
            final boolean hasFloor = belowState.isSolid() || !belowState.isAir();
            if (canPlace && hasFloor) { spot = c; break; }
        }
        if (spot == null) return null;

        // 3. Swap the table item into the main hand so BlockItem.place can consume it.
        // We move the table item to a free hotbar slot (or slot 0 if none free), saving
        // the current selected slot to restore after placement.
        final int origSelected = inv.getSelectedSlot();
        // Find a hotbar slot to use: prefer one that's already the table, else use 0–8.
        int hotbarSlot = -1;
        for (int i = 0; i < 9; i++) {
            if (inv.getItem(i).isEmpty()) { hotbarSlot = i; break; }
        }
        if (hotbarSlot < 0) hotbarSlot = 0;   // displace slot 0 temporarily

        // If the table is not already on the hotbar, move it there.
        final ItemStack tableStack;
        final ItemStack displacedStack;
        if (tableSlot != hotbarSlot) {
            displacedStack = inv.getItem(hotbarSlot).copy();
            tableStack = inv.getItem(tableSlot).copy();
            inv.setItem(hotbarSlot, tableStack);
            inv.setItem(tableSlot, displacedStack.isEmpty() ? ItemStack.EMPTY : displacedStack);
        } else {
            tableStack = inv.getItem(hotbarSlot);
            displacedStack = ItemStack.EMPTY;
        }
        inv.setSelectedSlot(hotbarSlot);

        // 4. Build the BlockHitResult: we click on the TOP face of the floor block below `spot`.
        final BlockPos floorPos = spot.below();
        final Vec3 hitLoc = new Vec3(spot.getX() + 0.5, spot.getY(), spot.getZ() + 0.5);
        final BlockHitResult bhr = new BlockHitResult(hitLoc, Direction.UP, floorPos, false);

        // Build BlockPlaceContext and call BlockItem.place.
        final BlockPlaceContext ctx = new BlockPlaceContext(p, InteractionHand.MAIN_HAND,
            inv.getItem(hotbarSlot), bhr);
        final net.minecraft.world.InteractionResult result =
            ((BlockItem) Items.CRAFTING_TABLE).place(ctx);

        // 5. Restore original hotbar selection.
        inv.setSelectedSlot(origSelected);

        if (result.consumesAction()) {
            // BlockItem.place already consumed the item from the hand slot — nothing more to do.
            Phyriager.LOGGER.info("[Phyriager] placeTableNear: placed crafting_table at ({},{},{}) via BlockItem.place",
                spot.getX(), spot.getY(), spot.getZ());
            // If the slot swap displaced something, it's already in the right place (tableStack was
            // placed, displaced stack stayed in tableSlot — the slot exchange above is consistent).
            return spot;
        }

        // Placement failed: undo the slot swap.
        if (tableSlot != hotbarSlot) {
            inv.setItem(tableSlot, inv.getItem(hotbarSlot));   // table stack (possibly unchanged)
            inv.setItem(hotbarSlot, displacedStack.isEmpty() ? ItemStack.EMPTY : displacedStack);
        }
        return null;
    }

    /** Returns true if the inventory holds at least {@code need} items matching {@code pred}. Non-mutating. */
    private static boolean canConsume(net.minecraft.world.entity.player.Inventory inv,
                                      java.util.function.Predicate<ItemStack> pred, int need) {
        return countOf(inv, pred) >= need;
    }

    /** Total count of items matching {@code pred} across the inventory. Non-mutating. */
    private static int countOf(net.minecraft.world.entity.player.Inventory inv,
                               java.util.function.Predicate<ItemStack> pred) {
        final int n = inv.getContainerSize();
        int have = 0;
        for (int i = 0; i < n; i++) {
            final ItemStack st = inv.getItem(i);
            if (!st.isEmpty() && pred.test(st)) have += st.getCount();
        }
        return have;
    }

    /**
     * Consume {@code need} total count of items matching {@code pred} from the inventory.
     * Shrinks stacks in slot order. Call only after {@link #canConsume} returns true (no partial
     * consumption guard here — callers must pre-check).
     */
    private static boolean consume(net.minecraft.world.entity.player.Inventory inv,
                                   java.util.function.Predicate<ItemStack> pred, int need) {
        final int n = inv.getContainerSize();
        int remaining = need;
        for (int i = 0; i < n && remaining > 0; i++) {
            final ItemStack st = inv.getItem(i);
            if (st.isEmpty() || !pred.test(st)) continue;
            final int take = Math.min(remaining, st.getCount());
            st.shrink(take);
            remaining -= take;
        }
        return remaining == 0;
    }
}
// Made with my soul - Swately <3
