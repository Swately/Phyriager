// framework/tools/include/phyriad/catalog/ToolDescriptor.hpp
// tools pillar — ToolDescriptor POD (376 B) + DispatchFn + LatencyClass.
//
// One ToolDescriptor per registered tool. It is a POD so it can live in the
// registry's BSS array today and (P2+) in an architecture::Category<ToolDescriptor>
// SHM catalog for cross-process discovery. The tool's JSON schema string is NOT
// stored inline — it is a caller-owned const char* held in the registry's per-slot
// bookkeeping — which keeps the descriptor small. dispatch_fn is a captureless,
// ctx-threaded, noexcept function pointer (dogma 9). Mirrors the shipped prototype
// phyriad::master::ToolCatalog, generalised.
#pragma once

#include <cstddef>
#include <cstdint>

#include <phyriad/schema/PodMessage.hpp>  // PHYRIAD_ASSERT_POD + (transitively) schema::Hash128

namespace phyriad::catalog {

// Captureless dispatch entry (dogma 9). ctx-threaded so a tool reaches
// caller-owned state without a closure; nullptr if it needs none.
//   ctx        — caller-supplied opaque pointer (per-slot, set at register time).
//   args_json  — NUL-terminated JSON string from the LLM tool-call.
//   out_result — caller-owned output buffer; NUL-terminated on return.
//   out_cap    — capacity of out_result in bytes.
// Returns true on success; false on error (out_result holds the error JSON).
using DispatchFn = bool (*)(void*        ctx,
                            const char*  args_json,
                            char*        out_result,
                            std::size_t  out_cap) noexcept;

// Caller guidance for scheduling / timeout selection. Pure metadata.
enum class LatencyClass : uint8_t {
    FAST     = 0,  // < 1 ms   (compute, ring lookup)
    MEDIUM   = 1,  // 1-100 ms (filesystem, local subprocess)
    SLOW     = 2,  // 100 ms-10 s (network, build, ctest)
    BLOCKING = 3,  // unbounded (LLM inference, long compilation)
};

// 376 B POD, alignof 8. Field offsets chosen so there are no internal padding
// holes (see static_asserts below). schema_json is external (pointer in the
// registry slot), NOT a member here.
struct ToolDescriptor {
    char            name[64];           //   0  NUL-terminated tool name ("list_dir")
    uint32_t        capability_tag;     //  64  CapabilityTag value
    uint32_t        side_effects;       //  68  SideEffects bitmask
    schema::Hash128 args_schema_hash;   //  72  dogma-12 gating; zero = unchecked
    schema::Hash128 result_schema_hash; //  88  informational in v0
    DispatchFn      dispatch_fn;        // 104  captureless, noexcept, ctx-threaded
    uint8_t         latency_class;      // 112  LatencyClass
    uint8_t         _pad[7];            // 113  explicit padding to align docstring
    char            docstring[256];     // 120  short description; full schema via ptr
};

static_assert(sizeof(ToolDescriptor)  == 376u, "ToolDescriptor layout drift");
static_assert(alignof(ToolDescriptor) == 8u,   "ToolDescriptor alignment drift");
PHYRIAD_ASSERT_POD(ToolDescriptor);   // TriviallyCopyable + StandardLayout + <=4096 + align<=64

} // namespace phyriad::catalog
// Made with my soul - Swately <3
