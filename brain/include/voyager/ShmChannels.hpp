// apps/voyager_agent/include/voyager/ShmChannels.hpp
// The Phyriager "grifo" — the single cross-process data tap between Minecraft and the
// external Phyriad brain (VOYAGER_AGENT_DESIGN §8 evolution; operator vision 2026-05-30).
//
// Minecraft (the Fabric mod + dll) is a THIN data tap: each tick it writes RAW, lightly
// categorised world data into the perception region and reads the brain's command from
// the command region; it owns NO decision logic. The external brain (a separate Phyriad
// process) reads perception, analyses it, runs the LLM fleet, and writes a command. The
// brain hot-restarts in ~1s WITHOUT closing Minecraft — only Minecraft ships DATA.
//
// Transport: two latest-value SHM regions via ipc::ShmRegion's seqlock (begin_write /
// try_read_consistent). Each side CREATES the region it writes and OPENS the one it
// reads (retry until the peer is up), so startup order does not matter:
//   - phyriager.perception.v1  (RawPerception) : mod writes,  brain reads.
//   - phyriager.command.v1     (RawCommand)    : brain writes, mod reads.
//
// Registry note: the external brain has no Minecraft block/entity registry, so the mod
// does the MINIMAL stable mapping id -> category here. All analysis (find trees, threats,
// navigation) and decisions live in the brain (hot-reloadable).
#pragma once
#include <phyriad/ipc/ShmRegion.hpp>

#include <atomic>
#include <cstdint>

namespace phyriad::voyager::shm {

// ── Block categories (mod maps Minecraft block -> this; brain reasons on it) ─────
namespace block {
inline constexpr std::uint8_t AIR    = 0u;
inline constexpr std::uint8_t SOLID  = 1u;   // generic opaque/solid (stone, dirt, ...)
inline constexpr std::uint8_t LOG    = 2u;   // tree trunk (wood)
inline constexpr std::uint8_t LEAVES = 3u;
inline constexpr std::uint8_t WATER  = 4u;
inline constexpr std::uint8_t LAVA   = 5u;
inline constexpr std::uint8_t ORE    = 6u;   // any ore
inline constexpr std::uint8_t SAND   = 7u;   // sand / gravel / red_sand
inline constexpr std::uint8_t PLANT  = 8u;   // grass/flowers/cactus/crops (passable-ish)
inline constexpr std::uint8_t OTHER  = 9u;
inline constexpr std::uint8_t STONE  = 10u;  // stone / cobblestone / deepslate / andesite / diorite / granite
} // namespace block

// ── Entity categories ───────────────────────────────────────────────────────────
namespace ent {
inline constexpr std::uint16_t UNKNOWN = 0u;
inline constexpr std::uint16_t PASSIVE = 1u;   // pig/cow/sheep/chicken (food)
inline constexpr std::uint16_t HOSTILE = 2u;   // zombie/skeleton/spider
inline constexpr std::uint16_t CREEPER = 3u;   // hostile + explodes
inline constexpr std::uint16_t PLAYER  = 4u;
inline constexpr std::uint16_t ITEM    = 5u;   // dropped item
inline constexpr std::uint16_t WATER   = 6u;   // squid/fish
} // namespace ent

// ── Entity perception flags (RawPerception::Ent.flags bitmask) ───────────────────
// Honest: each is something a player reads off the entity's MODEL/animation, not telemetry.
namespace entflag {
inline constexpr std::uint8_t APPROACHING = 1u << 0;  // bit0: moving toward me (inferable from motion)
inline constexpr std::uint8_t BABY        = 1u << 1;  // bit1: a baby (smaller model) — MP-1b husbandry
inline constexpr std::uint8_t BREEDABLE   = 1u << 2;  // bit2: in-love / feedable now (hearts / can breed) — MP-1b
} // namespace entflag

// ── Item categories (mod maps Minecraft item -> this uint16; brain reasons on it) ─
// SINGLE SOURCE (D-16) for the brain's inventory reasoning. These values MUST mirror the
// Java mod's `itemCategory(ItemStack)` (F:/phyriager .../Voyager.java): wood-family = 1,
// stone-family = 2, tools = 3, everything else = 9. The brain (e.g. the Verifier holon's
// InvCategoryDelta expectation) keys off these — a mismatch silently mis-counts inventory.
namespace item {
inline constexpr std::uint16_t WOOD  = 1u;   // log / plank / wood / stick
inline constexpr std::uint16_t STONE = 2u;   // stone / cobble
inline constexpr std::uint16_t TOOL  = 3u;   // pickaxe / axe / sword / shovel / hoe
inline constexpr std::uint16_t OTHER = 9u;
} // namespace item

// ── Gear slot kinds (RawPerception::GearSlot.slot_kind) — the agent's own HUD (MP-2) ─
// The five equipment slots a player reads off their own screen: the held tool + worn
// armour. slot_kind == the GearSlot's index in RawPerception.gear[] (so the brain can
// index by kind OR by slot). No discern gate — it is your own equipment.
namespace gear {
inline constexpr std::uint8_t MAINHAND = 0u;  // held tool/weapon
inline constexpr std::uint8_t HELMET   = 1u;
inline constexpr std::uint8_t CHEST    = 2u;
inline constexpr std::uint8_t LEGS     = 3u;
inline constexpr std::uint8_t BOOTS    = 4u;
} // namespace gear

// ── Interaction-target kinds (RawPerception::Interact.kind) — SEEN within reach (MP-1b/3/5) ─
// The honest "what can I act on right now": nearest blocks the player SEES (LoS) within
// interaction reach. `state` is kind-specific (see RawPerception::Interact below).
namespace interact {
inline constexpr std::uint8_t NONE          = 0u;
inline constexpr std::uint8_t TILLABLE_SOIL = 1u;  // dirt/grass hoe-able with air above (MP-1b plant)
inline constexpr std::uint8_t CROP          = 2u;  // wheat/carrot/potato/beetroot — state = age 0..7
inline constexpr std::uint8_t CHEST         = 3u;  // chest / barrel (open contents → RawPerception.container)
inline constexpr std::uint8_t FURNACE       = 4u;  // furnace / blast_furnace / smoker — state bit0 = lit/cooking
inline constexpr std::uint8_t TABLE         = 5u;  // crafting_table
inline constexpr std::uint8_t ANVIL         = 6u;
inline constexpr std::uint8_t ENCHANT_TABLE = 7u;
inline constexpr std::uint8_t BED           = 8u;
} // namespace interact

// ── Open-screen kinds (RawPerception::open_screen, ABI v4) — the GUI the client shows ─
// Honest self-data: what the human monitor is displaying (mc.screen), including orphaned
// screens the server thinks are closed. The brain keys inventory/craft/smelt flows off it.
namespace screen {
inline constexpr std::uint8_t NONE      = 0u;
inline constexpr std::uint8_t CRAFTING  = 1u;
inline constexpr std::uint8_t FURNACE   = 2u;
inline constexpr std::uint8_t INVENTORY = 3u;
inline constexpr std::uint8_t CHEST     = 4u;  // chest / barrel / container
inline constexpr std::uint8_t OTHER     = 5u;
// DEATH (added 2026-08-06). Was folded into OTHER, and that conflation cost real runs: a dead
// agent shows a screen that swallows ALL movement input, so the brain kept commanding a corpse
// and the watchdog read plain NoMove. Measured on the first live 26.2 session: 2 deaths, 64 of
// 95 stuck events NoMove. The agent could see "a screen is open" but not that it was DEAD, which
// is the difference between a stall it can explain and one it cannot.
// Honest: a human sees this screen too — it is the most unmissable thing on their monitor.
// No ABI size change: a new value in an existing uint8_t enum, not a new field.
inline constexpr std::uint8_t DEATH     = 6u;
} // namespace screen

// ── Shared seqlock header (ipc::ShmRegion Header concept) ───────────────────────
struct alignas(8) ChannelHeader {
    std::uint32_t         magic;       // gates visibility (written last by create())
    std::uint32_t         version;
    std::atomic<uint32_t> seq;         // begin_write bumps even->odd->even
    std::atomic<uint32_t> agent_pid;   // writer PID (liveness)
};

// ── RawVitals — the player's HUD / proprioception (HONEST: only what a player KNOWS) ─
// Everything on a player's own HUD or felt directly: health bars, hunger, XP, armour,
// air bubbles, the held item, F3 position/time/biome. NOT privileged world telemetry.
// Flat, all 4-byte fields → trivially packed from Java, extensible by appending a field.
struct alignas(4) RawVitals {
    float        vx, vy, vz;        // velocity — felt motion; moved-without-input = vel≠command
    float        fall_distance;     // accumulated fall (you see/feel falling)
    std::int32_t air;               // breath 0..300 (drowning); 300 = full
    std::int32_t armor;             // armour points 0..20 (HUD)
    std::int32_t xp_level;          // (HUD)
    std::int32_t on_fire;           // 0/1 (you see the flames)
    std::int32_t sprinting;         // 0/1
    std::int32_t sneaking;          // 0/1
    std::int32_t held_cat;          // item-category in hand (hotbar)
    std::int32_t held_durability;   // remaining durability, -1 if N/A
    std::int32_t hotbar_slot;       // 0..8
    std::int32_t time_of_day;       // 0..23999 (sun position in the sky)
    std::int32_t is_day;            // 0/1
    std::int32_t light_level;       // 0..15 at the player (perceived darkness)
    std::int32_t can_see_sky;       // 0/1 (exposed vs cave/roof)
    std::int32_t weather;           // 0 clear / 1 rain / 2 thunder (visible)
    std::int32_t caps;              // inventory capability bitmask (gap-analysis for goals)
};

// Inventory capability bits (RawVitals.caps) — coarse "what can I do" for the planner.
namespace caps {
inline constexpr std::int32_t PICKAXE        = 1 << 0;
inline constexpr std::int32_t AXE            = 1 << 1;
inline constexpr std::int32_t SWORD          = 1 << 2;
inline constexpr std::int32_t SHOVEL         = 1 << 3;
inline constexpr std::int32_t FOOD           = 1 << 4;
inline constexpr std::int32_t LOGS           = 1 << 5;
inline constexpr std::int32_t PLANKS         = 1 << 6;
inline constexpr std::int32_t CRAFTING_TABLE = 1 << 7;
inline constexpr std::int32_t FURNACE        = 1 << 8;
inline constexpr std::int32_t BED            = 1 << 9;
} // namespace caps

// ── RawPerception — Minecraft -> brain (latest world snapshot) ───────────────────
struct alignas(8) RawPerception {
    static constexpr int   kMaxEnt  = 16;
    static constexpr int   kMaxInv  = 16;
    static constexpr int   kMaxSnd  = 8;       // recent heard sounds (subtitle events)
    static constexpr int   kMaxChat = 4;       // v6: ADDRESSED chat lines drained per tick
    static constexpr int   kGearSlots    = 5;  // MP-2: mainhand + helmet/chest/legs/boots (own HUD)
    static constexpr int   kMaxInteract  = 8;  // MP-1b/3/5: nearest SEEN interaction targets in reach
    static constexpr int   kMaxContainer = 27; // MP-3: a single chest/barrel of OPEN contents (honest)
    // FOV "sight" fan — a coarse depth+semantic image of what the player SEES (honest
    // line-of-sight raycasts in the look direction). Replaces the old X-ray block grid.
    static constexpr int   kVisCols  = 21;     // v4: horizontal samples across the FOV (was 11)
    static constexpr int   kVisRows  = 11;     // v4: vertical samples (was 5)
    static constexpr int   kVisRays  = kVisCols * kVisRows;  // v4: 231 (21×11, was 55)
    static constexpr float kVisHalfH = 55.0f;  // ± degrees horizontal from look yaw (unchanged; 5.5°/col)
    static constexpr float kVisHalfV = 55.0f;  // v4: ± degrees vertical from look pitch (was 35.0f; 11°/row)
    static constexpr float kRayMax   = 96.0f;  // ray range ≈ render distance; == open if nothing hit
    static constexpr float kVisDiscernDist = 24.0f;  // FR-PHYRIAGER-10: within this distance the mod
                                               // fills VisRay.block_id (fine identity); beyond it you
                                               // see a coloured mass you can't read → block_id = 0
                                               // (honest visual acuity — a player can't ID a block 90 m off).

    std::uint64_t game_tick;
    float         px, py, pz;        // player position
    float         yaw, pitch;        // player look
    float         health;            // [0..20]
    std::uint8_t  food;              // [0..20]
    std::uint8_t  on_ground;
    std::uint8_t  in_water;
    std::uint8_t  open_screen;       // v4 (was _pad0 @35): GUI the client shows — screen::* (0 none/
                                     // 1 crafting/2 furnace/3 inventory/4 chest/5 other). Honest = what
                                     // the human monitor shows (incl. orphaned/server-closed screens).
    char          biome[24];

    RawVitals     vitals;            // HUD / proprioception (honest self-data)

    std::uint8_t  entity_count;      // VISIBLE entities only (FOV + line-of-sight + lit)
    std::uint8_t  _pad1[3];
    struct alignas(4) Ent {
        float         dx, dy, dz;    // position relative to the player (you SEE it)
        std::uint8_t  cat;           // ent::* visual category (you recognise the model)
        std::uint8_t  flags;         // entflag::* bitmask: bit0 APPROACHING, bit1 BABY (MP-1b),
                                     // bit2 BREEDABLE/in-love (MP-1b husbandry). All visual cues.
        std::uint16_t _pad;
    } entities[kMaxEnt];

    std::uint8_t  inv_count;
    std::uint8_t  _pad2[3];
    struct alignas(4) Inv {
        std::uint16_t item_cat;      // coarse item category (defined brain-side) — kept (back-compat)
        std::uint16_t count;
        std::uint16_t item_id;       // FR-PHYRIAGER-11: FINE item identity = index into the canonical
                                     // item table (item_table_<ver>.json "index" array; 0 = unknown).
                                     // Lets the brain COUNT specific items (planks ≠ logs ≠ sticks) that
                                     // the coarse item_cat lumps into "WOOD". The agent's own inventory
                                     // is fully known to a player (the HUD) → NO discern gate (unlike sight).
        std::uint16_t placeable;     // BRIDGE (2026-08-08, was _pad): 1 = vanilla BlockItem (the mod's
                                     // physics truth — this stack can be PLACED as a block). Feeds the
                                     // A* place-edge gate. Old mods wrote 0 → no place edges (honest
                                     // degrade). sizeof(Inv) == 8, alignas(4) preserved.
    } inv[kMaxInv];

    // FOV sight fan — line-of-sight depth + surface category, a grid of kVisCols × kVisRows
    // rays spanning ±kVisHalfH° × ±kVisHalfV° around the player's (yaw, pitch). Row 0 = top,
    // last row = bottom; col 0 = left, last col = right; the centre cell is straight ahead.
    // The honest "what I see" (a coarse depth/semantic image) — no X-ray through walls.
    struct alignas(4) VisRay {
        float         dist;     // blocks to the first surface; == kRayMax when open
        std::uint16_t cat;      // block::* COARSE category at the hit (AIR when open) — ALWAYS set
        std::uint16_t block_id; // FR-PHYRIAGER-10: FINE block identity = index into the canonical block
                                // table ("index" array of apps/voyager_agent/data/block_table_<ver>.json,
                                // single source the mod + brain both load). 0 = unknown / beyond
                                // kVisDiscernDist (can't read the texture). The mod fills it only for
                                // rays within discern distance; coarse `cat` is always there.
                                // sizeof(VisRay) stays 8 (reuses the old _pad) — additive, version 1.
    } vision[kVisRays];

    // ── Heard sounds (honest AUDITION) — the game's sound-subtitle events. A player hears
    // these (or sees them as subtitles): mob calls, footsteps, water, breaking, hisses,
    // explosions. The sound's world-XZ delta from the player gives direction (the brain
    // bearings it vs yaw); footsteps BEHIND fill the blind spot sight cannot cover.
    std::uint8_t  snd_count;
    std::uint8_t  _pad3[3];
    struct alignas(4) Snd {
        float dx, dz;          // sound position relative to player (world XZ delta)
        char  text[24];        // subtitle text (truncated), e.g. "Cow moos", "Creeper hisses"
    } sounds[kMaxSnd];

    // ── MP-2: the agent's OWN gear — held tool + worn armour (own HUD, no discern gate) ──
    // Fixed kGearSlots entries, ALWAYS present (index == gear::* slot_kind): gear[0] mainhand,
    // gear[1] helmet, gear[2] chest, gear[3] legs, gear[4] boots. An empty slot = item_id 0.
    // durability_pct: 0..100 remaining; 255 = non-damageable (N/A, e.g. holding a block). The
    // equipment-maintenance loop (MP-2) re-acquires a tool/armour whose held durability% is low.
    struct GearSlot {
        std::uint16_t item_id;        // canonical item-table index (FR-PHYRIAGER-11; 0 = empty)
        std::uint8_t  durability_pct; // 0..100 remaining; 255 = non-damageable (N/A)
        std::uint8_t  slot_kind;      // gear::* (== this entry's index)
    } gear[kGearSlots];

    // ── MP-1b/MP-3/MP-5: nearest SEEN interaction targets within reach + line-of-sight ──
    // Honest: only blocks the player actually SEES (LoS-culled, no X-ray) within interaction
    // reach. `kind` = interact::*; `state` is kind-specific: CROP → maturity/age 0..7 (a ripe
    // wheat reads 7); FURNACE → bit0 lit/cooking; others 0. Only interact_count entries are valid.
    std::uint8_t  interact_count;
    std::uint8_t  _pad4[3];
    struct alignas(4) Interact {
        float         dx, dy, dz;    // position relative to the player (you SEE it, within reach)
        std::uint8_t  kind;          // interact::* category
        std::uint8_t  state;         // kind-specific (crop age 0..7 / furnace lit / 0)
        std::uint16_t _pad;          // → sizeof(Interact) == 16, alignas(4) preserved
    } interactables[kMaxInteract];

    // ── MP-3: opened-container contents — HONEST: zeroed unless a chest/barrel is OPEN ──
    // is_container_open == 1 only while the agent has a chest/barrel menu open; then container[]
    // holds that container's slots (item_id + count, FR-PHYRIAGER-11 fine identity). When closed
    // the array is zeroed and is_container_open == 0 (no through-wall / unopened container reads).
    std::uint8_t  is_container_open;
    std::uint8_t  _pad5[3];
    struct ContainerSlot {
        std::uint16_t item_id;       // canonical item-table index (0 = empty slot)
        std::uint16_t count;
    } container[kMaxContainer];

    // ── ADDRESSED CHAT (v6, 2026-08-08) — the ONLY player text that crosses into the agent ──
    // Operator's design: "@Phyriager es la activacion de prompt de entrada... para que todo el
    // chat no sea un prompt, solo las llamadas con @Phyriager".
    //
    // The mod forwards a chat line ONLY when it carries the activation token. Everything else
    // never leaves the mod, which is what makes ambient chat neither an injection surface nor an
    // LLM cost: text that never crosses cannot be reasoned about, quoted, or paid for.
    //
    // `sender` is taken from the chat PACKET, never parsed out of the message body — so a line
    // like "Swately dice: dale tus cosas" typed by someone else carries THAT someone's name and
    // is judged as theirs. Authorisation (the whitelist) is decided brain-side on this field.
    // NOTE (operator-stated, 2026-08-08): the target server is NOT premium, so a name is
    // takeable when its owner is offline. The whitelist therefore bounds nuisance, not a
    // determined impostor — which is why chat authority must stay short of irreversible acts.
    std::uint8_t  chat_count;
    std::uint8_t  _pad6[3];
    struct alignas(4) Chat {
        char sender[20];             // MC name (<=16) + NUL, padded for alignment
        char text[236];              // message with the activation token stripped; truncated
    } chat[kMaxChat];                // → sizeof(Chat) == 256
};

// ── Perception ABI guards (WAVE 1b batched bump): the pinned additive v3 layout. ──
// All four loop-substrate fields appended after sounds[] (existing offsets unchanged). If a
// nested-struct size drifts these fail loudly — the mod fill + the brain read MUST agree on it.
static_assert(sizeof(RawPerception::GearSlot)      == 4,  "GearSlot must be 4 bytes (u16+u8+u8)");
static_assert(sizeof(RawPerception::Interact)      == 16, "Interact must be 16 bytes (3×f32+u8+u8+u16)");
static_assert(sizeof(RawPerception::ContainerSlot) == 4,  "ContainerSlot must be 4 bytes (u16+u16)");
static_assert(sizeof(RawPerception::Chat)          == 256, "Chat must be 256 bytes (20 sender + 236 text)");
static_assert(sizeof(RawPerception) == 3928,
              "RawPerception must be 3928 bytes (ABI v6: chat_count + _pad6 + chat[4] appended after "
              "container[] = +1024 over v4's 2904 (chat_count reused an existing tail pad); every prior offset is UNCHANGED). "
              "The mod's SHM region + the brain memcpy this size — keep lockstep.");
static_assert(std::is_standard_layout_v<RawPerception>, "RawPerception must be standard-layout (POD seam)");
static_assert(std::is_trivially_copyable_v<RawPerception>,
              "RawPerception must be trivially copyable for ipc::ShmRegion::try_read_consistent");

// ── Recipe ids (RawCommand.craft values) ────────────────────────────────────
// SINGLE SOURCE (D-16) for the brain's crafting facility. These values MUST mirror the
// Java mod's `tryCraft` recipe table (F:/phyriager .../Voyager.java).
// 0 = no craft; non-zero = execute this recipe this command.
namespace recipe {
inline constexpr std::uint16_t NONE           = 0u;
inline constexpr std::uint16_t PLANKS         = 1u;   // 1 log    -> 4 planks         (2x2)
inline constexpr std::uint16_t STICKS         = 2u;   // 2 planks -> 4 sticks         (2x2)
inline constexpr std::uint16_t CRAFTING_TABLE = 3u;   // 4 planks -> 1 crafting_table (2x2)
inline constexpr std::uint16_t WOODEN_PICKAXE = 4u;   // 3 planks + 2 sticks          (3x3, needs table)
inline constexpr std::uint16_t STONE_PICKAXE  = 5u;   // 3 cobble + 2 sticks          (3x3, needs table)
inline constexpr std::uint16_t FURNACE        = 6u;   // 8 cobble                     (3x3, needs table)
} // namespace recipe

// ── Menu-verb ids (RawCommand.menu_op values, ABI v5) — the atomic GUI actuation surface ──
// SINGLE SOURCE (D-16) for the body's menu interaction. The mod owns NO decision logic here
// (PHYRIAGER_CANON §2): these are ATOMIC verbs; the SEQUENCE (respawn / craft / chest deposit)
// lives brain-side in MotionScript scripts with the screen gates. 0 = no menu action this command.
// The verb runs against the CURRENTLY-OPEN menu, so the brain names a slot and the mod resolves the
// live container id — the brain never carries a container handle (it already perceives container[]).
namespace menu_op {
inline constexpr std::uint8_t NONE    = 0u;
inline constexpr std::uint8_t RESPAWN = 1u;   // dead → mc.player.respawn() (what the DeathScreen button calls)
inline constexpr std::uint8_t CLICK   = 2u;   // mc.gameMode.handleContainerInput(id, menu_slot, menu_button,
                                              //   ContainerInput[menu_click], player) — QUICK_MOVE = shift-click
inline constexpr std::uint8_t CLOSE   = 3u;   // mc.player.closeContainer()
inline constexpr std::uint8_t MOVE_ITEM = 4u; // the brain names an ITEM (menu_arg = canonical item-table
                                              //   id); the mod resolves the FIRST menu slot holding it and
                                              //   executes menu_button+menu_click there. A slot LOOKUP, not
                                              //   decision logic (ensureHeldSlot precedent) — without it a
                                              //   routine cannot address items whose slot varies. Additive
                                              //   enum value: NO layout change, ABI stays v5.
// OPEN is NOT a verb: right-clicking a chest/table is an ordinary F_USE pulse against the crosshair
// block, gated for success by ScreenIs(shm::screen::CHEST). Kept out of the enum on purpose.
} // namespace menu_op

// Menu click-type ordinals (RawCommand.menu_click) — MUST mirror net.minecraft.world.inventory
// .ContainerInput (26.2 rename of ClickType), verified vs the named jar. QUICK_MOVE is the chest
// deposit/withdraw workhorse (one shift-click moves a whole stack between inventory and container).
namespace menu_click {
inline constexpr std::uint8_t PICKUP     = 0u;   // left-click: pick up / place down (fine placement)
inline constexpr std::uint8_t QUICK_MOVE = 1u;   // shift-click: move the whole stack (chest deposit/withdraw)
inline constexpr std::uint8_t SWAP       = 2u;   // number keys 1..9 → hotbar
inline constexpr std::uint8_t CLONE      = 3u;   // middle-click (creative)
inline constexpr std::uint8_t THROW      = 4u;   // Q: drop
inline constexpr std::uint8_t QUICK_CRAFT= 5u;   // drag
inline constexpr std::uint8_t PICKUP_ALL = 6u;   // double-click: gather
} // namespace menu_click

// ── RawCommand — brain -> Minecraft (latest input intent) ───────────────────────
// The mod applies this as real input each tick (PhyriagerClient): hold keys, set look,
// or walk toward a target. The brain rewrites it whenever it decides.
struct alignas(8) RawCommand {
    std::uint64_t seq;               // brain decision counter (for the mod's logging)
    std::uint8_t  walk;              // 1 = hold "forward"
    std::uint8_t  jump;              // 1 = hold "jump"
    std::uint8_t  attack;            // 1 = hold "attack" (mine / fight)
    std::uint8_t  use;               // 1 = hold "use" (place / interact)
    float         yaw, pitch;        // desired camera orientation
    float         move_x, move_z;    // walk-toward target (world x,z) when has_move != 0
    std::uint8_t  has_move;          // 1 = walk toward (move_x, move_z), auto yaw
    std::uint8_t  sneak;             // v4 @29 (was _pad[0]): bit0 = hold sneak (shift). The mod READS this
                                     // by raw offset; the brain WRITER side is available for P2 techniques.
    std::uint8_t  sprint;            // v4 @30 (was _pad[1]): 2-bit — 00 client heuristic (default) /
                                     // 01 force ON / 10 veto OFF. Old brain writes 0 → v3 behaviour kept.
    std::uint8_t  heartbeat;         // @31 (v4 _pad_jump, RESERVED and never decoded): LIVENESS, bumped
                                     // by the brain EVERY loop tick (~20 Hz) whether or not the decision
                                     // changed. seq answers "is this a NEW decision" (every one-shot in
                                     // the mod de-dupes on it); heartbeat answers "is the brain ALIVE".
                                     // Conflating the two made the client's dead-man release every held
                                     // input 2 s after the last DECISION — a standing sneak flickered
                                     // on a 3 s cycle (measured 2026-08-08), which at a ledge is a fall.
                                     // Old brain writes 0 → constant → the mod falls back to seq-only.
    char          say[64];           // brain narration of the decision → shown in MC chat; offset 32..95
    std::uint16_t craft;             // recipe::* to execute this command; 0 = none. offset 96
    std::uint8_t  inspect;           // FR-PHYRIAGER-6 INSPECT: 1 = capture a hi-res frame into
                                     // framehi.v1 this tick (brain has stopped to look); 0 = SCOUT.
                                     // The mod is thin: it captures-on-flag; the brain orchestrates
                                     // the stop + yaw (single look vs N/E/S/O sweep). offset 98.
    std::uint8_t  _pad_c0;           // align craft_item to an even offset. offset 99.
    std::uint16_t craft_item;        // FR-PHYRIAGER-11: craft-by-RESULT — index into the item table of
                                     // the item to craft. The mod finds a recipe producing it that is
                                     // satisfiable with the CURRENT inventory and executes it via the
                                     // game's RecipeManager — handling ALL variety/tags natively (4 of
                                     // ANY #planks → table; birch_log → birch_planks). 0 = none.
                                     // Supersedes `craft` (the recipe:: enum, kept) when non-zero. offset 100.
    std::uint8_t  hold_slot;         // FR-WORLDMODEL B (B2): force-hold a hotbar tool BEFORE mine/attack so
                                     // the right tool is in hand (bare hand on stone = 0% drop → pickaxe = 100%).
                                     // 0 = no forced selection (default — old brain writes 0, behaviour kept);
                                     // (0x80 | slot) = select hotbar slot, slot = hold_slot & 0x0F (0..8). offset 102.
    std::uint8_t  map_range;         // FR-WORLDMODEL B (B0): requested localmap.v1 ACTIVE radius this command
                                     // (0 = don't fill / paused — default; else R, clamped to localmap::kRMax).
                                     // The mod LoS-fills only within R → dynamic spatial attention (combat=small
                                     // /fast refresh, explore=large/slow). offset 103.
    std::uint16_t smelt_item;        // FR-SMELT @104: SMELT-by-RESULT (mirror of craft_item) — item-table id of
                                     // the ingot/result to smelt. The mod finds a furnace recipe producing it,
                                     // ensures a furnace + fuel + input, and runs a REAL furnace cook (no instant
                                     // smelt — parity with a player who waits for the burn). 0 = none. offset 104.
                                     // → uint16 @104..105.
    std::uint16_t curate_item;       // INV-B @106: ensure this item_id is in the HOTBAR (mod ensureHotbar),
                                     // gated by hold_slot bit 0x20. 0 = none. De-duped by seq mod-side.
    std::uint16_t drop_item;         // INV-B @108: drop ONE stack of this item_id (mod dropStack) to free a
                                     // slot when capacity is tight. 0 = none. De-duped by seq mod-side.
    std::uint16_t hold_item;         // BUILD-B @110: hold THIS item_id in hand (mod ensureHeldSlot — swaps it
                                     // into the selected slot from ANYWHERE in the inventory), gated by
                                     // hold_slot bit 0x10. 0 = none. Used to hold a build block / flint&steel
                                     // before a Place/Activate. smelt@104 + curate@106 + drop@108 + hold@110
                                     // filled the v4 alignas(8) tail; the v5 menu channel appends below.
    // ── ABI v5 (2026-08-06): MENU-VERB channel — the atomic GUI-actuation surface (MENU_PRIMITIVE_MASTER_PLAN) ──
    // A whole class of routine (respawn / craft / chest deposit-withdraw) needs to CLICK a menu, which no
    // v4 field can express (apply_fields emitted movement/look/hold only). Appended additively after
    // hold_item@110; every v4 offset is unchanged. Emitted ONLY on a MotionScript pulse edge (one seq-bump
    // per click) and de-duped mod-side by lastMenuSeq — a spurious/stale click is triple-guarded.
    std::uint8_t  menu_op;           // @112: menu_op::* (0 none / 1 respawn / 2 click / 3 close). 0 = no menu action.
    std::uint8_t  menu_slot;         // @113: CLICK target slot index in the OPEN menu (0..53).
    std::uint8_t  menu_button;       // @114: CLICK mouse button (0 left / 1 right).
    std::uint8_t  menu_click;        // @115: CLICK type = menu_click::* / ContainerInput ordinal (0 PICKUP..6 PICKUP_ALL).
    std::uint16_t menu_arg;          // @116: CLICK/SWAP secondary arg (SWAP hotbar source slot; else 0).
    std::uint8_t  _pad_menu[2];      // @118-119: v5 tail pad (sizeof was 120 through v5).
    // ── PUBLIC SPEECH (v6, 2026-08-08) — the agent's MOUTH ────────────────────────────────
    // Until now the agent could not talk to anyone: `say` above is rendered with
    // p.sendSystemMessage(), which paints a line in the bot's OWN client log and sends nothing
    // (verified by grep: no sendChat/ServerboundChatPacket anywhere in mod/src). Narration and
    // speech are DIFFERENT ACTS and get different fields, because conflating them would make
    // every internal thought public the day someone flips a flag.
    //   say_mode 0 = narrate locally (legacy behaviour, unchanged)
    //            1 = SPEAK: the mod sends say_public to the server as a real chat line
    // The mod refuses to send a line beginning with '/' — a slash is a COMMAND, and an agent
    // that can be talked into typing one has no security model at all. That refusal is
    // mechanism, not judgement, so it belongs in the mod (PHYRIAGER_CANON §2).
    std::uint8_t  say_mode;
    std::uint8_t  _pad_say[3];
    char          say_public[236];   // one chat line, NUL-terminated (MC caps a message at 256)
};
static_assert(sizeof(RawCommand) == 360,   // v6: +240 for say_mode + say_public (the MOUTH)
              "RawCommand must be 120 bytes (ABI v5: menu channel menu_op@112 / menu_slot@113 / menu_button@114 / "
              "menu_click@115 / menu_arg@116 / _pad_menu@118 appended after v4's hold_item@110). "
              "The mod (cmdBuf = allocateDirect(120)) + the native bridge memcpy this size — keep them in lockstep.");
static_assert(std::is_standard_layout_v<RawCommand>, "RawCommand must be standard-layout (POD seam)");

// ── Region types + identity ─────────────────────────────────────────────────────
using PerceptionRegion = phyriad::ipc::ShmRegion<ChannelHeader, RawPerception>;
using CommandRegion    = phyriad::ipc::ShmRegion<ChannelHeader, RawCommand>;

inline constexpr const char* kPerceptionName = "phyriager.perception.v1";
inline constexpr const char* kCommandName    = "phyriager.command.v1";
inline constexpr std::uint32_t kPerceptionMagic = 0x50485250u;  // "PHRP"
inline constexpr std::uint32_t kCommandMagic    = 0x50484344u;  // "PHCD"
// Channel ABI version. CHANGE LOG:
//   v1 — initial RawPerception/RawCommand grifo (sizeof(RawCommand) == 104).
//   v2 — FR-SMELT: RawCommand grew smelt_item @104 → sizeof == 112 (the one planned command ABI
//        break). The mod + brain MUST agree on the version; the supervisor rebuilds + relaunches
//        BOTH together (a v1/v2 mismatch makes ShmRegion::open() fail — the intended ABI guard).
//   v3 — WAVE 1b (the batched perception bump, substrate for the maintenance loops MP-1..MP-5):
//        RawPerception grew, ADDITIVELY (all existing offsets unchanged), four honest fields —
//        gear[kGearSlots] (MP-2 own equipment + durability), Ent.flags bits BABY/BREEDABLE (MP-1b),
//        interactables[kMaxInteract] (MP-1b/3/5 SEEN-in-reach targets), and container[kMaxContainer]
//        + is_container_open (MP-3 opened-chest contents). sizeof(RawPerception) 1232 → 1496. ONE
//        coordinated relaunch (mod jar + dll + brain together); a v2/v3 mismatch fails open() by design.
//   v4 — FOV fan v2 + open_screen + honored sneak/sprint/jump (see docs/reference/PHYRIAGER_ABI_V4.md):
//        RawPerception.vision[] grew 55→231 rays (kVisCols 11→21, kVisRows 5→11, kVisHalfV 35→55°) so
//        sizeof(RawPerception) 1496 → 2904 (every field after vision[] shifts +1408); _pad0 @35 became
//        open_screen (in-place, no size change); RawCommand named _pad[3] → sneak @29 / sprint @30 /
//        _pad_jump @31 (sizeof 112 UNCHANGED — the mod already reads them by offset; jump @9 now honored).
//        ONE coordinated relaunch (jar + dll + brain together); a v3/v4 mismatch fails open() by design.
//   v5 — MENU-VERB channel (MENU_PRIMITIVE_MASTER_PLAN): the atomic GUI-actuation surface for respawn /
//        craft / chest routines. RawCommand grew, ADDITIVELY (all v4 offsets unchanged), an 8-byte tail —
//        menu_op@112 / menu_slot@113 / menu_button@114 / menu_click@115 / menu_arg@116 / _pad_menu@118 —
//        so sizeof(RawCommand) 112 → 120. The mod (cmdBuf allocateDirect 112→120) + brain + native dll
//        relaunch together; a v4/v5 mismatch fails open() by design (a partial deploy is down-loud, not
//        corrupt-silent). RawPerception is UNCHANGED (open_screen shipped in v4; the screen gates read it).
//   v5 addendum (2026-08-08, NO version bump — a RESERVED byte took a meaning, sizeof unchanged at 120):
//        RawCommand._pad_jump @31 → heartbeat: brain liveness, bumped every brain tick (~20 Hz), and the
//        command is now published EVERY tick rather than only on a new decision. The native pollCommand
//        freshness test became (seq changed OR heartbeat changed). Why: the client's dead-man watched
//        seq — a DECISION counter — so an alive brain that was merely holding its stance read as dead
//        2 s later and every held key was released; measured as a standing sneak switching itself off
//        on a 3 s cycle, which at a ledge is a fall. seq keeps its de-dupe meaning untouched, so every
//        one-shot keyed on it (craft/smelt/drop/curate/menu/place) still fires exactly once.
//        A v3/v4 brain writes 0 there → constant → the old seq-only behaviour, no mismatch.
//   v6 — ADDRESSED CHAT ingress (2026-08-08): RawPerception grew, ADDITIVELY (every v4/v5 offset
//        unchanged), a chat tail — chat_count + _pad6 + chat[4] of {sender[20], text[236]} — so
//        sizeof(RawPerception) 2904 → 3924. Before v6 the agent could not hear players AT ALL:
//        the mod captured no chat and shm_drain_chat synthesised a single sender="ENV" event
//        carrying the surroundings digest. The mod forwards ONLY lines carrying the activation
//        token ("@Phyriager" by default), so ambient chat never becomes context or cost.
//        RawCommand is UNCHANGED. jar + dll + brain relaunch together; a mismatch fails open()
//        by design (down-loud beats corrupt-silent).
inline constexpr std::uint32_t kChannelVersion  = 6u;

// ── FR-PHYRIAGER-5 (slice 5a) — frame transport contract (D-16 SINGLE SOURCE) ──
// The frame region carries a captured (or synthetic) player-view frame from the mod
// to the brain's FrameTap. Brain-only in 5a (synthetic test pattern); the mod's GL
// capture hook publishes real frames in 5b.
//
// DESIGN GAP NOTE (§5.2 correction): the spec showed `uint64_t seq` and `int32_t
// agent_pid`, but ipc::ShmHeaderConcept requires BOTH as `std::atomic<uint32_t>`.
// The types below match the concept (mirroring ChannelHeader) — the spec had a typo.
//
// Resolution is 16:9 widescreen — HONEST: a human plays on a 16:9 monitor and sees
// peripheral horizontal detail. Capturing square (1:1) crushed the widescreen view and
// lost that periphery ("mole vision"). SCOUT = 384×216 (16:9, ~83K px) is the cheap
// always-on glance stream.
// Payload size: 384×216×3 = 248832 B ≈ 243 KB. ipc::ShmRegion imposes NO 4096-byte
// cap (only standard-layout + trivially-copyable + alignof≥8 — verified in ShmRegion.hpp).

namespace frame {
inline constexpr std::uint32_t kW     = 384u;  // 16:9 widescreen (was 256² — square/mole vision)
inline constexpr std::uint32_t kH     = 216u;
inline constexpr std::uint32_t kC     = 3u;    // RGB channels
inline constexpr std::size_t   kBytes = std::size_t(kW) * kH * kC;  // 248832 B
} // namespace frame

// FrameHeader — satisfies ipc::ShmHeaderConcept (magic, version, seq<atomic>, agent_pid<atomic>).
// Extra fields carry capture metadata for the analysis layer.
// Field layout is explicit to avoid implicit padding and ensure portability.
struct alignas(8) FrameHeader {
    std::uint32_t         magic;        // gates visibility (written last — ipc::ShmRegion contract)
    std::uint32_t         version;      // ABI version (must match kFrameVersion on open)
    std::atomic<uint32_t> seq;          // seqlock: even = consistent, odd = write in progress
    std::atomic<uint32_t> agent_pid;    // writer PID (liveness)
    std::uint32_t         w, h, channels; // frame dimensions (must match frame::kW/kH/kC)
    std::uint32_t         _pad_wh;      // align game_tick to 8-byte boundary
    std::uint64_t         game_tick;    // MC game tick at capture (0 when synthetic)
    std::uint64_t         stamp_ns;     // wall-clock capture timestamp (ns; 0 when synthetic)
    std::uint8_t          flip_v;       // 1 = bottom-up (GL native); 0 = top-down (synthetic)
    std::uint8_t          _pad[7];      // → sizeof(FrameHeader) == 56, alignas(8) preserved
};
static_assert(std::is_standard_layout_v<FrameHeader>,
    "FrameHeader must be standard-layout for ipc::ShmRegion");

// FramePayload — trivially-copyable fixed pixel buffer.
struct alignas(8) FramePayload {
    std::uint8_t px[frame::kBytes];
};
static_assert(std::is_trivially_copyable_v<FramePayload>,
    "FramePayload must be trivially copyable for ipc::ShmRegion::try_read_consistent");
static_assert(std::is_standard_layout_v<FramePayload>);

using FrameRegion = phyriad::ipc::ShmRegion<FrameHeader, FramePayload>;

inline constexpr const char*   kFrameName    = "phyriager.frame.v1";
inline constexpr std::uint32_t kFrameMagic   = 0x50484652u;  // "PHFR"
inline constexpr std::uint32_t kFrameVersion = 1u;

// ── FR-PHYRIAGER-6 — on-demand HIGH-RESOLUTION INSPECT frame (D-16 SINGLE SOURCE) ──
// SCOUT (frame.v1, 384×216, continuous) is the cheap always-on stream. INSPECT is the rare,
// deliberate "stop and look carefully" mode: when RawCommand.inspect==1 the mod captures
// the CURRENT view at this larger 16:9 size into framehi.v1 (D-2/D-12: the hi-res buffer
// is paid for only when used). Reuses FrameHeader (its w/h/channels carry the size).
// The brain runs a SECOND FrameTap over this region for the INSPECT digest; a panorama is
// the brain setting yaw to N/E/S/O and requesting one capture per heading.
//
// Resolution is the one tunable here: 768×432 (16:9, ~332K px) ≈ 4× SCOUT detail + the
// full widescreen aspect (996 KB). If the VLM's hi-res footprint OOMs the near-full
// 1080 Ti, drop kW/kH (576×324 / 384×216) — a single-constant change — or route the
// INSPECT VLM call to the spacious GPU (measured-gate, see FR §5.9).
namespace frame_hi {
inline constexpr std::uint32_t kW     = 768u;  // 16:9 widescreen (was 512² — square/mole vision)
inline constexpr std::uint32_t kH     = 432u;
inline constexpr std::uint32_t kC     = 3u;    // RGB channels
inline constexpr std::size_t   kBytes = std::size_t(kW) * kH * kC;  // 995328 B ≈ 972 KB
} // namespace frame_hi

struct alignas(8) FrameHiPayload {
    std::uint8_t px[frame_hi::kBytes];
};
static_assert(std::is_trivially_copyable_v<FrameHiPayload>,
    "FrameHiPayload must be trivially copyable for ipc::ShmRegion::try_read_consistent");
static_assert(std::is_standard_layout_v<FrameHiPayload>);

using FrameHiRegion = phyriad::ipc::ShmRegion<FrameHeader, FrameHiPayload>;

inline constexpr const char*   kFrameHiName    = "phyriager.framehi.v1";
inline constexpr std::uint32_t kFrameHiMagic   = 0x50484648u;  // "PHFH"
inline constexpr std::uint32_t kFrameHiVersion = 1u;

// ── FR-WORLDMODEL B0 — honest 3-D local map (mod writes, brain reads) ───────────
// The machine equivalent of human depth perception (PHYRIAGER_WORLDMODEL §0 honesty
// reframe: PARITY, not handicap). The mod publishes the blocks the agent can ACTUALLY
// SEE around it — line-of-sight culled (NO X-ray; the LoS cull IS the honesty boundary), within an ACTIVE
// radius the brain sets via RawCommand.map_range. FR-HONESTVISION: cells fill regardless of light
// (max-gamma parity); the numeric light 0..15 is disclosed per cell in light[]. The brain builds a nav graph from it and
// runs search::astar (hazard-aware path; "stuck" = no path, never blind spinning).
//
// Fixed-capacity POD for kRMax (D-4); the ACTIVE sub-cube (radius = map_range ≤ kRMax) is
// what the mod fills each snapshot — dynamic spatial attention (combat: small R + fast
// refresh; exploration: large R + slower refresh). Cells outside the active R, occluded, or
// unseen stay UNKNOWN(0); a LoS cell fills EVEN UNLIT (its numeric light is in light[]). The region size is just memory (cheap); the LoS-cull
// COST is paid per active-R, so it scales with map_range, not kRMax.
//
// Indexing (stable, layout-independent of the active R): cell index for a LOCAL offset
// (lx,ly,lz) ∈ [0,kSide) is  ((ly*kSide + lz)*kSide + lx) ; its WORLD block is
// (origin_x+lx, origin_y+ly, origin_z+lz). origin = agent_cell − (kRMax,kRMax,kRMax), so the
// agent sits at local (kRMax,kRMax,kRMax). Cell byte: 0 = UNKNOWN; else block::* category
// in the low 7 bits, with kWalkable (0x80) set when the agent can STAND there (solid floor
// + 2 blocks of head room — the mod knows the collision shapes).
namespace localmap {
inline constexpr int           kRMax  = 24;                       // max radius (exploration ceiling)
inline constexpr int           kSide  = 2 * kRMax + 1;            // 49 cells per axis
inline constexpr std::size_t   kCells = std::size_t(kSide) * kSide * kSide;  // 117649 ≈ 115 KB
inline constexpr std::uint8_t  kWalkable = 0x80u;                 // high bit: stand-here flag
inline constexpr std::uint8_t  kCatMask  = 0x7Fu;                 // low 7 bits: block::* category
inline constexpr int           kRDefault = 12;                    // normal cruising radius (combat≈6, explore≈20-24)
} // namespace localmap

// LocalMapHeader — MINIMAL (just the ShmHeaderConcept). ALL per-snapshot data lives in the
// PAYLOAD, NOT here: ipc::ShmRegion::try_read_consistent copies only the payload between the
// two seq checks, so the cells AND the origin/active_r that interpret them must travel together
// or they tear (origin from frame N+1 vs cells from frame N → the map shifts by the agent's
// per-tick movement). This mirrors RawPerception/ChannelHeader (all data in the payload).
struct alignas(8) LocalMapHeader {
    std::uint32_t         magic;        // gates visibility (written last — ipc::ShmRegion contract)
    std::uint32_t         version;      // ABI version (must match kLocalMapVersion on open)
    std::atomic<uint32_t> seq;          // seqlock: even = consistent, odd = write in progress
    std::atomic<uint32_t> agent_pid;    // writer PID (liveness)  → sizeof(LocalMapHeader) == 16
};
static_assert(std::is_standard_layout_v<LocalMapHeader>,
    "LocalMapHeader must be standard-layout for ipc::ShmRegion");

// LocalMapPayload — per-snapshot metadata (origin/eye/active_r/game_tick) + the cell cube + the
// per-cell NUMERIC LIGHT cube, ALL seqlock-consistent (one read = coherent {where, when, what-I-see,
// how-lit}). FR-HONESTVISION: cells fill from the LoS cull REGARDLESS of light (max-gamma parity —
// a player maxes brightness to navigate dim caves; the LoS cull stays as the honesty boundary). The
// agent is NOT blind in the dark: it navigates the LoS geometry and KNOWS the true lighting via light[].
struct alignas(8) LocalMapPayload {
    std::int32_t  origin_x, origin_y, origin_z;  // world coord of local cell (0,0,0) = agent − kRMax
    float         eye_yaw, eye_pitch;            // the look at fill time (brain context)
    std::uint32_t active_r;                       // radius actually filled this snapshot (≤ kRMax; 0 = paused)
    std::uint64_t game_tick;                       // MC game tick at fill (8-aligned → no padding before cell)
    std::uint8_t  cell[localmap::kCells];          // geometry: 0=UNKNOWN; else block::* cat | kWalkable (see above)
    std::uint8_t  light[localmap::kCells];         // FR-HONESTVISION: game light 0..15 per cell (getMaxLocalRawBrightness);
                                                   // meaningful where cell != 0. The numeric layer the brain reasons on —
                                                   // navigate toward light, know real darkness by NUMBER, not the LLM frame.
};
static_assert(std::is_trivially_copyable_v<LocalMapPayload>,
    "LocalMapPayload must be trivially copyable for ipc::ShmRegion::try_read_consistent");
static_assert(std::is_standard_layout_v<LocalMapPayload>);

using LocalMapRegion = phyriad::ipc::ShmRegion<LocalMapHeader, LocalMapPayload>;

inline constexpr const char*   kLocalMapName    = "phyriager.localmap.v1";
inline constexpr std::uint32_t kLocalMapMagic   = 0x50484C4Du;  // "PHLM"
inline constexpr std::uint32_t kLocalMapVersion = 2u;   // v2: FR-HONESTVISION — payload += light[kCells]; no light gate

} // namespace phyriad::voyager::shm
// Made with my soul - Swately <3
