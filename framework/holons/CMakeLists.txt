# framework/holons/CMakeLists.txt
# phyriad_holons — work-assisted dynamic cooperation (CORE, gated until Phase 5).
#
# Two INTERFACE targets (Problem 1 of PILLAR_COMPOSABILITY_AUDIT):
#
#   phyriad_holons       — STANDALONE artifact.
#                          Exposes Cooperation, ClaimLoop, SplittableRange,
#                          Granularity, DivisibleUnit, Holons_make, detail/Resolve.
#                          Deps: hal, schema, transport, stigmergy, topology.
#                          NO pool dep — drivable by hand-rolled threads.
#
#   phyriad_holons_pool  — POOL BRIDGE. Exposes Submit.hpp only
#                          (`try_submit_divisible(pool, ...)`).
#                          Deps: phyriad_holons + phyriad_pool.
#                          Consumers wanting the pool integration link this;
#                          everyone else links the bare phyriad_holons.
#
# The header path `#include <phyriad/holons/Submit.hpp>` is unchanged for users;
# Submit.hpp physically lives in include_pool/phyriad/holons/ so the build can
# expose it through a separate INTERFACE target.
#
# See HOLON_IMPLEMENTATION_STRATEGIES.md §17 and
# docs/planning/archive/PILLAR_COMPOSABILITY_AUDIT.md.
cmake_minimum_required(VERSION 3.20)
project(phyriad_holons LANGUAGES CXX)

# Standalone dep resolution: when this pillar is configured on its own (not as
# part of the top-level Phyriad build), pull in the pillars it depends on.
# phyriad_pool is resolved separately below so it is only pulled in when the
# bridge target is actually built.
foreach(_dep IN ITEMS phyriad_hal phyriad_schema phyriad_topology
                      phyriad_transport phyriad_stigmergy)
    if(NOT TARGET ${_dep})
        string(REPLACE "phyriad_" "" _dep_dir "${_dep}")
        add_subdirectory(
            ${CMAKE_CURRENT_SOURCE_DIR}/../${_dep_dir}
            ${CMAKE_CURRENT_BINARY_DIR}/${_dep})
    endif()
endforeach()

# ── phyriad_holons — standalone INTERFACE target (no pool dep) ───────────────
add_library(phyriad_holons INTERFACE)
target_include_directories(phyriad_holons INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(phyriad_holons INTERFACE cxx_std_23)
target_link_libraries(phyriad_holons INTERFACE
    phyriad_hal phyriad_schema phyriad_topology
    phyriad_transport phyriad_stigmergy)

if(UNIX AND NOT APPLE)
    find_package(Threads REQUIRED)
    target_link_libraries(phyriad_holons INTERFACE Threads::Threads)
endif()

# ── phyriad_holons_pool — bridge target (Submit.hpp + pool) ──────────────────
# Resolves phyriad_pool only here so a build that omits pool still produces a
# usable phyriad_holons target. The bridge target is simply not created when
# pool is absent.
if(NOT TARGET phyriad_pool)
    if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/../pool/CMakeLists.txt)
        add_subdirectory(
            ${CMAKE_CURRENT_SOURCE_DIR}/../pool
            ${CMAKE_CURRENT_BINARY_DIR}/phyriad_pool)
    endif()
endif()

if(TARGET phyriad_pool)
    add_library(phyriad_holons_pool INTERFACE)
    target_include_directories(phyriad_holons_pool INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/include_pool)
    target_compile_features(phyriad_holons_pool INTERFACE cxx_std_23)
    target_link_libraries(phyriad_holons_pool INTERFACE
        phyriad_holons
        phyriad_pool)
endif()

# ── phyriad_holons_gpu — GPU BRIDGE target (GpuParticipant.hpp + gpu) ────────────
# The holons↔gpu integration (P3): a GPU participant claiming from the same cursor
# as CPU workers. CANON.md principle 4 — a SIBLING target on the consumer side,
# deps holons + gpu, NEVER inside either pillar (holons stays gpu-free). Created
# only when phyriad_gpu exists; the root adds framework/gpu BEFORE framework/holons
# so the target is present here when PHYRIAD_BUILD_GPU is ON. The public include
# path `#include <phyriad/holons/GpuParticipant.hpp>` resolves through include_gpu/.
if(TARGET phyriad_gpu)
    add_library(phyriad_holons_gpu INTERFACE)
    target_include_directories(phyriad_holons_gpu INTERFACE
        ${CMAKE_CURRENT_SOURCE_DIR}/include_gpu)
    target_compile_features(phyriad_holons_gpu INTERFACE cxx_std_23)
    target_link_libraries(phyriad_holons_gpu INTERFACE
        phyriad_holons
        phyriad_gpu)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
# Tests split by what they actually #include:
#   standalone — drive Cooperation by hand, no Submit.hpp / no pool
#   pool-bridge — include Submit.hpp, link phyriad_holons_pool
if(BUILD_TESTING OR PHYRIAD_BUILD_TESTS)
    include(CTest)

    # Tests that do NOT #include Submit.hpp.
    foreach(_t cooperation granularity zero_alloc)
        add_executable(test_${_t} tests/test_${_t}.cpp)
        target_link_libraries(test_${_t} PRIVATE phyriad_holons)
        target_compile_features(test_${_t} PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(test_${_t} PRIVATE /W4 /WX /permissive-)
        else()
            target_compile_options(test_${_t} PRIVATE -Wall -Wextra -Werror)
        endif()
        add_test(NAME test_${_t} COMMAND test_${_t})
        set_tests_properties(test_${_t} PROPERTIES LABELS "holons")
        if(COMMAND phyriad_test_dll_env)
            phyriad_test_dll_env(test_${_t})
        endif()
    endforeach()

    # Tests that DO #include Submit.hpp — link the pool bridge.
    if(TARGET phyriad_holons_pool)
        foreach(_t holons_pool holons_assist late_join scratch_arena)
            add_executable(test_${_t} tests/test_${_t}.cpp)
            target_link_libraries(test_${_t} PRIVATE phyriad_holons_pool)
            target_compile_features(test_${_t} PRIVATE cxx_std_23)
            if(MSVC)
                target_compile_options(test_${_t} PRIVATE /W4 /WX /permissive-)
            else()
                target_compile_options(test_${_t} PRIVATE -Wall -Wextra -Werror)
            endif()
            add_test(NAME test_${_t} COMMAND test_${_t})
            set_tests_properties(test_${_t} PROPERTIES LABELS "holons")
            if(COMMAND phyriad_test_dll_env)
                phyriad_test_dll_env(test_${_t})
            endif()
        endforeach()
    endif()

    # Heterogeneous CPU+GPU test — links the gpu bridge. The Mock phase runs without
    # a GPU (the CI-equivalent surface); the Vulkan phase runs the same logic on real
    # GPUs and is skipped gracefully when none is present. Built only when the bridge
    # exists (PHYRIAD_BUILD_GPU + PHYRIAD_BUILD_HOLONS both ON).
    if(TARGET phyriad_holons_gpu)
        add_executable(test_heterogeneous tests/test_heterogeneous.cpp)
        target_link_libraries(test_heterogeneous PRIVATE phyriad_holons_gpu)
        target_compile_features(test_heterogeneous PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(test_heterogeneous PRIVATE /W4 /permissive-)
        else()
            target_compile_options(test_heterogeneous PRIVATE -Wall -Wextra)
        endif()
        if(UNIX)
            find_package(Threads REQUIRED)
            target_link_libraries(test_heterogeneous PRIVATE Threads::Threads)
        endif()
        add_test(NAME test_heterogeneous COMMAND test_heterogeneous)
        set_tests_properties(test_heterogeneous PROPERTIES LABELS "holons;gpu")
        if(COMMAND phyriad_test_dll_env)
            phyriad_test_dll_env(test_heterogeneous)
        endif()

        # Capability-aware routing policy (select_participants) — PURE LOGIC over a MEASURED
        # catalog (no GPU needed), so it runs in the gpu-Mock CI job too.
        add_executable(test_routing tests/test_routing.cpp)
        target_link_libraries(test_routing PRIVATE phyriad_holons_gpu)
        target_compile_features(test_routing PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(test_routing PRIVATE /W4 /permissive-)
        else()
            target_compile_options(test_routing PRIVATE -Wall -Wextra)
        endif()
        add_test(NAME test_routing COMMAND test_routing)
        set_tests_properties(test_routing PROPERTIES LABELS "holons;gpu")
        if(COMMAND phyriad_test_dll_env)
            phyriad_test_dll_env(test_routing)
        endif()

        # Comfortable bridge entry (run_routed) — route + launch in one call. Mock backend +
        # a synthetic catalog (no GPU needed), so it runs in the gpu-Mock CI job too.
        add_executable(test_run_routed tests/test_run_routed.cpp)
        target_link_libraries(test_run_routed PRIVATE phyriad_holons_gpu)
        target_compile_features(test_run_routed PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(test_run_routed PRIVATE /W4 /permissive-)
        else()
            target_compile_options(test_run_routed PRIVATE -Wall -Wextra)
        endif()
        if(UNIX)
            find_package(Threads REQUIRED)
            target_link_libraries(test_run_routed PRIVATE Threads::Threads)
        endif()
        add_test(NAME test_run_routed COMMAND test_run_routed)
        set_tests_properties(test_run_routed PROPERTIES LABELS "holons;gpu")
        if(COMMAND phyriad_test_dll_env)
            phyriad_test_dll_env(test_run_routed)
        endif()

        # Mandelbrot showcase — a REAL float workload via run_routed. Mock phase exact (host
        # == CPU) runs in CI; the Vulkan phase checks the float-tolerance gate on hardware.
        add_executable(test_mandelbrot tests/test_mandelbrot.cpp)
        target_link_libraries(test_mandelbrot PRIVATE phyriad_holons_gpu)
        target_compile_features(test_mandelbrot PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(test_mandelbrot PRIVATE /W4 /permissive-)
        else()
            target_compile_options(test_mandelbrot PRIVATE -Wall -Wextra)
        endif()
        if(UNIX)
            find_package(Threads REQUIRED)
            target_link_libraries(test_mandelbrot PRIVATE Threads::Threads)
        endif()
        add_test(NAME test_mandelbrot COMMAND test_mandelbrot)
        set_tests_properties(test_mandelbrot PROPERTIES LABELS "holons;gpu")
        if(COMMAND phyriad_test_dll_env)
            phyriad_test_dll_env(test_mandelbrot)
        endif()
    endif()
endif()
# Made with my soul - Swately <3
