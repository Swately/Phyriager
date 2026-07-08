# framework/search/CMakeLists.txt
# phyriad_search — typed graph search + planning primitive (INTERFACE, header-only).
#
# P0 surface: Graph<Node,Edge,MaxN,MaxE> (CSR append-only) + SearchArena<MaxN>
# (caller-owned zero-alloc work memory) + BFS/DFS/topological-sort. All templates →
# header-only INTERFACE library. Foundation-tier leaf: deps are hal (cacheline
# constants for D-6 alignment) + schema (phyriad::Error for topo_sort) ONLY — no
# execution-tier deps, so the DAG stays acyclic and a consumer pays no transitive
# weight. Gated by PHYRIAD_BUILD_SEARCH (default OFF); pulled in transitively as a
# hard dep by phyriad_plugin (load_all's topo-sort migrated here).
# See docs/planning/SEARCH_MASTER_PLAN.md + SEARCH_IMPLEMENTATION_STRATEGIES.md.
cmake_minimum_required(VERSION 3.20)
project(phyriad_search LANGUAGES CXX)

# ── Standalone dependency resolution (mirrors framework/catalog) ──────────────
# When configured on its own (cmake -S framework/search) — or pulled in by a
# consumer before its deps exist — bring in the pillars it depends on.
foreach(_dep IN ITEMS phyriad_hal phyriad_schema)
    if(NOT TARGET ${_dep})
        string(REPLACE "phyriad_" "" _dep_dir "${_dep}")
        add_subdirectory(
            ${CMAKE_CURRENT_SOURCE_DIR}/../${_dep_dir}
            ${CMAKE_CURRENT_BINARY_DIR}/${_dep})
    endif()
endforeach()

# ── Library (INTERFACE — header-only, all templates) ──────────────────────────
add_library(phyriad_search INTERFACE)

target_include_directories(phyriad_search INTERFACE
    ${CMAKE_CURRENT_SOURCE_DIR}/include)

target_compile_features(phyriad_search INTERFACE cxx_std_23)

target_link_libraries(phyriad_search INTERFACE
    phyriad_hal
    phyriad_schema)

# ── Tests ─────────────────────────────────────────────────────────────────────
if(BUILD_TESTING OR PHYRIAD_BUILD_TESTS)
    include(CTest)
    # Target names are pillar-prefixed (search_*) to avoid collision with other
    # pillars' tests — the graph pillar already ships a `graph_test` target.
    # graph: CSR build. search: BFS/DFS/topo + zero-alloc. astar: Dijkstra/A* oracle.
    # plan: AND-OR planning oracle.
    foreach(_t graph search astar plan minimax)
        add_executable(search_${_t}_test tests/${_t}_test.cpp)
        target_link_libraries(search_${_t}_test PRIVATE phyriad_search)
        target_compile_features(search_${_t}_test PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(search_${_t}_test PRIVATE /W4)
        else()
            target_compile_options(search_${_t}_test PRIVATE -Wall -Wextra -Wpedantic)
        endif()
        add_test(NAME search_${_t}_test COMMAND search_${_t}_test)
        set_tests_properties(search_${_t}_test PROPERTIES LABELS "search")
    endforeach()

    # Concurrent search test (D-3): 2 threads, 2 arenas, 1 const graph — needs Threads.
    # TSan-clean by construction (read-only graph + per-thread arenas); CI runs it
    # under ThreadSanitizer on the Linux/clang path.
    find_package(Threads REQUIRED)
    add_executable(search_concurrent_test tests/search_concurrent_test.cpp)
    target_link_libraries(search_concurrent_test PRIVATE phyriad_search Threads::Threads)
    target_compile_features(search_concurrent_test PRIVATE cxx_std_23)
    if(MSVC)
        target_compile_options(search_concurrent_test PRIVATE /W4)
    else()
        target_compile_options(search_concurrent_test PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    add_test(NAME search_concurrent_test COMMAND search_concurrent_test)
    set_tests_properties(search_concurrent_test PROPERTIES LABELS "search")
endif()
# Made with my soul - Swately <3
