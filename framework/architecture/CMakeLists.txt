# framework/architecture/CMakeLists.txt
# phyriad_architecture — HMAS substrate pillar.
#
# Shipping layers: L1 (Substrate facade + Segment wrapper + AtomicView, P0),
# L2a (Publisher<T> + Subscriber<T> + named registry, P1),
# L2b (Blackboard / Category<F, SlotCount>, P2 — SHM-backed seqlock K/V),
# L2c (PheromoneChannel<T, GridSide>, P1-companion — 2D grid + decay).
# L3 (Holon), L4 (Holarchy), L5 (HMAS dynamics) land in P3-P7 per
# docs/planning/ARCHITECTURE_MASTER_PLAN.md §7.
#
# Direct dependencies (verified by scripts/verify_canon_deps.py):
#   phyriad_hal       — kDestructivePad, memory-order wrappers, Timestamp
#   phyriad_schema    — Error / ErrorCode, PodMessage<T>, schema_hash<T>()
#   phyriad_ipc       — ShmRegion<H, P> (the thing L1 wraps)
#   phyriad_transport — Ring<T, Cap> (the thing L2a wraps; added at P1)
#
# P2 adds nothing new. P3+ adds phyriad_topology, phyriad_holons,
# phyriad_stigmergy.
#
cmake_minimum_required(VERSION 3.20)
project(phyriad_architecture LANGUAGES CXX)

# ── Standalone dependency resolution ─────────────────────────────────────────
foreach(_dep schema hal transport ipc)
    if(NOT TARGET phyriad_${_dep})
        add_subdirectory(
            ${CMAKE_CURRENT_SOURCE_DIR}/../${_dep}
            ${CMAKE_CURRENT_BINARY_DIR}/phyriad_${_dep}
        )
    endif()
endforeach()

# ── Library (STATIC) ──────────────────────────────────────────────────────────
add_library(phyriad_architecture STATIC
    src/Substrate.cpp
    src/detail/RingChannelRegistry.cpp
)

target_include_directories(phyriad_architecture PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(phyriad_architecture PUBLIC cxx_std_23)

target_link_libraries(phyriad_architecture PUBLIC
    phyriad_hal
    phyriad_schema
    phyriad_transport
    phyriad_ipc
)

if(MSVC)
    target_compile_options(phyriad_architecture PRIVATE /W4)
else()
    target_compile_options(phyriad_architecture PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
if(BUILD_TESTING OR PHYRIAD_BUILD_TESTS)
    include(CTest)

    add_executable(architecture_substrate_test tests/substrate_test.cpp)
    target_link_libraries(architecture_substrate_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_substrate_test PRIVATE cxx_std_23)
    add_test(NAME architecture_substrate_test COMMAND architecture_substrate_test)

    add_executable(architecture_ring_channel_test tests/ring_channel_test.cpp)
    target_link_libraries(architecture_ring_channel_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_ring_channel_test PRIVATE cxx_std_23)
    add_test(NAME architecture_ring_channel_test COMMAND architecture_ring_channel_test)

    add_executable(architecture_pheromone_channel_test tests/pheromone_channel_test.cpp)
    target_link_libraries(architecture_pheromone_channel_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_pheromone_channel_test PRIVATE cxx_std_23)
    add_test(NAME architecture_pheromone_channel_test COMMAND architecture_pheromone_channel_test)

    # L2b (P2) — Blackboard unit test.
    add_executable(architecture_blackboard_test tests/blackboard_test.cpp)
    target_link_libraries(architecture_blackboard_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_blackboard_test PRIVATE cxx_std_23)
    add_test(NAME architecture_blackboard_test COMMAND architecture_blackboard_test)

    # L3 (P3) — Holon<Logic> unit test.
    add_executable(architecture_holon_test tests/holon_test.cpp)
    target_link_libraries(architecture_holon_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_holon_test PRIVATE cxx_std_23)
    add_test(NAME architecture_holon_test COMMAND architecture_holon_test)

    # L4 (P4) — Holarchy<Root, MaxHolons> unit test.
    add_executable(architecture_holarchy_test tests/holarchy_test.cpp)
    target_link_libraries(architecture_holarchy_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_holarchy_test PRIVATE cxx_std_23)
    add_test(NAME architecture_holarchy_test COMMAND architecture_holarchy_test)

    # L5 minimal (arc 6 — 2026-05-27) — Role::emerge_default rule unit test.
    # Header-only consumer (Emerge.hpp); the test exercises the seven
    # decision branches + determinism + the HMAS / legacy Role-value
    # alignment contract.
    add_executable(architecture_emerge_test tests/emerge_test.cpp)
    target_link_libraries(architecture_emerge_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_emerge_test PRIVATE cxx_std_23)
    add_test(NAME architecture_emerge_test COMMAND architecture_emerge_test)

    # L5 §7.6 (arc 7 — 2026-05-27) — boot-time infrastructure-holon
    # registration primitive. Exercises register_infrastructure_holon<Logic>,
    # lookup_infrastructure, finalize_boot lifecycle, name-collision +
    # capacity-exhaustion error paths, and sweep_infrastructure participation
    # (substrate-level sweep distinct from Holarchy::sweep). Each test uses
    # its own substrate namespace so the process-static registry's per-ns
    # state does not leak across tests.
    add_executable(architecture_infrastructure_holon_test tests/infrastructure_holon_test.cpp)
    target_link_libraries(architecture_infrastructure_holon_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_infrastructure_holon_test PRIVATE cxx_std_23)
    add_test(NAME architecture_infrastructure_holon_test COMMAND architecture_infrastructure_holon_test)

    # §11 (arc 14 — 2026-05-27) — HolonTiming publication mechanism.
    # Verifies POD layout (sizeof==40, PodMessage<>), timing opt-in flag,
    # last_tick_ns > 0 after sweep, total_ticks incrementing, EWMA convergence,
    # and per-child timing publication. Regression guard: holarchy_test MUST
    # still pass (timing_enabled==false by default; no existing tests touched).
    add_executable(architecture_holon_timing_test tests/holon_timing_test.cpp)
    target_link_libraries(architecture_holon_timing_test PRIVATE phyriad_architecture)
    target_compile_features(architecture_holon_timing_test PRIVATE cxx_std_23)
    add_test(NAME architecture_holon_timing_test COMMAND architecture_holon_timing_test)
endif()

# ── Stress tests (opt-in; gated separately to keep CI lean) ──────────────────
# The L2b validation gate from BLACKBOARD_DESIGN.md §10.3 — 100 writers ×
# 100 readers — is heavy; run it under PHYRIAD_BUILD_STRESS_TESTS=ON.
if(PHYRIAD_BUILD_STRESS_TESTS)
    add_executable(architecture_blackboard_stress_test
        tests/blackboard_stress_test.cpp)
    target_link_libraries(architecture_blackboard_stress_test
        PRIVATE phyriad_architecture)
    target_compile_features(architecture_blackboard_stress_test
        PRIVATE cxx_std_23)
    # The stress test honours -O3 for measurable p99 latency; aligns with
    # the "Mandato de eficiencia" in CLAUDE.md: measurable over assumed.
    if(MSVC)
        target_compile_options(architecture_blackboard_stress_test PRIVATE /O2)
    else()
        target_compile_options(architecture_blackboard_stress_test
            PRIVATE -O3 -march=native)
    endif()
    if(NOT WIN32)
        target_link_libraries(architecture_blackboard_stress_test PRIVATE pthread rt)
    endif()
    add_test(NAME architecture_blackboard_stress_test
             COMMAND architecture_blackboard_stress_test --short)
    set_tests_properties(architecture_blackboard_stress_test
        PROPERTIES TIMEOUT 60)
endif()
# Made with my soul - Swately <3
