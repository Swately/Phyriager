# apps/voyager_agent/CMakeLists.txt
# phyriad_voyager_agent_lib + voyager_agent exe + tests.
#
# Phyriad-side Voyager-class agent: perceives a Minecraft-like world via DataTap,
# plans via VoyagerPlannerLogic (qwen3:14b Planner), and acts through the `tools`
# registry. Tested mock-first against MockWorld (no Minecraft, no Ollama for the
# loop test). See docs/planning/VOYAGER_AGENT_DESIGN.md §2 + §7 (S4 row).
#
# Gate: PHYRIAD_BUILD_VOYAGER (default OFF). PHYRIAD_BUILD_CATALOG MUST be ON.
# S1/S2/S3 source files are listed below; the build fails until those Sonnet sessions
# land their paths — expected per VOYAGER_AGENT_DESIGN §7: "supervisor does the final
# build." Source paths follow §2 exactly.

cmake_minimum_required(VERSION 3.20)
project(voyager_agent LANGUAGES CXX)

# ── Prerequisite guard ─────────────────────────────────────────────────────────
# voyager_agent requires the tools pillar (VOYAGER_AGENT_DESIGN §1 decision B').
if(NOT PHYRIAD_BUILD_CATALOG AND NOT TARGET phyriad_catalog)
    message(FATAL_ERROR
        "apps/voyager_agent requires PHYRIAD_BUILD_CATALOG=ON "
        "(or phyriad_catalog already a configured target). "
        "Re-run cmake with -DPHYRIAD_BUILD_CATALOG=ON -DPHYRIAD_BUILD_VOYAGER=ON.")
endif()

# ── Standalone-build fallback (mirrors master_holon/CMakeLists.txt pattern) ───
# When configured standalone (not via the root CMakeLists.txt), pull in the
# framework deps so the project configures without the full tree.
foreach(_dep IN ITEMS phyriad_hal phyriad_schema phyriad_catalog
                      phyriad_architecture phyriad_holons phyriad_ipc phyriad_search)
    if(NOT TARGET ${_dep})
        string(REPLACE "phyriad_" "" _dep_dir "${_dep}")
        add_subdirectory(
            ${CMAKE_CURRENT_SOURCE_DIR}/../../framework/${_dep_dir}
            ${CMAKE_CURRENT_BINARY_DIR}/${_dep}
        )
    endif()
endforeach()

# ── RoutineScript v1 codegen (ROUTINE_AUTOMATA §9 inc 8) ─────────────────────
# brain/data/routines/*.routine.json is the source of truth; tools/routine_codegen.py
# validates each file (validate_routine.py runs first — the admission gate) and emits
# build_routine_catalog() as C++ POD initializers. Generated into the BUILD tree so the
# source tree carries no artifact; regenerates when a routine, a registry, the schema,
# or the toolchain scripts change.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(ROUTINE_CATALOG_GEN ${CMAKE_CURRENT_BINARY_DIR}/routine_catalog.gen.cpp)
file(GLOB ROUTINE_JSONS CONFIGURE_DEPENDS
     ${CMAKE_CURRENT_SOURCE_DIR}/data/routines/*.routine.json)
add_custom_command(
    OUTPUT ${ROUTINE_CATALOG_GEN}
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/../tools/routine_codegen.py
            --out ${ROUTINE_CATALOG_GEN}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/../tools/routine_codegen.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../tools/validate_routine.py
            ${CMAKE_CURRENT_SOURCE_DIR}/../tools/phyriager_paths.py
            ${ROUTINE_JSONS}
            ${CMAKE_CURRENT_SOURCE_DIR}/data/routines/routine.schema.json
            ${CMAKE_CURRENT_SOURCE_DIR}/data/routines/permitted_actions.json
            ${CMAKE_CURRENT_SOURCE_DIR}/data/routines/perception_fields.json
    COMMENT "routine_codegen: data/routines/*.routine.json -> routine_catalog.gen.cpp"
    VERBATIM)

# ── phyriad_voyager_agent_lib ─────────────────────────────────────────────────
# Aggregates all Sonnet sessions' source deliverables:
#   S2 — ~17 game tools as DispatchFn (each .cpp registers one tool on MockWorld
#         via ctx-threaded captureless fn; no heap, noexcept, dogma 1+9)
#   S2 — MockWorld.cpp (deterministic in-memory game backend)
#   S3 — VoyagerPlannerLogic.cpp (tick loop; Ollama HTTP async; dogma 1+8+9)
#
# The lib is STATIC so the test executables below link it without duplicate symbols.
# Build fails until S2 and S3 land their .cpp paths — expected (supervisor builds).
add_library(phyriad_voyager_agent_lib STATIC
    # Project-root resolution — every default path derives from the running executable
    # (2026-08-02: replaced 36 hardcoded `G:/Phyriager/...` defaults across 17 files).
    src/ProjectPaths.cpp

    # Symbolic item ids resolved BY NAME from the loaded table (G-12: they used to be
    # compiled-in numbers, and the 26.2 harvest moved 84% of them).
    src/ItemIds.cpp

    # LLM-operator command channel — routine-level actuation over a state-dir JSONL (no ABI)
    src/OperatorInbox.cpp
    src/ChatGate.cpp

    # S2 — action tools (CapabilityTag::GAME_ACTION)
    src/tools/place_block.cpp
    src/tools/break_block.cpp
    src/tools/move_to.cpp
    src/tools/look_at.cpp
    src/tools/attack_entity.cpp
    src/tools/craft_item.cpp
    src/tools/send_chat.cpp
    src/tools/sleep_in_bed.cpp
    # S2 — perception tools (CapabilityTag::GAME_PERCEPTION)
    src/tools/query_inventory.cpp
    src/tools/query_position.cpp
    src/tools/query_nearby_blocks.cpp
    src/tools/query_nearby_entities.cpp
    src/tools/query_health.cpp
    src/tools/query_biome.cpp
    # S2 — mission/meta tools (CapabilityTag::META)
    src/tools/start_mission.cpp
    src/tools/complete_mission.cpp
    src/tools/checkpoint_skill.cpp
    # S2 — tool registration aggregator (DEFINES register_voyager_tools)
    src/tools/ToolCatalog.cpp
    # S2 — mock world backend
    src/MockWorld.cpp
    # S3 — planner tick loop + Ollama async client (replicated from master_holon)
    src/VoyagerPlannerLogic.cpp
    # Bridge — DataTap backend over architecture Publisher/Subscriber rings (§8, Phase 1a)
    src/BridgeDataTap.cpp
    # Mock — DataTap backend synthesising perception PODs from MockWorld (Phase 1b)
    src/MockDataTap.cpp
    # Action — tool_call → GameAction translation for the emit_action path (Phase 1c)
    src/tools/ActionTranslator.cpp
    # Grifo — DataTap backend over the cross-process SHM grifo (external brain, step 2)
    src/ShmDataTap.cpp
    # Holonic fleet — fast rule-based Reflex holon (Stage 1: survival reflexes)
    src/ReflexHolon.cpp
    # Holonic fleet — Verifier holon (FR-PHYRIAGER-1: outcome verification)
    src/VerifierHolon.cpp
    # Perception cortex — Vista layer 2 (FR-PHYRIAGER-4: egocentric decaying spatial memory)
    src/PerceptionCortex.cpp
    # Frame tap — Vista-2 SHM frame reader (FR-PHYRIAGER-5 slice 5a: transport + instrumentation)
    src/FrameTap.cpp
    # Hi-res frame tap — INSPECT mode reader (FR-PHYRIAGER-6)
    src/FrameHiTap.cpp
    # OBSERVE→DECIDE→COMMIT cycle — deliberate planner/exploration FSM (FR-PHYRIAGER-7)
    src/ObserveDecideCommit.cpp
    # Drop knowledge — public loot tables for outcome-aware verification (FR-PHYRIAGER-9)
    src/DropKnowledge.cpp
    # Block table — fine block identity (chop-aim + planner digest) (FR-PHYRIAGER-10)
    src/BlockTable.cpp
    # Item table — fine item identity (name<->id) for counting (FR-PHYRIAGER-11)
    src/ItemTable.cpp
    # Recipe book — public crafting recipes as countable data (FR-PHYRIAGER-11)
    src/RecipeBook.cpp
    # Recipe planner — data-driven tech-tree planner consuming the search pillar (FR-PHYRIAGER-11)
    src/RecipePlanner.cpp
    # World graph — unified CRAFT/SMELT/MINE/MOB_DROP/GATHER + advancements (WorldModel Foundation A)
    src/WorldGraph.cpp
    # Landmark memory — persistent world-coord-keyed place-book (Foundation C1)
    src/LandmarkMemory.cpp
    # Local nav — nav-graph + A* path analysis + obstruction diagnosis (Foundation B1a)
    src/LocalNav.cpp
    src/NavSolvers.cpp          # PF1 v2 — the invocable stall-breakers (a PROGRAM over LocalNav)
    # Recovery maneuver toolkit — diagnosis → maneuver → command (Foundation B1b)
    src/Recovery.cpp
    # Survival vitals — hunger/eat, low-health, fire-lava decision function (SURVIVAL · VITALS)
    src/SurvivalVitals.cpp
    # Combat decision — honest hostile/creeper threat response (SURVIVAL · COMBAT)
    src/Combat.cpp
    # Explore / surface-return drive — deterministic locomotion backstop when idle (B1 goal seam)
    src/ExploreDrive.cpp
    # Survival shelter — night dig-in / wall-up defensive decision function (SURVIVAL · SHELTER)
    src/Shelter.cpp
    # Survival drives — Air / Footing / Exit / Rest instinct modules (DRIVE-CORE §2)
    src/SurvivalDrives.cpp
    # Progress Watchdog — goal-agnostic stall detector for instrumental escalation (WD-A)
    src/ProgressWatchdog.cpp
    # Hunt & cook food loop — kill a seen passive + smelt raw→cooked (LOOPS · MP-1a)
    src/HuntCook.cpp
    # Farming & husbandry — harvest/plant/till crops + breed animals (LOOPS · MP-1b)
    src/Farming.cpp
    # Equipment economy — durability→craft-replace, equip armour, tier up (LOOPS · MP-2)
    src/Equipment.cpp
    # Expedition — MP-6 directed long-range biome/structure exploration drive (LATE / progression)
    src/Expedition.cpp
    # Mining & resource descent — staircase to the ore's Y band + safe branch-mine (LOOPS · MP-4)
    src/Mining.cpp
    # Base, storage & inventory — chests/deposit/withdraw/torch/return-to-base (LOOPS · MP-3)
    src/Base.cpp
    # XP, enchanting & repair — build station/enchant/anvil-repair/combine (LOOPS · MP-5)
    src/Enchanting.cpp
    # MP-0 maintenance-goal selector — the spine that picks the standing goal to keep (LOOPS)
    src/MaintenanceGoals.cpp
    # OBTAIN · Phase B — the obtain executor: WorldPlan → command, reusing Mining/HuntCook strategies
    src/ObtainExecutor.cpp
    # BUILD-A — diff-driven build planner + scaffold synthesis (PHYRIAGER_CONSTRUCTION)
    src/BuildPlanner.cpp
    src/Structures.cpp
    # DRIVE-LIGHT (§1) — Vision/Light instinct: "it's dark → place a torch"
    src/VisionLight.cpp
    # INV-A — marginal item-utility ranker (hotbar curation / discard order / capacity)
    src/InventoryUtility.cpp
    # P4 (ADVANCEMENT_GRAPH S5) — append-only JSONL telemetry event log (plan/prim/stuck/llm/pos)
    src/EventLog.cpp
    # P6 (S7) — persistent waypoint-edge route graph + measured traversal costs
    src/RouteGraph.cpp
    # P7 (S8) — context-keyed lessons store, evidence-linked
    src/Lessons.cpp
    # S2 — save read-back: advancements bitset + composite death truth
    src/ProgressReader.cpp
    # S10 — MotionSense: FG-adapted motion/contour perception (CPU, rotation-compensated)
    src/MotionSense.cpp
    # MOVEMENT_CATALOG P0 (S1) — MotionScript: tick-precise movement-technique executor + P0 scripts
    src/MotionScript.cpp
    # ROUTINE_LIBRARY §4.5 — the COMPOSITE AUTOMATON: routines as states, typed completion records
    # as the alphabet. Pure transitions + the .composite.bin loader (no executor: the brain posts).
    src/CompositeRunner.cpp
    # ROUTINE_AUTOMATA §9 — codegen'd JSON routine catalog (generated above, build tree)
    # (also carries build_composite_catalog for the routineautomaton.v1 composites)
    ${ROUTINE_CATALOG_GEN}
    # SEENMAP P0 (S1) — SeenMap: persistent seen-voxel memory store (honest merge + per-slot persist)
    src/SeenMap.cpp
)

target_include_directories(phyriad_voyager_agent_lib PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    # FR-PHYRIAGER-5 5c: stb_image_write.h vendorized here (MIT/PD).
    ${CMAKE_CURRENT_SOURCE_DIR}
)

target_compile_features(phyriad_voyager_agent_lib PUBLIC cxx_std_23)

target_link_libraries(phyriad_voyager_agent_lib PUBLIC
    phyriad_catalog
    phyriad_architecture
    phyriad_holons
    phyriad_schema
    phyriad_hal
    phyriad_ipc           # ShmChannels.hpp — the cross-process grifo (ShmRegion)
    phyriad_search        # FR-PHYRIAGER-11 — AND-OR plan_backward over the crafting graph
)

# Win32: VoyagerPlannerLogic replicates master_holon's WinHTTP-based OllamaClient.
if(WIN32)
    target_link_libraries(phyriad_voyager_agent_lib PUBLIC winhttp)
    target_compile_definitions(phyriad_voyager_agent_lib PRIVATE
        WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

if(MSVC)
    target_compile_options(phyriad_voyager_agent_lib PRIVATE /W4)
else()
    target_compile_options(phyriad_voyager_agent_lib PRIVATE -Wall -Wextra -Wpedantic)
endif()

# MinGW: statically embed the GCC runtime to avoid libgcc_s_seh-1.dll / libwinpthread
# search failures when ctest runs without the MinGW bin in PATH.
# Same fix applied in apps/master_holon/CMakeLists.txt (see the comment there).
if(MINGW)
    target_link_options(phyriad_voyager_agent_lib INTERFACE
        -static-libgcc -static-libstdc++)
endif()

# ── voyager_agent executable ──────────────────────────────────────────────────
# Standalone runner: MockWorld + demo agent loop. Default mode = mock (no Ollama,
# no Minecraft). See src/main.cpp for the --help message and env-var switches.
add_executable(voyager_agent src/main.cpp)

target_compile_features(voyager_agent PRIVATE cxx_std_23)
target_link_libraries(voyager_agent PRIVATE phyriad_voyager_agent_lib)

if(WIN32)
    target_compile_definitions(voyager_agent PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

if(MSVC)
    target_compile_options(voyager_agent PRIVATE /W4)
else()
    target_compile_options(voyager_agent PRIVATE -Wall -Wextra)
endif()

if(MINGW)
    target_link_options(voyager_agent PRIVATE -static-libgcc -static-libstdc++)
endif()

# ── phyriager_brain executable (grifo step 2) ─────────────────────────────────
# The external Phyriad brain: opens the SHM grifo, runs VoyagerPlannerLogic over an
# SHM-backed DataTap, and writes RawCommand back to Minecraft. Runs OUTSIDE the game
# and hot-restarts without it. Requires qwen3:14b via Ollama. See src/phyriager_brain.cpp.
add_executable(phyriager_brain src/phyriager_brain.cpp)

target_compile_features(phyriager_brain PRIVATE cxx_std_23)
target_link_libraries(phyriager_brain PRIVATE phyriad_voyager_agent_lib)

if(WIN32)
    target_compile_definitions(phyriager_brain PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

if(MSVC)
    target_compile_options(phyriager_brain PRIVATE /W4)
else()
    target_compile_options(phyriager_brain PRIVATE -Wall -Wextra)
endif()

if(MINGW)
    # Fully self-contained: -static-libgcc/-static-libstdc++ left libwinpthread-1.dll as the ONE
    # remaining MinGW runtime dependency (verified with objdump -p). The brain is deployed by
    # copying the exe to a machine that has no toolchain, so a single missing DLL there means "it
    # does not start" with no useful message. `-static` folds that last one in; everything else it
    # imports is a Windows system DLL (KERNEL32, WINHTTP, the UCRT api-ms-win-crt-* set).
    target_link_options(phyriager_brain PRIVATE -static-libgcc -static-libstdc++ -static)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
# voyager_pods_test  — S1: sizeof static_asserts + PHYRIAD_ASSERT_POD (S1 delivers)
# voyager_tools_test — S2: each of the ~17 tools round-trips on MockWorld (S2 delivers)
# voyager_loop_test  — S4: stubbed-LLM dispatch loop → GameAction emission (this session)
#
# All tests link phyriad_voyager_agent_lib so they share the registered tool set.
# Each test source is guarded with if(EXISTS ...) so missing S1/S2 test files don't
# block the S4 voyager_loop_test from being added.
if(BUILD_TESTING OR PHYRIAD_BUILD_TESTS)
    include(CTest)

    foreach(_test_name
            voyager_pods_test
            voyager_tools_test
            voyager_loop_test
            voyager_bridge_test
            voyager_perception_test
            voyager_action_test
            voyager_shm_test
            voyager_brain_test
            voyager_frame_test
            voyager_vision_test
            voyager_inspect_test
            voyager_odc_test
            voyager_drops_test
            voyager_blocktable_test
            voyager_planner_test
            voyager_worldmodel_test
            voyager_placebook_test
            voyager_placebook_c2_test
            voyager_recovery_test
            voyager_localnav_test
            voyager_navsolvers_test
            voyager_vitals_test
            voyager_combat_test
            voyager_explore_test
            voyager_shelter_test
            voyager_drives_test
            voyager_watchdog_test
            voyager_smelt_test
            voyager_substrate_test
            voyager_huntcook_test
            voyager_farming_test
            voyager_equipment_test
            voyager_expedition_test
            voyager_mining_test
            voyager_base_test
            voyager_enchant_test
            voyager_maintenance_test
            voyager_obtain_test
            voyager_build_test
            voyager_visionlight_test
            voyager_invutil_test
            voyager_routegraph_test
            voyager_lessons_test
            voyager_progress_test
            voyager_motion_test
            voyager_eventlog_test
            voyager_motionscript_test
            voyager_seenmap_test
            voyager_operator_test
            # §4.7 point 4 — the runtime routine loader's PARITY GATE (also the --dump reference
            # emitter tools/routine_compile.py --parity measures the Python emission against).
            voyager_routinebin_test
            # §4.5 — the COMPOSITE AUTOMATON: the pure runner's behaviour + the composite .bin
            # parity gate (its own --dump reference emitter).
            voyager_composite_test)
        set(_src ${CMAKE_CURRENT_SOURCE_DIR}/tests/${_test_name}.cpp)
        if(EXISTS ${_src})
            add_executable(${_test_name} tests/${_test_name}.cpp)
            target_compile_features(${_test_name} PRIVATE cxx_std_23)
            target_link_libraries(${_test_name} PRIVATE phyriad_voyager_agent_lib)
            if(WIN32)
                target_compile_definitions(${_test_name} PRIVATE
                    WIN32_LEAN_AND_MEAN NOMINMAX)
            endif()
            if(MSVC)
                target_compile_options(${_test_name} PRIVATE /W4)
            else()
                target_compile_options(${_test_name} PRIVATE -Wall -Wextra)
            endif()
            if(MINGW)
                target_link_options(${_test_name} PRIVATE
                    -static-libgcc -static-libstdc++)
            endif()
            add_test(NAME ${_test_name} COMMAND ${_test_name})
            set_tests_properties(${_test_name} PROPERTIES LABELS "voyager")
        endif()
    endforeach()
endif()

# Made with my soul - Swately <3
