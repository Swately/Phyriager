// framework/tools/include/phyriad/catalog/ToolIO.hpp
// tools pillar — ToolArgs (32 B) / ToolResult (40 B) registry-API wrappers.
//
// These wrap the JSON-in / JSON-out call at the registry's dispatch() entry point.
// Each carries the caller's schema_hash so dispatch can enforce dogma-12 gating
// (a zero hash means "unchecked", the v0 default for JSON-typed tools that have no
// Phyriad POD schema yet). The byte buffers are caller-owned: ToolArgs points at the
// LLM-supplied JSON; ToolResult points at the caller's output buffer. Internally
// dispatch unpacks these into the (ctx, args_json, out, cap) arguments of DispatchFn.
#pragma once

#include <cstdint>
#include <type_traits>

#include <phyriad/schema/SchemaHash.hpp>  // schema::Hash128

namespace phyriad::catalog {

// Args wrapper. json_bytes is NOT owned (points at caller/LLM memory).
struct ToolArgs {
    schema::Hash128 schema_hash;  // schema_hash<ArgsT>(); zero = unchecked
    const char*     json_bytes;   // NUL-terminated JSON; not owned
    uint32_t        json_len;     // strlen(json_bytes); 0 = compute lazily
    uint32_t        _pad;
};
static_assert(sizeof(ToolArgs) == 32u, "ToolArgs layout drift");
static_assert(std::is_trivially_copyable_v<ToolArgs>, "ToolArgs must be POD");
static_assert(std::is_standard_layout_v<ToolArgs>,    "ToolArgs must be standard-layout");

// Result wrapper. buf is the caller-owned output buffer.
struct ToolResult {
    schema::Hash128 schema_hash;   // schema_hash<ResultT>(); zero = unchecked
    char*           buf;           // caller-owned output buffer
    uint32_t        buf_cap;       // capacity in bytes
    uint32_t        bytes_written; // filled by dispatch; 0 on error
    bool            ok;            // mirrors the tool fn's bool return
    uint8_t         _pad[7];
};
static_assert(sizeof(ToolResult) == 40u, "ToolResult layout drift");
static_assert(std::is_trivially_copyable_v<ToolResult>, "ToolResult must be POD");
static_assert(std::is_standard_layout_v<ToolResult>,    "ToolResult must be standard-layout");

} // namespace phyriad::catalog
// Made with my soul - Swately <3
