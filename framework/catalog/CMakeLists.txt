# framework/catalog/CMakeLists.txt
# phyriad_catalog — runtime-queryable typed tool registry + dispatcher (STATIC lib).
#
# A fixed-array ToolRegistry + 376 B ToolDescriptor POD + lock-free dispatch.
# Foundation-tier leaf: deps are hal (memory-order wrappers) + schema (Hash128,
# PodMessage, Error) ONLY — NO execution-tier deps, so the DAG stays acyclic and a
# consumer pays no transitive weight. Gated by PHYRIAD_BUILD_CATALOG (default OFF).
# See docs/planning/TOOLS_MASTER_PLAN.md + TOOLS_IMPLEMENTATION_STRATEGIES.md.
cmake_minimum_required(VERSION 3.20)
project(phyriad_catalog LANGUAGES CXX)

# Standalone dep resolution (mirrors framework/holons): when configured on its own
# (not as part of the top-level build) pull in the pillars it depends on.
foreach(_dep IN ITEMS phyriad_hal phyriad_schema)
    if(NOT TARGET ${_dep})
        string(REPLACE "phyriad_" "" _dep_dir "${_dep}")
        add_subdirectory(
            ${CMAKE_CURRENT_SOURCE_DIR}/../${_dep_dir}
            ${CMAKE_CURRENT_BINARY_DIR}/${_dep})
    endif()
endforeach()

add_library(phyriad_catalog STATIC
    src/ToolRegistry.cpp)
target_include_directories(phyriad_catalog PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(phyriad_catalog PUBLIC cxx_std_23)
target_link_libraries(phyriad_catalog PUBLIC
    phyriad_hal
    phyriad_schema)

if(MSVC)
    target_compile_options(phyriad_catalog PRIVATE /W4)
else()
    target_compile_options(phyriad_catalog PRIVATE -Wall -Wextra -Wpedantic)
endif()

# ── Tests ─────────────────────────────────────────────────────────────────────
if(BUILD_TESTING OR PHYRIAD_BUILD_TESTS)
    include(CTest)
    find_package(Threads REQUIRED)
    foreach(_t tools_registry tools_stress tools_concurrent)
        add_executable(${_t}_test tests/${_t}_test.cpp)
        target_link_libraries(${_t}_test PRIVATE phyriad_catalog Threads::Threads)
        target_compile_features(${_t}_test PRIVATE cxx_std_23)
        if(MSVC)
            target_compile_options(${_t}_test PRIVATE /W4)
        else()
            target_compile_options(${_t}_test PRIVATE -Wall -Wextra)
        endif()
        add_test(NAME ${_t}_test COMMAND ${_t}_test)
        set_tests_properties(${_t}_test PROPERTIES LABELS "tools")
        if(COMMAND phyriad_test_dll_env)
            phyriad_test_dll_env(${_t}_test)
        endif()
    endforeach()
endif()
# Made with my soul - Swately <3
