// framework/tools/include/phyriad/catalog/ToolHandle.hpp
// tools pillar — ToolHandle: opaque slot index returned by register_tool.
//
// A successful register_tool() returns a ToolHandle wrapping the slot index the
// descriptor landed in. It is the future key for unregister_tool() (P1) and a
// stable per-tool identity for consumers that want to refer to a tool without
// re-resolving by name. Trivially copyable; kInvalidToolHandle is the sentinel.
#pragma once

#include <cstdint>

namespace phyriad::catalog {

struct ToolHandle {
    uint32_t idx;  // slot index in the registry's fixed array
    [[nodiscard]] constexpr bool operator==(const ToolHandle&) const noexcept = default;
};

inline constexpr ToolHandle kInvalidToolHandle{0xFFFFFFFFu};

} // namespace phyriad::catalog
// Made with my soul - Swately <3
