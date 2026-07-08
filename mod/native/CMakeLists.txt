cmake_minimum_required(VERSION 3.20)
project(phyriager_native LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Pass on the command line:
#   -DPHYRIAD_DIR=G:/phyriad   -DJAVA_HOME="C:/Program Files/Eclipse Adoptium/jdk-25..."
# PHYRIAD_DIR defaults to G:/phyriad (the live repo); override if it moves.
if(NOT DEFINED PHYRIAD_DIR)
    set(PHYRIAD_DIR "G:/phyriad" CACHE PATH "Phyriad source root")
endif()
if(NOT DEFINED JAVA_HOME)
    message(FATAL_ERROR "Set -DJAVA_HOME to the JDK root (for jni.h), e.g. your JDK 25 install")
endif()
if(NOT EXISTS "${PHYRIAD_DIR}/CMakeLists.txt")
    message(FATAL_ERROR "PHYRIAD_DIR='${PHYRIAD_DIR}' is not a Phyriad checkout")
endif()

# ── Grifo step 3: the dll is a THIN SHM adapter ───────────────────────────────
# The agent now lives in the external phyriager_brain.exe; this dll only moves DATA
# across the two grifo regions. Deps are HEADER-ONLY (ShmChannels + ipc/ShmRegion +
# their schema/hal header deps) — NO Phyriad sub-build, NO phyriad_voyager_agent_lib,
# NO Ollama/winhttp. See G:/phyriad/docs/planning/PHYRIAGER_GRIFO_HANDOFF.md.
#
# (src/voyager_jni.cpp is the SUPERSEDED in-process agent path, kept for reference;
#  it is no longer built.)
add_library(phyriager_bridge SHARED src/phyriager_grifo.cpp)
target_compile_features(phyriager_bridge PRIVATE cxx_std_23)
target_include_directories(phyriager_bridge PRIVATE
    "${JAVA_HOME}/include"
    "${JAVA_HOME}/include/win32"
    "${PHYRIAD_DIR}/apps/voyager_agent/include"   # voyager/ShmChannels.hpp
    "${PHYRIAD_DIR}/framework/ipc/include"        # phyriad/ipc/ShmRegion.hpp
    "${PHYRIAD_DIR}/framework/schema/include"     # phyriad/schema/Error.hpp
    "${PHYRIAD_DIR}/framework/hal/include")       # phyriad/hal/MemoryOrder.hpp + Arch.hpp

# Static MinGW runtime → the JVM loads the .dll with no MinGW runtime DLLs on PATH.
if(MINGW)
    target_link_options(phyriager_bridge PRIVATE -static -static-libgcc -static-libstdc++)
endif()
