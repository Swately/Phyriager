# G:\Phyriager\CMakeLists.txt
# Phyriager — top-level build orchestrator for the standalone fork.
#
# Adds the vendored Phyriad pillars (framework/) in dependency order so every
# target exists before the brain's CMakeLists runs — its standalone dep-fallback
# then never fires, and the vendored `framework/` is the single source of pillars.
# The pool/gpu bridges inside holons are self-guarded (EXISTS/TARGET) and stay
# off because neither pillar is vendored — the brain links only bare phyriad_holons.
#
# Fork lineage: a byte-identical vendoring of the Phyriad artifacts Phyriager uses
# (see docs/FORK_MAP.md), modified freely for this project. Leaves the canonical
# Phyriad tree intact.
cmake_minimum_required(VERSION 3.20)
project(phyriager LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The brain guards on this; the vendored catalog is a real pillar here.
set(PHYRIAD_BUILD_CATALOG ON CACHE BOOL "vendored catalog pillar" FORCE)

# Pillars in dependency order (verified first-hand from each CMakeLists):
#   hal → schema → {transport, topology, ipc, search, catalog}
#       → stigmergy(→transport) → architecture(→transport,ipc) → holons(→topology,transport,stigmergy)
add_subdirectory(framework/hal)
add_subdirectory(framework/schema)
add_subdirectory(framework/transport)
add_subdirectory(framework/topology)
add_subdirectory(framework/ipc)
add_subdirectory(framework/search)
add_subdirectory(framework/catalog)
add_subdirectory(framework/stigmergy)
add_subdirectory(framework/architecture)
add_subdirectory(framework/holons)

# The Phyriager brain (C++ agent), linking the vendored pillars above.
add_subdirectory(brain)

enable_testing()

# Made with my soul - Swately <3
