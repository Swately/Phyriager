cmake_minimum_required(VERSION 3.20)
project(phyriager_native LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# PHYRIAD_DIR is the source root holding voyager/ShmChannels.hpp — the ABI header this dll must
# compile against. It DEFAULTS to this repository (this file lives at <root>/mod/native), so a
# normal clone needs no -D at all; override only when building against a tree somewhere else:
#   -DPHYRIAD_DIR=/path/to/root   -DJAVA_HOME="/path/to/jdk-25"   (JAVA_HOME is required, for jni.h)
if(NOT DEFINED PHYRIAD_DIR)
    get_filename_component(PHYRIAGER_REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)
    set(PHYRIAD_DIR "${PHYRIAGER_REPO_ROOT}" CACHE PATH "Source root holding voyager/ShmChannels.hpp")
endif()
if(NOT DEFINED JAVA_HOME)
    message(FATAL_ERROR "Set -DJAVA_HOME to the JDK root (for jni.h), e.g. your JDK 25 install")
endif()

# Locate voyager/ShmChannels.hpp — the fork keeps it under brain/include, the canonical Phyriad tree
# under apps/voyager_agent/include. Pick whichever exists so the dll builds against either layout.
if(EXISTS "${PHYRIAD_DIR}/brain/include/voyager/ShmChannels.hpp")
    set(VOYAGER_INCLUDE_DIR "${PHYRIAD_DIR}/brain/include")            # Phyriager fork
elseif(EXISTS "${PHYRIAD_DIR}/apps/voyager_agent/include/voyager/ShmChannels.hpp")
    set(VOYAGER_INCLUDE_DIR "${PHYRIAD_DIR}/apps/voyager_agent/include")  # canonical Phyriad
else()
    message(FATAL_ERROR "PHYRIAD_DIR='${PHYRIAD_DIR}': voyager/ShmChannels.hpp not found under "
                        "brain/include or apps/voyager_agent/include")
endif()

# ── Grifo step 3: the dll is a THIN SHM adapter ───────────────────────────────
# The agent now lives in the external phyriager_brain.exe; this dll only moves DATA
# across the two grifo regions. Deps are HEADER-ONLY (ShmChannels + ipc/ShmRegion +
# their schema/hal header deps) — NO Phyriad sub-build, NO phyriad_voyager_agent_lib,
# NO Ollama/winhttp.
#
# (src/voyager_jni.cpp is the SUPERSEDED in-process agent path, kept for reference;
#  it is no longer built.)
add_library(phyriager_bridge SHARED src/phyriager_grifo.cpp)
target_compile_features(phyriager_bridge PRIVATE cxx_std_23)
target_include_directories(phyriager_bridge PRIVATE
    "${JAVA_HOME}/include"
    "${JAVA_HOME}/include/win32"
    "${VOYAGER_INCLUDE_DIR}"                       # voyager/ShmChannels.hpp (fork: brain/include)
    "${PHYRIAD_DIR}/framework/ipc/include"        # phyriad/ipc/ShmRegion.hpp
    "${PHYRIAD_DIR}/framework/schema/include"     # phyriad/schema/Error.hpp
    "${PHYRIAD_DIR}/framework/hal/include")       # phyriad/hal/MemoryOrder.hpp + Arch.hpp

# Static MinGW runtime → the JVM loads the .dll with no MinGW runtime DLLs on PATH.
if(MINGW)
    target_link_options(phyriager_bridge PRIVATE -static -static-libgcc -static-libstdc++)
endif()

# Made with my soul - Swately <3
