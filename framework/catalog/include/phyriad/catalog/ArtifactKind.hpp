// framework/catalog/include/phyriad/catalog/ArtifactKind.hpp
// The kinds of artifact the `catalog` pillar registers.
//
// The catalog converges ALL of Phyriad's reusable code artifacts, not only
// dispatchable tools (the pillar was renamed `tools` -> `catalog` 2026-05-30; see
// CANON `catalog`). TOOL is the first, shipped kind — a captureless dispatch callback
// + JSON schema, described by `ToolDescriptor`. The remaining kinds are reserved for
// as-built population, each with its own descriptor type (BridgeDescriptor, …) added
// when that artifact class is first catalogued.
#pragma once
#include <cstdint>

namespace phyriad::catalog {

enum class ArtifactKind : uint8_t {
    Tool     = 0u,    // captureless dispatch callback + JSON schema (shipped: ToolDescriptor)
    Bridge   = 1u,    // reusable host-interop recipe (e.g. a JNI bridge over ipc + holons)
    Pod      = 2u,    // a schema-hashed POD type the framework offers
    Pattern  = 3u,    // a reusable coordination pattern (e.g. the DataTap seam, the grifo)
    Channel  = 4u,    // a transport / SHM channel artifact
    Reserved = 255u,
};

} // namespace phyriad::catalog
// Made with my soul - Swately <3
