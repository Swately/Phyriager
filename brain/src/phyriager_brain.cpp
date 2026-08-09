// apps/voyager_agent/src/phyriager_brain.cpp
// phyriager_brain — the external Phyriad brain (grifo step 2).
//
// Runs OUTSIDE Minecraft. Opens the two SHM grifo regions, runs VoyagerPlannerLogic
// over an SHM-backed DataTap, and writes the decided RawCommand back to the mod each
// time the agent acts. The brain hot-restarts in ~1s WITHOUT touching Minecraft — only
// Minecraft ships DATA (PHYRIAGER_IMPLEMENTATION_STRATEGIES.md §3, the grifo evolution).
//
//   perception.v1  (RawPerception) : mod writes,  brain OPENS  (retry until mod is up)
//   command.v1     (RawCommand)    : brain CREATES, mod opens
//
// The agent (VoyagerPlannerLogic) is byte-for-byte the one the mock/JNI paths run — only
// the DataTap backend swaps to the cross-process SHM backend. Requires qwen3:14b on
// Ollama (localhost:11434). Ctrl+C joins the async worker and unmaps the regions.
#include "voyager/ShmChannels.hpp"
#include "voyager/ProjectPaths.hpp"
#include "voyager/ItemIds.hpp"          // G-12: symbolic ids resolved by name
#include "voyager/OperatorInbox.hpp"     // LLM-operator command channel (file JSONL, no ABI)   // paths::* — every default derives from the executable
#include "voyager/ChatGate.hpp"         // ABI v6: who the agent obeys in public chat
#include "voyager/CompositeRunner.hpp"   // §4.5: the composite automaton (routines as states)
#include "voyager/NavSolvers.hpp"        // PF1 v2: solver routines (escape_up / dig_to)
#include "voyager/ShmDataTap.hpp"
#include "voyager/ReflexHolon.hpp"
#include "voyager/VerifierHolon.hpp"
#include "voyager/PerceptionCortex.hpp"   // FR-PHYRIAGER-4: Vista layer 2
#include "voyager/FrameTap.hpp"           // FR-PHYRIAGER-5: Vista-2 frame transport (slice 5a)
#include "voyager/MotionSense.hpp"        // S10: FG-adapted CPU motion/contour perception (rotation-compensated)
#include "voyager/ObserveDecideCommit.hpp"// FR-PHYRIAGER-7: OBSERVE→DECIDE→COMMIT cycle
#include "voyager/DropKnowledge.hpp"      // FR-PHYRIAGER-9: outcome-aware verification
#include "voyager/BlockTable.hpp"         // FR-PHYRIAGER-10: fine block identity
#include "voyager/ItemTable.hpp"          // FR-PHYRIAGER-11: fine item identity (name<->id)
#include "voyager/RecipeBook.hpp"         // FR-PHYRIAGER-11: public crafting recipes (counts)
#include "voyager/RecipePlanner.hpp"      // FR-PHYRIAGER-11: data-driven tech-tree planner (consumes search)
#include "voyager/WorldGraph.hpp"         // WorldModel Foundation A: unified CRAFT/SMELT/MINE/MOB_DROP/GATHER graph
#include "voyager/ObtainExecutor.hpp"     // OBTAIN Phase A: execute the WorldGraph plan (Mine/Hunt/Gather/…)
#include "voyager/LandmarkMemory.hpp"     // Foundation C1: the pinned, persistent place-book engine (consumed)
#include "voyager/LandmarkWiring.hpp"     // Foundation C2: honest populate + recall wiring (this front)
#include "voyager/LocalNav.hpp"           // Foundation B1a: A* path analysis + obstruction diagnosis
#include "voyager/Recovery.hpp"           // Foundation B1b: the recovery maneuver toolkit (consumes NavResult)
#include "voyager/ExploreDrive.hpp"       // B1 goal seam: deterministic explore / surface-return when idle
#include "voyager/SeenMap.hpp"            // SEENMAP P1: persistent seen-voxel memory (nav-union + frontier + scan)
#include "voyager/SurvivalVitals.hpp"     // SURVIVAL · Vitals: hunger/eat, low-health, fire-lava (decide)
#include "voyager/Combat.hpp"             // SURVIVAL · Combat: honest hostile/creeper threat response (decide)
#include "voyager/Shelter.hpp"            // SURVIVAL · Shelter: night dig-in / wall-up (decide)
#include "voyager/VisionLight.hpp"        // SURVIVAL · Light: place a torch when blind (the keystone drive)
#include "voyager/SurvivalDrives.hpp"     // SURVIVAL · Air/Footing/Exit/Rest drive modules
#include "voyager/MaintenanceGoals.hpp"   // MP-0: the standing-goal selector + the MaintenanceGoal type
#include "voyager/InventoryUtility.hpp"   // INV: marginal item-utility ranker (load drive + obtain self-limit)
#include "voyager/ProgressWatchdog.hpp"   // INSTRUMENTAL: goal-stall detector → escalating StuckSignal
#include "voyager/EventLog.hpp"           // P4 (ADVANCEMENT_GRAPH S5): append-only JSONL telemetry log
#include "voyager/MotionScript.hpp"       // MOVEMENT_CATALOG P0: tick-precise movement-technique executor
#include "voyager/ProgressReader.hpp"     // S2 (ADVANCEMENT_GRAPH): read-only save read-back (adv bitset + death truth)
#include "voyager/RouteGraph.hpp"         // P6 (ADVANCEMENT_GRAPH S7): persistent waypoint-edge route graph
#include "voyager/Lessons.hpp"            // P7 (ADVANCEMENT_GRAPH S8): context-keyed lessons store (digest injection)
#include "voyager/BuildPlanner.hpp"       // BUILD: diff-driven build_step → BuildAct (Place/Clear/Nav/Activate)
#include "voyager/Structures.hpp"         // BUILD: named structure schemas (pillar_up / shelter_box / nether_portal)
#include "voyager/HuntCook.hpp"           // LOOPS MP-1a: kFoodGoals + huntcook_decide
#include "voyager/Farming.hpp"            // LOOPS MP-1b: kFarmGoals + farm_decide
#include "voyager/Equipment.hpp"          // LOOPS MP-2: kEquipGoals + equipment_decide
#include "voyager/Mining.hpp"             // LOOPS MP-4: kMineGoals + mining_decide
#include "voyager/Base.hpp"               // LOOPS MP-3: kBaseGoals + base_decide
#include "voyager/Enchanting.hpp"         // LOOPS MP-5: kEnchantGoals + enchant_decide
#include "voyager/Expedition.hpp"         // LOOPS MP-6: expedition_decide (reactive idle-filler)
#include "voyager/VoyagerPlannerLogic.hpp"
#include "voyager/ToolCatalog.hpp"
#include "voyager/MockWorld.hpp"

#include <phyriad/catalog/ToolRegistry.hpp>
#include <phyriad/hal/MemoryOrder.hpp>   // HAL: stat_load/store_relaxed for the run flag

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>   // std::getenv — PHYRIAGER_OLLAMA_{MODEL,ENDPOINT} launch overrides
#include <csignal>
#include <cstdio>
#include <cstring>
#include <thread>

namespace {

std::atomic<bool> g_running{true};

extern "C" void on_sigint(int) noexcept { phyriad::hal::stat_store_relaxed(g_running, false); }

// FR-PHYRIAGER-11: the hardcoded 5-rung ladder (goal_for_progress), the caps-bit gather table
// (gather_for_progress), and the goal↔expectation map (expectation_for_progress) were REMOVED.
// Their job — pick the goal + the next gather/craft step — now belongs to the data-driven
// RecipePlanner (apps/voyager_agent/src/RecipePlanner.cpp): it plans over the REAL crafting graph
// (search::plan_backward) and the COUNTED inventory (Σ inv.count by fine item_id), which is what
// ends bug 2 — a craft is never fired without sufficient counted ingredients. The goal milestones
// are resolved + pursued in main(); the demand resolver derives every intermediate step.

using namespace std::chrono_literals;

} // namespace

int main() {
    // Unbuffered stdout so the perceive→plan→command log streams in real time even when
    // piped (block buffering would otherwise hide startup + connection messages).
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    using namespace phyriad;
    using namespace phyriad::voyager;
    namespace sh = phyriad::voyager::shm;

    std::signal(SIGINT, on_sigint);

    std::puts("=== phyriager_brain — external Phyriad brain (grifo step 2) ===");
    std::puts("(Requires qwen3:14b via Ollama on localhost:11434. Ctrl+C to stop.)");

    // ── Create the command region (brain writes; the mod opens it) ──────────────
    auto cmd_r = sh::CommandRegion::create(sh::kCommandName, sh::kCommandMagic, sh::kChannelVersion);
    if (!cmd_r) {
        std::fprintf(stderr, "[brain] FATAL: cannot create command grifo '%s' (ec=%u)\n",
                     sh::kCommandName, static_cast<unsigned>(cmd_r.error().code));
        return 1;
    }
    sh::CommandRegion cmd = std::move(*cmd_r);
    std::printf("[brain] created command grifo '%s'\n", sh::kCommandName);

    // ── Open the perception region (mod creates it) — retry until Minecraft is up ─
    sh::PerceptionRegion perc;
    for (int attempt = 0; phyriad::hal::stat_load_relaxed(g_running); ++attempt) {
        auto r = sh::PerceptionRegion::open(sh::kPerceptionName, sh::kPerceptionMagic, sh::kChannelVersion);
        if (r) { perc = std::move(*r); break; }
        if (attempt % 20 == 0)
            std::printf("[brain] waiting for Minecraft perception grifo '%s'...\n", sh::kPerceptionName);
        std::this_thread::sleep_for(250ms);
    }
    if (!perc.is_open()) return 0;   // Ctrl+C before the mod came up
    std::printf("[brain] opened perception grifo '%s' — Minecraft is live\n", sh::kPerceptionName);

    // ── Wire the agent: action-only tools (schemas + clean dispatch) + SHM seam ──
    // A scratch MockWorld is the tool-execution ctx so dispatch never null-derefs; the
    // REAL action path is emit_action → RawCommand (the planner translates every
    // tool_call into a GameAction and calls the seam). world_ stays null so init() does
    // not also register the 17-tool perception set — the agent acts perception-first.
    MockWorld scratch{};
    scratch.reset();
    register_voyager_action_tools(catalog::ToolRegistry::instance(), &scratch);

    ShmBrainCtx ctx;
    VoyagerPlannerLogic planner;
    // Model + endpoint default to qwen3:14b @ localhost:11434/api/chat (the 4090). Override at
    // launch for model×GPU testing — e.g. a second Ollama pinned to the 1080 Ti on :11435:
    //   set PHYRIAGER_OLLAMA_MODEL=qwen3:4b
    //   set PHYRIAGER_OLLAMA_ENDPOINT=http://localhost:11435/api/chat
    const char* env_model = std::getenv("PHYRIAGER_OLLAMA_MODEL");
    const char* env_ep    = std::getenv("PHYRIAGER_OLLAMA_ENDPOINT");
    const char* env_vlm   = std::getenv("PHYRIAGER_VLM_ENDPOINT");   // OLA-2 run header (telemetry only)
    if (env_model) planner.set_model(env_model);
    if (env_ep)    planner.ollama.set_endpoint(env_ep);
    std::printf("[brain] LLM: model='%s' endpoint='%s'\n",
                planner.model_, env_ep ? env_ep : "http://localhost:11434/api/chat (default)");
    planner.set_datatap(make_shm_datatap(ctx));
    planner.init();
    // FR-PHYRIAGER-7: the brain's OBSERVE→DECIDE→COMMIT FSM (below) gates planning so the
    // agent stops to look, decides on a FRESH visual digest, then commits to the target —
    // instead of re-planning (and wandering) every second while the slow analysis lags.
    planner.set_external_plan_control(true);

    // ── P4 (ADVANCEMENT_GRAPH S5): the append-only JSONL telemetry event log ──────────────
    // Owned here (static → its 256 KB setvbuf buffer is off the loop stack frame). It records
    // plans / primitive transitions / stall escalations / LLM round-trips / periodic position —
    // the ground truth the measured-cost (P5), route graph (P6), lessons (P7) and supervisor
    // daemon (P8) are built against. Honest degrade: a failed open() leaves every emit a no-op.
    static EventLog event_log;
    if (event_log.open()) {
        std::printf("[brain] telemetry: %s (append-only JSONL, flush ≤64 events / ≤2 s)\n",
                    event_log.path());
        planner.set_event_log(&event_log);   // the LLM round-trip emits "llm" from the planner
    } else {
        std::fprintf(stderr, "[brain] telemetry: DISABLED (could not open a log file) — emits are no-ops\n");
    }
    // Enum → wire-name tables for the telemetry `prim` / `reason` string fields (EventLog is
    // domain-agnostic; the brain owns the enum vocabulary). kPrimName/kMethName are defined below
    // for the mind dashboard and reused here; the stall-reason names mirror StallReason.
    static const char* const kStallName[] = {"None","NoMove","NoDepth","NoYield","Oscillating","MoveIneffective","NoDisplacement"};

    // ── S2 ProgressReader + P6 RouteGraph + P7 Lessons: the ADVANCEMENT_GRAPH read-back + persistent
    //    route graph + context-keyed lessons, wired into the live loop. Each DEGRADES to today's
    //    behavior when its input is absent (no save dir / no lessons file / empty route graph) — the
    //    brain runs exactly as before in mock/no-game contexts. All construction is COLD (startup).
    // NO DEFAULTS HERE, deliberately: the save directory and the account UUID are per-installation
    // and per-person. They used to default to this author's Prism instance path and Minecraft
    // account UUID, which is meaningless (and a privacy leak) for anyone else running the bot.
    // Unset simply means "no save read-back" — the degradation this block already supports.
    const char* world_dir   = std::getenv("PHYRIAGER_WORLD_DIR");
    const char* player_uuid = std::getenv("PHYRIAGER_PLAYER_UUID");
    if (!world_dir   || !world_dir[0])   world_dir   = "";
    if (!player_uuid || !player_uuid[0]) player_uuid = "";
    if (!world_dir[0] || !player_uuid[0]) {
        std::fprintf(stderr, "[brain] save read-back OFF — set PHYRIAGER_WORLD_DIR and "
                             "PHYRIAGER_PLAYER_UUID to enable advancement/stat progress reading\n");
    }
    const char* state_dir = paths::state_dir();   // $PHYRIAGER_STATE_DIR, else <root>/state
    // LLM-operator inbox (routine-level actuation; see OperatorInbox.hpp for the contract).
    OperatorInbox op_inbox;
    op_inbox.init(state_dir);
    static ChatGate chat_gate;
    chat_gate.init(state_dir);
    std::fprintf(stderr, "[brain] operator inbox: %s/operator_inbox.jsonl (goal/clear/pause/resume/say)\n", state_dir);
    // world key = the trailing path component of the world dir (routes_<key>.vN.json filename).
    char world_key[128];
    {
        const char* base = world_dir;
        for (const char* q = world_dir; *q; ++q) if (*q == '/' || *q == '\\') base = q + 1;
        std::snprintf(world_key, sizeof(world_key), "%s", (base && base[0]) ? base : "world");
    }

    // ── OLA-2 telemetry: the one-shot "run" header (emit ONCE, right after open()). commit = env
    // PHYRIAGER_BUILD_COMMIT if set, else the repo's .git HEAD read COLD here (fallback "unknown");
    // ep/vlm = the LLM/VLM endpoints; world = world_key; note = the run-shaping flags. Cold path
    // (once, at startup) — a small stack read is fine; the emit itself is the pinned zero-alloc line.
    if (event_log.is_open()) {
        char commit[64] = "unknown";
        if (const char* bc = std::getenv("PHYRIAGER_BUILD_COMMIT"); bc && bc[0]) {
            std::snprintf(commit, sizeof(commit), "%s", bc);
        } else if (char ghp[512]; std::FILE* hf = std::fopen(paths::join(ghp, sizeof(ghp), ".git/HEAD"), "rb")) {
            char head[256] = {}; const std::size_t hn = std::fread(head, 1, sizeof(head) - 1, hf); std::fclose(hf);
            head[hn] = '\0';
            for (char* q = head; *q; ++q) if (*q == '\n' || *q == '\r') { *q = '\0'; break; }
            if (std::strncmp(head, "ref: ", 5) == 0) {   // symbolic HEAD → resolve the ref file
                char refpath[320];
                std::snprintf(refpath, sizeof(refpath), "%s/.git/%s", paths::root(), head + 5);
                if (std::FILE* rf = std::fopen(refpath, "rb")) {
                    char sha[64] = {}; const std::size_t sn = std::fread(sha, 1, sizeof(sha) - 1, rf); std::fclose(rf);
                    sha[sn] = '\0';
                    for (char* q = sha; *q; ++q) if (*q == '\n' || *q == '\r' || *q == ' ') { *q = '\0'; break; }
                    if (sha[0]) std::snprintf(commit, sizeof(commit), "%.12s", sha);
                }
            } else if (head[0]) {   // detached HEAD → the raw SHA
                std::snprintf(commit, sizeof(commit), "%.12s", head);
            }
        }
        const char* bs_env = std::getenv("PHYRIAGER_BUILD_STRUCTURE");
        char note[160];
        std::snprintf(note, sizeof(note), "model=%s ext_plan=1 build=%s world_dir=%s",
                      planner.model_, (bs_env && bs_env[0]) ? bs_env : "none", world_dir);
        event_log.run(0u, commit, env_ep ? env_ep : "http://localhost:11434/api/chat (default)",
                      env_vlm ? env_vlm : "(none)", world_key, note);
    }

    // P7 Lessons (S8): context-keyed knowledge store; top-K injected into the planner digest. load()
    // is tolerant of a missing file (empty store, not an error). set_lessons() hands it to the planner.
    static Lessons lessons;
    char lessons_path[512];
    std::snprintf(lessons_path, sizeof(lessons_path), "%s/lessons.jsonl", state_dir);
    {
        const Lessons::LoadStats ls = lessons.load(lessons_path);
        std::printf("[brain] lessons: %zu loaded / %zu rejected from %s\n",
                    ls.loaded, ls.rejected, lessons_path);
        planner.set_lessons(&lessons);
    }

    // S2 ProgressReader: read-only save read-back (advancements done-bitset + composite death truth).
    // Full explicit paths composed here from the world dir + uuid (the reader never hardcodes them).
    static ProgressReader progress_reader;
    {
        char adv_path[600], stats_path[600];
        std::snprintf(adv_path,   sizeof(adv_path),   "%s/players/advancements/%s.json", world_dir, player_uuid);
        std::snprintf(stats_path, sizeof(stats_path), "%s/players/stats/%s.json",        world_dir, player_uuid);
        progress_reader.set_paths(adv_path, stats_path);
        std::printf("[brain] progress read-back: %s\n", adv_path);
    }

    // P6 RouteGraph: persistent waypoint-edge graph over LandmarkMemory place ids; world-keyed
    // persistence under PHYRIAGER_STATE_DIR. load() is graceful on a missing file (empty store).
    static RouteGraph route_graph;
    {
        const bool rg_ok = route_graph.load(world_key);
        std::printf("[brain] route-graph: %s (%d edges) key='%s' state='%s'\n",
                    rg_ok ? "ready" : "corrupt-file -> empty", route_graph.edge_count(), world_key, state_dir);
    }

    // ── SEENMAP P1: the persistent seen-voxel memory (state/seenmap_<world>.v1.bin). 192 MiB pool is a
    // function-local static (BSS, committed lazily per touched chunk — RSS grows only as the agent
    // explores; NOT 192 MiB up front). start() loads at boot (file-missing → empty, refuse-foreign → empty,
    // per-slot clean-fail). Ingested ~1 Hz below, cold-saved ~5 min + on shutdown. Cold path (startup).
    static seenmap::SeenMap seen_map;
    {
        const seenmap::SeenMap::StartReport sr = seen_map.start(state_dir, world_key);
        std::printf("[brain] seenmap: %s (%zu chunks loaded, %zu slots discarded) key='%s' state='%s'\n",
                    sr.file_missing    ? "fresh (no file yet)"
                    : sr.refused_foreign ? "REFUSED foreign (D-16) -> empty"
                    : sr.file_error    ? "file error -> empty"
                                       : "loaded",
                    sr.loaded, sr.slots_discarded, world_key, state_dir);
    }

    // Holonic fleet (Stage 1): a fast rule-based Reflex holon shares this blackboard with
    // the slow LLM planner. The reflex overrides locomotion on hazards (e.g. stuck in
    // water); its threat is woven into the planner's observation so the planner is aware.
    // The Verifier holon (FR-PHYRIAGER-1) evaluates each action's expectation and writes
    // verdict + last_outcome — the goal ladder advances only on verified Success.
    AgentBlackboard  bb;
    ReflexState      rfx{};
    VerifierState    vrf{};
    PerceptionCortex cortex;   // FR-PHYRIAGER-4: egocentric decaying spatial memory

    // FR-PHYRIAGER-9: load the PUBLIC block-drop tables once at startup (cold path; the
    // lookup is hot-path zero-alloc). The baked coarse table works even if the file is
    // absent (honest degradation). Override the path with PHYRIAGER_DROPS_JSON.
    DropKnowledge drops;
    {
        const char* drops_path = std::getenv("PHYRIAGER_DROPS_JSON");
        static char s_drops[512];
        if (!drops_path) drops_path = paths::data_file(s_drops, sizeof(s_drops), "block_drops");
        const bool ok = drops.load(drops_path);
        std::printf("[brain] drop-knowledge: %s (%s, %u tables) — outcome-aware verifier %s\n",
                    ok ? "loaded" : "baked-fallback",
                    drops_path, drops.source_count(),
                    ok ? "ON" : "ON (baked)");
    }

    // FR-PHYRIAGER-10: load the CANONICAL block table (fine block identity) — the SAME file
    // the mod loads, so the block_id it writes into VisRay matches our lookup. Cold path;
    // block_name/block_props are zero-alloc. Override path with PHYRIAGER_BLOCKTABLE_JSON.
    BlockTable block_table;
    {
        const char* bt_path = std::getenv("PHYRIAGER_BLOCKTABLE_JSON");
        static char s_bt[512];
        if (!bt_path) bt_path = paths::data_file(s_bt, sizeof(s_bt), "block_table");
        const bool ok = block_table.load(bt_path);
        std::printf("[brain] block-table: %s (%s, %u blocks) — fine identity %s\n",
                    ok ? "loaded" : "absent",
                    bt_path, block_table.count(),
                    ok ? "ON" : "OFF (coarse cat only)");
    }
    ctx.block_table = &block_table;   // the drain path appends "see:<name>@Nm" for discerned blocks

    // FR-PHYRIAGER-11: load the item table + recipe book, then build the data-driven crafting-tree
    // planner ONCE (cold). It replaces the hardcoded ladder + the caps-bit craft: it CONSUMES the
    // search pillar (AND-OR plan_backward) and counts the inventory by fine item_id (bug-2 fix).
    // The tables are static (≈0.5 MB of fixed buffers — kept off the loop stack frame) and must
    // outlive the planner (non-owning). Override paths with PHYRIAGER_ITEMTABLE_JSON / _RECIPES_JSON.
    static ItemTable  item_tbl;
    static RecipeBook recipe_book;
    {
        const char* it_path = std::getenv("PHYRIAGER_ITEMTABLE_JSON");
        static char s_it[512];
        if (!it_path) it_path = paths::data_file(s_it, sizeof(s_it), "item_table");
        const char* rc_path = std::getenv("PHYRIAGER_RECIPES_JSON");
        static char s_rc[512];
        if (!rc_path) rc_path = paths::data_file(s_rc, sizeof(s_rc), "recipes");
        const bool it_ok = item_tbl.load(it_path);
        const bool rc_ok = recipe_book.load(rc_path, item_tbl);
        std::printf("[brain] item-table: %s (%u items); recipe-book: %s (%u recipes)\n",
                    it_ok ? "loaded" : "absent", static_cast<unsigned>(item_tbl.count()),
                    rc_ok ? "loaded" : "absent", static_cast<unsigned>(recipe_book.count()));

        // G-12: resolve every symbolic item id BY NAME, now that the table is loaded. Must happen
        // before any standing-goal registry or structure schema is read — they read these ids.
        // Unresolved ids stay 0 rather than becoming a plausible-but-wrong item from another version.
        const int id_miss = item_ids::resolve(item_tbl);
        std::printf("[brain] item-ids: %s (%d symbolic ids, %d unresolved)\n",
                    id_miss == 0 ? "resolved" : "INCOMPLETE", item_ids::count(), id_miss);
    }
    RecipePlanner recipe_planner;
    const bool planner_ok = recipe_planner.build(item_tbl, recipe_book);
    std::printf("[brain] recipe-planner: %s — data-driven tech-tree planner (bug-2 counting %s)\n",
                planner_ok ? "built" : "DISABLED (tables absent)",
                planner_ok ? "ON" : "OFF — agent explores, no craft");

    // WorldModel Foundation A: the unified WorldGraph (CRAFT/SMELT/MINE/MOB_DROP/GATHER + the MC
    // advancement tree as goals) runs ALONGSIDE the FR-11 planner and surfaces the DEEP decomposition
    // (e.g. iron armor → smelt → mine iron_ore → stone pickaxe → mine stone → wooden pickaxe → wood).
    // The FR-11 RecipePlanner still DRIVES execution for the steps the current grifo can act on (gather
    // + craft). The WorldGraph's SMELT / MINE-with-tool / HUNT primitives await their execution seams
    // (RawCommand.smelt_item + hold_slot, Foundation B) before driving the body — so it INFORMS now and
    // DRIVES once those land, never deciding a step the agent cannot yet execute. Brain-only.
    WorldGraph world_graph;
    const bool wg_ok = world_graph.build(item_tbl, recipe_book);
    std::printf("[brain] world-graph: %s — unified CRAFT/SMELT/MINE/MOB_DROP/GATHER + advancement goals\n",
                wg_ok ? "built (SMELT drives via RawCommand.smelt_item; MINE-tool/HUNT await their seams)" : "DISABLED");

    // FR-PHYRIAGER-11: milestone goals = DURABLE tool acquisitions (not consumables like a table,
    // which would regress the goal when placed). The brain pursues the first milestone it does not
    // hold; the demand resolver derives every intermediate (wood→planks→table→sticks→pickaxe).
    std::uint16_t goal_milestones[4];
    int           n_goal_ms = 0;
    for (const char* nm : { "wooden_pickaxe", "stone_pickaxe" }) {
        const std::uint16_t id = item_tbl.id_of(nm);
        if (id != ItemTable::kInvalidId && n_goal_ms < 4) goal_milestones[n_goal_ms++] = id;
    }

    // MP-0: concatenate every loop's exported maintenance-goal registry into ONE table the selector
    // scans. Once the bootstrap pickaxes are in hand, select_maintenance_goal drives the planner
    // toward whatever has lapsed (keep tools/food/armour/ore-stock/light), re-triggering forever —
    // the agent stops being a one-shot tech-tree climber and starts sustaining itself.
    static MaintenanceGoal all_goals[64];
    int n_all_goals = 0;
    {
        const auto add_reg = [&](const MaintenanceGoal* r, int rn) noexcept {
            for (int i = 0; i < rn && n_all_goals < 64; ++i) all_goals[n_all_goals++] = r[i];
        };
        add_reg(food_goals(),    kFoodGoalsCount);   // MP-1a — keep cooked-food stock
        add_reg(farm_goals(),    kFarmGoalsCount);   // MP-1b — renewable crop food
        add_reg(equip_goals(),   kEquipGoalCount);   // MP-2  — keep pickaxe/sword/armour (durability)
        add_reg(mine_goals(),    kMineGoalsCount);   // MP-4  — keep an ore/ingot stock
        add_reg(base_goals(),    kBaseGoalCount);    // MP-3  — base infra + torch stock
        add_reg(enchant_goals(), kEnchantGoalCount); // MP-5  — keep key gear enchanted/mended
        // Expedition + Shelter are reactive (no standing item goal).
    }
    // Anti-strand: ALWAYS keep a SPARE stone_pickaxe (2 total). A pickaxe breaking deep underground
    // then never leaves the agent bare-handed/trapped — the mod equips the spare and this re-crafts a
    // replacement from the cobble it is already mining (cheap: 3 cobble + 2 sticks). COUNT-based (not
    // durability) so it can't loop: when the held one breaks, the count drops to 1 → craft one more.
    // Priority just above iron_pickaxe — a working pickaxe is the prerequisite for getting iron at all.
    if (const std::uint16_t sp = item_tbl.id_of("stone_pickaxe");
            sp != ItemTable::kInvalidId && n_all_goals < 64) {
        MaintenanceGoal g{};
        g.kind = MaintainKind::Tool; g.item = sp;
        g.min_count = 2u; g.min_durability_pct = 0u; g.priority = 36.0f;
        all_goals[n_all_goals++] = g;
    }
    // Light drive stock: keep TORCHES so the Vision/Light instinct has something to place (it crafts
    // them from coal+stick — the obtain acquires them when the stock lapses). Without a stock the agent
    // stays blind underground.
    if (const std::uint16_t tr = item_tbl.id_of("torch"); tr != ItemTable::kInvalidId && n_all_goals < 64) {
        MaintenanceGoal g{};
        g.kind = MaintainKind::Light; g.item = tr;
        // FOUNDATIONAL: light gates perception (you can't mine/navigate what you can't see), so keeping a
        // torch stock outranks the deep tool/ore goals — the agent crafts torches FIRST (coal+stick, a
        // 2x1 inv craft, no table/ascent needed) → the Light drive places them → it can finally see + dig.
        g.min_count = 8u; g.min_durability_pct = 0u; g.priority = 45.0f;
        all_goals[n_all_goals++] = g;
    }
    std::fprintf(stderr, "[brain] MP-0: maintenance registry = %d standing goals\n", n_all_goals);

    // FR-WORLDMODEL B2 (TEMP drive): pickaxe ids (any tier) so the brain can HOLD a pickaxe before
    // mining a pickaxe-block → ends bare-hand 0% stone drops. B2 proper selects by tier/target block.
    std::uint16_t pickaxe_ids[6]; int n_pick = 0;
    for (const char* nm : { "wooden_pickaxe", "stone_pickaxe", "iron_pickaxe",
                            "golden_pickaxe", "diamond_pickaxe", "netherite_pickaxe" }) {
        const std::uint16_t id = item_tbl.id_of(nm);
        if (id != ItemTable::kInvalidId && n_pick < 6) pickaxe_ids[n_pick++] = id;
    }
    std::fprintf(stderr, "[brain] hold_slot drive: %d pickaxe ids (wooden=%u)\n",
                 n_pick, item_tbl.id_of("wooden_pickaxe"));

    // ── Foundation C2: the durable landmark place-book (alongside world_graph) ────
    // Own the C1 engine; consume it via the pinned API (lmwire::* are C2's honest perceive+recall
    // helpers). load() at startup so remembered places survive a brain/MC restart + death (the point);
    // save() periodically + on shutdown. lmwire::kPickaxeTier is parallel to pickaxe_ids' order above.
    LandmarkMemory landmarks;
    const char* lm_path = std::getenv("PHYRIAGER_LANDMARKS_JSON");
    static char s_lm[512];
    if (!lm_path) { std::snprintf(s_lm, sizeof(s_lm), "%s/landmarks.json", paths::data_dir()); lm_path = s_lm; }
    const bool lm_loaded = landmarks.load(lm_path);   // tolerant of a missing file (fresh start)
    std::printf("[brain] landmark place-book: %s (%d known) from %s\n",
                lm_loaded ? "loaded" : "fresh (no file yet)", landmarks.size(), lm_path);

    // P4 repoint: the mind-dashboard JSON sink → the fork's tools/mindview/ (was the stale
    // G:/phyriad/apps/voyager_agent/tools/mindview path). Override with PHYRIAGER_MINDVIEW_JSON.
    const char* mindview_path = std::getenv("PHYRIAGER_MINDVIEW_JSON");
    static char s_mv[512];
    if (!mindview_path) mindview_path = paths::join(s_mv, sizeof(s_mv), "tools/mindview/phyriager_mind.json");

    // Foundation B0 localmap reader: OPEN the honest 3-D local map the mod publishes (coarse cat).
    // Non-fatal (older mod → absent → fan-only populate). The ~115 KB snapshot is ONE static buffer
    // (BSS — zero per-tick alloc, D-2). Used for LAVA hazards + revisit-correction (the fan, with its
    // FINE block_id, is the authoritative source for DeferredOre tiers + typed stations/beds).
    sh::LocalMapRegion localmap_r;
    bool localmap_open = false;
    {
        auto r = sh::LocalMapRegion::open(sh::kLocalMapName, sh::kLocalMapMagic, sh::kLocalMapVersion);
        if (r) { localmap_r = std::move(*r); localmap_open = true; }
        std::printf("[brain] localmap.v1: %s\n",
                    localmap_open ? "attached — honest 3-D map for hazards + revisit-correction"
                                  : "not found — landmark populate uses the FOV fan only");
    }
    static sh::LocalMapPayload lm_snapshot;   // reused buffer; filled by try_read_consistent when live
    static NavArena   nav_arena;              // Foundation B1a: 164 KB BSS nav-graph arena (NOT stack); reused per call
    RecoveryState     rstate{};               // Foundation B1b: recovery FSM cross-tick state (persists across the loop)
    ExploreState      explore_state{};        // B1 goal seam: explore-leg + surface-return waypoint (cross-tick)
    ScanState         scan_state{};           // SEENMAP P1 (S4): scan-before-commit look-sweep FSM (cross-tick)
    static sh::LocalMapPayload seen_synth;    // SEENMAP P1 (S5): dedicated 235 KiB BSS buffer for the nav union payload
    // ── MOVEMENT_CATALOG P0 — the MotionScript executor as one more preemptible drive (D-12) ──
    // The catalog + cooldown table load COLD here; the tick path (motionscript::step) is zero-alloc.
    // In P0 the ONLY perception-gated auto-requester wired is the MLG fall-trigger (naturally dormant
    // — it fires only mid-fall with a water bucket; its honest abort makes a false trigger harmless).
    // melee_chain + swim_out are catalog+tested but NOT auto-triggered here (combat-drive / P1 integration).
    static motionscript::MotionCatalog     ms_catalog;   // static: built once (kMaxScripts fixed table)
    motionscript::build_p0_catalog(ms_catalog);
    const unsigned ms_p0_n = ms_catalog.n;
    motionscript::build_routine_catalog(ms_catalog);     // codegen'd routine.json automata (ids >= 100)
    std::printf("[brain] motion catalog: %u scripts (%u P0 + %u routine.json)\n",
                static_cast<unsigned>(ms_catalog.n), ms_p0_n,
                static_cast<unsigned>(ms_catalog.n) - ms_p0_n);
    // ── §4.7 point 4: RUNTIME-INSTALLED routines (hot-load, no recompile) ────────────────────
    // <data_dir>/routines_compiled/*.routine.bin are POD images emitted by tools/routine_compile.py
    // from a VALIDATED routine JSON. They load AFTER the codegen'd catalog, so a .bin sharing an id
    // with a compiled-in routine deliberately supersedes it (that is the authoring loop: edit the
    // JSON, POST it, watch the live brain pick it up). ids < 100 are refused by the loader, so the
    // hand-written P0 survival scripts can never be overridden this way.
    static char ms_bin_dir[512];
    {
        const char* dd = std::getenv("PHYRIAGER_DATA_DIR");
        std::snprintf(ms_bin_dir, sizeof(ms_bin_dir), "%s/routines_compiled",
                      (dd && *dd) ? dd : paths::data_dir());
    }
    int  ms_bin_loaded = motionscript::scan_routine_bins(ms_bin_dir, ms_catalog);
    auto ms_bin_total  = static_cast<unsigned>(ms_catalog.n);
    std::printf("[brain] runtime routines: %d .bin loaded from %s (catalog now %u scripts)\n",
                ms_bin_loaded, ms_bin_dir, ms_bin_total);
    // ── §4.5: the COMPOSITE automaton catalog (routines as states, completion records as the
    // alphabet). Codegen'd composites + runtime .composite.bin from the same install dir.
    static composite::CompositeCatalog comp_catalog;
    composite::build_composite_catalog(comp_catalog);
    int comp_bin_loaded = composite::scan_composite_bins(ms_bin_dir, comp_catalog);
    std::printf("[brain] composite catalog: %u automata (%d runtime .bin)\n",
                static_cast<unsigned>(comp_catalog.n), comp_bin_loaded);
    composite::CompositeState comp_state{};   // cross-tick composite executor state (idle at rest)
    static std::uint32_t comp_inv = 0u;       // the running composite's invocation id (R2 correlation)
    motionscript::MotionScriptState        ms_state{};   // cross-tick executor state (idle at rest)
    // R2 (ROUTINE_LIBRARY): the CURRENT invocation's identity — set at dispatch, consumed by the
    // completion record when the script ends (any path: outcome, preempt, operator stop).
    static std::uint32_t ms_run_inv    = 0u;   // monotonic invocation counter (the routine event's id)
    static std::uint16_t ms_run_script = 0u;   // script id of the running invocation (0 = none)
    motionscript::DescentGuardState        descent_state{};  // S3.3 safe-descent accumulator
    motionscript::CooldownTable            ms_cooldowns;
    {
        // Honest degrade if the data file is missing: the table keeps its bare-hand default.
        const char* dd = std::getenv("PHYRIAGER_DATA_DIR");
        char cdpath[512];
        std::snprintf(cdpath, sizeof(cdpath), "%s/weapon_cooldowns_%s.json",
                      (dd && *dd) ? dd : paths::data_dir(), paths::kDataVersion);
        const bool okcd = motionscript::load_cooldowns(cdpath, ms_cooldowns);
        std::printf("[brain] weapon cooldowns: %s (%u rows, hand=%u)\n",
                    okcd ? cdpath : "DEFAULT (file missing → hand only)",
                    static_cast<unsigned>(ms_cooldowns.n), static_cast<unsigned>(ms_cooldowns.hand_ticks));
        (void)ms_cooldowns;  // consumed by the (deferred) melee auto-requester; the lookup is exercised in tests
    }
    // ── SURVIVAL layer state (HARD mode) ────────────────────────────────────────────────────
    CombatState       combat_state{};         // SURVIVAL · Combat: target-lock hysteresis (cross-tick)
    VitalsState       vitals_state{};         // SURVIVAL · Vitals: eat hysteresis + the edible-id set
    // Edible item-ids the Vitals hotbar scan tests against — game knowledge (like the fuel table),
    // NOT a perception cheat. A built-in common set resolved via the item table now; the proper
    // data dump (an edible flag from the mod, mirroring FuelValues) is a follow-up. Unknown names
    // resolve to kInvalidId and are skipped.
    std::uint16_t food_ids[24]; std::uint16_t n_food = 0;
    for (const char* nm : { "apple","bread","cooked_mutton","cooked_beef","cooked_porkchop",
                            "cooked_chicken","cooked_cod","cooked_salmon","cooked_rabbit",
                            "baked_potato","carrot","golden_carrot","melon_slice","sweet_berries",
                            "mutton","beef","porkchop","chicken","cod","salmon" }) {
        const std::uint16_t id = item_tbl.id_of(nm);
        if (id != ItemTable::kInvalidId && n_food < 24u) food_ids[n_food++] = id;
    }
    vitals_state.food_ids = food_ids; vitals_state.n_food = n_food;
    // SURVIVAL · Shelter — placeable-block id set for walling-up / digging-in at night (game
    // knowledge, like the fuel/food tables; built-in common set, the data dump is a follow-up).
    ShelterState  shelter_state{};
    LightState    light_state{};    // SURVIVAL · Light drive: torch-spacing + anti-thrash
    ExitState     exit_state{};     // SURVIVAL · Exit drive: anti-strand hysteresis
    WatchdogState watchdog_state{}; // INSTRUMENTAL: goal-stall window (escalates URG_UNBLOCK when boxed)
    // TOUCH-NAV: honest-touch detector state (learned-blocked cells). A commanded WALK toward an
    // adjacent cell that produces ~0 real horizontal displacement over kTouchStall commanded-walk
    // ticks marks that world cell blocked-in-effect (local_nav_mark_blocked) so the nav stops routing
    // a walk into it and mines a real way out instead. Tolerates brief non-walk gaps (scan/reveal).
    struct TouchDetect {
        bool          armed = false;
        std::int32_t  dwx = 0, dwy = 0, dwz = 0;   // the destination world cell the walk keeps failing
        float         anch_px = 0.f, anch_pz = 0.f;// position anchor for the net-displacement test
        std::uint32_t move_ticks = 0u;             // commanded-walk-toward-dwx ticks with < eps net move
        std::uint32_t idle_run = 0u;               // consecutive non-walk ticks (sustained → disarm)
    } touch_detect{};
    static constexpr std::uint32_t kTouchStall     = 20u;   // ~1 s of frozen walk toward the same cell → mark
    static constexpr std::uint32_t kTouchIdleReset = 60u;   // sustained non-walk ticks → disarm (a real pause/dig)
    static constexpr float         kTouchNetEps    = 0.6f;  // < 0.6 blocks net = "the walk didn't relocate me"
    std::uint16_t place_ids[24]; std::uint16_t n_place = 0;
    for (const char* nm : { "cobblestone","dirt","cobbled_deepslate","stone","oak_planks",
                            "spruce_planks","birch_planks","andesite","diorite","granite","netherrack","tuff" }) {
        const std::uint16_t id = item_tbl.id_of(nm);
        if (id != ItemTable::kInvalidId && n_place < 24u) place_ids[n_place++] = id;
    }
    shelter_state.block_ids = place_ids; shelter_state.n_block = n_place;
    constexpr int kLmPopulateEvery = 10;      // ~2 Hz: landmarks don't need 20 Hz (efficiency mandate)
    constexpr int kLmSaveEvery     = 1200;    // ~60 s: persist periodically (cold path)
    constexpr int kCurateEvery     = 120;     // INV-B: ~6 s between idle hotbar-curation pulses (cold path)
    // ── SEENMAP P1 cadences + thresholds (§S3/§S5/§S6) ──────────────────────────────────────────────
    constexpr int         kSeenIngestEvery      = 20;    // ~1 Hz default (configurable): fold localmap+fan into the SeenMap
    constexpr int         kSeenSaveEvery        = 6000;  // ~5 min: cold persist of dirty chunks (budgeted, round-robin)
    constexpr std::size_t kSeenSaveBudget       = 32;    // chunks per save pass (≈24 MiB worst case, §S2)
    constexpr std::size_t kSeenFrontierMinChunks = 4;    // coverage gate before frontier-directed explore (else compass fan)
    constexpr std::uint32_t kSeenScanWalk       = 10u;   // < this many walkable cells in the action radius = POOR knowledge → scan
    // (PF0.2 retired kSeenDegenWalk/kSeenInPlaceEps: the nav union is first-class now — synthesized
    //  every tick, no degeneracy trigger. See the B1 nav seam.)

    // BUILD-B: explicit-target construction. PHYRIAGER_BUILD_STRUCTURE names a schema; the brain builds it
    // (gathering missing materials via the obtain system) at an anchor captured on the first build tick.
    const Structure* build_struct = nullptr;
    if (const char* bs_name = std::getenv("PHYRIAGER_BUILD_STRUCTURE")) {
        if      (std::strcmp(bs_name, "nether_portal") == 0) build_struct = &structure_nether_portal();
        else if (std::strcmp(bs_name, "shelter_box")   == 0) build_struct = &structure_shelter_box();
        else if (std::strcmp(bs_name, "pillar_up")     == 0) build_struct = &structure_pillar_up();
        std::printf("[brain] BUILD target: %s (%s)\n", bs_name,
                    build_struct ? "schema loaded" : "UNKNOWN name — ignored");
    }
    bool          build_complete = false;     // latched once build_step returns Done
    bool          build_anchored = false;     // has the anchor been captured?
    int           build_ax = 0, build_ay = 0, build_az = 0;   // world-block anchor (the structure origin)
    std::uint16_t build_need     = 0u;        // material the last build_step lacked → feeds the obtain goal

    // FR-PHYRIAGER-5 (slice 5a): FrameTap — non-fatal attach to the frame region.
    // The mod publishes frames when capture is live (slice 5b). If the region is absent
    // (mod not yet upgraded), the brain continues normally — Vista-2 is optional.
    FrameTap frame_tap;
    std::printf("[brain] frame.v1: %s\n",
                frame_tap.open(sh::kFrameName)
                    ? "attached — Vista-2 capture stream live (slice 5b active)"
                    : "not found — awaiting mod 5b capture hook (no-op)");

    // ── S10 MotionSense — FG-adapted residual-motion perception over the SCOUT frame stream ──
    // Static: its ~0.26 MB of fixed buffers (and the ~243 KB latest-frame scratch) stay OFF the
    // loop stack frame, exactly as event_log's setvbuf does. Fed only on a genuinely new frame
    // seq; emits the "motion" telemetry kind when residual-motion regions appear (≤~5 Hz).
    static MotionSense      motion_sense;
    static sh::FramePayload motion_frame;   // latest-frame RGB scratch (static — off-stack)
    sh::FrameHeader         motion_hdr{};    // small scalar metadata (w/h/stamp_ns/game_tick)

    ctx.bb = &bb;
    bool reflex_engaged = false;

    std::puts("[brain] planner initialised — entering perceive → plan → command loop");

    // ── The loop: read perception → tick the agent → write any new command ───────
    uint64_t commands_written = 0;
    uint64_t loop_n = 0;
    char     last_obs[256] = {0};
    // ── P4 telemetry cross-tick state (transition-detected emits; never per-tick spam) ──
    std::uint64_t tel_last_pos_tick   = 0u;      // "pos" cadence anchor (game ticks)
    std::uint8_t  tel_prim_kind       = 0u;      // active primitive kind (Primitive enum); 0 = none active
    std::uint16_t tel_prim_target     = 0u;      // its want_item_id (the sub-target)
    std::uint32_t tel_prim_have0      = 0u;      // held count of the target when the primitive started
    std::uint8_t  tel_stuck_level     = 0u;      // last-emitted stall level
    std::uint8_t  tel_stuck_reason    = 0u;      // last-emitted StallReason (as its enum value)
    float         tel_last_health     = 20.0f;   // for the HP→0 death detector
    bool          tel_death_latched   = false;   // one death event per death (cleared on respawn/heal)
    constexpr std::uint64_t kPosEveryTicks = 100u;   // ~5 s of game time at 20 Hz (route-graph feed)
    // FR-PHYRIAGER-3 narration (principle 8b): track the last goal rung so transitions
    // fire a one-shot say event (Java's !say.equals(lastSay) de-dupe keeps it quiet).
    char     prev_goal[64]  = {};

    // ── P6 RouteGraph cross-tick state (at-a-place detection + measured-leg accumulators) ──
    int           route_prev_place  = -1;      // last landmark index the agent was confidently AT (-1 = none)
    std::int32_t  route_prev_x = 0, route_prev_y = 0, route_prev_z = 0;   // its coords when last confirmed (guard)
    std::uint32_t route_left_tick   = 0u;      // game tick last AT route_prev_place (== leg start on departure)
    float         route_leg_damage  = 0.0f;    // HP lost during the current leg (health-drop accumulator)
    bool          route_leg_died    = false;   // a death happened during the current leg -> edge died=true
    float         route_last_health = 20.0f;   // for the per-tick health-drop delta
    constexpr float kRouteAtRadius  = 6.0f;    // within this of a known place = "AT" it (a route node)
    // ── S2 ProgressReader cross-tick state (done-bitset built in the slow section, consumed at goal-select) ──
    bool          have_adv_data = false;       // a versioned save read succeeded -> guards the next_goal drive
    GoalBitset    adv_done{};                   // done-bitset over the WorldGraph goal-index space (from the save)
    GoalBitset    adv_emitted{};                // which goal indices already emitted an "adv" event (dedup, monotonic)

    // ── OLA-2 telemetry cross-tick state (the 12 new EventLog kinds wired below) ─────────────────
    // ALL fixed buffers → zero heap on the emit path (EventLog D-2 contract); every emit is on-change
    // or window-aggregated (never per-tick raw). See the honest-gap notes at each emit site.
    struct TelInv { std::uint16_t item; std::int32_t n; };
    static TelInv tel_inv[48];                  // last-known held counts (distinct held items ≤ kMaxInv + headroom)
    int           tel_inv_n = 0;                // # valid entries in tel_inv
    bool          tel_inv_primed = false;       // first perception → full snapshot, then diff
    std::uint64_t tel_inv_snap_tick = 0u;       // last full-snapshot tick
    std::uint64_t tel_inv_seen_tick = 0u;       // last game_tick we diffed (skip re-diffing a torn/repeat snap)
    constexpr std::uint64_t kInvSnapTicks = 6000u;   // ~5 min game time between full re-snapshots
    // env (on any quantized change): last-emitted fields (−1 = unprimed).
    std::int32_t  tel_env_todb = -1, tel_env_isday = -1, tel_env_bl = -1, tel_env_wx = -1,
                  tel_env_sees = -1, tel_env_hp = -1, tel_env_food = -1;
    // sense (~1/min): cadence anchor + frame/localmap freshness (ages = game-tick lag × 50 ms).
    std::uint64_t tel_sense_tick = 0u;
    constexpr std::uint64_t kSenseEveryTicks = 1200u;    // ~1 min
    std::uint64_t tel_frame_tick = 0u;          // last frame game_tick observed (fage source; 0 = no frame yet)
    // cmd (1 Hz window): duty counters + yaw variance accumulators + real cmd/s + perception delta.
    std::uint32_t tel_cmd_ticks = 0u, tel_cmd_atk = 0u, tel_cmd_use = 0u;
    bool          tel_cmd_mv = false;
    double        tel_cmd_yaw_sum = 0.0, tel_cmd_yaw_sq = 0.0;
    std::uint64_t tel_cmd_win_written = 0u, tel_cmd_win_tick = 0u;
    bool          tel_cmd_primed = false;
    constexpr std::uint32_t kCmdWindowTicks = 20u;       // ~1 s at 20 Hz
    // goal (on change): last-emitted goal id + adoption tick (stag = ticks held while unmet).
    std::uint16_t tel_goal_last = 0u; std::uint64_t tel_goal_since = 0u; bool tel_goal_primed = false;
    // combat: melee rising-edge latch (attack commanded while a hostile is in the FOV).
    bool          tel_melee_active = false;
    // act(craft): watch obtain_state's craft-verify commitment cross-tick (obtain_state is READ-only here).
    std::uint16_t tel_craft_item = 0u;          // craft target we last observed committed (0 = none)
    std::uint16_t tel_craft_have0 = 0u;         // its count at our observed commit (a rise = LANDED)
    std::uint32_t tel_craft_tries = 0u;         // consecutive craft attempts on the same target
    // act(verify): last verdict, to detect the Pending→Success/Fail edge.
    int           tel_verdict_last = -1;
    // nav (on class change / ~1 Hz): last-emitted class.
    int           tel_nav_ok = -1, tel_nav_obs = -1, tel_nav_dig = -1; std::uint64_t tel_nav_tick = 0u;
    // recov (on change): last-emitted maneuver + escalation (0xFF = unprimed).
    std::uint8_t  tel_recov_man = 0xFFu, tel_recov_esc = 0xFFu;
    // ent (first sighting per category in a window): last-emit tick per ent::* cat (0 = never).
    std::uint64_t tel_ent_seen[8] = {};
    constexpr std::uint64_t kEntWindowTicks = 200u;
    // sfx (new subtitle): a tiny ring of recently-emitted subtitle texts (dedupe consecutive repeats).
    char          tel_sfx_ring[4][24] = {};

    // ── FR-PHYRIAGER-7: OBSERVE→DECIDE→COMMIT deliberate cycle ────────────────────
    // The deliberate planner/exploration layer is a pure 3-phase FSM (ObserveDecideCommit):
    // the agent STOPS to look, DECIDES on a FRESH visual digest tied to its (stationary)
    // position, then COMMITS to the chosen target without re-observing/re-planning every tick.
    // The survival REFLEX stays continuous at 20 Hz ABOVE this — a hazard interrupts any phase
    // and the cycle restarts at OBSERVE on stand-down. State lives in the struct (D-2 POD).
    ObserveDecideCommit odc;
    ObsPhase            last_odc_phase = ObsPhase::Observe;   // for transition logging only
    // AUDITOR ADDENDUM (2026-07-09): consecutive verifier-Fail streak on the current navigation
    // target. Fail #1..#kVerifierFailRetries RETRY the same target (execution-side misses — e.g.
    // the input press-edge bug — must not make the agent forget a good target and wander off);
    // only a spent streak wipes has_seen_resource/has_explore for a re-scan.
    constexpr std::uint8_t kVerifierFailRetries = 2u;
    std::uint8_t           vfail_streak         = 0u;
    char                hud_wg[160] = "";   // last WorldGraph digest, for the mind-dashboard snapshot
    // OBTAIN Phase A: the WorldGraph plan toward the current goal — refreshed ~2 Hz, EXECUTED every
    // tick by obtain_execute (Mine/dig-to-Y/Hunt/Gather/Craft) so the agent goes and GETS the raw
    // instead of freezing. obtain_state holds the reused Mining/HuntCook sub-states + anti-thrash.
    WorldPlan   obtain_plan{};
    bool        have_obtain_plan = false;
    ObtainState obtain_state{};
    // Readable names for the mind-dashboard "obtain" object (indexed by Primitive / ObtainMethod).
    static const char* const kPrimName[] = {"NoPlan","Done","Gather","Mine","Smelt","Craft","Hunt","Locate"};
    static const char* const kMethName[] = {"none","craft","smelt","gather","branch_mine","dig_down","hunt"};
    while (phyriad::hal::stat_load_relaxed(g_running)) {
        sh::RawPerception snap;
        if (perc.try_read_consistent(&snap)) {
            ctx.perception      = snap;
            ctx.have_perception = true;
        }

        // Rebuild the action command fresh each tick: clear the per-tick action flags + craft/smelt
        // seams so ONLY the driver that DECIDES this tick sets them. Persisting them leaked stale state
        // forward — a stale craft_item blocked the obtain dispatch + re-crafted; a stale has_move/attack
        // made obtain's own gate (!has_move && !attack) fail on the tick AFTER it fired, so obtain ran
        // every OTHER tick and the panorama-inspect ran in the gaps (stalling the descend, esp. with the
        // VLM down). Every driver below (planner/obtain/explore/survival/ODC) re-sets what it needs.
        ctx.command.has_move = 0u; ctx.command.walk = 0u;
        ctx.command.attack   = 0u; ctx.command.use  = 0u; ctx.command.jump = 0u;
        ctx.nav_verified     = false;   // per-tick: only an A*-routed emitter re-asserts it
        ctx.command.craft_item = 0u; ctx.command.smelt_item = 0u; ctx.command.hold_slot = 0u;
        ctx.command.curate_item = 0u; ctx.command.drop_item = 0u;   // INV-B lateral fields — only the driver that decides sets them
        ctx.command.hold_item = 0u;                                 // BUILD-B hold-by-id lateral field
        ctx.command.menu_op = 0u;                                   // ABI v5 menu-verb — only a MotionScript F_MENU pulse sets it

        // ── DEATH → respawn preempt (SEAM 1, MENU_PRIMITIVE_MASTER_PLAN §3.3). A dead agent's screen swallows
        // ALL movement input, so the whole decision cascade below commands a corpse and the watchdog misreads
        // it as NoMove (measured: 2 deaths, 64/95 NoMove stucks, first live 26.2 session). When dead the only
        // meaningful act is to respawn: survival stands down (each override gains `&& !dead` below) so it cannot
        // abort the respawn routine, and the MotionScript block requests+drives kRespawn at a lease above every
        // URG_*/VAL_*. Reads open_screen (ABI v4) — carried since 26.2 but consumed nowhere until now.
        const bool dead = ctx.have_perception && ctx.perception.open_screen == sh::screen::DEATH;
        // COCKPIT manual mode (operator directive 2026-08-07): the autonomous layers stand down so
        // cockpit-run routines own the wheel uncontested — the operator saw survival ("Low health —
        // retreating", urg 80) preempt every routine at operator tier 60 and chose to REMOVE the
        // competition, not to out-rank it. Gated below with the same seam pattern as `dead`:
        // reflex/survival/homeostat/scan/explore/MLG requester + goal zeroed. What STAYS live in
        // manual: perception, the operator inbox, the MotionScript executor, and the respawn
        // auto-requester (a dead bot cannot run routines). Per-process state — re-send after a
        // brain restart (the inbox replay guard skips acked ops).
        const bool manual = op_inbox.task().manual;
        // Granular drive mask (operator 2026-08-08): each autonomous drive is individually
        // toggleable in AUTO via {"op":"drive",...}; manual stays the master (everything off).
        // bits: 0 survival(reflex+vitals+combat) 1 shelter 2 homeostat 3 light 4 explore(+scan)
        //       5 odc(+inspect-hold) 6 curation 7 mlg
        const std::uint16_t drv_mask = op_inbox.task().drives_off;
        auto drive_off = [&](int bit) noexcept { return manual || ((drv_mask >> bit) & 1u) != 0u; };

        PlanKind plan_kind = PlanKind::NoPlan;   // FR-PHYRIAGER-11: the planner's verdict this tick
        if (ctx.have_perception) {
            // TOUCH-NAV: advance the learned-block TTL clock BEFORE any local_nav* call this tick so
            // build_graph reads a current window (expired blocks decay; the world changes).
            local_nav_touch_tick(ctx.perception.game_tick);
            // Clear-on-enter: the agent standing in a cell proves it is walkable after all → forget it.
            local_nav_clear_blocked_cell(static_cast<std::int32_t>(std::floor(ctx.perception.px)),
                                         static_cast<std::int32_t>(std::floor(ctx.perception.py)),
                                         static_cast<std::int32_t>(std::floor(ctx.perception.pz)));
            // ── P4 telemetry: periodic position (route-reconstruction feed, ~every 5 s game time) ──
            // dim = 0: the perception ABI carries no dimension field yet (a PERCEPTION_CONTRACT
            // amendment, operator-gated) — emitted as overworld/0 and refined when that field lands.
            if (ctx.perception.game_tick - tel_last_pos_tick >= kPosEveryTicks || tel_last_pos_tick == 0u) {
                event_log.pos(ctx.perception.game_tick, ctx.perception.px, ctx.perception.py,
                              ctx.perception.pz, 0u);
                tel_last_pos_tick = ctx.perception.game_tick;
            }
            // ── P4 telemetry: coarse death detector (HP crossed to ~0). cause is "hp0" — the precise
            // minecraft:killed_by cause needs the world/stats read-back (P1/S2 ProgressReader), not yet
            // built; this is the cleanly-available signal in P4. Latched → one event per death.
            if (!tel_death_latched && tel_last_health > 0.5f && ctx.perception.health <= 0.0f) {
                // OLA-2: EXTENDED death form (the pinned signature now allows context). prev_hp = the
                // health the tick before; src = 0 (RawPerception carries NO damage-source id — honest gap);
                // dim = 0 (no dimension field in the perception ABI — overworld/0, documented); tod/food
                // = the compact env snapshot at death. cause stays "hp0" (the precise minecraft:killed_by
                // still needs the S2 stats read-back).
                event_log.death(ctx.perception.game_tick, "hp0", tel_last_health, /*src*/0u, /*dim*/0,
                                static_cast<std::uint32_t>(ctx.perception.vitals.time_of_day),
                                static_cast<std::int32_t>(ctx.perception.food));
                tel_death_latched = true;
                route_leg_died = true;   // P6: a death on the current leg -> record_traversal(died=true)
            } else if (ctx.perception.health > 1.0f) {
                tel_death_latched = false;   // healed / respawned → re-arm
            }
            // OLA-2 combat("dmg"): an honest HP drop (not the death tick, which carries its own context).
            // src/tgt = 0 (RawPerception has no damage-source/entity-id field — the documented gap); amt =
            // the HP lost this tick. Only on a real drop ≥ 0.5 so passive regen/rounding never spams.
            if (!tel_death_latched && ctx.perception.health > 0.0f
                    && tel_last_health - ctx.perception.health >= 0.5f) {
                event_log.combat(ctx.perception.game_tick, "dmg", /*src*/0u, /*tgt*/0u,
                                 tel_last_health - ctx.perception.health);
            }
            tel_last_health = ctx.perception.health;
            // P6 RouteGraph: accumulate HP lost this tick into the current traversal leg (honest damage
            // feed). Reset to 0 whenever the agent is confirmed AT a place (the landmark-cadence block).
            if (ctx.perception.health < route_last_health)
                route_leg_damage += (route_last_health - ctx.perception.health);
            route_last_health = ctx.perception.health;

            // ── OLA-2 telemetry: inventory diff / environment / sounds / sightings (perception fresh) ──
            const std::uint64_t gtick = ctx.perception.game_tick;
            // inv: aggregate held items by FINE item_id, diff vs the last-known counts → inv_delta on
            // change; a full inv_snapshot at first sight AND every kInvSnapTicks. Fixed buffers (D-2).
            if (gtick != tel_inv_seen_tick) {
                tel_inv_seen_tick = gtick;
                TelInv cur[sh::RawPerception::kMaxInv]; int cur_n = 0;
                const int icn = ctx.perception.inv_count < sh::RawPerception::kMaxInv
                              ? static_cast<int>(ctx.perception.inv_count) : sh::RawPerception::kMaxInv;
                for (int i = 0; i < icn; ++i) {
                    const std::uint16_t id = ctx.perception.inv[i].item_id;
                    const std::uint16_t c  = ctx.perception.inv[i].count;
                    if (id == 0u || c == 0u) continue;
                    int j = 0; for (; j < cur_n; ++j) if (cur[j].item == id) break;
                    if (j < cur_n) cur[j].n += static_cast<std::int32_t>(c);
                    else if (cur_n < static_cast<int>(sh::RawPerception::kMaxInv)) {
                        cur[cur_n].item = id; cur[cur_n].n = static_cast<std::int32_t>(c); ++cur_n;
                    }
                }
                const bool snap_due = !tel_inv_primed || (gtick - tel_inv_snap_tick) >= kInvSnapTicks;
                if (snap_due) {
                    EventLog::InvPair sp[EventLog::kInvSnapMax]; std::uint32_t sn = 0u;
                    for (int i = 0; i < cur_n && sn < EventLog::kInvSnapMax; ++i) {
                        sp[sn].item = cur[i].item; sp[sn].n = cur[i].n; ++sn;
                    }
                    event_log.inv_snapshot(gtick, sp, sn);
                    tel_inv_primed = true; tel_inv_snap_tick = gtick;
                } else {
                    for (int i = 0; i < cur_n; ++i) {   // rises / new items
                        int j = 0; for (; j < tel_inv_n; ++j) if (tel_inv[j].item == cur[i].item) break;
                        const std::int32_t prev = (j < tel_inv_n) ? tel_inv[j].n : 0;
                        if (cur[i].n != prev)
                            event_log.inv_delta(gtick, cur[i].item, cur[i].n - prev, cur[i].n);
                    }
                    for (int j = 0; j < tel_inv_n; ++j) {   // items that dropped to zero
                        int i = 0; for (; i < cur_n; ++i) if (cur[i].item == tel_inv[j].item) break;
                        if (i == cur_n) event_log.inv_delta(gtick, tel_inv[j].item, -tel_inv[j].n, 0);
                    }
                }
                for (int i = 0; i < cur_n && i < 48; ++i) tel_inv[i] = cur[i];
                tel_inv_n = (cur_n < 48) ? cur_n : 48;
            }
            // env: quantize the vitals; emit only when a field changes. sky = 0 (RawPerception carries
            // no SEPARATE sky-light channel — only the combined `bl` perceived light_level; `sees`
            // already conveys sky-exposure). dim = 0 (no dimension field in the ABI). biome omitted
            // (perception has a biome STRING, not the numeric id env's optional field expects).
            {
                const auto& vt = ctx.perception.vitals;
                const std::int32_t todb  = vt.time_of_day / 1000;   // 24 buckets over 0..23999
                const std::int32_t bl    = vt.light_level;
                const std::int32_t hp_i  = static_cast<std::int32_t>(ctx.perception.health + 0.5f);
                if (todb != tel_env_todb || vt.is_day != tel_env_isday || bl != tel_env_bl
                        || vt.weather != tel_env_wx || vt.can_see_sky != tel_env_sees
                        || hp_i != tel_env_hp || static_cast<std::int32_t>(ctx.perception.food) != tel_env_food) {
                    event_log.env(gtick, static_cast<std::uint32_t>(vt.time_of_day), /*sky*/0u,
                                  static_cast<std::uint8_t>(bl < 0 ? 0 : (bl > 15 ? 15 : bl)),
                                  static_cast<std::uint8_t>(vt.weather & 0xFF), vt.can_see_sky != 0,
                                  /*dim*/0, ctx.perception.health,
                                  static_cast<std::int32_t>(ctx.perception.food));
                    tel_env_todb = todb; tel_env_isday = vt.is_day; tel_env_bl = bl; tel_env_wx = vt.weather;
                    tel_env_sees = vt.can_see_sky; tel_env_hp = hp_i;
                    tel_env_food = static_cast<std::int32_t>(ctx.perception.food);
                }
            }
            // sfx: emit each NEW heard subtitle (dedupe against a tiny ring of recent texts). World pos
            // = player + the sound's XZ delta (honest audition; the field is RawPerception::Snd.text).
            {
                const int sc = ctx.perception.snd_count < sh::RawPerception::kMaxSnd
                             ? static_cast<int>(ctx.perception.snd_count) : sh::RawPerception::kMaxSnd;
                for (int i = 0; i < sc; ++i) {
                    const char* txt = ctx.perception.sounds[i].text;
                    if (!txt[0]) continue;
                    bool seen = false;
                    for (int r = 0; r < 4; ++r) if (std::strcmp(tel_sfx_ring[r], txt) == 0) { seen = true; break; }
                    if (seen) continue;
                    event_log.sfx(gtick, txt, /*has_pos*/true,
                                  ctx.perception.px + ctx.perception.sounds[i].dx,
                                  ctx.perception.pz + ctx.perception.sounds[i].dz);
                    // rotate the ring (evict the oldest)
                    for (int r = 3; r > 0; --r) std::snprintf(tel_sfx_ring[r], sizeof(tel_sfx_ring[r]), "%s", tel_sfx_ring[r - 1]);
                    std::snprintf(tel_sfx_ring[0], sizeof(tel_sfx_ring[0]), "%s", txt);
                }
            }
            // ent: FIRST sighting per visual category in a ~200-tick window. id = 0 — RawPerception::Ent
            // carries NO stable entity id (dx,dy,dz,cat,flags only), so per-entity identity is not honestly
            // available; the category + world position (player + the seen delta) is what a player reads.
            {
                const int ec = ctx.perception.entity_count < sh::RawPerception::kMaxEnt
                             ? static_cast<int>(ctx.perception.entity_count) : sh::RawPerception::kMaxEnt;
                for (int i = 0; i < ec; ++i) {
                    const std::uint8_t cat = ctx.perception.entities[i].cat;
                    if (cat >= 8u) continue;
                    if (tel_ent_seen[cat] != 0u && (gtick - tel_ent_seen[cat]) < kEntWindowTicks) continue;
                    tel_ent_seen[cat] = gtick;
                    event_log.ent(gtick, cat, /*id*/0u,
                                  ctx.perception.px + ctx.perception.entities[i].dx,
                                  ctx.perception.py + ctx.perception.entities[i].dy,
                                  ctx.perception.pz + ctx.perception.entities[i].dz);
                }
            }

            // FR-PHYRIAGER-11: the data-driven planner replaces the hardcoded ladder + caps-bit
            // gather/craft. Goal = the first milestone tool not yet held; the planner returns the
            // next concrete step over the COUNTED inventory (search::plan_backward + demand walk).
            // Pick the first milestone not yet satisfied. A tier milestone is SUPERSEDED (already
            // satisfied) when a HIGHER milestone is held: holding a stone_pickaxe means the
            // wooden_pickaxe rung is done, so the brain does not loop crafting a tool it has outgrown
            // (and could not even re-craft once a better one exists). goal_milestones[] is ordered
            // low→high tier, so a later held entry supersedes this one.
            std::uint16_t goal_id = (n_goal_ms > 0) ? goal_milestones[n_goal_ms - 1] : 0u;
            std::uint32_t goal_want = 1u;   // how many of goal_id to keep (>1 for a maintenance spare)
            const char*   goal_why = "milestone";   // OLA-2 goal-kind rationale: which branch chose goal_id
            EventLog::GoalAlt goal_alt[EventLog::kGoalAltMax]{}; std::uint32_t goal_alt_n = 0u;  // frontier alternates
            bool bootstrap_pending = false;   // a milestone tool still missing → bootstrap before maintenance
            for (int mi = 0; mi < n_goal_ms; ++mi) {
                if (RecipePlanner::count_item(ctx.perception, goal_milestones[mi]) >= 1u) continue;
                bool superseded = false;                       // a higher-tier milestone already held?
                for (int mj = mi + 1; mj < n_goal_ms; ++mj)
                    if (RecipePlanner::count_item(ctx.perception, goal_milestones[mj]) >= 1u) {
                        superseded = true; break;
                    }
                if (superseded) continue;
                goal_id = goal_milestones[mi]; bootstrap_pending = true; goal_why = "bootstrap"; break;
            }
            // MP-0: once the bootstrap pickaxes are in hand, the maintenance selector takes over — it
            // picks the highest-priority LAPSED need (iron tools / food / armour / ore-stock / light);
            // the planner chains Mine→Smelt→Craft for it. Loop-specific acts (hunt/farm/place/enchant)
            // are dispatched after the planner step (the supervisor loop-dispatch, landing next).
            bool maintenance_content = true;   // no lapsed sustain need → the progression frontier may take over
            if (!bootstrap_pending && n_all_goals > 0) {
                const MaintainResult mg = select_maintenance_goal(ctx.perception, all_goals, n_all_goals);
                if (mg.has_goal) { goal_id = mg.goal_item; goal_want = mg.min_count; maintenance_content = false;
                                   goal_why = "maintenance"; }
            }
            // S2 ProgressReader (goal drive): once a real save read has yielded advancement data AND the
            // WorldGraph goal table is ready, the ADVANCEMENT frontier takes over — next_goal(p, adv_done)
            // cost-picks the cheapest reachable unsatisfied advancement's enabling item. Two guards make it
            // safe (goal-stagnation fix, 2026-07-09): (a) ONLY when maintenance is CONTENT — a live sustain
            // need (torch/iron/food) is the sensible near-term objective and must NOT be pre-empted by a
            // cheapest-advancement pick; (b) ONLY when the frontier item is still UNHELD — next_goal prices
            // an already-held enabling item at ~0 cost, so a done-but-not-yet-persisted advancement (autosave
            // lag) or a stale bitset would otherwise re-select a Done item and idle the agent. Guarded on
            // have_adv_data so it is BYTE-IDENTICAL to the legacy path in mock/no-save contexts. NOT over the
            // bootstrap-tool phase — a pickaxe is the prerequisite for chasing anything. adv_done is (re)built
            // one slow-cadence tick earlier (the ProgressReader poll below), consumed here with <=1-tick lag.
            // GOALS BY PROMPT (operator directive 2026-08-08): the advancement frontier is no
            // longer the agent's default source of purpose — it is the "advancement" MODE, kept
            // as a demo of the tech-tree drive. In "prompt" mode the queue supplies purpose and
            // self-sustenance (bootstrap tools, maintenance) still selects, because an agent that
            // cannot keep a pickaxe cannot honour a request either. In "off" mode, only the queue.
            const bool adv_mode = (op_inbox.task().goal_mode == GoalMode::Advancement);
            if (adv_mode && have_adv_data && maintenance_content && !bootstrap_pending
                && wg_ok && world_graph.goal_count() > 0u) {
                // OLA-2: capture the top-3 reachable alternates (cheapest-first) for the "goal" rationale.
                EventLog::GoalAlt fa[EventLog::kGoalAltMax]; std::uint8_t fan = 0u;
                GoalCand cand[EventLog::kGoalAltMax]; std::uint8_t cn = 0u;
                const GoalChoice gc = world_graph.next_goal(ctx.perception, adv_done, cand, &cn,
                                                            static_cast<std::uint8_t>(EventLog::kGoalAltMax));
                for (std::uint8_t i = 0u; i < cn; ++i) { fa[i].goal = cand[i].want_item_id; fa[i].cost = cand[i].cost; ++fan; }
                if (gc.goal_index != kInvalidGoal && gc.want_item_id != 0u
                    && RecipePlanner::count_item(ctx.perception, gc.want_item_id) < 1u) {
                    goal_id = gc.want_item_id; goal_want = 1u; goal_why = "frontier";
                    for (std::uint32_t i = 0u; i < fan; ++i) goal_alt[i] = fa[i];
                    goal_alt_n = fan;
                }
            }
            // Never-Done backstop (goal-stagnation guard, 2026-07-09): if the standing goal is already
            // satisfied (would resolve Done) yet the tech tree still holds an UNHELD frontier, adopt the
            // cheapest still-unheld advancement criterion so the agent ALWAYS has a non-Done objective while
            // anything remains. next_goal_item returns 0 only when nothing unheld is left (literally done) →
            // goal_id unchanged (a genuine Done). Skipped during bootstrap and whenever the goal is still
            // unmet (count < want), so it never disturbs an actionable maintenance/milestone plan.
            // (the backstop is part of the advancement drive — it exists so the tech tree always
            // offers a next rung, which is exactly the behaviour "prompt" mode retires.)
            if (adv_mode && !bootstrap_pending && wg_ok && goal_id != 0u
                && RecipePlanner::count_item(ctx.perception, goal_id) >= goal_want) {
                const std::uint16_t frontier = world_graph.next_goal_item(ctx.perception);
                if (frontier != 0u) { goal_id = frontier; goal_want = 1u; goal_why = "backstop"; goal_alt_n = 0u; }
            }
            // "off": nothing autonomous may hold the wheel — an empty queue means no objective.
            if (op_inbox.task().goal_mode == GoalMode::Off) {
                goal_id = 0u; goal_want = 0u; goal_alt_n = 0u; goal_why = "goals-off";
            }
            // BUILD-B: while a build is active and the last build_step lacked a material, that material
            // becomes the obtain goal (overrides maintenance) so the agent gathers it, then resumes building.
            if (build_struct && !build_complete && build_need != 0u) {
                goal_id = build_need; goal_want = 1u; goal_why = "build"; goal_alt_n = 0u;
            }
            // OPERATOR (2026-08-06): the LLM-operator's standing task outranks every autonomous goal
            // source — maintenance, frontier, backstop, even an in-flight build. It does NOT outrank
            // survival: the drives preempt at the arbitration layer exactly as they preempt everything
            // else, which is the role contract ("a preempted plan is not a failure"). Poll is slow
            // cadence; the hot loop never touches disk.
            if (loop_n % 20 == 0) {
                op_inbox.set_tick_hint(ctx.perception.game_tick);
                op_inbox.poll(item_tbl, &ms_catalog, &comp_catalog);
                chat_gate.reload_if_changed();   // revoking a nick must not need a restart
            }
            // ── ADDRESSED CHAT (ABI v6): drain what the mod's activation gate let through.
            // Every line is RECORDED with the trust its sender earns — including trust "none",
            // because an incident nobody wrote down cannot be read afterwards, and the volume is
            // already bounded upstream by the activation token.
            // Delivery is best-effort by construction: the mod drains its queue into each
            // perception publish, so a line survives only until the next one. At 20 Hz on both
            // sides that is comfortable, but under load a line CAN be missed — this channel is a
            // conversation, not a transaction log, and it must never be treated as the latter.
            {
                static std::uint64_t s_last_chat_tick = 0u;
                const unsigned cc = ctx.perception.chat_count > sh::RawPerception::kMaxChat
                                  ? static_cast<unsigned>(sh::RawPerception::kMaxChat)
                                  : static_cast<unsigned>(ctx.perception.chat_count);
                if (cc > 0u && ctx.perception.game_tick != s_last_chat_tick) {
                    s_last_chat_tick = ctx.perception.game_tick;
                    for (unsigned ci = 0u; ci < cc; ++ci) {
                        const char* who = ctx.perception.chat[ci].sender;
                        const char* txt = ctx.perception.chat[ci].text;
                        if (!txt[0]) continue;
                        const ChatTrust tr = chat_gate.trust_of(who);
                        (void)chat_gate.next_id();
                        chat_gate.record(ctx.perception.game_tick, who, tr, txt);
                        std::fprintf(stderr, "[chat] <%s> (%s) %s\n", who,
                                     tr == ChatTrust::Owner   ? "owner"
                                   : tr == ChatTrust::Request ? "request"
                                   : tr == ChatTrust::Talk    ? "talk" : "NOT TRUSTED", txt);
                    }
                }
            }
            // The prompt queue's head outranks every autonomous source. It does NOT outrank
            // survival: the drives preempt at the arbitration layer exactly as before.
            if (const GoalRequest* g = op_inbox.head_goal()) {
                goal_id = g->item; goal_want = g->count; goal_alt_n = 0u;
                goal_why = (g->source == GoalSource::Player) ? "prompt-player" : "prompt";
                // RETIREMENT: a satisfied request is popped so the next one is promoted and the
                // requester gets a typed completion record. Without this the queue would stall on
                // a finished goal and the agent would look done while three requests waited.
                if (RecipePlanner::count_item(ctx.perception, g->item) >= g->count) {
                    op_inbox.pop_goal("satisfied");
                    if (const GoalRequest* nx = op_inbox.head_goal()) {
                        goal_id = nx->item; goal_want = nx->count;
                        goal_why = (nx->source == GoalSource::Player) ? "prompt-player" : "prompt";
                    } else {
                        goal_id = 0u; goal_want = 0u; goal_why = "prompt-done";
                    }
                }
            }
            if (op_inbox.task().paused || op_inbox.task().manual) {
                // Goal-level idle: the planner sees no objective, so it emits no obtain/navigate
                // intent. Survival drives are untouched by PAUSE — a paused agent still eats and
                // flees. MANUAL additionally stands the drives down (seams below): routines only.
                goal_id = 0u; goal_want = 0u; goal_alt_n = 0u;
                goal_why = op_inbox.task().manual ? "manual" : "paused";
            }
            // ── OLA-2 telemetry: the "goal" kind — emit on a goal-id CHANGE. why = the selecting branch;
            // stag = ticks the goal has been held while still unmet (goal-level stagnation, distinct from
            // the movement watchdog); alt = the frontier's cheapest reachable alternates (empty otherwise).
            {
                const std::uint32_t held = RecipePlanner::count_item(ctx.perception, goal_id);
                if (!tel_goal_primed || goal_id != tel_goal_last) {
                    tel_goal_last = goal_id; tel_goal_since = gtick; tel_goal_primed = true;
                }
                const std::uint32_t stag = (held < goal_want && gtick >= tel_goal_since)
                                         ? static_cast<std::uint32_t>(gtick - tel_goal_since) : 0u;
                static std::uint16_t emitted_goal = 0xFFFFu;
                if (goal_id != emitted_goal) {
                    event_log.goal(gtick, goal_id, goal_why, stag,
                                   goal_alt_n ? goal_alt : nullptr, goal_alt_n);
                    emitted_goal = goal_id;
                }
            }
            const PlanDecision dec = recipe_planner.plan_next(ctx.perception, goal_id);
            plan_kind = dec.kind;
            // Gather state for the existing chop override in emit_action (block_cat/item_cat).
            ctx.gather_block_cat   = (dec.kind == PlanKind::Gather) ? dec.gather_block_cat : 0u;
            ctx.gather_item_cat    = (dec.kind == PlanKind::Gather) ? dec.gather_item_cat  : 0u;
            // Craft target for the kActionCraft seam + the brain-driven craft below (0 = none yet).
            ctx.plan_craft_item_id = (dec.kind == PlanKind::Craft)  ? dec.craft_item_id   : 0u;
            update_seen_resource(ctx, ctx.gather_block_cat);   // active-vision memory: retain glimpsed resource

            // ── Foundation C2: landmark place-book — POPULATE (honest) + RECALL ──────────
            // Senses: write the places honestly perceived this tick (DeferredOre/Station/Bed/Hazard).
            // Recall: before a blind explore leg, redirect the EXISTING nav goal to a remembered place.
            const std::uint32_t lm_now    = static_cast<std::uint32_t>(ctx.perception.game_tick);
            const std::uint8_t  best_tier  =
                lmwire::best_pickaxe_tier(ctx.perception, pickaxe_ids, lmwire::kPickaxeTier, n_pick);
            const sh::LocalMapPayload* lm_snap = nullptr;
            if (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) lm_snap = &lm_snapshot;
            // P6 RouteGraph: nearest KNOWN place (any kind) to a point, by Euclidean dist within radius.
            // A route node is any landmark; PlaceId == the LandmarkMemory index (stable except slot-reuse
            // on eviction, guarded below). Manual scan because LandmarkMemory::nearest filters by kind.
            auto nearest_place = [&](float fx, float fy, float fz, float radius) noexcept -> int {
                int best = -1; float best_d2 = radius * radius;
                const int nlm = landmarks.size();
                for (int i = 0; i < nlm; ++i) {
                    const Landmark& lm = landmarks.at(i);
                    const float dx = fx - (static_cast<float>(lm.x) + 0.5f);
                    const float dy = fy - (static_cast<float>(lm.y) + 0.5f);
                    const float dz = fz - (static_cast<float>(lm.z) + 0.5f);
                    const float d2 = dx * dx + dy * dy + dz * dz;
                    if (d2 < best_d2) { best_d2 = d2; best = i; }
                }
                return best;
            };
            // P6 route consumption (minimal, honest): a landmark recall sets seen_resource toward a raw
            // target; if a learned MULTI-hop route from the agent's current place to that target exists,
            // steer to the FIRST hop instead (the chain follows on subsequent arrivals). Degrades to the
            // raw target when the route graph is empty / no from-place / a direct (<=2-wp) route.
            auto try_route_refine = [&](LmKind kind, float range, std::uint16_t ref,
                                        std::uint8_t htier) noexcept {
                if (route_graph.edge_count() == 0) return;
                const int to_idx = landmarks.nearest(kind, ctx.perception.px, ctx.perception.py,
                                                     ctx.perception.pz, range, ref, htier);
                if (to_idx < 0) return;
                const int from_idx = nearest_place(ctx.perception.px, ctx.perception.py,
                                                   ctx.perception.pz, kRouteAtRadius * 2.0f);
                if (from_idx < 0 || from_idx == to_idx) return;
                PlaceId wp[RouteGraph::kMaxRouteNodes]; int wn = 0;
                if (!route_graph.plan_route(from_idx, to_idx, wp, RouteGraph::kMaxRouteNodes, &wn)) return;
                if (wn < 3) return;   // direct route -> first hop == target -> no change (degrade to raw)
                const Landmark& hop = landmarks.at(wp[1]);
                ctx.seen_resource_x = static_cast<float>(hop.x) + 0.5f;
                ctx.seen_resource_z = static_cast<float>(hop.z) + 0.5f;
                std::fprintf(stderr, "[brain] ROUTE %d->%d first hop place %d (%d waypoints)\n",
                             from_idx, to_idx, wp[1], wn);
            };
            if (loop_n % kLmPopulateEvery == 0) {            // ~2 Hz; zero-alloc fixed scans (D-2)
                lmwire::populate_fan(landmarks, ctx.perception, block_table, best_tier, lm_now);
                if (lm_snap) lmwire::populate_localmap_hazards(landmarks, *lm_snap, lm_now);
                lmwire::revisit_correct(landmarks, ctx.perception, lm_snap);   // mined-out → CONSUMED
                // ── P6 RouteGraph: at-a-place detection -> measured traversal deposit ──────────────
                // Nodes ARE LandmarkMemory place ids. Arriving at a DIFFERENT known place than the one
                // last AT deposits the completed leg prev->curr with measured (ticks, damage, died).
                // FRAGILITY GUARD (LandmarkMemory.cpp:112 — at kCap=256 upsert OVERWRITES items_[weakest]
                // in place -> a slot index can be recycled for a different place): only record when
                // route_prev_place STILL resolves to the coords we last knew for it (else skip — the slot
                // was reused; recording would corrupt the graph). LandmarkMemory never shifts/compacts
                // indices (append at :90-98, merge in place keeping coords at :78-86), so the coord check
                // is sufficient; a CONSUMED flag-flip does not move coords, so it does not trip the guard.
                const int cur_place = nearest_place(ctx.perception.px, ctx.perception.py,
                                                    ctx.perception.pz, kRouteAtRadius);
                if (cur_place >= 0) {
                    if (route_prev_place >= 0 && cur_place != route_prev_place) {
                        const Landmark& pv = landmarks.at(route_prev_place);
                        const bool prev_ok = (pv.x == route_prev_x && pv.y == route_prev_y
                                              && pv.z == route_prev_z);
                        if (prev_ok) {
                            const std::uint32_t dt = (lm_now >= route_left_tick)
                                                   ? (lm_now - route_left_tick) : 0u;
                            (void)route_graph.record_traversal(route_prev_place, cur_place,
                                                               static_cast<float>(dt), route_leg_damage,
                                                               route_leg_died, lm_now);
                        }
                    }
                    if (cur_place != route_prev_place) {   // advance the anchor to where we now ARE
                        const Landmark& c = landmarks.at(cur_place);
                        route_prev_place = cur_place;
                        route_prev_x = c.x; route_prev_y = c.y; route_prev_z = c.z;
                    }
                    // AT a place (arrived or lingering): not traversing -> freeze the leg start here + reset.
                    route_left_tick = lm_now; route_leg_damage = 0.0f; route_leg_died = false;
                }
                // cur_place < 0 -> in transit: keep the anchor; damage/death accrue from the top block.
            }
            // Recall only when NOT already tracking a live glimpse (a currently-seen resource beats a
            // remembered one). Honest: every recalled coord is one the agent perceived earlier.
            if (!ctx.has_seen_resource) {
                float rx = 0.0f, rz = 0.0f;
                // (1) The killer case: the plan wants ORE and the agent can NOW mine it → walk back to
                //     the remembered vein (have_tier gate = the engine's "need_tier ≤ have_tier").
                if (plan_kind == PlanKind::Gather && ctx.gather_block_cat == sh::block::ORE
                    && lmwire::recall(landmarks, LmKind::DeferredOre, ctx.perception,
                                      128.0f, /*ref=any ore*/0u, best_tier, rx, rz)) {
                    ctx.seen_resource_x = rx; ctx.seen_resource_z = rz; ctx.has_seen_resource = true;
                    std::fprintf(stderr, "[brain] RECALL DeferredOre @(%.0f,%.0f) tier_ok=%u — returning to the vein\n",
                                 static_cast<double>(rx), static_cast<double>(rz),
                                 static_cast<unsigned>(best_tier));
                    try_route_refine(LmKind::DeferredOre, 128.0f, /*ref=any ore*/0u, best_tier);  // P6 consumption
                }
                // (2) Night / low HP → head to a known bed (PINNED). Reflex still owns acute danger.
                else if ((ctx.perception.vitals.is_day == 0 || ctx.perception.health < 8.0f)
                         && lmwire::recall(landmarks, LmKind::Bed, ctx.perception, 192.0f, 0u, 255u, rx, rz)) {
                    ctx.seen_resource_x = rx; ctx.seen_resource_z = rz; ctx.has_seen_resource = true;
                    std::fprintf(stderr, "[brain] RECALL Bed @(%.0f,%.0f) — heading home (night/low HP)\n",
                                 static_cast<double>(rx), static_cast<double>(rz));
                    try_route_refine(LmKind::Bed, 192.0f, 0u, 255u);   // P6 consumption (route home if learned)
                }
            }
            if (loop_n % kLmSaveEvery == 0 && loop_n > 0) {
                landmarks.save(lm_path);                     // periodic persist (place-book)
                (void)route_graph.save(world_key);           // P6: persist the learned route graph (world-keyed)
            }

            // ── SEENMAP P1 (S3): fold the honest localmap + FOV fan into the persistent seen-voxel memory.
            // ~1 Hz (kSeenIngestEvery), cold path (D-2 zero-alloc ingest; may fault-in/evict). `now` = brain
            // loop tick (LRU/last_touch); each cell's last_seen is stamped from the payload's own game_tick.
            if (loop_n % kSeenIngestEvery == 0) {
                if (lm_snap) seen_map.ingest_localmap(*lm_snap, static_cast<std::uint32_t>(loop_n));
                seen_map.ingest_fan(ctx.perception, static_cast<std::uint32_t>(loop_n));
                // ── SEENMAP P1 (S6): refresh the explore FRONTIER target once coverage clears the gate.
                // No goal-bearing v0 (nearest frontier); the compass fan remains the honest sub-gate fallback.
                if (seen_map.covered_chunks() >= kSeenFrontierMinChunks) {
                    const std::int32_t fax = static_cast<std::int32_t>(std::floor(ctx.perception.px));
                    const std::int32_t fay = static_cast<std::int32_t>(std::floor(ctx.perception.py));
                    const std::int32_t faz = static_cast<std::int32_t>(std::floor(ctx.perception.pz));
                    float ffx = 0.0f, ffz = 0.0f;
                    explore_state.frontier_has =
                        seen_map.find_seen_frontier(fax, fay, faz, false, 0.0f, 0.0f, ffx, ffz);
                    if (explore_state.frontier_has) { explore_state.frontier_x = ffx; explore_state.frontier_z = ffz; }
                } else {
                    explore_state.frontier_has = false;
                }
            }
            if (loop_n % kSeenSaveEvery == 0 && loop_n > 0)
                (void)seen_map.save_dirty(kSeenSaveBudget);  // cold periodic persist (budgeted, round-robin)

            // FR-SMELT: the WorldGraph SMELT edge is now DRIVING (was informational). ~Every 10 ticks
            // (2 Hz — plenty to initiate a ~200-tick furnace cook), plan toward the next advancement
            // goal; when the next primitive is SMELT (furnace + input + fuel ALREADY counted-satisfied),
            // record the result ingot id so the emit block below writes RawCommand.smelt_item (mirrors
            // the craft_item path). The full decomposition digest is still surfaced (~every 40 ticks).
            // plan() is zero-alloc over the graph's arenas (D-2). MINE-tool/HUNT still await their seams.
            // OBTAIN Phase A + FR-SMELT: plan toward the CURRENT goal (the maintenance/bootstrap
            // goal_id the dashboard shows — consistent with the agent's actual aim) over the
            // WorldGraph, ~2 Hz (plenty for a ~200-tick cook + smooth re-plan). The cached plan drives
            // execution: SMELT records the ingot (the smelt block below), and obtain_execute (after the
            // planner) executes the FULL plan — Gather/Mine(+dig-to-Y)/Hunt/Craft — every tick. plan()
            // is zero-alloc over the graph arenas (D-2) and cost-picks the risk method on wp.method.
            ctx.plan_smelt_item_id = 0u;
            if (wg_ok && goal_id != 0u && loop_n % 10 == 0) {
                obtain_plan = world_graph.plan(ctx.perception, goal_id, goal_want);
                have_obtain_plan = (obtain_plan.kind != Primitive::NoPlan
                                 && obtain_plan.kind != Primitive::Done);
                if (obtain_plan.kind == Primitive::Smelt) ctx.plan_smelt_item_id = obtain_plan.result_item_id;
                std::strncpy(hud_wg, obtain_plan.digest, sizeof(hud_wg) - 1); hud_wg[sizeof(hud_wg) - 1] = '\0';
                if (loop_n % 40 == 0) std::fprintf(stderr, "[brain] WORLDGRAPH: %s\n", obtain_plan.digest);

                // ── P4 telemetry: the plan (fields map 1:1 from WorldPlan) + primitive transitions ──
                // The obtain_plan IS the primitive the agent executes → this refresh is the ONE clean
                // choke point (a single prim concept, not a spray of hooks). prim_s/prim_e fire only on
                // an ACTIVE (kind,target) change; ok is derived from counted progress on the prior
                // target (held count rose) or a Done verdict — purely from data already in hand.
                const std::uint8_t pk  = static_cast<std::uint8_t>(obtain_plan.kind);
                const char* const  pnm = (pk < 8u) ? kPrimName[pk] : "NoPlan";
                const char* const  mnm = (obtain_plan.method < 7u) ? kMethName[obtain_plan.method] : "none";
                event_log.plan(ctx.perception.game_tick, goal_id, pnm, obtain_plan.want_item_id, mnm,
                               obtain_plan.need, obtain_plan.have, obtain_plan.digest);
                const std::uint16_t tgt = obtain_plan.want_item_id;
                if (tel_prim_kind != 0u && (!have_obtain_plan || pk != tel_prim_kind
                                            || tgt != tel_prim_target)) {
                    const std::uint32_t have_now = tel_prim_target
                        ? RecipePlanner::count_item(ctx.perception, tel_prim_target) : 0u;
                    const bool ok = (obtain_plan.kind == Primitive::Done) || (have_now > tel_prim_have0);
                    event_log.prim_end(ctx.perception.game_tick,
                                       (tel_prim_kind < 8u) ? kPrimName[tel_prim_kind] : "NoPlan",
                                       ok, ok ? "progress" : "replan");
                    tel_prim_kind = 0u; tel_prim_target = 0u;
                }
                if (have_obtain_plan && tel_prim_kind == 0u) {
                    event_log.prim_start(ctx.perception.game_tick, pnm, tgt);
                    tel_prim_kind   = pk;
                    tel_prim_target = tgt;
                    tel_prim_have0  = tgt ? RecipePlanner::count_item(ctx.perception, tgt) : 0u;
                }
            }

            // FR-PHYRIAGER-4: perception cortex — ingest the fan + decay, then compute a
            // peril-avoiding heading toward the current nav goal (resource or explore waypoint).
            // The cortex output goes into ctx so emit_action + reflex_tick can consume it.
            cortex.ingest(ctx.perception);
            cortex.decay();
            {
                // Goal vector: toward the seen resource if gathering, else toward the committed
                // explore waypoint if one exists, else default north (+Z) as a seed.
                float gdx = 0.0f, gdz = 1.0f;
                if (ctx.has_seen_resource) {
                    gdx = ctx.seen_resource_x - ctx.perception.px;
                    gdz = ctx.seen_resource_z - ctx.perception.pz;
                } else if (ctx.has_explore) {
                    gdx = ctx.explore_x - ctx.perception.px;
                    gdz = ctx.explore_z - ctx.perception.pz;
                }
                ctx.cortex_heading = cortex.best_heading(gdx, gdz);
            }
            cortex.digest(ctx.cortex_digest, sizeof(ctx.cortex_digest));

            // intends_move = last command tried to walk; standing still on purpose (chopping/mining)
            // must NOT count as "stuck", and the arbiter weighs urgency vs the action's value.
            // FR-PHYRIAGER-4: pass cortex_boxed_in so dig-out is a last resort only.
            reflex_tick(ctx.perception, bb, rfx, ctx.command.has_move != 0u,
                        ctx.cortex_heading.boxed_in);   // fast hazard holon
            // FR-PHYRIAGER-11: the goal text is the planner's data-driven digest ("make X: gather
            // wood (need N, have M)" / "craft Y now (counts ok)") — not a hardcoded rung string.
            // The LLM reads it as the current aim + the honest "need N of X, have M" surface (task §4).
            std::strncpy(bb.goal, dec.digest[0] ? dec.digest : "explore for resources", sizeof(bb.goal) - 1);
            bb.goal[sizeof(bb.goal) - 1] = '\0';
            // Principle 8b: announce a rung transition the tick it fires (one-shot via de-dupe).
            if (narrate_goal_transition(ctx.command.say, sizeof(ctx.command.say),
                                         prev_goal, sizeof(prev_goal), bb.goal)) {
                ++ctx.command.seq;
                ctx.command_dirty = true;
            }
            // Operator say (one-shot): explicit narration from the LLM operator wins over the
            // automatic transition line — it is rarer and it is a deliberate act.
            if (op_inbox.consume_say(ctx.command.say, sizeof(ctx.command.say))) {
                ++ctx.command.seq;
                ctx.command_dirty = true;
            }
            // PUBLIC SPEECH (v6): say_mode is a ONE-SHOT. It is armed only on the tick a line is
            // consumed and cleared immediately after, so a sticky command republished at 20 Hz by
            // the heartbeat can never re-speak — the mod's per-seq guard is the second lock, not
            // the only one.
            ctx.command.say_mode = 0u;
            if (op_inbox.consume_say_public(ctx.command.say_public,
                                            sizeof(ctx.command.say_public))) {
                ctx.command.say_mode = 1u;
                ++ctx.command.seq;
                ctx.command_dirty = true;
            }
            // Operator digest (~2 Hz, on change): what the agent SEES + HEARS this moment.
            if (loop_n % 10 == 0) {
                char obs[256];
                build_observation_from_raw(ctx.perception, obs, sizeof(obs));
                if (std::strcmp(obs, last_obs) != 0) {
                    std::fprintf(stderr, "[brain] SEE: %s\n", obs);
                    std::strncpy(last_obs, obs, sizeof(last_obs) - 1);
                    last_obs[sizeof(last_obs) - 1] = '\0';
                }
            }
            if (loop_n % 40 == 0)   // TEMP diagnostic: the night/exposure vitals Shelter gates on
                std::fprintf(stderr, "[brain] VITALS: is_day=%d weather=%d light=%d can_see_sky=%d time=%d\n",
                             ctx.perception.vitals.is_day, ctx.perception.vitals.weather,
                             ctx.perception.vitals.light_level, ctx.perception.vitals.can_see_sky,
                             ctx.perception.vitals.time_of_day);
        }

        planner.tick();   // slow LLM holon — non-blocking; emit_action fills ctx.command

        // FR-PHYRIAGER-11: brain-driven craft. Progression is brain-owned (like the gather chop
        // override): when the planner decided CRAFT this tick (counts already verified sufficient),
        // emit the craft directly so progression does not stall waiting for the LLM to call the
        // craft tool. Narrated for transparency (principle 8b). The reflex below still overrides on
        // a real hazard (threat_urgency > VAL_MINE).
        if (ctx.have_perception && plan_kind == PlanKind::Craft && ctx.plan_craft_item_id != 0u) {
            ctx.command.craft      = sh::recipe::NONE;
            ctx.command.craft_item = ctx.plan_craft_item_id;
            ctx.command.has_move   = 0u; ctx.command.attack = 0u; ctx.command.use = 0u;
            ctx.action_value       = arb::VAL_MINE;
            ctx.want               = Expectation{};   // count-driven progression (no per-craft caps verdict)
            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", bb.goal);
            ++ctx.command.seq;
            ctx.command_dirty = true;
        }

        // FR-SMELT: brain-driven smelt. Mirror of the craft block — when the WorldGraph's next step
        // is SMELT (input + fuel + furnace already counted-satisfied) and we are NOT crafting this
        // tick, emit RawCommand.smelt_item so the mod runs a REAL furnace cook (no instant smelt; the
        // ingot appears in inventory → the brain sees progress via perception, like a player). The
        // mod de-dupes per command seq + ignores it while a cook is in flight, so re-emitting is safe.
        if (ctx.have_perception && ctx.plan_smelt_item_id != 0u && ctx.plan_craft_item_id == 0u) {
            ctx.command.smelt_item = ctx.plan_smelt_item_id;
            ctx.command.has_move   = 0u; ctx.command.attack = 0u; ctx.command.use = 0u;
            ctx.action_value       = arb::VAL_MINE;
            ctx.want               = Expectation{};   // count-driven (the ingot count rising IS the verdict)
            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", bb.goal);
            ++ctx.command.seq;
            ctx.command_dirty = true;
        }

        // ── OBTAIN (Phase A): execute the WorldGraph's full plan ─────────────────────────────────
        // Turn the rich plan into a command — the Gather / Mine(+dig-to-Y) / Hunt steps the craft &
        // smelt blocks above don't cover — so the agent GOES AND GETS the raw instead of freezing (the
        // stall the operator saw: goal iron_pickaxe, no iron in sight → no intermediate action). Runs
        // only when otherwise idle this tick (no craft/smelt/move/attack chosen) and the plan is
        // actionable. It self-navigates (reuses Mining/HuntCook), so it gates out the explore drive +
        // the B1 nav below. The survival arbiter further down still preempts (threat vs action_value).
        bool obtain_drove = false;
        // INV-B: rank the perceived inventory each tick (zero-alloc, D-2) — feeds the LOAD instinct (drop
        // the lowest-utility stack when full, in the homeostat below), the obtain SELF-LIMIT (don't keep
        // mining a satiated common), and proactive hotbar curation. goal = the obtain step's sub-target.
        const InvRanking inv_rank = ctx.have_perception
            ? rank_inventory(ctx.perception, world_graph,
                             have_obtain_plan ? obtain_plan.want_item_id : static_cast<std::uint16_t>(0u))
            : InvRanking{};
        // SELF-LIMIT: if the obtain sub-target is already in EXCESS (qty > sufficiency — a satiated common
        // block/ore), don't drive obtain to pile up dead weight; let explore/idle take the tick instead.
        bool obtain_satiated = false;
        if (have_obtain_plan && obtain_plan.want_item_id != 0u)
            for (std::uint8_t i = 0; i < inv_rank.n; ++i)
                if (inv_rank.items[i].item_id == obtain_plan.want_item_id) {
                    obtain_satiated = inv_rank.items[i].excess; break;
                }
        // MINING-NAV B: run the dig-aware A* toward target_y (walk where it can, MINE where it must —
        // the staircase down/up emerges; no hardcoded pitch). Returns true if it drove a command.
        auto run_dig_nav = [&](std::int32_t target_y, float action_val, const char* say) -> bool {
            if (!ctx.have_perception) return false;
            if (!(localmap_open && localmap_r.try_read_consistent(&lm_snapshot))) return false;
            local_nav_set_pick_tier(lmwire::best_pickaxe_tier(ctx.perception, pickaxe_ids,
                                                              lmwire::kPickaxeTier, n_pick));
            // DIRECT DESCEND primitive: if the goal is BELOW and the floor directly under the agent is a
            // perceived breakable solid, DIG straight down (aim ~88° down, attack). The simple, reliable
            // descent — local_nav_micro's general step kept preferring a horizontal walk and circling at
            // one level. Honest: only a PERCEIVED breakable floor (never UNKNOWN/lava); a perceived-lava
            // cell two below aborts the drop; the footing/fire drives guard a bad landing as cells reveal.
            // GUARD: only dive when fully breathing + not on fire — once the agent hits water/lava the
            // air drops or the fire flag sets, which stops further straight-down digging (it won't keep
            // diving into a hazard; the survival drives then surface/escape it). Interim safety for the
            // blind straight-down — the proper fix is a see-ahead staircase (TODO).
            if (target_y < static_cast<std::int32_t>(ctx.perception.py)
                    && ctx.perception.vitals.air >= 300 && ctx.perception.vitals.on_fire == 0) {
                const int S = sh::localmap::kSide;
                const int blx = static_cast<int>(std::floor(ctx.perception.px)) - lm_snapshot.origin_x;
                const int bly = static_cast<int>(std::floor(ctx.perception.py)) - lm_snapshot.origin_y;
                const int blz = static_cast<int>(std::floor(ctx.perception.pz)) - lm_snapshot.origin_z;
                if (blx >= 0 && blx < S && (bly - 1) >= 0 && blz >= 0 && blz < S) {
                    const std::uint8_t fr = lm_snapshot.cell[(static_cast<std::size_t>(bly - 1) * S + blz) * S + blx];
                    const std::uint8_t fc = fr & sh::localmap::kCatMask;
                    const bool floor_breakable = fr != 0u
                        && (fc == sh::block::STONE || fc == sh::block::SOLID || fc == sh::block::ORE
                            || fc == sh::block::SAND || fc == sh::block::LOG);
                    bool lava_below = false;
                    if ((bly - 2) >= 0) {
                        const std::uint8_t l2 = lm_snapshot.cell[(static_cast<std::size_t>(bly - 2) * S + blz) * S + blx];
                        lava_below = (l2 & sh::localmap::kCatMask) == sh::block::LAVA;
                    }
                    if (floor_breakable && !lava_below) {
                        ctx.command.attack = 1u; ctx.command.has_move = 0u; ctx.command.jump = 0u;
                        ctx.command.hold_slot = obtain::kHoldBestPickaxe;
                        ctx.command.yaw = ctx.perception.yaw; ctx.command.pitch = 88.0f;
                        ctx.action_value = action_val;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say),
                                      "Mining straight down toward Y%d", static_cast<int>(target_y));
                        ++ctx.command.seq; ctx.command_dirty = true;
                        return true;
                    }
                }
            }
            const double yr  = static_cast<double>(ctx.perception.yaw) * 3.14159265358979323846 / 180.0;
            const float  fdx = static_cast<float>(-std::sin(yr)), fdz = static_cast<float>(std::cos(yr));
            const float  gx  = ctx.perception.px + fdx * 6.0f;   // forward-biased → a staircase, not a shaft
            const float  gz  = ctx.perception.pz + fdz * 6.0f;
            // MICRO-PATH: the best LOCAL step toward the target — reach-bounded (dig only an adjacent
            // in-reach cell, then step into it = the dig-and-advance staircase), goal-directed, re-planned
            // every tick. Replaces local_nav's "full path or look-to-reveal" with "advance with what's
            // perceived now" (the operator's micro-path principle; fixes mining-in-place at one block).
            const NavResult nr = local_nav_micro(lm_snapshot, ctx.perception.px, ctx.perception.py,
                                                 ctx.perception.pz, gx, static_cast<float>(target_y), gz, nav_arena);
            if (!nr.has_path) {
                // No perceived route yet → LOOK toward the target to REVEAL the frontier (honest:
                // perceive before digging). With light, looking down/up discloses the next cell so the
                // A* can dig it next tick — the incremental reveal-then-dig that makes the staircase work.
                // (Returning false here would wrongly drop to the surface-return explore fallback.)
                const bool up = target_y > static_cast<std::int32_t>(ctx.perception.py);
                ctx.command.has_move = 0u; ctx.command.walk = 0u; ctx.command.attack = 0u; ctx.command.jump = 0u;
                ctx.command.yaw   = ctx.perception.yaw;
                ctx.command.pitch = up ? -55.0f : 55.0f;          // look up (ascend) / down (descend) to reveal
                ctx.action_value  = action_val;
                std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Looking for a way %s", up ? "up" : "down");
                ++ctx.command.seq; ctx.command_dirty = true;
                return true;
            }
            follow_step(nr, ctx.command);                        // dig_step → attack/has_move=0/hold=0x40; else walk
            // PF0.3 (PATHFINDING_MASTER_PLAN): follow_step's jump compares ABSOLUTE step_y > 0.4 —
            // always true in the overworld (the long-standing bug). World-y override, same as the
            // B1 main site; this was one of the two call sites still holding jump permanently.
            if (!nr.dig_step) ctx.command.jump = (nr.step_y > ctx.perception.py + 0.4f) ? 1u : 0u;
            if (loop_n % 40 == 0) {   // DIGNAV-DIAG: why isn't the descend digging down? measure, don't guess.
                const int S = sh::localmap::kSide;
                const int dlx = static_cast<int>(std::floor(ctx.perception.px)) - lm_snapshot.origin_x;
                const int dly = static_cast<int>(std::floor(ctx.perception.py)) - lm_snapshot.origin_y;
                const int dlz = static_cast<int>(std::floor(ctx.perception.pz)) - lm_snapshot.origin_z;
                auto rAt = [&](int x,int y,int z)->int{ if(x<0||x>=S||y<0||y>=S||z<0||z>=S) return -1;
                    return lm_snapshot.cell[(static_cast<std::size_t>(y)*S+z)*S+x]; };
                std::fprintf(stderr, "[brain] DIGNAV-DIAG dig=%d step=(%.1f,%.1f,%.1f) agentY=%.1f tier=%u "
                    "down=%d fdwn[1,-1,0]=%d[-1,-1,0]=%d[0,-1,1]=%d[0,-1,-1]=%d self=%d head=%d fwd[1,0,0]=%d\n",
                    static_cast<int>(nr.dig_step), nr.step_x, nr.step_y, nr.step_z,
                    static_cast<double>(ctx.perception.py),
                    static_cast<unsigned>(lmwire::best_pickaxe_tier(ctx.perception, pickaxe_ids, lmwire::kPickaxeTier, n_pick)),
                    rAt(dlx,dly-1,dlz), rAt(dlx+1,dly-1,dlz), rAt(dlx-1,dly-1,dlz), rAt(dlx,dly-1,dlz+1),
                    rAt(dlx,dly-1,dlz-1), rAt(dlx,dly,dlz), rAt(dlx,dly+1,dlz), rAt(dlx+1,dly,dlz));
            }
            if (ctx.command.attack && ctx.command.has_move == 0u) {   // a dig step → aim at the cell to break
                const double ex = ctx.perception.px, ey = ctx.perception.py + 1.6, ez = ctx.perception.pz;
                // AIM FIX (2026-08-08): step_y is the block BASE (no +0.5 by design — jump anchor);
                // aiming at it lands ~0.5 low. Aim the CENTER. Shared fix with NavSolvers/boxed-escape.
                const double ddx = nr.step_x - ex, ddy = (nr.step_y + 0.5) - ey, ddz = nr.step_z - ez;
                const double horiz = std::sqrt(ddx * ddx + ddz * ddz);
                ctx.command.yaw   = static_cast<float>(std::atan2(-ddx, ddz) * 180.0 / 3.14159265358979323846);
                ctx.command.pitch = static_cast<float>(-std::atan2(ddy, horiz) * 180.0 / 3.14159265358979323846);
            }
            // follow_step's jump uses ABSOLUTE step_y (>0.4 is ALWAYS true) — a long-standing bug that made
            // the agent HOP on every walk step, so a descend "walk into the cleared cell below" jumped up
            // instead of dropping in → no descent. Correct it: jump ONLY for a genuine step-UP (target cell
            // above the agent's feet); a level/down walk drops/advances without hopping.
            if (ctx.command.has_move != 0u)
                ctx.command.jump = (nr.step_y > static_cast<float>(ctx.perception.py) + 0.5f) ? 1u : 0u;
            ctx.action_value = action_val;
            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", say);
            ++ctx.command.seq; ctx.command_dirty = true;
            return true;
        };

        // ACCESS · BUILD-TO-REACH: drive access_build_up (pillar_up / BuildStair) toward a committed
        // target that is 2..6 blocks ABOVE and unreachable — the goal-directed vertical-access branch
        // (sibling of the escape ladder). Returns false on an honest abort (no placeable block / already
        // high enough) so the caller falls through to descend/explore instead of a dead stand.
        auto run_build_to_reach = [&](std::int32_t target_y, float gdx, float gdz,
                                      float action_val, const char* say) -> bool {
            if (!ctx.have_perception) return false;
            if (!(localmap_open && localmap_r.try_read_consistent(&lm_snapshot))) return false;
            const Maneuver bm = access_build_up(target_y, gdx, gdz, ctx.perception, lm_snapshot,
                                                rstate, ctx.command);
            if (bm == Maneuver::None) return false;   // no blocks / capped / high enough → fall through
            ctx.action_value = action_val;
            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", say);
            ++ctx.command.seq; ctx.command_dirty = true;
            return true;
        };
        // ── BUILD-B: explicit-target construction (diff-driven build_step → command) ──────────────
        // When a structure is configured (PHYRIAGER_BUILD_STRUCTURE) and not yet complete, build it at the
        // captured anchor. build_step diffs the schema vs the PERCEIVED localmap and returns one micro-act:
        //   Place → hold the block (0x10 + hold_item) + aim + use · Clear → aim + mine the obstruction ·
        //   Nav → walk to the cell · Activate → hold the activation item + aim + use · None → obtain the
        //   material (fed to the goal above) · Done → latch. action_value = VAL_PLACE so survival preempts.
        bool build_drove = false;
        if (build_struct && !build_complete && ctx.have_perception
                && !ctx.command.has_move && !ctx.command.attack
                && ctx.command.craft_item == 0u && ctx.command.smelt_item == 0u) {
            const sh::LocalMapPayload* lm_bu =
                (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) ? &lm_snapshot : nullptr;
            if (lm_bu) {
                if (!build_anchored) {
                    build_ax = static_cast<int>(std::floor(ctx.perception.px));
                    build_ay = static_cast<int>(std::floor(ctx.perception.py));
                    build_az = static_cast<int>(std::floor(ctx.perception.pz));
                    build_anchored = true;
                    std::fprintf(stderr, "[brain] BUILD anchor @(%d,%d,%d)\n", build_ax, build_ay, build_az);
                }
                const BuildAct ba = build_step(*lm_bu, *build_struct, build_ax, build_ay, build_az, ctx.perception);
                build_need = 0u;
                switch (ba.op) {
                    case BuildOp::Done:
                        build_complete = true;
                        std::fprintf(stderr, "[brain] BUILD complete: %s\n", ba.say);
                        break;
                    case BuildOp::None:
                        build_need = ba.block_id;   // lacks this material → the goal block obtains it next tick
                        break;
                    case BuildOp::Place:
                        ctx.command.hold_slot = 0x10u; ctx.command.hold_item = ba.block_id;
                        ctx.command.use = 1u; ctx.command.yaw = ba.yaw; ctx.command.pitch = ba.pitch;
                        ctx.action_value = arb::VAL_PLACE;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", ba.say);
                        ++ctx.command.seq; ctx.command_dirty = true; build_drove = true;
                        break;
                    case BuildOp::Clear: {
                        const double ex = ctx.perception.px, ey = ctx.perception.py + 1.6, ez = ctx.perception.pz;
                        const double ddx = (ba.cell_x + 0.5) - ex, ddy = (ba.cell_y + 0.5) - ey, ddz = (ba.cell_z + 0.5) - ez;
                        const double horiz = std::sqrt(ddx * ddx + ddz * ddz);
                        ctx.command.yaw   = static_cast<float>(std::atan2(-ddx, ddz) * 180.0 / 3.14159265358979323846);
                        ctx.command.pitch = static_cast<float>(-std::atan2(ddy, horiz) * 180.0 / 3.14159265358979323846);
                        ctx.command.attack = 1u; ctx.command.hold_slot = obtain::kHoldBestPickaxe;
                        ctx.action_value = arb::VAL_MINE;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", ba.say);
                        ++ctx.command.seq; ctx.command_dirty = true; build_drove = true;
                        break;
                    }
                    case BuildOp::Nav:
                        ctx.command.has_move = 1u;
                        ctx.command.move_x = static_cast<float>(ba.cell_x) + 0.5f;
                        ctx.command.move_z = static_cast<float>(ba.cell_z) + 0.5f;
                        ctx.command.pitch = 0.0f;
                        ctx.action_value = arb::VAL_PLACE;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", ba.say);
                        ++ctx.command.seq; ctx.command_dirty = true; build_drove = true;
                        break;
                    case BuildOp::Activate:
                        ctx.command.hold_slot = 0x10u; ctx.command.hold_item = build_struct->activate_item;
                        ctx.command.use = 1u; ctx.command.yaw = ba.yaw; ctx.command.pitch = ba.pitch;
                        ctx.action_value = arb::VAL_PLACE;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", ba.say);
                        ++ctx.command.seq; ctx.command_dirty = true; build_drove = true;
                        break;
                }
            }
        }

        if (ctx.have_perception && have_obtain_plan && !obtain_satiated && !build_drove
                && !ctx.command.has_move && !ctx.command.attack
                && ctx.command.craft_item == 0u && ctx.command.smelt_item == 0u) {
            const sh::LocalMapPayload* lm_ob =
                (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) ? &lm_snapshot : nullptr;
            const ObtainAct oa = obtain_execute(obtain_plan, ctx.perception, lm_ob, obtain_state,
                                                pickaxe_ids, n_pick);
            if (oa.has_decision && oa.want_build_up) {
                // ACCESS · the committed target is ABOVE + unreachable → BUILD up to it (pillar/stair).
                // On an honest abort (no blocks / already high enough) obtain_drove stays false → the
                // explore/recovery below backstops (never a dead stand).
                obtain_drove = run_build_to_reach(oa.build_target_y, oa.build_dir_x, oa.build_dir_z,
                                                  oa.action_value, oa.say);
            } else if (oa.has_decision && oa.want_dig_nav) {
                // descend/ascend → the dig-aware A* (walk + mine). If boxed (no path) it returns false →
                // obtain didn't drive → the explore/recovery below backstops.
                obtain_drove = run_dig_nav(oa.nav_target_y, oa.action_value, oa.say);
            } else if (oa.has_decision) {
                ctx.command.has_move = oa.has_move;
                ctx.command.attack   = oa.attack;
                ctx.command.use      = oa.use;
                if (oa.has_move) { ctx.command.move_x = oa.move_x; ctx.command.move_z = oa.move_z; }
                ctx.command.yaw   = oa.yaw;
                ctx.command.pitch = oa.pitch;
                ctx.command.jump  = (oa.jump != 0.f) ? 1u : 0u;
                if (oa.craft_item != 0u) ctx.command.craft_item = oa.craft_item;
                if (oa.smelt_item != 0u) ctx.command.smelt_item = oa.smelt_item;
                if (oa.hold_slot  != 0u) ctx.command.hold_slot  = oa.hold_slot;
                ctx.action_value = oa.action_value;
                std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", oa.say);
                ++ctx.command.seq; ctx.command_dirty = true;
                obtain_drove = true;
            }
        }

        // ── OLA-2 telemetry: "act" (craft outcome) — watch ObtainExecutor's craft-verify commitment
        // cross-tick (obtain_state is READ-only here; the verify/escalation lives in ObtainExecutor,
        // not my claim). A commit → LANDED when the result count rises within the verify window (ok=1),
        // or DEFER when the executor arms its post-timeout cooldown (ok=0) — the sterile-craft-loop the
        // operator hit now emits one honest act row per attempt instead of silent per-tick re-emits.
        if (ctx.have_perception) {
            const std::uint16_t cc = obtain_state.craft_item;
            if (tel_craft_item != 0u) {
                const std::uint32_t held = RecipePlanner::count_item(ctx.perception, tel_craft_item);
                if (held > tel_craft_have0) {
                    event_log.act(ctx.perception.game_tick, "craft", tel_craft_item, true, "landed",
                                  tel_craft_tries);
                    tel_craft_item = 0u; tel_craft_tries = 0u;
                } else if (obtain_state.craft_cool != 0u) {
                    event_log.act(ctx.perception.game_tick, "craft", tel_craft_item, false, "timeout-defer",
                                  tel_craft_tries);
                    tel_craft_item = 0u;
                } else if (cc == 0u) {
                    tel_craft_item = 0u;   // commitment cleared without a detected rise (plan moved off craft)
                }
            }
            if (tel_craft_item == 0u && cc != 0u) {   // a NEW craft commitment this cycle
                tel_craft_item  = cc;
                tel_craft_have0 = static_cast<std::uint16_t>(RecipePlanner::count_item(ctx.perception, cc));
                ++tel_craft_tries;
            }
        }

        // ── Explore / surface-return drive (deterministic locomotion backstop) ──────────────────
        // The agent only moves when something sets has_move (the LLM's move_to, or a sighted /
        // remembered resource). When it is otherwise IDLE — no move this tick, not mining, not
        // crafting, no resource to walk to — it used to stand still ("Inspecting…") even with goals
        // elsewhere. Pick a goal so the B1 nav below has something to route: underground → a far
        // seed (B1a's light-frontier / B1b recovery climb out toward daylight); on the surface → a
        // fanning explore leg. The inspect-hold + the survival reflex below still override this.
        bool det_move = false;   // a DETERMINISTIC idle-explore move this tick — exempt from the ODC's
                                 // "stop & mark" halt (that halt is for the LLM observe cadence; it must
                                 // NOT freeze the deterministic explorer, or the agent never moves).
        if (ctx.have_perception && !obtain_drove && !build_drove && !ctx.command.has_move && !ctx.command.attack
                && plan_kind != PlanKind::Craft && !ctx.has_seen_resource) {
            // ── SEENMAP P1 (S4): SCAN-BEFORE-COMMIT ────────────────────────────────────────────────
            // If local knowledge is POOR (few walkable cells in the action radius), sweep the head FIRST
            // so the localmap fills all around before committing an explore/escape leg — the freeze is a
            // FIXED yaw, so the live walkable set only ever reflects one bearing and reads degenerate.
            // The survival reflex below still preempts. While sweeping: LOOK only (has_move=0 gates the B1
            // nav out); the ~1 Hz ingest above then folds the newly-revealed geometry into the SeenMap.
            // Live walkable count in the action radius — the shared "poor knowledge / degenerate" signal
            // for BOTH the scan gate AND the dig-up broadening below. A genuine open clearing has hundreds
            // of walkable cells → high live_walk → neither the scan nor the dig-up broadening fires there
            // (that walk-count guard is what keeps the can_see_sky==0 canopy false-positive from tunnelling).
            std::uint32_t live_walk = 0u;
            if (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) {
                const int S = sh::localmap::kSide, RM = sh::localmap::kRMax;
                const int R = static_cast<int>(lm_snapshot.active_r);
                if (R > 0) {
                    const int lo = (RM - R < 0) ? 0 : RM - R, hi = (RM + R >= S) ? S - 1 : RM + R;
                    for (int ly = lo; ly <= hi; ++ly)
                        for (int lz = lo; lz <= hi; ++lz)
                            for (int lx = lo; lx <= hi; ++lx)
                                if (lm_snapshot.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx]
                                        & sh::localmap::kWalkable) ++live_walk;
                }
            }
            bool scanning = false;
            if (!drive_off(4)) {   // explore/scan drive (bit 4; manual = all off)
                if (scan_should_arm(scan_state, ctx.perception, live_walk, kSeenScanWalk))
                    scan_arm(scan_state, ctx.perception);
                if (scan_state.active) scanning = scan_step(scan_state, ctx.perception, ctx.command);
                if (scanning) {
                    det_move = true; ctx.has_explore = false;   // deliberate LOOK: exempt from the ODC halt, B1 nav gated
                    ctx.action_value = arb::VAL_EXPLORE;
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", "Scanning surroundings");
                    ++ctx.command.seq; ctx.command_dirty = true;
                }
            }
            if (!scanning && !drive_off(4)) {
            // Hazard-detour inputs (addendum: the "Routing around hazard" ↔ "Exploring for resources"
            // flap = NO commitment on the detour). The perception cortex already routes AROUND peril;
            // feed its bearing + a peril-ahead signal so this deterministic leg COMMITS to a detour and
            // holds it (dwell) instead of overwriting it with a fresh fanning leg the very next tick.
            const CortexHeading& ch = ctx.cortex_heading;
            const int explCols = sh::RawPerception::kVisCols;
            const int explMidR = sh::RawPerception::kVisRows / 2, explMidC = explCols / 2;
            const float aheadDist = ctx.perception.vision[explMidR * explCols + explMidC].dist;
            const bool peril_ahead = (aheadDist < 4.0f) || ch.boxed_in;
            const ExploreGoal eg = explore_decide(ctx.perception, explore_state,
                                                  ch.dir_x, ch.dir_z, peril_ahead);
            if (eg.has) {
                // Surface-return from UNDERGROUND must ACTUALLY ascend — route it through the dig-aware
                // A* (walk + mine a stairway up). Without it the agent just walks into the ceiling.
                // BUT gate the dig-up on ACTUAL enclosure: can_see_sky==0 under a forest canopy is a FALSE
                // "underground" signal — in an OPEN clearing the agent has walkable ground on every side and
                // must NOT tunnel up (that froze it forever in a "Digging a stairway up" loop, atk=0, never
                // working — the same can_see_sky canopy hijack the UNBLOCK drive had). Same honest localmap
                // enclosure gate; when NOT enclosed, fall through to a normal surface explore leg (walk).
                bool surface_enclosed = false;
                if (eg.surface_return && ctx.perception.vitals.can_see_sky == 0
                        && localmap_open && localmap_r.try_read_consistent(&lm_snapshot))
                    surface_enclosed = lmwire::agent_enclosed(lm_snapshot, ctx.perception);
                // SEENMAP P1: agent_enclosed() FALSE-NEGATIVES on a tiny dead pocket (a couple of walkable
                // cells count as "a cardinal exit" though they lead nowhere → walk-in-place forever). A
                // degenerate walkable set (live_walk < kSeenScanWalk) is the more honest "boxed" signal —
                // and it is guarded by the same walk-count that keeps an OPEN canopy clearing (high
                // live_walk) from ever tunnelling. Either signal → dig a stairway up toward the surface
                // (the proven run_dig_nav path: pick tier + aim + reveal-look), which the union/frontier
                // walk fallbacks cannot do (they route toward the goal through STONE and clamp in place).
                const bool poor_knowledge = (live_walk < kSeenScanWalk);
                if (eg.surface_return && ctx.perception.vitals.can_see_sky == 0 && (surface_enclosed || poor_knowledge)
                        && run_dig_nav(static_cast<std::int32_t>(ctx.perception.py) + 64,
                                       arb::VAL_EXPLORE, "Digging a stairway up")) {
                    det_move = true; obtain_drove = true;   // the dig-nav drives + gates B1 nav below
                    ctx.has_explore = false;
                } else {
                    ctx.command.move_x = eg.x; ctx.command.move_z = eg.z;
                    ctx.command.has_move = 1u; det_move = true;
                    ctx.command.pitch = 0.0f;   // look AHEAD (level) → the FOV fan fills the localmap forward
                    ctx.has_explore = true; ctx.explore_x = eg.x; ctx.explore_z = eg.z;
                    ctx.action_value   = arb::VAL_EXPLORE;
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s",
                                  (eg.surface_return && surface_enclosed) ? "Heading back to the surface"
                                  : eg.detour                             ? "Routing around hazard"
                                  : eg.frontier                           ? "Exploring toward the frontier"
                                                                          : "Exploring for resources");
                    ++ctx.command.seq;
                    ctx.command_dirty = true;
                }
            }
            }  // if (!scanning) — SEENMAP P1 scan-before-commit gate
        }

        // ── Foundation B1: intelligent locomotion (the supervisor seam) ─────────────────────────
        // When the agent is MOVING toward a goal (has_move) and the honest localmap is live, replace
        // the straight-line move with an A* path over the localmap (B1a) — or, if there is NO path, a
        // recovery maneuver (B1b: staircase/pillar/bridge/dig/re-route). This RETIRES the old blind spin
        // (now gone from ReflexHolon). The planner's in-place action (craft/mine → has_move==0) is left
        // untouched, and the survival reflex below still vetoes on hazards. Falls back to the planner's
        // move when the localmap isn't live. Honest: paths only over perceived walkable cells.
        const bool digging_up = (ctx.command.attack != 0u && ctx.command.pitch < -30.0f);
        if (ctx.have_perception && !obtain_drove && !digging_up && ctx.command.has_move && localmap_open
                && localmap_r.try_read_consistent(&lm_snapshot)) {
            const float gx = ctx.command.move_x, gz = ctx.command.move_z;   // the planner's nav target
            // ── PF0.2 (PATHFINDING_MASTER_PLAN): the SeenMap union is FIRST-CLASS. Synthesized EVERY
            // tick — measured before promotion (voyager_seenmap_test T12: 160.3/160.4 µs/call across
            // two independent runs, 21,608 cells filled — noise against the 50 ms tick). The union is
            // live-pisa-memoria: non-stale remembered terrain fills ONLY live-UNKNOWN cells, so the
            // primary A* plans over strictly MORE truth; filled==0 → live payload, byte-identical to
            // the old path. The old degenerate-only trigger is retired — planning through memory every
            // tick is the PF1 NavProgram's substrate arriving early. A memory lie (world changed inside
            // the staleness horizon) is caught by TOUCH-NAV + re-observation, the primitive form of
            // PF1's two-tier trust.
            const std::size_t u_filled = seen_map.synthesize(lm_snapshot, seen_synth);
            const bool nav_used_union = (u_filled > 0u);
            const sh::LocalMapPayload& nav_map = nav_used_union ? seen_synth : lm_snapshot;
            NavResult nr = local_nav(nav_map,
                                     ctx.perception.px, ctx.perception.py, ctx.perception.pz,
                                     gx, ctx.perception.py, gz, nav_arena);
            {
                // nav_walk: the LIVE walkable census — kept, it is the node-cap measurement PF0.1
                // requires before widening R to 24, now surfaced in the union log line.
                std::uint32_t nav_walk = 0u;
                const int S = sh::localmap::kSide, RM = sh::localmap::kRMax;
                const int R = static_cast<int>(lm_snapshot.active_r);
                if (R > 0) {
                    const int lo = (RM - R < 0) ? 0 : RM - R, hi = (RM + R >= S) ? S - 1 : RM + R;
                    for (int ly = lo; ly <= hi; ++ly)
                        for (int lz = lo; lz <= hi; ++lz)
                            for (int lx = lo; lx <= hi; ++lx)
                                if (lm_snapshot.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx]
                                        & sh::localmap::kWalkable) ++nav_walk;
                }
                if (nav_used_union) {
                    static std::uint64_t s_last_union_log = 0u;
                    if (ctx.perception.game_tick - s_last_union_log >= 100u) {   // ~5 s cadence (fires often now)
                        std::fprintf(stderr, "[brain] SEENMAP union first-class: +%zu remembered cells "
                                     "(live walkable %u, R=%d, %zu seen total)\n", u_filled,
                                     static_cast<unsigned>(nav_walk), R, seen_map.seen_cells_fast());
                        s_last_union_log = ctx.perception.game_tick;
                    }
                }
            }
            // ── OLA-2 telemetry: "nav" — A* nav health at the B1 explore seam. Emit on a class change
            // (has_path / obstruction / dig_step) or ~1 Hz. pl = has_path?1:0 — the local_nav seam yields
            // a SINGLE next-step lookahead (no full path length), so pl is the lookahead depth: 1 while a
            // step exists (the degenerate walk-in-place the operator saw reads pl=1, ok=1, pos frozen —
            // cross-reference cmd.yvar/pd), 0 when boxed. Documented honest limitation.
            {
                const int nok = nr.has_path ? 1 : 0, nobs = static_cast<int>(nr.obstruction),
                          ndig = nr.dig_step ? 1 : 0;
                const std::uint64_t nt = ctx.perception.game_tick;
                if (nok != tel_nav_ok || nobs != tel_nav_obs || ndig != tel_nav_dig
                        || nt - tel_nav_tick >= 20u) {
                    event_log.nav(nt, nr.has_path ? 1u : 0u, static_cast<std::uint32_t>(nr.obstruction),
                                  nr.dig_step, nr.has_path);
                    tel_nav_ok = nok; tel_nav_obs = nobs; tel_nav_dig = ndig; tel_nav_tick = nt;
                }
            }
            if (nr.has_path) {
                follow_step(nr, ctx.command);
                ctx.command.jump = (nr.step_y > ctx.perception.py + 0.4f) ? 1u : 0u;  // B1a flag: world-y compare
                ctx.nav_verified = true;
            } else {
                const Maneuver rm_diag = recovery_tick(nr, ctx.perception, lm_snapshot, rstate, ctx.command);
                // ── OLA-2 telemetry: "recov" — a recovery maneuver ran. Emit on a maneuver OR escalation
                // change (the escalation edges are what the post-mortem cares about, never the steady
                // state). REPLACES the old per-40-tick B1-RECOVERY-DIAG printf (removed). man = the
                // controlled maneuver name; esc = the escalation level; ok = the maneuver actually drove
                // a command this tick (verified by state, not assumed).
                const std::uint8_t rm_id = static_cast<std::uint8_t>(rm_diag);
                if (rm_id != tel_recov_man || rstate.escalation != tel_recov_esc) {
                    const bool rok = (ctx.command.has_move != 0u) || (ctx.command.attack != 0u)
                                  || (ctx.command.use != 0u) || (ctx.command.jump != 0u);
                    event_log.recov(ctx.perception.game_tick, maneuver_name(rm_diag),
                                    static_cast<std::uint32_t>(rstate.escalation), rok);
                    tel_recov_man = rm_id; tel_recov_esc = rstate.escalation;
                }
                if (rstate.abandon) {   // cannot reach this goal → forget it so the planner re-plans
                    landmarks.mark_consumed(rstate.abandon_x, rstate.abandon_y, rstate.abandon_z,
                                            LmKind::DeferredOre);
                    ctx.has_seen_resource = false; ctx.has_explore = false;
                }
            }
        }

        // FR-PHYRIAGER-1/9: Verifier holon — copy the action's declared expectation from the
        // seam into the blackboard, then evaluate against honest perception. For break/gather
        // actions (InvCategoryDelta during a gather phase) build the OUTCOME-AWARE context from
        // the PUBLIC drop tables: it knows the fall+pickup window, the pickaxe gate for stone/
        // ore, and that probabilistic drops do not fail on a single dropless attempt.
        bb.expectation = ctx.want;                           // planner declared it via the seam
        if (ctx.have_perception) {
            OutcomeContext octx{};
            if (bb.expectation.kind == ExpectKind::InvCategoryDelta && ctx.gather_block_cat != 0u) {
                octx.enabled = true;
                octx.expect  = drops.expected_drops(ctx.gather_block_cat,
                                                    ctx.perception.vitals.caps);
                // FR-PHYRIAGER-10: refine the tool gate with FINE identity. When the chop-aim is
                // striking a known block whose proper tool is a pickaxe, the harvest gate is a
                // pickaxe regardless of the coarse cat (e.g. a discerned ore the coarse map may
                // not flag). The caps bitmask has no tier bit, so we gate on PICKAXE possession;
                // the exact tier (iron/diamond) is surfaced to the planner via the digest, not
                // the binary gate. VerifierHolon is untouched — we only fill octx.expect.
                if (ctx.aim_block_id != 0u) {
                    const BlockProps bp = block_table.block_props(ctx.aim_block_id);
                    if (bp.valid && bp.mine == MineTool::Pickaxe) {
                        octx.expect.needs_tool = true;
                        octx.expect.tool_cap   = shm::caps::PICKAXE;
                        octx.expect.has_tool   =
                            (ctx.perception.vitals.caps & shm::caps::PICKAXE) != 0;
                        octx.expect.expects_item = octx.expect.has_tool && octx.expect.base_chance > 0.0f;
                    }
                }
                // Honest collection window: an ent::ITEM the agent SEES within walking range
                // (it can navigate onto it — the drop-collect path already does). Only what we
                // perceive — no teleport, no reading items we cannot see.
                using RP = shm::RawPerception;
                const int ec = ctx.perception.entity_count > RP::kMaxEnt
                             ? RP::kMaxEnt : static_cast<int>(ctx.perception.entity_count);
                for (int i = 0; i < ec; ++i) {
                    const auto& e = ctx.perception.entities[i];
                    if (e.cat != static_cast<std::uint8_t>(sh::ent::ITEM)) continue;
                    if (e.dx * e.dx + e.dz * e.dz < 64.0f) { octx.item_seen_nearby = true; break; }
                }
            }
            verify_tick(ctx.perception, bb, vrf, octx.enabled ? &octx : nullptr);
        }
        if (bb.verdict == Verdict::Fail) {
            // The action produced no outcome. A single Fail is often EXECUTION-side (the input
            // press-edge bug; a swing a hair off target) — wiping the navigation memory on the
            // first Fail made the agent forget the perfectly-good target it was standing at and
            // wander off (operator-observed "se distrae"). RETRY the SAME target for up to
            // kVerifierFailRetries consecutive Fails (each Fail = a full elapsed verify window,
            // an edge — VerifierHolon re-arms after emitting it); only a spent streak drops the
            // memory for a re-scan. Any Success resets the streak.
            ++vfail_streak;
            if (vfail_streak > kVerifierFailRetries) {
                ctx.has_seen_resource = false;
                ctx.has_explore       = false;
                vfail_streak          = 0u;
                std::fprintf(stderr, "[brain] VERIFIER Fail: %s — re-acquiring (retries spent)\n",
                             bb.last_outcome);
            } else {
                std::fprintf(stderr, "[brain] VERIFIER Fail: %s — retrying same target (%u/%u)\n",
                             bb.last_outcome, static_cast<unsigned>(vfail_streak),
                             static_cast<unsigned>(kVerifierFailRetries));
            }
        } else if (bb.verdict == Verdict::Success) {
            vfail_streak = 0u;
        }
        // ── OLA-2 telemetry: "act" (Verifier outcome vs expectation) — the general action-result signal
        // the Verifier holon already computes. Emit on the Success/Fail EDGE (verify_tick re-arms to
        // Pending between windows, so each verdict is a transition). verb = the action class being
        // verified; item = the obtain sub-target; why = the honest outcome text; tries = the retry streak.
        {
            const int vd = static_cast<int>(bb.verdict);
            if ((bb.verdict == Verdict::Success || bb.verdict == Verdict::Fail) && vd != tel_verdict_last) {
                event_log.act(ctx.perception.game_tick,
                              (ctx.gather_block_cat != 0u) ? "gather" : "verify",
                              have_obtain_plan ? obtain_plan.want_item_id : 0u,
                              bb.verdict == Verdict::Success, bb.last_outcome,
                              static_cast<std::uint32_t>(vfail_streak));
            }
            tel_verdict_last = vd;
        }
        // Principle 8b: announce the verdict the tick it transitions from Pending (one-shot).
        if (narrate_verdict(ctx.command.say, sizeof(ctx.command.say),
                             bb.verdict, bb.last_outcome)) {
            ++ctx.command.seq;
            ctx.command_dirty = true;
        }

        // Weighted arbitration: the Reflex overrides the planner ONLY when its threat urgency
        // outweighs the VALUE of what the planner is doing (arb::*). So the agent endures a
        // safe nuisance to finish something worthwhile (chop a tree → it stops being killed
        // mid-chop), but always drops everything to flee real danger (drowning, lava, low HP).
        const bool reflex_overriding = bb.has_override && bb.threat_urgency > ctx.action_value && !dead && !drive_off(0);
        if (reflex_overriding) {
            ctx.command.move_x = bb.override_x;
            ctx.command.move_z = bb.override_z;
            ctx.command.use    = 0u;
            if (bb.override_dig) {
                // Dig out: MINE the breakable block we're wedged against — push forward + hold
                // attack + hop, sweeping the pitch up/level so we also clear a canopy leaf above.
                ctx.command.has_move = 1u;     // keep pushing so we step through once it breaks
                ctx.command.attack   = 1u;
                ctx.command.jump     = 1u;
                const double ddx = bb.override_x - ctx.perception.px;
                const double ddz = bb.override_z - ctx.perception.pz;
                ctx.command.yaw   = static_cast<float>(std::atan2(-ddx, ddz) * 180.0 / 3.14159265358979323846);
                ctx.command.pitch = ((loop_n / 8) % 2 == 0) ? -35.0f : 5.0f;   // sweep above ↔ ahead
                std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Stuck — digging out");
            } else {
                ctx.command.has_move = 1u;
                ctx.command.attack   = 0u;
                ctx.command.jump     = 1u;     // swim up / hop out
                if (bb.threat == Threat::Drowning)
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Out of air — surfacing!");
                else
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Stuck — escaping (%s)",
                                  threat_name(bb.threat));
            }
            ++ctx.command.seq;
            ctx.command_dirty    = true;
        }
        if (reflex_overriding != reflex_engaged) {
            reflex_engaged = reflex_overriding;
            if (reflex_engaged) ctx.has_explore = false;   // drop the blocked explore leg → re-route
            std::fprintf(stderr, "[brain] REFLEX %s (threat=%s urg=%.0f vs action=%.0f)\n",
                         reflex_engaged ? "ENGAGED — overriding planner" : "stood down (action outweighs)",
                         threat_name(bb.threat), static_cast<double>(bb.threat_urgency),
                         static_cast<double>(ctx.action_value));
        }

        // ── SURVIVAL arbiter (HARD mode): Vitals + Combat ───────────────────────────────────────
        // Mirrors the reflex arbiter above. The survival modules return an act + an urgency on the
        // arb::URG_* scale (read ONLY the agent's HUD + SEEN entities + HEARD sounds — honest). The
        // higher of the two OVERRIDES the planner when it outranks BOTH the current action value and
        // the reflex threat — so drowning still wins (95), but a creeper (90) beats mining (50) and
        // hunger (25) yields to it. Runs only when the reflex did not already take the wheel.
        bool survival_overriding = false;
        bool melee_struck = false;   // OLA-2 combat("melee"): did a combat Fight command a strike this tick?
        if (ctx.have_perception && !reflex_overriding && !dead && !drive_off(0)) {   // survival drive (bit 0)
            const VitalsDecision vd = survival_vitals_decide(ctx.perception, vitals_state);
            const CombatDecision cd = combat_decide(ctx.perception, combat_state);
            const bool  vitals_win = (vd.act != VitalsAct::None) && (vd.urgency >= cd.urgency);
            // SeekFood (hungry, no food in hotbar) carries NO command target — it must NOT win the
            // override (it would walk toward 0,0). Exclude it; the explore/planner finds food instead.
            const bool  has_act    = vitals_win ? (vd.act != VitalsAct::SeekFood) : (cd.act != CombatAct::None);
            const float surv_urg   = vitals_win ? vd.urgency : cd.urgency;
            if (has_act && surv_urg > ctx.action_value && surv_urg > bb.threat_urgency) {
                survival_overriding = true;
                ctx.command.attack = 0u; ctx.command.use = 0u; ctx.command.jump = 0u;
                if (vitals_win) {
                    if (vd.act == VitalsAct::Eat && vd.food_slot != 0xFFu) {
                        ctx.command.has_move  = 0u; ctx.command.walk = 0u;
                        ctx.command.hold_slot = static_cast<std::uint8_t>(0x80u | (vd.food_slot & 0x0F));
                        ctx.command.use       = 1u;   // hold "use" → eat the held food
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Eating — hungry");
                    } else {   // FleeTo (low-health / fire); SeekFood carries no command override
                        ctx.command.has_move = 1u; ctx.command.move_x = vd.tx; ctx.command.move_z = vd.tz;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s",
                            vd.threat == Threat::Lava ? "Escaping the fire!" : "Low health — retreating");
                    }
                } else {       // Combat: face + (Fight) close & strike, or (Flee/Backoff) move to safety
                    ctx.command.yaw      = cd.face_yaw;
                    ctx.command.has_move = 1u; ctx.command.move_x = cd.tx; ctx.command.move_z = cd.tz;
                    if (cd.act == CombatAct::Fight) {
                        if (cd.weapon_slot != 0xFFu)
                            ctx.command.hold_slot = static_cast<std::uint8_t>(0x80u | (cd.weapon_slot & 0x0F));
                        ctx.command.attack = cd.want_attack ? 1u : 0u;
                        // OLA-2 telemetry: "melee" — the combat drive commanded a strike. tgt = 0
                        // (RawPerception::Ent has no stable entity id — documented gap); amt = 0 (damage
                        // dealt is not perceivable). Rising-edge below so a sustained fight emits once.
                        melee_struck = (ctx.command.attack != 0u);
                        if (melee_struck && !tel_melee_active)
                            event_log.combat(ctx.perception.game_tick, "melee", 0u, 0u, 0.0f);
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Fighting a %s",
                                      threat_name(cd.threat));
                    } else {
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s",
                            cd.threat == Threat::Creeper ? "Backing off — creeper!" : "Fleeing a threat");
                    }
                }
                ctx.command.inspect = 0u;                       // life > inspection
                bb.threat         = vitals_win ? vd.threat : cd.threat;
                bb.threat_urgency = surv_urg;
                ++ctx.command.seq;
                ctx.command_dirty = true;
                std::fprintf(stderr, "[brain] SURVIVAL override: %s (urg=%.0f vs action=%.0f)\n",
                             ctx.command.say, static_cast<double>(surv_urg),
                             static_cast<double>(ctx.action_value));
            }
        }
        tel_melee_active = melee_struck;   // OLA-2: clear the melee latch when no strike was commanded

        // ── SURVIVAL · Shelter: a night-defence override BELOW combat (only when survival did not
        //    already take the wheel). Night + exposed + no bed + a placeable block → wall up / dig in.
        if (!survival_overriding && ctx.have_perception && !reflex_overriding && !dead && !drive_off(1)) {
            const sh::LocalMapPayload* lm_s =
                (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) ? &lm_snapshot : nullptr;
            const ShelterDecision sd = shelter_decide(ctx.perception, lm_s, shelter_state);
            if (sd.act != ShelterAct::None && sd.urgency > ctx.action_value && sd.urgency > bb.threat_urgency) {
                survival_overriding = true;
                ctx.command.has_move = 0u; ctx.command.walk = 0u; ctx.command.attack = 0u;
                ctx.command.use = 0u; ctx.command.jump = 0u;
                ctx.command.yaw = static_cast<float>(std::atan2(-static_cast<double>(sd.dir_x),
                                    static_cast<double>(sd.dir_z)) * 180.0 / 3.14159265358979323846);
                ctx.command.pitch = 0.0f;
                if (sd.act == ShelterAct::WallUp && sd.block_slot != 0xFFu) {
                    ctx.command.hold_slot = static_cast<std::uint8_t>(0x80u | (sd.block_slot & 0x0F));
                    ctx.command.use = 1u;                       // place a block in the facing direction
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Walling up for the night");
                } else {                                        // DigIn — carve into the wall, seal over ticks
                    ctx.command.attack = 1u;
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Digging in for the night");
                }
                ctx.command.inspect = 0u;
                bb.threat_urgency = sd.urgency;
                ++ctx.command.seq; ctx.command_dirty = true;
                std::fprintf(stderr, "[brain] SHELTER override: %s (urg=%.0f vs action=%.0f)\n",
                             ctx.command.say, static_cast<double>(sd.urgency),
                             static_cast<double>(ctx.action_value));
            }
        }

        // ── SURVIVAL · Homeostat: the additional DRIVES (Light/Air/Footing/Exit/Rest) ─────────────
        // Each is a sensor→urgency instinct; the highest unmet urgency above the current action value
        // (and the reflex threat) takes the wheel — the agent LIGHTS UP before mining when blind,
        // surfaces before drowning, backs off a deadly edge, digs an exit when trapped, sleeps with a
        // bed. Runs below the acute Vitals/Combat/Shelter above; still preempts the obtain/explore work.
        // INSTRUMENTAL ESCALATION: the progress watchdog tracks goal-stall EVERY tick (computed here so it
        // sees this tick's intent + drivers). intent = the agent is trying to make goal progress; target_y
        // = the obtain step's descend target; goal = the sub-target item + its current count. The escalated
        // urgency feeds the homeostat below as the UNBLOCK drive (which==7).
        StuckSignal stuck{};
        if (ctx.have_perception) {
            const std::int32_t  wd_target_y = (have_obtain_plan && obtain_plan.locate_y != 0)
                                              ? obtain_plan.locate_y : INT32_MIN;
            const std::uint16_t wd_goal  = have_obtain_plan ? obtain_plan.want_item_id : 0u;
            const std::uint32_t wd_count = wd_goal ? RecipePlanner::count_item(ctx.perception, wd_goal) : 0u;
            const bool          wd_intent = have_obtain_plan || obtain_drove || det_move || build_drove;
            // WD-B (resolutor-8): the commanded-move signal — a move ordered while the position
            // freezes is a stall the intent-proxy cannot see (the quarry-pit blind spot).
            const bool wd_move_cmd = (ctx.command.has_move != 0u) || (ctx.command.walk != 0u);
            stuck = watchdog_update(ctx.perception, wd_target_y, wd_goal, wd_count, wd_intent,
                                    watchdog_state, wd_move_cmd);
            // ── P4 telemetry: the StuckSignal was COMPUTED-AND-DISCARDED before P4 (front-8 audit).
            // Emit only on a level/reason CHANGE (not every tick) — the escalation edges are what the
            // post-mortem / lessons care about, never the steady state.
            const std::uint8_t sreason = static_cast<std::uint8_t>(stuck.reason);
            if (stuck.level != tel_stuck_level || sreason != tel_stuck_reason) {
                event_log.stuck(ctx.perception.game_tick, stuck.level,
                                (sreason < 7u) ? kStallName[sreason] : "None", stuck.escalated_urg);
                tel_stuck_level  = stuck.level;
                tel_stuck_reason = sreason;
            }
        }

        if (!survival_overriding && ctx.have_perception && !reflex_overriding) {
            const sh::LocalMapPayload* lm_d =
                (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) ? &lm_snapshot : nullptr;
            const LightDecision   ld = vision_light_decide(ctx.perception, lm_d, light_state);
            const AirDecision     ad = air_decide(ctx.perception);
            const FootingDecision fd = footing_decide(ctx.perception, lm_d);
            const ExitDecision    ed = exit_decide(ctx.perception, lm_d, exit_state);
            // rest: a known bed within reach → the rest drive may Sleep (use). When the bed is FAR, the
            // night/low-HP landmark recall in the goal block (≤192 blocks) already walks the agent toward
            // it; here we only signal bedKnown once it is close enough that `use` actually beds down.
            float bed_rx = 0.f, bed_rz = 0.f;
            const bool bed_near = lmwire::recall(landmarks, LmKind::Bed, ctx.perception, 3.0f, 0u, 255u, bed_rx, bed_rz);
            const RestDecision    rd = rest_decide(ctx.perception, /*bedKnown=*/bed_near);   // place-book bed (close)
            // INV-B LOAD instinct: inventory full (≤3 free slots) + something droppable → free a slot so
            // loot/ores can be picked up. Below mining work value; the self-limit above stops the agent
            // mining a satiated common in the first place, so this fires for genuine overflow, not churn.
            const bool load_due = inv_rank.capacity_tight && inv_rank.n_discard > 0u;
            float best = ctx.action_value > bb.threat_urgency ? ctx.action_value : bb.threat_urgency;
            int which = 0;   // 1=air 2=footing 3=light 4=exit 5=rest 6=load 7=unblock
            if (ad.urgency > best) { best = ad.urgency; which = 1; }
            if (fd.urgency > best) { best = fd.urgency; which = 2; }
            if (ld.urgency > best) { best = ld.urgency; which = 3; }
            if (ed.urgency > best) { best = ed.urgency; which = 4; }
            if (rd.urgency > best) { best = rd.urgency; which = 5; }
            if (load_due && arb::URG_LOAD > best) { best = arb::URG_LOAD; which = 6; }
            // INSTRUMENTAL: the escalating unblock supersedes the goal + soft survival once the stall is
            // severe enough (L2=46 > EXIT=45 > SHELTER=40; L4=70). At L1 (34) EXIT/SHELTER still win — the
            // conservative ascend gets a chance before the committed mine-out takes over.
            // UNBLOCK only makes sense when ENCLOSED/underground — "mine out toward the light / dig a
            // staircase" is a dig-out behaviour. On the surface (can_see_sky=1) a stalled gather/explore
            // goal must NOT escalate the dig-unblock above SHELTER — that was blocking the agent from
            // sheltering at night on HARD. Surface stalls are for explore/shelter/combat.
            // BUT can_see_sky==0 ALONE is a FALSE enclosure signal under a forest canopy: in an OPEN
            // clearing at night can_see_sky==0 while the agent has walkable ground on every side, and the
            // sky-only gate made a stalled Gather believe it was buried and "mine out toward the light"
            // forever (the drive-hijack fixed here). Require ACTUAL enclosure from the honest localmap —
            // no walkable horizontal exit — AND-ed with the sky gate (strictly more restrictive: only
            // removes false firing, never adds it; the surface-shelter protection above is preserved).
            // No localmap → fall back to the sky gate (conservative; a reveal-sweep discloses the shell).
            // ESCAPE-TRAP fix (R3): gate the dig-out on the honest localmap GEOMETRY, NOT the sky.
            // agent_enclosed already returns false the instant ANY cardinal is a walkable step-out
            // (so it never false-fires in an open clearing — the canopy hijack the sky-AND was added
            // for), while ALSO firing for a destapado-but-laterally-boxed shaft (can_see_sky==1, no
            // walkable exit, goal above) that the old `can_see_sky==0 &&` made unreachable — the
            // agent walked-in-place forever. So geometry alone is strictly the correct, honest gate;
            // the sky proxy remains ONLY as the conservative fallback when the localmap is unavailable.
            const bool escape_boxed = (lm_d != nullptr)
                ? lmwire::agent_enclosed(*lm_d, ctx.perception)
                : (ctx.perception.vitals.can_see_sky == 0);
            // TOUCH-NAV un-mask: agent_enclosed() reads "not boxed" the instant ANY cardinal is a
            // PERCEIVED-walkable cell — but the live pocket's phantom walkable cell (physics refused
            // it) makes that read a LIE, so the escalation was computed-and-discarded forever. A
            // commanded move that produced ZERO real displacement (WD-B MoveIneffective / WD-C
            // NoDisplacement) is first-hand proof of enclosure-in-effect, MORE honest than the
            // perception-derived gate → let it drive UNBLOCK even when agent_enclosed() says "open".
            // Requires a COMMANDED move with no displacement (not a mere goal-NoMove), so it never
            // fires on a legit idle pause; combined with the learned-block above, the re-plan then
            // emits a DIG (mine out) instead of the phantom walk, breaking the escalate→fall cycle.
            const bool honest_frozen = (stuck.reason == StallReason::NoDisplacement)
                                    || (stuck.reason == StallReason::MoveIneffective);
            if (stuck.level > 0u && (escape_boxed || honest_frozen)
                    && stuck.escalated_urg > best) { best = stuck.escalated_urg; which = 7; }
            if (which != 0 && !dead && !drive_off(2)) {   // homeostat drives (bit 2)
                survival_overriding = true;
                ctx.command.has_move = 0u; ctx.command.walk = 0u; ctx.command.attack = 0u;
                ctx.command.use = 0u; ctx.command.jump = 0u; ctx.command.inspect = 0u;
                if (which == 3) {                                   // LIGHT — the keystone
                    if (drive_off(3)) {                             // light drive toggled OFF (bit 3):
                        survival_overriding = false;                // the noisy Seeking-light stands down
                    } else if (ld.act == LightAct::PlaceTorch) {
                        ctx.command.hold_slot = ld.torch_slot; ctx.command.use = 1u;
                        ctx.command.yaw = ld.yaw; ctx.command.pitch = ld.pitch;
                        light_state.last_torch_x = ld.cx; light_state.last_torch_z = ld.cz; light_state.has_last = true;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Placing a torch to see");
                    } else if (ld.act == LightAct::SeekLight) {
                        ctx.command.has_move = 1u;
                        ctx.command.move_x = static_cast<float>(ld.cx); ctx.command.move_z = static_cast<float>(ld.cz);
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Seeking light");
                    } else {
                        survival_overriding = false;   // dark but NO torch → defer to the obtain (craft torches)
                    }
                } else if (which == 1) {                            // AIR → surface
                    ctx.command.has_move = 1u; ctx.command.jump = 1u;
                    ctx.command.move_x = ctx.perception.px + ad.dir_x * 4.0f;
                    ctx.command.move_z = ctx.perception.pz + ad.dir_z * 4.0f;
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Surfacing for air!");
                } else if (which == 2) {                            // FOOTING → back off the edge
                    ctx.command.has_move = 1u;
                    ctx.command.move_x = ctx.perception.px + fd.dir_x * 2.0f;
                    ctx.command.move_z = ctx.perception.pz + fd.dir_z * 2.0f;
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Edge — backing off");
                } else if (which == 4) {                            // EXIT → dig a stairway up (dig-nav)
                    survival_overriding = run_dig_nav(static_cast<std::int32_t>(ctx.perception.py) + 64,
                                                      arb::URG_EXIT, "Digging an exit up");
                } else if (which == 5) {                            // REST → sleep (use a bed)
                    ctx.command.use = 1u;
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Sleeping for the night");
                } else if (which == 6) {                            // LOAD → drop the lowest-utility stack
                    ctx.command.drop_item = inv_rank.discard[0];     // mod dropStack (de-duped by seq); stand still
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say),
                                  "Inventory full — dropping excess (item %u)",
                                  static_cast<unsigned>(inv_rank.discard[0]));
                } else if (which == 7) {                            // UNBLOCK — escalating instrumental
                    // Stuck on the goal → reveal, then COMMIT to mine out toward the brightest perceived
                    // openness (MC is manipulable). L1: sweep the gaze to disclose the way out. L≥2: dig it.
                    if (stuck.level <= 1u || lm_d == nullptr) {
                        ctx.command.yaw   = ctx.perception.yaw + 45.0f;   // reveal-sweep (fill the localmap)
                        // ESCAPE-TRAP (R3b): open above → tilt UP so the L1 sweep discloses the
                        // vertical shaft before L≥2 digs it (a flat sweep only reveals horizontally).
                        ctx.command.pitch = (ctx.perception.vitals.can_see_sky != 0) ? -40.0f : 0.0f;
                        std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Stuck — looking for a way out");
                    } else {
                        local_nav_set_pick_tier(lmwire::best_pickaxe_tier(ctx.perception, pickaxe_ids,
                                                                          lmwire::kPickaxeTier, n_pick));
                        // GOAL-DIRECTIONAL: if the goal is to DESCEND (obtain target below the agent), push a
                        // micro-step toward it — do NOT mine UP toward the light against a descent (that was
                        // the descend-vs-light conflict). Only fall back to the light-escape when there is no
                        // downward goal (genuinely lost / the way out is up).
                        const bool descend_goal = have_obtain_plan && obtain_plan.locate_y != 0
                            && obtain_plan.locate_y < static_cast<std::int32_t>(ctx.perception.py);
                        NavResult nr;
                        if (descend_goal) {
                            const double yr  = static_cast<double>(ctx.perception.yaw) * 3.14159265358979323846 / 180.0;
                            const float  fdx = static_cast<float>(-std::sin(yr)), fdz = static_cast<float>(std::cos(yr));
                            nr = local_nav_micro(*lm_d, ctx.perception.px, ctx.perception.py, ctx.perception.pz,
                                                 ctx.perception.px + fdx * 6.0f, static_cast<float>(obtain_plan.locate_y),
                                                 ctx.perception.pz + fdz * 6.0f, nav_arena);
                        } else if (ctx.perception.vitals.can_see_sky != 0) {
                            // ESCAPE-TRAP (R3b): boxed with no downward goal but OPEN ABOVE → the way
                            // out is UP. Route the dig-aware micro-nav toward a far target overhead so
                            // it carves a staircase to the surface (the destapado-shaft escape that
                            // local_nav_escape — biased to the brightest HORIZONTAL opening — missed).
                            const double yr  = static_cast<double>(ctx.perception.yaw) * 3.14159265358979323846 / 180.0;
                            const float  fdx = static_cast<float>(-std::sin(yr)), fdz = static_cast<float>(std::cos(yr));
                            nr = local_nav_micro(*lm_d, ctx.perception.px, ctx.perception.py, ctx.perception.pz,
                                                 ctx.perception.px + fdx * 6.0f,
                                                 static_cast<float>(ctx.perception.py) + 64.0f,
                                                 ctx.perception.pz + fdz * 6.0f, nav_arena);
                        } else {
                            nr = local_nav_escape(*lm_d, ctx.perception.px, ctx.perception.py,
                                                  ctx.perception.pz, nav_arena);
                        }
                        if (nr.has_path) {
                            follow_step(nr, ctx.command);             // dig_step → attack/hold=0x40; else walk
                            // PF0.3: world-y jump override (see the B1 main site) — the second
                            // uncorrected call site of follow_step's absolute-step_y jump bug.
                            if (!nr.dig_step) ctx.command.jump = (nr.step_y > ctx.perception.py + 0.4f) ? 1u : 0u;
                            if (ctx.command.attack && ctx.command.has_move == 0u) {
                                const double ex = ctx.perception.px, ey = ctx.perception.py + 1.6, ez = ctx.perception.pz;
                                // AIM FIX (2026-08-08): aim the block CENTER (see the B1 site).
                                const double ddx = nr.step_x - ex, ddy = (nr.step_y + 0.5) - ey, ddz = nr.step_z - ez;
                                const double horiz = std::sqrt(ddx * ddx + ddz * ddz);
                                ctx.command.yaw   = static_cast<float>(std::atan2(-ddx, ddz) * 180.0 / 3.14159265358979323846);
                                ctx.command.pitch = static_cast<float>(-std::atan2(ddy, horiz) * 180.0 / 3.14159265358979323846);
                            }
                            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "%s", descend_goal
                                          ? "Boxed in — pushing down toward the goal" : "Boxed in — mining out toward the light");
                        } else {
                            ctx.command.yaw   = ctx.perception.yaw + 45.0f;   // no perceived escape → keep revealing
                            // ESCAPE-TRAP (R3b): open above (destapado box) → tilt the gaze UP to
                            // disclose the vertical shaft; a flat horizontal sweep never reveals the
                            // way out of a shaft, which kept the agent "looking for an opening" forever.
                            ctx.command.pitch = (ctx.perception.vitals.can_see_sky != 0) ? -40.0f : 0.0f;
                            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "Boxed in — looking for an opening");
                            // DIAG (escape no-path): dump the localmap state around the agent to learn WHY —
                            // is the immediate shell disclosed at all? (FOV sees stone but the dig-nav can't.)
                            if (loop_n % 40 == 0) {
                                const int S = sh::localmap::kSide;
                                const int alx = static_cast<int>(std::floor(ctx.perception.px)) - lm_d->origin_x;
                                const int aly = static_cast<int>(std::floor(ctx.perception.py)) - lm_d->origin_y;
                                const int alz = static_cast<int>(std::floor(ctx.perception.pz)) - lm_d->origin_z;
                                auto rawAt = [&](int x, int y, int z) -> int {
                                    if (x < 0 || x >= S || y < 0 || y >= S || z < 0 || z >= S) return -1;
                                    return lm_d->cell[(static_cast<std::size_t>(y) * S + z) * S + x];
                                };
                                std::size_t nonzero = 0;
                                for (std::size_t i = 0; i < sh::localmap::kCells; ++i) if (lm_d->cell[i] != 0u) ++nonzero;
                                std::fprintf(stderr, "[brain] ESCAPE-DIAG agent_local=(%d,%d,%d) origin=(%d,%d,%d) nonzero=%zu/%zu "
                                    "nbrs +x=%d -x=%d +y=%d -y=%d +z=%d -z=%d (self=%d)\n",
                                    alx, aly, alz, lm_d->origin_x, lm_d->origin_y, lm_d->origin_z,
                                    nonzero, sh::localmap::kCells,
                                    rawAt(alx+1,aly,alz), rawAt(alx-1,aly,alz), rawAt(alx,aly+1,alz),
                                    rawAt(alx,aly-1,alz), rawAt(alx,aly,alz+1), rawAt(alx,aly,alz-1), rawAt(alx,aly,alz));
                            }
                        }
                    }
                }
                if (survival_overriding) {
                    bb.threat_urgency = best; ++ctx.command.seq; ctx.command_dirty = true;
                    std::fprintf(stderr, "[brain] DRIVE override (%d): %s (urg=%.0f)\n",
                                 which, ctx.command.say, static_cast<double>(best));
                }
            }
        }

        // ── MOVEMENT_CATALOG P0 — MotionScript drive + safe-descent guard (one preemptible drive, D-12) ──
        // Runs AFTER the survival tier: the survival veto ALWAYS wins (a script is preempted, never the
        // reverse — MASTER_PLAN §1.3). In P0 the ONLY perception-gated auto-requester is the MLG fall-
        // trigger (naturally dormant — fires only mid-fall with a water bucket; its InvLacks abort makes
        // a false trigger harmless). melee_chain + swim_out are catalog+tested but NOT auto-triggered here
        // (combat-drive / P1 integration). When no requester posts, this whole block is a strict no-op.
        bool script_driving = false;
        if (ctx.have_perception) {
            // S3.3 safe-descent guard → SIGNAL to the blackboard (consumed by Recovery/task#7 later; this
            // plan only surfaces it, it does NOT change Recovery's maneuver preference — D-16, one owner).
            const bool mlg_active = (ms_state.active_id == motionscript::script_id::kMlgBucket);
            const motionscript::DescentSignal ds =
                motionscript::descent_guard(ctx.perception, mlg_active, descent_state);
            bb.descent_hazard = ds.hazard;
            bb.descent_drop   = ds.accum_drop;

            // Respawn auto-requester (SEAM 1, MENU_PRIMITIVE_MASTER_PLAN P1): dead → request kRespawn at a
            // lease above every URG_* (acute max 95) and every VAL_* action value (max 55) so it ALWAYS takes
            // the wheel. Survival is gated off while dead (the `&& !dead` overrides above), so nothing preempts
            // it; the routine's 40-tick timeout Aborts and — still dead — this re-requests it (self-healing).
            // Placed before the MLG requester so death outranks a mid-fall MLG.
            if (ms_state.active_id == 0u && !bb.script_request.active && dead) {
                bb.script_request.script_id = motionscript::script_id::kRespawn;
                bb.script_request.urgency   = 100.0f;   // above URG_AIR/URG_DROWN_CRIT(95); nothing outranks respawn
                bb.script_request.p0 = 20.0f;           // pulse gap ~1 s: first respawn() immediate, retry every 1 s
                bb.script_request.p1 = bb.script_request.p2 = 0.0f;  // (de-dupes duplicate respawn packets while waiting for ScreenNone)
                bb.script_request.src = 0u;             // drive (auto-requester)
                bb.script_request.active = true;
            }

            // MLG auto-requester → POST to the blackboard ScriptRequest slot (the requester pattern the
            // plan mandates; any drive/LLM-tier requester posts here the same way).
            if (ms_state.active_id == 0u && !bb.script_request.active
                    && !reflex_overriding && !survival_overriding && !drive_off(7)
                    && ctx.perception.vitals.fall_distance > motionscript::kMlgArmFall) {
                std::uint32_t nbuckets = 0u;
                const int nv = (ctx.perception.inv_count < sh::RawPerception::kMaxInv)
                             ? static_cast<int>(ctx.perception.inv_count) : sh::RawPerception::kMaxInv;
                for (int i = 0; i < nv; ++i)
                    if (ctx.perception.inv[i].item_id == motionscript::item_id::kWaterBucket)
                        nbuckets += ctx.perception.inv[i].count;
                if (nbuckets > 0u) {
                    bb.script_request.script_id = motionscript::script_id::kMlgBucket;
                    bb.script_request.urgency   = 72.0f;   // above FALL(70), below LOW_HEALTH(80)
                    bb.script_request.p0 = bb.script_request.p1 = bb.script_request.p2 = 0.0f;
                    bb.script_request.src = 0u;            // drive (auto-requester)
                    bb.script_request.active = true;
                }
            }
            // ── §4.7 point 4: the cadence RESCAN — an installed routine appears WITHOUT a restart ──
            // Slow on purpose (~30 s at 20 Hz): this touches the filesystem and rereads every .bin,
            // which is fine cold and unacceptable per-tick. GUARDED ON IDLE (active_id == 0): a
            // reload REPLACES a def in place, and doing that under a running script would swap the
            // steps out from beneath the executor's step index / goto budgets mid-flight. Idle is
            // the only moment where "the catalog changed" cannot mean "the running routine changed".
            if (loop_n % 600 == 0 && loop_n > 0 && ms_state.active_id == 0u
                    && comp_state.active_id == 0u) {   // §4.5: nor under a running composite
                const int cn_now = composite::scan_composite_bins(ms_bin_dir, comp_catalog);
                if (cn_now != comp_bin_loaded) {
                    std::printf("[brain] runtime composites: %d .composite.bin loaded (was %d)\n",
                                cn_now, comp_bin_loaded);
                    comp_bin_loaded = cn_now;
                }
                const int n_now = motionscript::scan_routine_bins(ms_bin_dir, ms_catalog);
                const auto total_now = static_cast<unsigned>(ms_catalog.n);
                if (n_now != ms_bin_loaded || total_now != ms_bin_total) {
                    std::printf("[brain] runtime routines: %d .bin loaded (was %d), catalog %u scripts\n",
                                n_now, ms_bin_loaded, total_now);
                    ms_bin_loaded = n_now;
                    ms_bin_total  = total_now;
                }
            }
            // R2 (ROUTINE_LIBRARY): the typed COMPLETION record — every script end (outcome,
            // preempt, operator stop) emits routine_e telemetry + an outbox record the LLM replans
            // on. The semantic detail is MECHANICAL: the ended step's SUCCESS gate (what it was
            // waiting for) + the value perception measures right now — gate+measurement, never
            // invention. Params resolve exactly as the executor resolves them (p0-p2 persist after
            // end_script; move_tx/tz persist for ArrivedWithin distance).
            auto emit_completion = [&](bool ok, const char* why, std::uint8_t stepi) {
                const auto* rdef = ms_catalog.find(ms_run_script);
                const char* gname = ""; float need = 0.0f, have = 0.0f; std::uint16_t item = 0u;
                std::uint8_t kind_byte = 0u;   // §4.5: the transition symbol's gate byte
                if (rdef && stepi < rdef->n_steps) {
                    const motionscript::GateSpec& g = rdef->steps[stepi].success;
                    auto pat = [&](std::int8_t i) -> float {
                        return i == 0 ? ms_state.p0 : i == 1 ? ms_state.p1 : ms_state.p2; };
                    const float a_eff = (g.a_param >= 0) ? pat(g.a_param) : g.a;
                    item = (g.item_param >= 0) ? static_cast<std::uint16_t>(pat(g.item_param)) : g.item;
                    gname = motionscript::gate_name(g.kind);
                    kind_byte = static_cast<std::uint8_t>(g.kind);
                    need  = a_eff;
                    switch (g.kind) {
                        case motionscript::GateKind::InvHas:
                        case motionscript::GateKind::InvLacks:
                        case motionscript::GateKind::HoldingItem:
                            have = static_cast<float>(RecipePlanner::count_item(ctx.perception, item));
                            break;
                        case motionscript::GateKind::ArrivedWithin: {
                            const float dx = ctx.perception.px - ms_state.move_tx;
                            const float dz = ctx.perception.pz - ms_state.move_tz;
                            have = std::sqrt(dx * dx + dz * dz);
                            break;
                        }
                        case motionscript::GateKind::ScreenIs:
                        case motionscript::GateKind::ScreenNot:
                            need = static_cast<float>(g.item);   // the expected screen id rides `item`
                            have = static_cast<float>(ctx.perception.open_screen);
                            break;
                        case motionscript::GateKind::HealthBelow: have = ctx.perception.health; break;
                        case motionscript::GateKind::FoodAbove:   have = static_cast<float>(ctx.perception.food); break;
                        default: break;
                    }
                }
                event_log.routine_end(ctx.perception.game_tick, ms_run_inv, ms_run_script, ok,
                                      why, stepi, gname, need, have, item);
                op_inbox.complete(ms_run_inv, rdef ? rdef->name : "?", ms_run_script, ok,
                                  why, stepi, gname, need, have, item);
                ms_run_script = 0u;   // consumed — one completion per invocation
                // §4.5: the completion IS the transition symbol — feed the running composite.
                // (An operator stop clears comp_state BEFORE aborting the leaf, so a stop never
                // transitions; only genuine sub-routine outcomes drive the automaton.)
                if (comp_state.active_id != 0u) {
                    const std::uint16_t cid = comp_state.active_id;
                    const auto* cdef = comp_catalog.find(cid);
                    const auto cs = composite::composite_on_completion(comp_catalog, comp_state, ok, kind_byte);
                    if (cs.action == composite::CompAction::PostSub) {
                        bb.script_request.script_id = cs.next.routine_id;
                        bb.script_request.urgency   = 60.0f;
                        bb.script_request.p0 = cs.next.p0; bb.script_request.p1 = cs.next.p1;
                        bb.script_request.p2 = cs.next.p2;
                        bb.script_request.src = 1u;
                        bb.script_request.active = true;
                    } else {
                        const bool cok = (cs.action == composite::CompAction::Done);
                        event_log.routine_end(ctx.perception.game_tick, comp_inv, cid, cok,
                                              cs.why ? cs.why : "", cs.state, "", 0.0f, 0.0f, 0u);
                        op_inbox.complete(comp_inv, cdef ? cdef->name : "?", cid, cok,
                                          cs.why ? cs.why : "", cs.state, "", 0.0f, 0.0f, 0u);
                        comp_state = composite::CompositeState{};
                    }
                }
            };
            // Operator control bus (inc 8, COCKPIT): stop aborts the active routine (idempotent when
            // idle); run posts to the SAME ScriptRequest slot every requester uses, at urgency 60 —
            // the operator tier: above every planner action value (VAL_* max 55), below survival
            // URG_*. It stays queued (queue of one) while survival overrides or another script runs,
            // so an operator run waits for the wheel instead of being dropped or instantly preempted.
            if (op_inbox.consume_stop()) {
                // §4.5: stop means STOP — kill the whole automaton FIRST (so the leaf abort below
                // cannot fail-transition it), record its abort, then abort the running leaf.
                if (comp_state.active_id != 0u) {
                    const std::uint16_t cid = comp_state.active_id;
                    const auto* cdef = comp_catalog.find(cid);
                    event_log.routine_end(ctx.perception.game_tick, comp_inv, cid, false,
                                          "operator:stop", comp_state.state_idx, "", 0.0f, 0.0f, 0u);
                    op_inbox.complete(comp_inv, cdef ? cdef->name : "?", cid, false,
                                      "operator:stop", comp_state.state_idx, "", 0.0f, 0.0f, 0u);
                    comp_state = composite::CompositeState{};
                }
                if (ms_state.active_id != 0u) {
                    const std::uint8_t stop_step = ms_state.step;
                    motionscript::abort_active(ms_state, &event_log, ctx.perception.game_tick, "operator:stop");
                    if (ms_run_script != 0u) emit_completion(false, "operator:stop", stop_step);
                }
            }
            if (ms_state.active_id == 0u && !bb.script_request.active && comp_state.active_id == 0u
                    && !reflex_overriding && !survival_overriding) {
                std::uint16_t op_rid = 0u; float op_p0 = 0.0f, op_p1 = 0.0f, op_p2 = 0.0f;
                if (op_inbox.consume_run(op_rid, op_p0, op_p1, op_p2)) {
                    if (op_rid >= 200u) {
                        // §4.5: COMPOSITE dispatch — the automaton owns the ScriptRequest slot until
                        // done/abort/stop; each sub-routine it posts gets its own dispatch edge +
                        // completion record automatically (the tree reads by adjacency).
                        const auto* cdef = comp_catalog.find(op_rid);
                        event_log.routine(ctx.perception.game_tick, ++ms_run_inv, op_rid,
                                          cdef ? cdef->name : "?", "human");
                        comp_inv = ms_run_inv;
                        const auto cs = composite::composite_start(comp_catalog, op_rid, comp_state);
                        if (cs.action == composite::CompAction::PostSub) {
                            bb.script_request.script_id = cs.next.routine_id;
                            bb.script_request.urgency   = 60.0f;
                            bb.script_request.p0 = cs.next.p0; bb.script_request.p1 = cs.next.p1;
                            bb.script_request.p2 = cs.next.p2;
                            bb.script_request.src = 1u;
                            bb.script_request.active = true;
                        } else {   // malformed/unknown → immediate honest abort record
                            event_log.routine_end(ctx.perception.game_tick, comp_inv, op_rid, false,
                                                  cs.why ? cs.why : "start-failed", 0u, "", 0.0f, 0.0f, 0u);
                            op_inbox.complete(comp_inv, cdef ? cdef->name : "?", op_rid, false,
                                              cs.why ? cs.why : "start-failed", 0u, "", 0.0f, 0.0f, 0u);
                            comp_state = composite::CompositeState{};
                        }
                    } else {
                        bb.script_request.script_id = op_rid;
                        bb.script_request.urgency   = 60.0f;
                        bb.script_request.p0 = op_p0; bb.script_request.p1 = op_p1; bb.script_request.p2 = op_p2;
                        bb.script_request.src = 1u;   // human (operator channel; the LLM loop will post 2)
                        bb.script_request.active = true;
                    }
                }
            }
            // Dispatch: a pending request activates the executor (idle → active) with its lease + params.
            if (ms_state.active_id == 0u && bb.script_request.active) {
                // COCKPIT P2: emit the invocation edge (who asked for what) before the execution
                // events — prim_s/prim_e stay the ground truth of what RAN; this records the ask.
                const auto* rdef = ms_catalog.find(bb.script_request.script_id);
                ms_run_script = bb.script_request.script_id;   // R2: the completion record's identity
                event_log.routine(ctx.perception.game_tick, ++ms_run_inv,
                                  bb.script_request.script_id, rdef ? rdef->name : "?",
                                  bb.script_request.src == 1u ? "human"
                                  : bb.script_request.src == 2u ? "llm" : "drive");
                motionscript::activate(ms_catalog, bb.script_request.script_id, bb.script_request.urgency,
                                       bb.script_request.p0, bb.script_request.p1, bb.script_request.p2,
                                       ms_state);
                bb.script_request.active = false;   // consumed (the running state owns the lifetime now)
            }
            // Drive: run the active script unless survival/reflex took the wheel (then PREEMPT it). A
            // script only takes the wheel when its lease outranks the current planner action value.
            if (ms_state.active_id != 0u) {
                if (reflex_overriding || survival_overriding) {
                    const std::uint8_t pre_step = ms_state.step;
                    motionscript::abort_active(ms_state, &event_log, ctx.perception.game_tick, "preempt:survival");
                    if (ms_run_script != 0u) emit_completion(false, "preempt:survival", pre_step);
                } else if (ms_state.urgency_lease >= ctx.action_value) {
                    const motionscript::StepResult sr = motionscript::step(
                        ms_catalog, ctx.perception, bb.threat_urgency, ms_state, ctx.command, &event_log);
                    if (sr.wrote_command) {
                        script_driving = true;
                        if (sr.bumped_seq) { ++ctx.command.seq; ctx.command_dirty = true; }
                    }
                    // R2: terminal outcome → the typed completion record (success and abort alike).
                    if (ms_run_script != 0u
                            && (sr.outcome == motionscript::ScriptOutcome::Succeeded
                                || sr.outcome == motionscript::ScriptOutcome::Aborted
                                || sr.outcome == motionscript::ScriptOutcome::Preempted)) {
                        emit_completion(sr.outcome == motionscript::ScriptOutcome::Succeeded,
                                        motionscript::outcome_name(sr.outcome), sr.end_step);
                    }
                    // ── PF1 v2: the SOLVER HOOK. While the active step declares a solver, the 20 Hz
                    // dig-aware machinery drives the command, and its verdict — not the step's
                    // timeout_only gate — becomes the outcome (Arrived => success the gates could
                    // not express; NoPath/Stalled => honest fail with the named why).
                    if (sr.outcome == motionscript::ScriptOutcome::Running && ms_state.active_id != 0u
                            && ctx.have_perception && localmap_open
                            && localmap_r.try_read_consistent(&lm_snapshot)) {
                        const auto* sdef = ms_catalog.find(ms_state.active_id);
                        const std::uint8_t sv = (sdef && ms_state.step < sdef->n_steps)
                                              ? sdef->steps[ms_state.step].solver : 0u;
                        if (sv != 0u) {
                            static std::uint32_t s_last_skey = 0xFFFFFFFFu;
                            static navsolve::SolverState solver_st{};
                            const std::uint32_t skey =
                                (static_cast<std::uint32_t>(ms_state.active_id) << 8) | ms_state.step;
                            if (skey != s_last_skey) { solver_st = navsolve::SolverState{}; s_last_skey = skey; }
                            const std::size_t su2 = seen_map.synthesize(lm_snapshot, seen_synth);
                            const sh::LocalMapPayload& smap = (su2 > 0u) ? seen_synth : lm_snapshot;
                            const std::uint8_t tier = lmwire::best_pickaxe_tier(
                                ctx.perception, pickaxe_ids, lmwire::kPickaxeTier, n_pick);
                            navsolve::SolveStatus ss;
                            if (sv == motionscript::solver::ESCAPE_UP) {
                                ss = navsolve::solve_escape_up(ctx.perception, smap, tier,
                                                               nav_arena, solver_st, ctx.command);
                            } else {
                                ss = navsolve::solve_dig_to(ctx.command.move_x, ms_state.p2, ctx.command.move_z,
                                                            ctx.perception, smap, tier,
                                                            nav_arena, solver_st, ctx.command);
                            }
                            script_driving = true;
                            if (!sr.bumped_seq) { ++ctx.command.seq; ctx.command_dirty = true; }
                            if (ss != navsolve::SolveStatus::Driving) {
                                const bool sok = (ss == navsolve::SolveStatus::Arrived);
                                const char* swhy = sok ? "solver:arrived"
                                                 : (ss == navsolve::SolveStatus::NoPath) ? "solver:no-path"
                                                                                         : "solver:stalled";
                                const std::uint8_t sstep = ms_state.step;
                                motionscript::end_active(ms_state, sok, &event_log,
                                                         ctx.perception.game_tick, swhy);
                                if (ms_run_script != 0u) emit_completion(sok, swhy, sstep);
                            }
                        }
                    }
                }
            }
        }

        // ── PF1 v1 (PATHFINDING): NAV-ASSIST for routine moves. The B1 A* seam runs BEFORE the
        // MotionScript block, so a routine's F_MOVE went STRAIGHT to the mod — the walked-into-a-
        // wall failure class (run 11: ArrivedWithin 4.8 > 1.5). Route the script's move through
        // the SAME A*-over-union machinery: the ROUTINE still owns goal, gates and outcome (the
        // ArrivedWithin gate measures the CAPTURED target, untouched); only the next STEP the mod
        // walks toward comes from the pathfinder. No path → the straight line stands (the mod's
        // collision hop may still make it) and the routine's own timeout keeps the honest abort.
        // Attack steps excluded (dig aim is load-bearing there). Walk-only tier (no dig edges).
        if (script_driving && ctx.command.has_move != 0u && ctx.command.attack == 0u
                && ctx.have_perception && localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) {
            const float sgx = ctx.command.move_x, sgz = ctx.command.move_z;
            local_nav_set_pick_tier(0);
            const std::size_t su = seen_map.synthesize(lm_snapshot, seen_synth);
            const sh::LocalMapPayload& snav = (su > 0u) ? seen_synth : lm_snapshot;
            const NavResult snr = local_nav(snav,
                                            ctx.perception.px, ctx.perception.py, ctx.perception.pz,
                                            sgx, ctx.perception.py, sgz, nav_arena);
            if (snr.has_path && !snr.dig_step) {
                ctx.command.move_x = snr.step_x;
                ctx.command.move_z = snr.step_z;
                ctx.command.jump = (snr.step_y > ctx.perception.py + 0.4f) ? 1u : 0u;
            }
        }

        // ── STANDING TOGGLES (operator 2026-08-09) — persistent intents filling otherwise-idle
        // ticks in BOTH modes; they never fight an active routine or drive (command_dirty yields).
        // float: idle-in-water holds jump (the water-sink death class the player audit ranked #2).
        // goto: a standing nav goal pursued via the union A* every idle tick until arrival — no
        // routine timeout; the LLM polls progress and the arrival record lands in the outbox.
        if (ctx.have_perception && !ctx.command_dirty && !script_driving) {
            const auto& otask = op_inbox.task();
            // FACE-POINT (obstacle course 6): live-computed look toward an operator-named point —
            // robust to any parking spot. Runs BEFORE the goto pursuit so a cleared-goto facing
            // window is never stolen; while active it owns the camera for ~1.5 s.
            {
                float ffx, ffy, ffz;
                if (op_inbox.face_tick(ffx, ffy, ffz)) {
                    const float dxf = ffx - ctx.perception.px;
                    const float dzf = ffz - ctx.perception.pz;
                    const float dyf = ffy - (ctx.perception.py + 1.62f);
                    const float dhf = std::sqrt(dxf * dxf + dzf * dzf);
                    ctx.command.yaw = static_cast<float>(
                        std::atan2(-static_cast<double>(dxf), static_cast<double>(dzf)) * 180.0 / 3.14159265358979);
                    ctx.command.pitch = static_cast<float>(
                        std::atan2(-static_cast<double>(dyf), static_cast<double>(dhf > 1e-4f ? dhf : 1e-4f))
                        * 180.0 / 3.14159265358979);
                    ctx.command.has_move = 0u; ctx.command.walk = 0u;
                    ++ctx.command.seq; ctx.command_dirty = true;
                }
            }
            // STANCE HOLD (operator question 2026-08-08: "¿puede mantener los inputs presionados?").
            // The bridge stance emitted VERBATIM for N ticks with the pathfinder out of the loop —
            // same three bits the sticky bridge mode sends (sneak + use + goal-ward move) plus the
            // placeable equipped by id. It answers the input question alone: if the client's held
            // shift/back/use survive here, a failed bridge is a NAV defect, not an input defect.
            {
                float hhx, hhz;
                if (op_inbox.hold_tick(hhx, hhz)) {
                    std::uint16_t hold_item = 0u; std::uint32_t hold_n = 0u;
                    const int icnh = ctx.perception.inv_count < sh::RawPerception::kMaxInv
                                   ? static_cast<int>(ctx.perception.inv_count) : sh::RawPerception::kMaxInv;
                    for (int ii = 0; ii < icnh; ++ii)
                        if (ctx.perception.inv[ii].placeable != 0u && ctx.perception.inv[ii].count > 0u) {
                            hold_n += ctx.perception.inv[ii].count;
                            if (hold_item == 0u) hold_item = ctx.perception.inv[ii].item_id;
                        }
                    ctx.command.has_move = 1u; ctx.command.walk = 1u;
                    ctx.command.move_x = hhx; ctx.command.move_z = hhz;
                    ctx.command.jump = 0u; ctx.command.sprint = 0u; ctx.command.attack = 0u;
                    ctx.command.sneak = 1u; ctx.command.use = 1u;
                    ctx.command.hold_item = hold_item;
                    ctx.command.hold_slot = (hold_item != 0u) ? 0x10u : 0u;
                    ctx.nav_verified = true;   // operator-authored, not a guessed step
                    static std::uint32_t s_hold_n = 0u;
                    if ((s_hold_n++ % 20u) == 0u)
                        std::fprintf(stderr, "[hold] stance toward (%.1f,%.1f) item=%u blocks=%u pos=(%.2f,%.2f,%.2f)\n",
                                     static_cast<double>(hhx), static_cast<double>(hhz),
                                     static_cast<unsigned>(hold_item), static_cast<unsigned>(hold_n),
                                     static_cast<double>(ctx.perception.px), static_cast<double>(ctx.perception.py),
                                     static_cast<double>(ctx.perception.pz));
                    ++ctx.command.seq; ctx.command_dirty = true;
                }
            }
            if (otask.goto_active && !ctx.command_dirty) {
                const float dgx = otask.goto_x - ctx.perception.px;
                const float dgz = otask.goto_z - ctx.perception.pz;
                const float gdist = std::sqrt(dgx * dgx + dgz * dgz);
                if (gdist <= 2.0f) {
                    op_inbox.clear_goto();
                    op_inbox.complete(0u, "standing_goto", 0u, true, "arrived", 0u, "", 2.0f, gdist, 0u);
                    std::snprintf(ctx.command.say, sizeof(ctx.command.say), "goto: arrived");
                    ++ctx.command.seq; ctx.command_dirty = true;
                } else if (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) {
                    // ── STICKY BRIDGE MODE (obstacle course 6, the flapping killer) ────────
                    // Once the pursuit chooses a place step, the maneuver is COMMITTED: emit the
                    // bridge command (sneak+use+goal-ward move) EVERY tick without re-planning —
                    // per-tick replans alternated walk/place, the client latch expired mid-void,
                    // and the STEPPING branch walked the body forward off the lip (death at
                    // z=22.4 with sneak off). Exit only on: arrival (handled above), placeables
                    // exhausted, or ~5 s without goal-ward progress (then a fresh replan).
                    static bool s_bridge_mode = false;
                    static float s_bridge_best_d = 1e30f;
                    static std::uint64_t s_bridge_last_prog = 0u;
                    if (s_bridge_mode) {
                        std::uint32_t nb2 = 0u; std::uint16_t bi2 = 0u;
                        const int icn3 = ctx.perception.inv_count < sh::RawPerception::kMaxInv
                                       ? static_cast<int>(ctx.perception.inv_count) : sh::RawPerception::kMaxInv;
                        for (int ii = 0; ii < icn3; ++ii)
                            if (ctx.perception.inv[ii].placeable != 0u && ctx.perception.inv[ii].count > 0u) {
                                nb2 += ctx.perception.inv[ii].count;
                                if (bi2 == 0u) bi2 = ctx.perception.inv[ii].item_id;
                            }
                        const float bdx = otask.goto_x - ctx.perception.px;
                        const float bdz = otask.goto_z - ctx.perception.pz;
                        const float bd  = std::sqrt(bdx * bdx + bdz * bdz);
                        if (bd < s_bridge_best_d - 0.4f) {
                            s_bridge_best_d = bd; s_bridge_last_prog = ctx.perception.game_tick;
                        }
                        if (nb2 == 0u || ctx.perception.game_tick - s_bridge_last_prog > 100u) {
                            s_bridge_mode = false;   // out of blocks or stalled → honest replan
                        } else {
                            ctx.command.has_move = 1u; ctx.command.walk = 1u;
                            ctx.command.move_x = otask.goto_x; ctx.command.move_z = otask.goto_z;
                            ctx.command.jump = 0u; ctx.command.sprint = 0u;
                            ctx.command.sneak = 1u; ctx.command.use = 1u;
                            ctx.command.hold_item = bi2; ctx.command.hold_slot = 0x10u;
                            ctx.nav_verified = true;
                            ++ctx.command.seq; ctx.command_dirty = true;
                        }
                    }
                    if (!s_bridge_mode) {
                    local_nav_set_pick_tier(0);
                    // BRIDGE (obstacle course 6): declare the placeable-block budget (the mod's
                    // BlockItem truth bit) so the A* may plan place edges; remember the first
                    // placeable stack's item id for the hold below.
                    std::uint32_t n_place = 0u; std::uint16_t place_item = 0u;
                    {
                        const int icn2 = ctx.perception.inv_count < sh::RawPerception::kMaxInv
                                       ? static_cast<int>(ctx.perception.inv_count) : sh::RawPerception::kMaxInv;
                        for (int ii = 0; ii < icn2; ++ii)
                            if (ctx.perception.inv[ii].placeable != 0u && ctx.perception.inv[ii].count > 0u) {
                                n_place += ctx.perception.inv[ii].count;
                                if (place_item == 0u) place_item = ctx.perception.inv[ii].item_id;
                            }
                    }
                    local_nav_set_place_blocks(n_place);
                    const std::size_t sg = seen_map.synthesize(lm_snapshot, seen_synth);
                    const sh::LocalMapPayload& gmap = (sg > 0u) ? seen_synth : lm_snapshot;
                    const NavResult gnr = local_nav(gmap,
                                                    ctx.perception.px, ctx.perception.py, ctx.perception.pz,
                                                    otask.goto_x, ctx.perception.py, otask.goto_z, nav_arena);
                    local_nav_set_place_blocks(0u);   // never leak the budget into other seams
                    if (gnr.has_path && gnr.place_step && place_item != 0u) {
                        // ── BRIDGE step (obstacle course 6): sneak-place toward the void cell.
                        // sneak (edge-clamp = the safety) + use (the client BRIDGE branch owns
                        // the lip-aim/place micro-cycle) + the placeable block equipped by id.
                        ctx.command.has_move = 1u; ctx.command.walk = 1u;
                        ctx.command.move_x = gnr.step_x; ctx.command.move_z = gnr.step_z;
                        ctx.command.jump = 0u; ctx.command.sprint = 0u;
                        ctx.command.sneak = 1u;
                        ctx.command.use = 1u;
                        ctx.command.hold_item = place_item;
                        ctx.command.hold_slot = 0x10u;   // equip-by-id (the F_USE fix's mechanism)
                        ctx.nav_verified = true;
                        // COMMIT: the maneuver is now sticky (see STICKY BRIDGE MODE above) —
                        // no per-tick replan can flap the stance until arrival/exhaustion/stall.
                        s_bridge_mode = true; s_bridge_best_d = 1e30f;
                        s_bridge_last_prog = ctx.perception.game_tick;
                        std::fprintf(stderr, "[brain] BRIDGE MODE ENGAGED toward (%.1f,%.1f)\n",
                                     static_cast<double>(otask.goto_x), static_cast<double>(otask.goto_z));
                        ++ctx.command.seq; ctx.command_dirty = true;
                    } else if (gnr.has_path && !gnr.dig_step) {
                        ctx.command.has_move = 1u; ctx.command.walk = 1u;
                        ctx.command.move_x = gnr.step_x; ctx.command.move_z = gnr.step_z;
                        // GAP-JUMP INFERENCE (obstacle course 2): a same-level step >2.0 blocks out
                        // is the A*'s jump-gap edge (parkour over one void cell; colinear cells may
                        // compress it farther) — it MUST carry jump=1 or it degrades into a plain
                        // walk that the ledge guard rightly vetoes (observed live: step (-1.5,18.5)
                        // over the void at (-2,14), vetoed 20/s forever). Adjacent-cell steps are
                        // ≤~1.6 blocks from any in-cell position — the 2.0 threshold never falsely
                        // hops a normal step.
                        const float sjx = gnr.step_x - ctx.perception.px;
                        const float sjz = gnr.step_z - ctx.perception.pz;
                        const float sj2 = sjx * sjx + sjz * sjz;
                        const bool step_up  = gnr.step_y > ctx.perception.py + 0.4f;
                        // TRUTH over heuristic (three lip deaths): jump ONLY when the A* run
                        // actually contains a jump edge. A far colinear-merged WALK target is a
                        // walk — guard + lip caution apply to it.
                        bool gap_jump = !step_up && gnr.jump_run;
                        // LIVE-LANDING VERIFICATION (obstacle course 4): jump steps are EXEMPT
                        // from the ledge guard, so a jump onto a union GHOST landing (remembered
                        // walkable, live void — the operator rebuilt the course; the SeenMap
                        // still offers the OLD rail) is an unguarded death flight — the bot died
                        // on the same ghost jump at (1.7,-56,7.8) three times running. A jump is
                        // committed only if the LIVE payload marks the landing walkable; a ghost
                        // landing is marked learned-blocked (TTL) so the A* replans without it.
                        if (gap_jump) {
                            const int S2 = sh::localmap::kSide;
                            const int llx = static_cast<int>(std::floor(gnr.step_x)) - lm_snapshot.origin_x;
                            const int lly = static_cast<int>(std::floor(ctx.perception.py)) - lm_snapshot.origin_y;
                            const int llz = static_cast<int>(std::floor(gnr.step_z)) - lm_snapshot.origin_z;
                            bool live_ok = false;
                            if (llx >= 0 && lly >= 0 && llz >= 0 && llx < S2 && lly < S2 && llz < S2)
                                live_ok = (lm_snapshot.cell[(static_cast<std::size_t>(lly) * S2 + llz) * S2 + llx]
                                           & sh::localmap::kWalkable) != 0u;
                            if (!live_ok) {
                                local_nav_mark_blocked(static_cast<std::int32_t>(std::floor(gnr.step_x)),
                                                       static_cast<std::int32_t>(std::floor(ctx.perception.py)),
                                                       static_cast<std::int32_t>(std::floor(gnr.step_z)),
                                                       static_cast<std::int32_t>(std::floor(ctx.perception.px)),
                                                       static_cast<std::int32_t>(std::floor(ctx.perception.py)),
                                                       static_cast<std::int32_t>(std::floor(ctx.perception.pz)),
                                                       ctx.perception.game_tick);
                                std::fprintf(stderr, "[brain] JUMP VETO: landing (%.1f,%.1f) not LIVE-walkable "
                                             "(union ghost?) — marked, replanning\n",
                                             static_cast<double>(gnr.step_x), static_cast<double>(gnr.step_z));
                                gap_jump = false;
                                ctx.command.has_move = 0u; ctx.command.walk = 0u;
                            }
                        }
                        ctx.command.jump = (step_up || gap_jump) ? 1u : 0u;
                        // Long jumps (obstacle course 4): the 2-gap cardinal (3.0) and the 2,2
                        // diagonal (2.83) need SPRINT flight — force it via the ABI's 2-bit sprint
                        // (01 = force ON); the 1-gap hop (2.0) keeps walk-jump so a 1x1 landing
                        // pad is not overshot. The field is sticky — explicitly reset to heuristic
                        // (00) on every other step.
                        ctx.command.sprint = (gap_jump && sj2 > 5.76f) ? 1u : 0u;
                        // BRIDGE fields are sticky — a plain step must exit bridge mode.
                        // LIP-APPROACH CAUTION (obstacle course 6, the 1024-block death): the walk
                        // TOWARD a lip arrives at full speed and momentum carries the body over
                        // before the bridge step (with its sneak) ever gets emitted. If the cell
                        // ONE BEYOND this step's target along the heading has no standable floor
                        // within 3 below, approach SNEAKING — the vanilla clamp absorbs the
                        // momentum at the edge. Costs nothing on safe ground.
                        bool lip_ahead = false;
                        if (!step_up && !gap_jump) {
                            const int S3 = sh::localmap::kSide;
                            const int tcx2 = static_cast<int>(std::floor(gnr.step_x));
                            const int tcz2 = static_cast<int>(std::floor(gnr.step_z));
                            const int hx = (sjx > 0.3f) - (sjx < -0.3f);
                            const int hz = (sjz > 0.3f) - (sjz < -0.3f);
                            const int bx2 = tcx2 + hx - lm_snapshot.origin_x;
                            const int byy = static_cast<int>(std::floor(ctx.perception.py)) - lm_snapshot.origin_y;
                            const int bz2 = tcz2 + hz - lm_snapshot.origin_z;
                            if ((hx || hz) && bx2 >= 0 && byy >= 2 && bz2 >= 0 && bx2 < S3 && bz2 < S3) {
                                lip_ahead = true;
                                for (int dv = 0; dv <= 3; ++dv)
                                    if (lm_snapshot.cell[(static_cast<std::size_t>(byy - dv) * S3 + bz2) * S3 + bx2]
                                        & sh::localmap::kWalkable) { lip_ahead = false; break; }
                            }
                        }
                        ctx.command.sneak = (otask.sneak_on || lip_ahead) ? 1u : 0u;
                        ctx.command.use = 0u;
                        ctx.nav_verified = true;
                        {
                            static std::uint32_t s_em_n = 0u;   // OC6 TEMP: goto walk-emit inputs
                            if ((s_em_n++ % 40u) == 0u)
                                std::fprintf(stderr, "[goto-emit] step=(%.1f,%.1f,%.1f) su=%u jr=%u lip=%u j=%u\n",
                                             static_cast<double>(gnr.step_x), static_cast<double>(gnr.step_y),
                                             static_cast<double>(gnr.step_z),
                                             static_cast<unsigned>(step_up), static_cast<unsigned>(gnr.jump_run),
                                             static_cast<unsigned>(lip_ahead), static_cast<unsigned>(ctx.command.jump));
                        }
                        ++ctx.command.seq; ctx.command_dirty = true;
                    } else {
                        // OBSTACLE-COURSE-2 fix: the old else walked BLIND toward the raw goal —
                        // on a 1-wide path over void that blind diagonal is a death vector (the
                        // ledge guard caught it live at (-1,-56,7)). No path = STOP + say why,
                        // throttled; the operator/LLM replans. Never guess with the body.
                        // STALE-REBROADCAST fix (found live at (-2,13)): the clear must happen EVERY
                        // no-path tick, not only inside the log throttle — between throttled clears,
                        // narration/digest emitters bumped seq+dirty and REBROADCAST the stale walk
                        // command (ctx.command is sticky), which the ledge guard then vetoed and
                        // re-marked 20/s, refreshing a ghost mark forever. Only the LOG is throttled.
                        ctx.command.has_move = 0u; ctx.command.walk = 0u;
                        static std::uint64_t s_last_gnp_log = 0u;
                        if (ctx.perception.game_tick - s_last_gnp_log >= 60u) {
                            s_last_gnp_log = ctx.perception.game_tick;
                            std::fprintf(stderr, "[brain] GOTO: no A* path to (%.1f,%.1f) — holding "
                                         "(obstruction=%d dig=%u block=(%d,%d,%d) cat=%u n_place=%u)\n",
                                         static_cast<double>(otask.goto_x), static_cast<double>(otask.goto_z),
                                         static_cast<int>(gnr.obstruction), static_cast<unsigned>(gnr.dig_step),
                                         static_cast<int>(gnr.block_x), static_cast<int>(gnr.block_y),
                                         static_cast<int>(gnr.block_z), static_cast<unsigned>(gnr.block_cat),
                                         static_cast<unsigned>(n_place));
                            std::fprintf(stderr, "[brain] GOTO tn_live=%u blocked(-2,-56,22)=%u "
                                         "blocked(-1,-56,21)=%u\n",
                                         local_nav_blocked_count(),
                                         local_nav_is_blocked(-2, -56, 22) ? 1u : 0u,
                                         local_nav_is_blocked(-1, -56, 21) ? 1u : 0u);
                            std::snprintf(ctx.command.say, sizeof(ctx.command.say), "goto: sin camino (obs %d)",
                                          static_cast<int>(gnr.obstruction));
                            // DEBUG CAPTURE (obstacle course 2): dump the EXACT payload the A*
                            // consumed, once per boot — replayed offline through local_nav on the
                            // build rig for full introspection. Args recorded in the sidecar line.
                            {
                                static std::uint64_t s_last_dump = 0u;
                                if (ctx.perception.game_tick - s_last_dump >= 1200u) {
                                    s_last_dump = ctx.perception.game_tick;
                                    std::FILE* df = std::fopen("C:/PhyriagerShare/goto_nopath_map.bin", "wb");
                                    if (df) {
                                        std::fwrite(&gmap, sizeof(gmap), 1, df);
                                        std::fclose(df);
                                        std::fprintf(stderr, "[brain] GOTO DUMP: payload %zu B + args "
                                                     "agent=(%.3f,%.3f,%.3f) goal=(%.1f,%.1f,%.1f)\n",
                                                     sizeof(gmap),
                                                     static_cast<double>(ctx.perception.px),
                                                     static_cast<double>(ctx.perception.py),
                                                     static_cast<double>(ctx.perception.pz),
                                                     static_cast<double>(otask.goto_x),
                                                     static_cast<double>(ctx.perception.py),
                                                     static_cast<double>(otask.goto_z));
                                    }
                                }
                            }
                            // DEBUG SLICE (obstacle course 2): the live truth of the nav layer.
                            // '#'=walkable '.'=unknown 'X'=solid-ish (cat, no walkable bit), '@'=agent.
                            {
                                const int S = sh::localmap::kSide;
                                const int alx = static_cast<int>(std::floor(ctx.perception.px)) - gmap.origin_x;
                                const int aly = static_cast<int>(std::floor(ctx.perception.py)) - gmap.origin_y;
                                const int alz = static_cast<int>(std::floor(ctx.perception.pz)) - gmap.origin_z;
                                std::fprintf(stderr, "[brain] GOTO slice y=%d (x %d..%d, z %d..%d):\n",
                                             gmap.origin_y + aly, gmap.origin_x + alx - 7, gmap.origin_x + alx + 7,
                                             gmap.origin_z + alz - 3, gmap.origin_z + alz + 14);
                                for (int dz2 = -3; dz2 <= 14; ++dz2) {
                                    char row[32]; int w = 0;
                                    for (int dx2 = -7; dx2 <= 7; ++dx2) {
                                        const int lx = alx + dx2, lz = alz + dz2;
                                        char ch = '?';
                                        if (lx < 0 || lz < 0 || lx >= S || lz >= S || aly < 0 || aly >= S) ch = '!';
                                        else {
                                            const std::uint8_t cb = gmap.cell[(static_cast<std::size_t>(aly) * S + lz) * S + lx];
                                            ch = (dx2 == 0 && dz2 == 0) ? '@'
                                               : (cb & sh::localmap::kWalkable) ? '#'
                                               : (cb == 0u) ? '.' : 'X';
                                        }
                                        row[w++] = ch;
                                    }
                                    row[w] = '\0';
                                    std::fprintf(stderr, "[brain]   z=%+03d %s\n", dz2, row);
                                }
                            }
                            ++ctx.command.seq; ctx.command_dirty = true;
                        }
                    }
                }
                }  // if (!s_bridge_mode)
            }
            if (otask.float_on && ctx.perception.in_water != 0u && !ctx.command_dirty) {
                ctx.command.jump = 1u;   // tread water — never sink while idle
                ++ctx.command.seq; ctx.command_dirty = true;
            }
        }

        // Survival/reflex owns the wheel this tick → drop any craft/smelt the obtain or planner queued.
        // Else a stale craft_item/smelt_item leaks into a shelter/flee command (the agent "digs in for
        // the night" AND tries to craft a table — the craft never lands and the command is incoherent).
        // Survive first; resume making things when survival stands down.
        if (reflex_overriding || survival_overriding || script_driving) {
            ctx.command.craft_item = 0u;
            ctx.command.smelt_item = 0u;
        }

        // ── FR-PHYRIAGER-7: OBSERVE→DECIDE→COMMIT deliberate cycle ──────────────────
        // Reflex (survival) already overrode above if a hazard outranked the action. The pure
        // FSM (ObserveDecideCommit) owns the transition logic; the brain performs the side
        // effects it returns. A hazard interrupts any phase and the cycle restarts at OBSERVE.
        // COCKPIT manual: the whole deliberate cycle stands down (it was the residual driver the
        // operator caught live — "Inspecting (panorama)..." kept firing in manual). Bit 5 = odc.
        if (!drive_off(5)) {
            OdcTick t{};
            t.have_perception   = ctx.have_perception;
            t.reflex_overriding = reflex_overriding || survival_overriding || script_driving;  // survival + an active MotionScript own the wheel: no inspect/halt over them
            t.px = ctx.perception.px; t.pz = ctx.perception.pz;
            t.game_tick         = ctx.perception.game_tick;
            t.inspect_active    = planner.inspect_active();
            t.is_planning       = planner.is_planning();
            t.command_seq       = ctx.command.seq;
            t.boxed_in          = ctx.cortex_heading.boxed_in;
            t.verifier_success  = (bb.verdict == Verdict::Success);
            t.emitted_move_x    = ctx.command.move_x;
            t.emitted_move_z    = ctx.command.move_z;
            t.emitted_has_move  = (ctx.command.has_move != 0u);

            const OdcAction act = odc.step(t);

            if (act.halt_and_mark && !det_move && !obtain_drove && !build_drove) {
                // Stop and hold stationary so the INSPECT digest binds to THIS position. EXCEPT when a
                // deterministic driver is at the wheel (det_move explore OR obtain_drove): freezing it
                // here is what kept the agent standing still forever. The real INSPECT (trigger_inspect →
                // inspect-hold below) still halts briefly for the VLM; this "mark" halt yields to motion.
                ctx.command.has_move = 0u; ctx.command.walk = 0u;
                ctx.command.attack   = 0u; ctx.command.use  = 0u;
                ++ctx.command.seq; ctx.command_dirty = true;
            }
            if (act.trigger_inspect) {
                trigger_inspect(act.deep);
                std::fprintf(stderr, "[brain] OBSERVE (%s) — stop & look @(%.0f,%.0f)\n",
                             act.deep ? "DEEP/panorama" : "QUICK",
                             static_cast<double>(ctx.perception.px),
                             static_cast<double>(ctx.perception.pz));
            }
            if (act.request_plan) {
                planner.request_plan();   // exactly ONE plan on the fresh digest
                std::fprintf(stderr, "[brain] DECIDE — planning on fresh INSPECT digest\n");
            }
            if (act.phase != last_odc_phase) {
                std::fprintf(stderr, "[brain] ODC phase → %s (%s) noProgress=%u\n",
                             act.phase == ObsPhase::Observe ? "OBSERVE"
                                 : act.phase == ObsPhase::Decide ? "DECIDE" : "COMMIT",
                             act.note, odc.no_progress());
                last_odc_phase = act.phase;
            }
        }

        // INV-B: proactive HOTBAR curation. In a genuinely idle tick (nothing else decided this tick),
        // at a low cadence, pulse one hand-worthy item (InventoryUtility.hotbar_want, by utility) into the
        // hotbar via the mod (hold_slot bit 0x20 + curate_item; ensureHotbar is idempotent → no-op if the
        // item is already at hand). Cycles through hotbar_want one item per pulse. Honest + cheap, and it
        // yields to the VLM inspect on every other idle tick (only fires on the cadence boundary).
        bool curated = false;
        static std::uint8_t curate_idx = 0u;
        if (!reflex_overriding && !survival_overriding && !det_move && !obtain_drove && !drive_off(6)
                && !ctx.command_dirty && inv_rank.n_hotbar > 0u && (loop_n % kCurateEvery) == 0) {
            const std::uint8_t i = static_cast<std::uint8_t>(curate_idx % inv_rank.n_hotbar);
            curate_idx = static_cast<std::uint8_t>(curate_idx + 1u);
            ctx.command.hold_slot   = 0x20u;                     // bit 0x20 = curate-hotbar pulse (mod ensureHotbar)
            ctx.command.curate_item = inv_rank.hotbar_want[i];
            std::snprintf(ctx.command.say, sizeof(ctx.command.say),
                          "Tidying hotbar (item %u)", static_cast<unsigned>(inv_rank.hotbar_want[i]));
            ++ctx.command.seq; ctx.command_dirty = true; curated = true;
        }

        // FR-PHYRIAGER-6: INSPECT command flag.
        // While the VLM worker is performing an INSPECT cycle, the brain holds
        // the agent stationary and signals the mod to capture a hi-res frame.
        // The reflex can still override (life > inspection), so this check is LAST
        // in the arbitration chain (reflex already wrote its command above).
        if (planner.inspect_active() && !reflex_overriding && !survival_overriding
                && !det_move && !obtain_drove && !build_drove && !curated && !drive_off(5)) {
            // A deterministic driver (explore/obtain) outranks the periodic VLM gaze: don't freeze the
            // agent mid-pursuit to capture a frame (a moving frame is stale anyway, and with the VLM/
            // Ollama down inspect_active never clears — that froze the agent for the whole day). The VLM
            // still inspects in the idle windows (no det_move/obtain decision this tick).
            ctx.command.inspect  = 1u;
            ctx.command.has_move = 0u;
            ctx.command.attack   = 0u;
            ctx.command.use      = 0u;
            ctx.command.walk     = 0u;
            // FR-PHYRIAGER-6 PANORAMA: the brain loop OWNS ctx.command.yaw. If a 4-yaw
            // rotation is in progress, inspect_panorama_drive returns the heading to turn
            // toward AND confirms gaze-settle from the REAL perceived yaw (honest handshake
            // with the VLM worker — it captures only once the gaze actually reaches each
            // heading). For SINGLE inspect it returns false and the yaw is left as-is.
            float pano_yaw = ctx.command.yaw;
            if (inspect_panorama_drive(ctx.perception.yaw, &pano_yaw)) {
                ctx.command.yaw = pano_yaw;
                std::snprintf(ctx.command.say, sizeof(ctx.command.say),
                              "Inspecting (panorama)...");
            } else {
                // FR-PHYRIAGER-6 fix (2026-06-01): a SINGLE inspect must look STRAIGHT AHEAD —
                // its current gaze — not a stale command yaw left over from a prior action (that
                // snapped the agent to one fixed side every inspect). Keep the perceived gaze.
                ctx.command.yaw   = ctx.perception.yaw;
                ctx.command.pitch = ctx.perception.pitch;
                std::snprintf(ctx.command.say, sizeof(ctx.command.say),
                              "Inspecting surroundings...");
            }
            ++ctx.command.seq;
            ctx.command_dirty = true;
        } else if (!script_driving) {
            // Clear the flag when not inspecting — UNLESS an active MotionScript owns the wheel:
            // an F_INSPECT routine (inspect_panorama) writes it and this else must not wipe it.
            ctx.command.inspect = 0u;
        }

        if (ctx.command_dirty) {
            // PF0.1 (PATHFINDING_MASTER_PLAN): dynamic spatial attention — the knob the ABI always
            // advertised, finally driven. The mod refreshes R<=8 at full 20 Hz and R>8 at 2.5 Hz
            // (LOCALMAP_SLOW_EVERY), so: threat/survival -> R=8 buys an 8x fresher map exactly when
            // reaction time matters; exploring -> R=20 buys horizon (2.5 Hz is fine while roaming);
            // cruise -> the old 12. Node-cap guard: R=20 is 41^3 = 68,921 cells; kNavMaxNodes 8192
            // caps the GRAPH, not the map — nav_walk is printed by the B1 path for the measurement
            // the plan requires before ever going to R=24.
            const bool threat_now = reflex_overriding || survival_overriding
                                 || (bb.threat_urgency > 0.0f);
            // 2026-08-08 operator range directive ("aumentemos el rango"): explore 20 -> 24 (the
            // localmap::kRMax ceiling — no ABI change) and cruise 12 -> 16 (long standing-goto legs
            // plan through a 33^3 window instead of 25^3). Paired with kNavMaxNodes 8192 -> 16384 so
            // the wider graph cannot silently truncate (the PF0.1 guard the old comment demanded).
            // MISSION-SIZED WINDOW (operator 2026-08-08, "la meta está fuera de la ventana"):
            // an active standing goto whose goal lies beyond the cruise radius widens R toward
            // the kRMax=24 ceiling so the A* can SEE its goal — the bridge target at dz=17 was
            // invisible at R=16 and the place chain had nothing to route to. Cost: the mod's
            // fill scales R³ at 2.5 Hz (explore already pays it).
            std::uint8_t cruise_r = 16u;
            {
                const auto& gt = op_inbox.task();
                if (gt.goto_active) {
                    const float gdx2 = gt.goto_x - ctx.perception.px;
                    const float gdz2 = gt.goto_z - ctx.perception.pz;
                    const float gd = std::sqrt(gdx2 * gdx2 + gdz2 * gdz2);
                    if (gd + 4.0f > 16.0f)
                        cruise_r = static_cast<std::uint8_t>(gd + 4.0f > 24.0f ? 24.0f : gd + 4.0f);
                }
            }
            ctx.command.map_range = threat_now       ? 8u
                                  : ctx.has_explore  ? 24u
                                  :                    cruise_r;
            // FR-WORLDMODEL B2: pickaxe-in-hand for mining. When attacking (mining) and NOT under a
            // survival hold (which already chose a sword/food/block slot), request the BEST pickaxe in
            // hand via the 0x40 signal — the mod equips it from ANYWHERE (full inventory, not just the
            // hotbar), ending the bare-hand 0% drops when mined items push the pickaxe out of the hotbar
            // (the stall the operator hit). An explicit hold the obtain executor already set (it also
            // uses 0x40 for its mine sub-acts) is kept; survival's hold is kept. Scans the full inv.
            if (!survival_overriding && ctx.command.hold_slot == 0u
                    && ctx.have_perception && ctx.command.attack && n_pick > 0) {
                bool have_pick = false;
                const int icn = ctx.perception.inv_count < sh::RawPerception::kMaxInv
                              ? static_cast<int>(ctx.perception.inv_count) : sh::RawPerception::kMaxInv;
                for (int i = 0; i < icn && !have_pick; ++i) {
                    if (ctx.perception.inv[i].item_id == 0u) continue;
                    for (int k = 0; k < n_pick; ++k)
                        if (ctx.perception.inv[i].item_id == pickaxe_ids[k]) { have_pick = true; break; }
                }
                if (have_pick) ctx.command.hold_slot = obtain::kHoldBestPickaxe;
            }
            // ── VIABILITY VETO / ledge guard (operator 2026-08-08: "transitable != viable") ────
            // The A* refuses >3-block drops BY CONSTRUCTION (safe-drop edges 1-3, hazard column
            // check), so every A*-routed producer is already viable. This choke point covers the
            // RAW walk producers (drives, force-move-style routines, blind pursuit): a commanded
            // plain walk (walk=1, no jump, no attack) whose immediate destination column shows no
            // standable floor within 3 below, is not a wall, and has no water in the fall column
            // is vetoed loud. NOTE the localmap cannot distinguish seen-void from unseen (AIR=0 ==
            // UNKNOWN byte) — the guard therefore also vetoes raw walks into UNKNOWN columns,
            // deliberately: that blind step is exactly how the agent fell into the ravine.
            // Commanded jumps are exempt (A* jump-gap parkour and hop routines are deliberate).
            // BRIDGE exemption: a SNEAKING step is self-guarded — vanilla's sneak edge-clamp
            // physically cannot walk off a lip, and the bridge branch NEEDS to press into void.
            if (ctx.have_perception && ctx.perception.on_ground != 0u
                && !ctx.nav_verified
                && ctx.command.has_move != 0u && ctx.command.walk != 0u
                && ctx.command.attack == 0u && ctx.command.jump == 0u
                && ctx.command.sneak == 0u
                && localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) {
                const std::int32_t gax = static_cast<std::int32_t>(std::floor(ctx.perception.px));
                const std::int32_t gay = static_cast<std::int32_t>(std::floor(ctx.perception.py));
                const std::int32_t gaz = static_cast<std::int32_t>(std::floor(ctx.perception.pz));
                const std::int32_t gtx = static_cast<std::int32_t>(std::floor(ctx.command.move_x));
                const std::int32_t gtz = static_cast<std::int32_t>(std::floor(ctx.command.move_z));
                std::int32_t gdx = (gtx > gax) - (gtx < gax);
                std::int32_t gdz = (gtz > gaz) - (gtz < gaz);
                // FAR targets: sign-of-both-axes fabricates a DIAGONAL first column the walk may
                // never enter (found live at the obstacle-2 turn: target 12 south + 1 east vetoed
                // on the diagonal). The client walks the dominant axis first — when one axis
                // clearly dominates (2x), judge THAT column only. Near-diagonal stays diagonal.
                {
                    const float fdx = ctx.command.move_x - ctx.perception.px;
                    const float fdz = ctx.command.move_z - ctx.perception.pz;
                    const float adx = fdx < 0 ? -fdx : fdx, adz = fdz < 0 ? -fdz : fdz;
                    if      (adx >= 2.0f * adz) gdz = 0;
                    else if (adz >= 2.0f * adx) gdx = 0;
                }
                if (gdx != 0 || gdz != 0) {
                    const int S = sh::localmap::kSide;
                    auto lmc = [&](std::int32_t wx, std::int32_t wy, std::int32_t wz) -> std::uint8_t {
                        const int lx = static_cast<int>(wx - lm_snapshot.origin_x);
                        const int ly = static_cast<int>(wy - lm_snapshot.origin_y);
                        const int lz = static_cast<int>(wz - lm_snapshot.origin_z);
                        if (lx < 0 || ly < 0 || lz < 0 || lx >= S || ly >= S || lz >= S) return 0u;
                        return lm_snapshot.cell[(static_cast<std::size_t>(ly) * S + lz) * S + lx];
                    };
                    const std::int32_t dwx = gax + gdx, dwz = gaz + gdz;
                    const std::uint8_t foot = lmc(dwx, gay, dwz);
                    const std::uint8_t fcat = foot & sh::localmap::kCatMask;
                    // A wall bumps (no fall) and water at foot level is a swim — both viable.
                    const bool wall  = (foot != 0u) && !(foot & sh::localmap::kWalkable)
                                     && fcat != sh::block::WATER;
                    bool floor_near = false, water_below = false;
                    for (int dyv = 0; dyv <= 3 && !floor_near && !water_below; ++dyv) {
                        const std::uint8_t cb = lmc(dwx, gay - dyv, dwz);
                        if (cb & sh::localmap::kWalkable) floor_near = true;
                        if ((cb & sh::localmap::kCatMask) == sh::block::WATER) water_below = true;
                    }
                    if (!wall && !floor_near && !water_below && fcat != sh::block::WATER) {
                        ctx.command.has_move = 0u;
                        ctx.command.walk = 0u;
                        // TWO-TIER TRUST RECONCILIATION (obstacle course 2): the veto must TEACH
                        // the nav, or the A* keeps proposing the same step through a union GHOST
                        // cell (remembered walkable, live void — the world changed) and the guard
                        // keeps vetoing it: an infinite stalemate observed live at (-1,-56,9).
                        // A veto is evidence-grade (the LIVE map shows no floor) — mark the cell
                        // learned-blocked so build_graph drops it and the A* reroutes over REAL
                        // cells. TTL-bounded like any touch-block; re-observation clears it.
                        // NEAR-TARGET GATE: teach ONLY from an immediate follow-step (target ≤2.5
                        // blocks out). A far/stale target's derived column is speculative — marking
                        // from it poisoned real course cells during turns (found live at (-2,13)).
                        {
                            const float tdx = ctx.command.move_x - ctx.perception.px;
                            const float tdz = ctx.command.move_z - ctx.perception.pz;
                            if (tdx * tdx + tdz * tdz <= 6.25f)
                                local_nav_mark_blocked(dwx, gay, dwz, gax, gay, gaz, ctx.perception.game_tick);
                        }
                        std::fprintf(stderr, "[brain] LEDGE GUARD: vetoed raw walk (%+d,%+d) at "
                                     "(%d,%d,%d) — no standable floor within 3 below, no water, "
                                     "not a wall (column may be void OR unseen); cell marked "
                                     "learned-blocked (nav will reroute)\n",
                                     static_cast<int>(gdx), static_cast<int>(gdz),
                                     static_cast<int>(dwx), static_cast<int>(gay),
                                     static_cast<int>(dwz));
                    }
                }
            }
            ctx.command_dirty = false;
            ++commands_written;
            std::fprintf(stderr,
                "[brain] command #%llu seq=%llu move=%u(%.1f,%.1f) walk=%u j=%u sn=%u sp=%u yaw=%.0f pitch=%.0f atk=%u use=%u hold=0x%02X pos=(%.0f,%.0f) say=\"%s\"\n",
                static_cast<unsigned long long>(commands_written),
                static_cast<unsigned long long>(ctx.command.seq),
                static_cast<unsigned>(ctx.command.has_move),
                static_cast<double>(ctx.command.move_x), static_cast<double>(ctx.command.move_z),
                static_cast<unsigned>(ctx.command.walk),
                static_cast<unsigned>(ctx.command.jump), static_cast<unsigned>(ctx.command.sneak),
                static_cast<unsigned>(ctx.command.sprint),
                static_cast<double>(ctx.command.yaw),    static_cast<double>(ctx.command.pitch),
                static_cast<unsigned>(ctx.command.attack), static_cast<unsigned>(ctx.command.use),
                static_cast<unsigned>(ctx.command.hold_slot),
                static_cast<double>(ctx.perception.px), static_cast<double>(ctx.perception.pz),
                ctx.command.say);
        }

        // ── HEARTBEAT PUBLISH (2026-08-08, the flickering-sneak defect) ────────────────────────────
        // The command goes out EVERY loop tick (~20 Hz), decision or not, with a rolling heartbeat
        // byte. Before this, the payload was published only on a NEW decision, and the client's
        // dead-man — which watches command freshness — declared the brain dead 40 ticks (2 s) after
        // the last one. Measured live: with only the standing sneak toggle up, the brain emitted a
        // decision every ~3 s, so the dead-man released EVERY held input on a 3 s cycle:
        //   [10:29:56] dead-man: command seq 752 stale > 40 ticks — releasing all held inputs
        //   [10:29:57] dead-man: command seq advanced (753) — resuming input
        // The operator saw it as the crouch turning itself on and off; at a ledge, with the sneak
        // clamp as the only edge safety, that is a fall.
        // seq is untouched: it still changes ONLY on a real decision, so every one-shot the mod
        // de-dupes on it (craft/smelt/drop/curate/menu/place) keeps firing exactly once.
        if (ctx.have_perception) {
            ++ctx.command.heartbeat;   // u8 rolls over; the mod compares for CHANGE, not order
            auto g = cmd.begin_write();
            cmd.payload() = ctx.command;
        }

        // ── TOUCH-NAV: honest-touch detector (learned-blocked cells) ──────────────────────────────
        // Runs on the FINAL command each tick. A commanded WALK toward an adjacent cell that produces
        // ~0 real horizontal displacement over kTouchStall commanded-walk ticks is honest proof the
        // destination is solid-in-effect (perception marked it walkable; physics refused it — the live
        // dripstone pocket). Marking it makes the nav stop the walk-in-place and mine a real way out.
        if (ctx.have_perception) {
            // STEERING-GATE AWARENESS (obstacle course 2): the client now deliberately HOLDS
            // forward while its heading error is >35° (face-before-walk) — commanded-walk ticks
            // with zero displacement during that alignment are NOT physics refusing the cell, and
            // counting them poisoned every corner of the 1-wide course (tn marks severed the sole
            // edge). Skip touch-counting while the bearing to the move target is outside a cone
            // slightly wider than the client's gate (40° > 35° — never count an aligning tick).
            bool aligning = false;
            {
                const float mdx = ctx.command.move_x - ctx.perception.px;
                const float mdz = ctx.command.move_z - ctx.perception.pz;
                if (mdx * mdx + mdz * mdz > 1e-4f) {
                    const float want_yaw = static_cast<float>(
                        std::atan2(-static_cast<double>(mdx), static_cast<double>(mdz)) * 180.0 / 3.14159265358979);
                    float yerr = want_yaw - ctx.perception.yaw;
                    while (yerr > 180.0f)  yerr -= 360.0f;
                    while (yerr < -180.0f) yerr += 360.0f;
                    aligning = (yerr > 40.0f) || (yerr < -40.0f);
                }
            }
            // BRIDGE exemption: sneak steps creep at ~0.6 b/s and deliberately press against the
            // lip while placing — near-zero displacement is NORMAL there, not blocked physics.
            const bool is_walk = (ctx.command.has_move != 0u) && (ctx.command.walk != 0u)
                              && (ctx.command.attack == 0u) && (ctx.command.sneak == 0u) && !aligning;
            const std::int32_t acx = static_cast<std::int32_t>(std::floor(ctx.perception.px));
            const std::int32_t acy = static_cast<std::int32_t>(std::floor(ctx.perception.py));
            const std::int32_t acz = static_cast<std::int32_t>(std::floor(ctx.perception.pz));
            // Immediate destination cell toward the commanded move target (sign-clamped to |d|≤1).
            const std::int32_t tcx = static_cast<std::int32_t>(std::floor(ctx.command.move_x));
            const std::int32_t tcz = static_cast<std::int32_t>(std::floor(ctx.command.move_z));
            const std::int32_t adx = (tcx > acx) - (tcx < acx);
            const std::int32_t adz = (tcz > acz) - (tcz < acz);
            if (is_walk && (adx != 0 || adz != 0)) {
                touch_detect.idle_run = 0u;
                const std::int32_t dwx = acx + adx;
                const std::int32_t dwz = acz + adz;
                // NOTE (foot-vs-head): a walk's destination is the FOOT cell (acy) for a level step OR
                // acy+1 for a step-up. We do NOT trust command.jump to disambiguate — follow_step
                // (LocalNav.cpp) sets jump whenever the ABSOLUTE step_y>0.4 (always true; a known quirk,
                // re-corrected only on the run_dig_nav path), so it is unreliable on the escape path.
                // Track the destination COLUMN (dwx,dwz) and, on a confirmed stall, block BOTH the foot
                // AND the step-up cell so the walk edge is suppressed whichever level the nav routed to.
                if (!touch_detect.armed || dwx != touch_detect.dwx || dwz != touch_detect.dwz) {
                    touch_detect.armed = true;                       // new destination column → fresh window
                    touch_detect.dwx = dwx; touch_detect.dwy = acy; touch_detect.dwz = dwz;
                    touch_detect.anch_px = ctx.perception.px; touch_detect.anch_pz = ctx.perception.pz;
                    touch_detect.move_ticks = 0u;
                } else {
                    const float ddx = ctx.perception.px - touch_detect.anch_px;
                    const float ddz = ctx.perception.pz - touch_detect.anch_pz;
                    if (ddx*ddx + ddz*ddz >= kTouchNetEps * kTouchNetEps) {
                        touch_detect.anch_px = ctx.perception.px;    // the walk relocated me → no wall here
                        touch_detect.anch_pz = ctx.perception.pz;
                        touch_detect.move_ticks = 0u;
                    } else if (++touch_detect.move_ticks >= kTouchStall) {
                        // Block the destination column at BOTH the foot and the step-up level.
                        local_nav_mark_blocked(dwx, acy,     dwz, acx, acy, acz, ctx.perception.game_tick);
                        local_nav_mark_blocked(dwx, acy + 1, dwz, acx, acy, acz, ctx.perception.game_tick);
                        std::fprintf(stderr, "[brain] TOUCH-NAV learned-blocked (%d,%d/%d,%d) from (%d,%d,%d) "
                            "— walk-in-place %u ticks; %u live blocks\n",
                            static_cast<int>(dwx), static_cast<int>(acy), static_cast<int>(acy + 1),
                            static_cast<int>(dwz), static_cast<int>(acx), static_cast<int>(acy),
                            static_cast<int>(acz), static_cast<unsigned>(kTouchStall),
                            static_cast<unsigned>(local_nav_blocked_count()));
                        touch_detect.anch_px = ctx.perception.px;    // re-anchor; a persisting walk re-marks (refreshes TTL)
                        touch_detect.anch_pz = ctx.perception.pz;
                        touch_detect.move_ticks = 0u;
                    }
                }
            } else if (touch_detect.armed) {
                // Not a walk-toward-a-cell this tick (scan/dig/idle). Tolerate a brief gap; a SUSTAINED
                // idle run disarms (a real pause or a committed dig — not a walk-in-place).
                if (++touch_detect.idle_run >= kTouchIdleReset) touch_detect.armed = false;
            }
        }

        // ── S10 MotionSense (FG-adapted, CPU): residual-motion regions over frame.v1 ──────────
        // Polled at ~5 Hz (every 4th loop of the 20 Hz cortex) to match the SCOUT frame cadence and
        // the ≤5 Hz emit budget. FrameTap re-reads the latest frame each poll; MotionSense runs its
        // Sobel/compensate/cluster work ONLY on a genuinely NEW frame seq (self-gated) — a repeated
        // frame is a cheap no-op. The camera rotation is KNOWN (the perception yaw/pitch the brain
        // commanded) → compensated exactly; each region's `conf` scales down with translation speed.
        if (frame_tap.is_open() && ctx.have_perception && (loop_n % 4u) == 0u) {
            if (frame_tap.try_latest(&motion_frame, &motion_hdr)) {
                if (motion_hdr.game_tick) tel_frame_tick = motion_hdr.game_tick;   // OLA-2 sense: fage source
                // New-frame id: prefer the capture wall-stamp; fall back to the game tick (synthetic).
                const std::uint64_t fseq = motion_hdr.stamp_ns ? motion_hdr.stamp_ns
                                                               : motion_hdr.game_tick;
                const int mn = motion_sense.feed(
                    motion_frame.px, motion_hdr.w, motion_hdr.h, fseq,
                    ctx.perception.yaw, ctx.perception.pitch,
                    ctx.perception.px, ctx.perception.py, ctx.perception.pz,
                    ctx.perception.game_tick);
                if (motion_sense.processed_last() && mn > 0) {
                    EventLog::MotionRegion mr[MotionSense::kMaxRegions];
                    const int nn = (mn < MotionSense::kMaxRegions) ? mn : MotionSense::kMaxRegions;
                    const MotionSense::Region* rs = motion_sense.regions();
                    for (int i = 0; i < nn; ++i) {
                        mr[i].cx = rs[i].cx;  mr[i].cy = rs[i].cy;  mr[i].size = rs[i].size;
                        mr[i].mag = rs[i].mag; mr[i].dir = rs[i].dir; mr[i].conf = rs[i].conf;
                    }
                    event_log.motion(ctx.perception.game_tick, mr, static_cast<std::uint32_t>(nn));
                }
            }
        }

        // ── OLA-2 telemetry: "sense" — perception health (~1/min). fan = fraction of the FOV fan with a
        // valid (non-degenerate) depth reading; walk = walkable-cell count from the live localmap (cells
        // with the kWalkable stand-here bit); seen = SEENMAP P1 persistent seen-voxel count (Σ n_seen); fage /
        // lage = frame.v1 / localmap.v1 staleness in ms, derived from the game-tick lag × 50 ms/tick
        // (no wall clock needed). A collapsed grifo shows as a large lage / a frozen fan.
        if (ctx.have_perception
                && (tel_sense_tick == 0u || ctx.perception.game_tick - tel_sense_tick >= kSenseEveryTicks)) {
            tel_sense_tick = ctx.perception.game_tick;
            std::uint32_t fan_valid = 0u;
            for (int i = 0; i < sh::RawPerception::kVisRays; ++i)
                if (ctx.perception.vision[i].dist > 0.01f) ++fan_valid;
            const float fan = static_cast<float>(fan_valid)
                            / static_cast<float>(sh::RawPerception::kVisRays);
            std::uint32_t walk = 0u, lage = 0u;
            if (localmap_open && localmap_r.try_read_consistent(&lm_snapshot)) {
                for (std::size_t i = 0; i < sh::localmap::kCells; ++i)
                    if (lm_snapshot.cell[i] & sh::localmap::kWalkable) ++walk;
                lage = (ctx.perception.game_tick >= lm_snapshot.game_tick)
                     ? static_cast<std::uint32_t>((ctx.perception.game_tick - lm_snapshot.game_tick) * 50u) : 0u;
            }
            const std::uint32_t fage = (frame_tap.is_open() && tel_frame_tick != 0u
                                        && ctx.perception.game_tick >= tel_frame_tick)
                                     ? static_cast<std::uint32_t>((ctx.perception.game_tick - tel_frame_tick) * 50u) : 0u;
            // SEENMAP P1: seen = the persistent seen-voxel count (Σ n_seen over resident chunks — cheap).
            const std::uint32_t seen_ct = static_cast<std::uint32_t>(seen_map.seen_cells_fast());
            event_log.sense(ctx.perception.game_tick, fan, walk, seen_ct, fage, lage);
        }

        // ── S2 ProgressReader (~1 Hz call, self-throttled to >=2 s real reads): poll the read-only save
        // read-back in the slow section. On a Fresh snapshot with versioned advancement data: (a) rebuild
        // the done-bitset over the WorldGraph goal-index space (goal_index_of), (b) emit event_log.adv(
        // goal_index) for each NEWLY-done advancement (dedup via adv_emitted — this closes P4's honestly-
        // unwired adv hook), (c) flip have_adv_data so the goal drive above prefers next_goal(p, adv_done).
        // MissingFile (no save dir) resets the snapshot -> have_adv_data goes false -> the loop degrades to
        // today's behavior exactly. The emitted "adv" id is the WorldGraph goal_index (-> goal_adv_id str).
        if (ctx.have_perception && loop_n % 20 == 0) {
            const std::uint64_t pnow_ms = static_cast<std::uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now().time_since_epoch()).count());
            const ProgressPollStatus pst = progress_reader.poll(pnow_ms);
            const ProgressSnapshot&  psnap = progress_reader.snapshot();
            have_adv_data = (psnap.advancements_data_version != 0u);
            if (pst == ProgressPollStatus::Fresh && have_adv_data) {
                adv_done = GoalBitset{};   // rebuild from the fresh snapshot (~0.5 Hz; not the hot path)
                const std::uint16_t nd = psnap.done_count < ProgressSnapshot::kMaxDone
                                       ? psnap.done_count : ProgressSnapshot::kMaxDone;
                for (std::uint16_t i = 0u; i < nd; ++i) {
                    const std::uint16_t gi = world_graph.goal_index_of(psnap.done_ids[i]);
                    if (gi == kInvalidGoal) continue;
                    adv_done.set(gi);
                    if (!adv_emitted.test(gi)) {
                        event_log.adv(ctx.perception.game_tick, gi);   // id = WorldGraph goal_index
                        adv_emitted.set(gi);
                    }
                }
            }
        }

        // ── Mind dashboard (~2 Hz): emit the brain's live logic state as JSON for the supervisor's
        // viewer (apps/voyager_agent/tools/mindview/). Minimal — a plain JSON file dump, no heavy
        // artifacts. Honest: it mirrors what the brain already decided this tick (incl. is_day tri-state).
        if (ctx.have_perception && loop_n % 10 == 0) {
            const MaintainResult hud_mg = select_maintenance_goal(ctx.perception, all_goals, n_all_goals);
            const auto& vt = ctx.perception.vitals;
            int hud_host = 0, hud_pass = 0;
            const int hud_ec = ctx.perception.entity_count > sh::RawPerception::kMaxEnt
                             ? sh::RawPerception::kMaxEnt : static_cast<int>(ctx.perception.entity_count);
            for (int i = 0; i < hud_ec; ++i) {
                const std::uint8_t c = ctx.perception.entities[i].cat;
                if (c == sh::ent::HOSTILE || c == sh::ent::CREEPER) ++hud_host;
                else if (c == sh::ent::PASSIVE) ++hud_pass;
            }
            const char* hud_drv = survival_overriding ? "survival" : (det_move ? "explore" : "plan");
            std::FILE* mf = std::fopen(mindview_path, "wb");
            if (mf) {
                // OBTAIN Phase A: the "how to get it" object for the dashboard's strategy panel.
                const unsigned ob_k = static_cast<unsigned>(obtain_plan.kind);
                const unsigned ob_m = static_cast<unsigned>(obtain_plan.method);
                const char* ob_prim = (have_obtain_plan && ob_k < 8u) ? kPrimName[ob_k] : "none";
                const char* ob_meth = (have_obtain_plan && ob_m < 7u) ? kMethName[ob_m] : "none";
                const char* ob_tgt  = (have_obtain_plan && obtain_plan.want_item_id != 0u)
                                    ? item_tbl.name_of(obtain_plan.want_item_id) : "none";
                std::fprintf(mf,
                    "{\"tick\":%llu,\"say\":\"%s\","
                    "\"goal\":{\"name\":\"%s\",\"source\":\"%s\",\"digest\":\"%s\"},"
                    "\"plan\":%d,\"arbiter\":{\"driver\":\"%s\",\"survival\":%d,\"threat\":\"%s\",\"urgency\":%.0f,\"action_value\":%.0f},"
                    "\"vitals\":{\"is_day\":%d,\"health\":%.0f,\"food\":%u,\"can_see_sky\":%d,\"light\":%d,\"on_fire\":%d,\"weather\":%d,\"xp\":%d},"
                    "\"perception\":{\"entities\":%u,\"hostiles\":%d,\"passives\":%d},"
                    "\"command\":{\"has_move\":%u,\"walk\":%u,\"attack\":%u,\"use\":%u,\"craft\":%u,\"smelt\":%u,\"pos\":[%.0f,%.0f,%.0f]},"
                    "\"obtain\":{\"primitive\":\"%s\",\"method\":\"%s\",\"target_item\":\"%s\",\"target_y\":%d,\"current_y\":%d},"
                    "\"maintenance\":[",
                    static_cast<unsigned long long>(ctx.perception.game_tick), ctx.command.say,
                    hud_mg.has_goal ? item_tbl.name_of(hud_mg.goal_item) : "(bootstrap)",
                    hud_mg.has_goal ? "maintenance" : "bootstrap", hud_wg,
                    static_cast<int>(plan_kind), hud_drv, survival_overriding ? 1 : 0, threat_name(bb.threat),
                    static_cast<double>(bb.threat_urgency), static_cast<double>(ctx.action_value),
                    vt.is_day, static_cast<double>(ctx.perception.health), static_cast<unsigned>(ctx.perception.food),
                    vt.can_see_sky, vt.light_level, vt.on_fire, vt.weather, vt.xp_level,
                    static_cast<unsigned>(ctx.perception.entity_count), hud_host, hud_pass,
                    static_cast<unsigned>(ctx.command.has_move), static_cast<unsigned>(ctx.command.walk),
                    static_cast<unsigned>(ctx.command.attack), static_cast<unsigned>(ctx.command.use),
                    static_cast<unsigned>(ctx.command.craft_item), static_cast<unsigned>(ctx.command.smelt_item),
                    static_cast<double>(ctx.perception.px), static_cast<double>(ctx.perception.py),
                    static_cast<double>(ctx.perception.pz),
                    ob_prim, ob_meth, ob_tgt,
                    static_cast<int>(have_obtain_plan ? obtain_plan.locate_y : 0),
                    static_cast<int>(ctx.perception.py));
                for (int i = 0; i < n_all_goals; ++i) {
                    const MaintenanceGoal& g = all_goals[i];
                    const std::uint32_t have = RecipePlanner::count_item(ctx.perception, g.item);
                    std::fprintf(mf,
                        "%s{\"kind\":%u,\"name\":\"%s\",\"need\":%u,\"have\":%u,\"sat\":%d,\"active\":%d,\"prio\":%.0f}",
                        i ? "," : "", static_cast<unsigned>(g.kind), item_tbl.name_of(g.item),
                        static_cast<unsigned>(g.min_count), have, (have >= g.min_count) ? 1 : 0,
                        (hud_mg.has_goal && g.item == hud_mg.goal_item) ? 1 : 0, static_cast<double>(g.priority));
                }
                std::fprintf(mf, "],\"inv\":[");   // the held inventory → the viewer marks tree nodes obtained
                int hud_in = 0;
                const int hud_ic2 = ctx.perception.inv_count > sh::RawPerception::kMaxInv
                                  ? sh::RawPerception::kMaxInv : static_cast<int>(ctx.perception.inv_count);
                for (int i = 0; i < hud_ic2; ++i) {
                    if (ctx.perception.inv[i].item_id == 0u) continue;
                    std::fprintf(mf, "%s{\"name\":\"%s\",\"count\":%u}", hud_in++ ? "," : "",
                        item_tbl.name_of(ctx.perception.inv[i].item_id),
                        static_cast<unsigned>(ctx.perception.inv[i].count));
                }
                std::fprintf(mf, "]}\n");
                std::fclose(mf);
            }
        }

        // ── OLA-2 telemetry: "cmd" — the 1 Hz command-stream aggregate. Accumulates THIS tick's decided
        // command (the flags are cleared at the loop top, so they reflect this tick's decision) and emits
        // once per ~1 s window. aps/ups = the fraction of window ticks the brain DECIDED attack/use (the
        // command-decision duty, not the mod's applied-hold); mv = any movement decided; yvar = yaw
        // variance over the window (the signal that caught the in-place spin); cps = real commands
        // written/s; pd = perception game_tick advance over the window (0 ⇒ a STALE grifo); say = current.
        if (ctx.have_perception) {
            if (!tel_cmd_primed) {
                tel_cmd_win_written = commands_written;
                tel_cmd_win_tick    = ctx.perception.game_tick;
                tel_cmd_primed      = true;
            }
            ++tel_cmd_ticks;
            if (ctx.command.attack != 0u) ++tel_cmd_atk;
            if (ctx.command.use    != 0u) ++tel_cmd_use;
            if (ctx.command.has_move != 0u || ctx.command.walk != 0u) tel_cmd_mv = true;
            const double y = static_cast<double>(ctx.command.yaw);
            tel_cmd_yaw_sum += y; tel_cmd_yaw_sq += y * y;
            if (tel_cmd_ticks >= kCmdWindowTicks) {
                const double n    = static_cast<double>(tel_cmd_ticks);
                const double mean = tel_cmd_yaw_sum / n;
                double yvar = tel_cmd_yaw_sq / n - mean * mean; if (yvar < 0.0) yvar = 0.0;
                const float aps = static_cast<float>(tel_cmd_atk) / static_cast<float>(tel_cmd_ticks);
                const float ups = static_cast<float>(tel_cmd_use) / static_cast<float>(tel_cmd_ticks);
                const float cps = static_cast<float>(commands_written - tel_cmd_win_written)
                                / (static_cast<float>(tel_cmd_ticks) * 0.05f);
                const std::uint32_t pd = (ctx.perception.game_tick >= tel_cmd_win_tick)
                                       ? static_cast<std::uint32_t>(ctx.perception.game_tick - tel_cmd_win_tick) : 0u;
                event_log.cmd(ctx.perception.game_tick, aps, ups, tel_cmd_mv,
                              static_cast<float>(yvar), cps, pd, ctx.command.say);
                tel_cmd_ticks = 0u; tel_cmd_atk = 0u; tel_cmd_use = 0u; tel_cmd_mv = false;
                tel_cmd_yaw_sum = 0.0; tel_cmd_yaw_sq = 0.0;
                tel_cmd_win_written = commands_written; tel_cmd_win_tick = ctx.perception.game_tick;
            }
        }

        ++loop_n;
        std::this_thread::sleep_for(50ms);   // ~20 Hz
    }

    std::puts("\n[brain] shutting down — joining async worker...");
    VoyagerOllamaClientShutdown::shutdown_async_worker();
    if (landmarks.save(lm_path))   // Foundation C2: persist the place-book on exit (survives restart)
        std::printf("[brain] landmark place-book saved (%d known) to %s\n", landmarks.size(), lm_path);
    if (route_graph.save(world_key))   // P6: persist the learned route graph on exit (survives restart)
        std::printf("[brain] route-graph saved (%d edges) key='%s'\n", route_graph.edge_count(), world_key);
    seen_map.shutdown();               // SEENMAP P1: cold-save every dirty seen chunk on clean exit (survives restart)
    std::printf("[brain] seenmap saved (%zu chunks resident, %zu seen cells) to %s\n",
                seen_map.resident_count(), seen_map.seen_cells_fast(), seen_map.file_path());
    event_log.close();   // P4: flush + close the telemetry log (the static dtor also would; explicit here)
    std::printf("[brain] wrote %llu command(s). Bye.\n",
                static_cast<unsigned long long>(commands_written));
    return 0;
}
// Made with my soul - Swately <3
