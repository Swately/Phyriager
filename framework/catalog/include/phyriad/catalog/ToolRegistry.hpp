// framework/tools/include/phyriad/catalog/ToolRegistry.hpp
// tools pillar — process-local lock-free tool registry + dispatcher.
//
// A fixed BSS array of ToolDescriptor (no heap; dogma 2/4). Registration is the
// cold path: a relaxed fetch_add claims a slot, the descriptor is filled with plain
// stores, then a per-slot release-store publishes it. Dispatch is the hot path and
// is lock-free: an acquire-load of the count bounds an O(N) scan, each candidate
// gated by an acquire-load of its committed flag (which synchronises-with the
// registrar's release, making the slot fields visible). Schema-hash gating (dogma
// 12) rejects a mismatched caller before the tool runs. Singleton + non-movable
// (dogma 10). Generalises the shipped phyriad::master::ToolCatalog prototype.
#pragma once

#include <phyriad/catalog/CapabilityTag.hpp>
#include <phyriad/catalog/ToolDescriptor.hpp>
#include <phyriad/catalog/ToolHandle.hpp>
#include <phyriad/catalog/ToolIO.hpp>

#include <phyriad/schema/Error.hpp>       // phyriad::Error, phyriad::ErrorCode
#include <phyriad/schema/SchemaHash.hpp>  // schema::Hash128

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>

namespace phyriad::catalog {

// Process-local singleton. Address-stable (dogma 10): constructed once, never moved.
class ToolRegistry {
public:
    // Resolved §8.Q3: 256 tools x 376 B descriptor + bookkeeping ~ 101 KB BSS.
    static constexpr std::size_t kMaxTools = 256u;

    // Captureless iteration callback (dogma 9): used to compose an LLM `tools` array.
    using IterFn = void (*)(void* user, const char* name, const char* schema_json) noexcept;

    // §8.Q2 resolved: function-local-static (Meyers) singleton — first-call init is
    // thread-safe and immune to static-init-order issues from bridge initializers.
    [[nodiscard]] static ToolRegistry& instance() noexcept;

    // ── Registration (cold path; init/shutdown) ───────────────────────────────
    // schema_json_ptr and ctx must outlive the registry (typically string literals
    // and process-static state). Returns the slot handle, or an Error:
    //   AlreadyConnected  — a tool with the same name is already registered
    //   ResourceExhausted — the registry is full (kMaxTools reached)
    [[nodiscard]] std::expected<ToolHandle, phyriad::Error>
    register_tool(const ToolDescriptor& desc,
                  const char*           schema_json_ptr,
                  void*                 ctx = nullptr) noexcept;

    // Unregister (cold path). Tombstones the slot (release-store committed_=0) so
    // find/dispatch skip it; the slot index is NOT reclaimed (a later same-name
    // register claims a fresh slot). Returns false if `name` was not registered.
    // NOT safe during a concurrent dispatch of the same tool — caller ensures the
    // tool is quiescent (same cold-path contract as register_tool).
    bool unregister_tool(const char* name) noexcept;

    // ── Lookup (lock-free O(N) scan over committed slots) ──────────────────────
    [[nodiscard]] const ToolDescriptor* find_by_name(const char* name) const noexcept;
    [[nodiscard]] const ToolDescriptor* find_by_capability(CapabilityTag tag) const noexcept;
    [[nodiscard]] const ToolDescriptor* find_by_schema_hash(schema::Hash128 h) const noexcept;

    // ── Dispatch (hot path; noexcept; no allocation) ───────────────────────────
    // Returns: None (resolved + dispatched; result.ok carries the tool's bool),
    //          Unavailable (name/hash not found), SchemaMismatch (dogma-12 gate).
    [[nodiscard]] phyriad::ErrorCode
    dispatch_by_name(const char* name, const ToolArgs& args, ToolResult& result) const noexcept;
    [[nodiscard]] phyriad::ErrorCode
    dispatch_by_hash(schema::Hash128 args_schema_hash,
                     const ToolArgs& args, ToolResult& result) const noexcept;

    // ── Introspection (cold path) ──────────────────────────────────────────────
    std::size_t  snapshot_catalog(ToolDescriptor* out, std::size_t max) const noexcept;
    void         iter_descriptors(void* user, IterFn cb) const noexcept;
    [[nodiscard]] std::uint32_t registered_count() const noexcept;

    // Constructible (tests / isolated registries); copy + move deleted so a live
    // registry is never moved (dogma 10). instance() is the canonical process-wide one.
    ToolRegistry() noexcept = default;
    ToolRegistry(const ToolRegistry&)            = delete;
    ToolRegistry& operator=(const ToolRegistry&) = delete;
    ToolRegistry(ToolRegistry&&)                 = delete;
    ToolRegistry& operator=(ToolRegistry&&)      = delete;

private:
    // Returns the slot index of a committed tool named `name`, or kNoSlot.
    [[nodiscard]] std::uint32_t find_index_(const char* name) const noexcept;
    [[nodiscard]] std::uint32_t live_count_() const noexcept;

    static constexpr std::uint32_t kNoSlot = 0xFFFFFFFFu;

    std::atomic<std::uint32_t> count_{0u};
    std::atomic<std::uint32_t> committed_[kMaxTools]{};  // 0 = unpublished, 1 = live
    ToolDescriptor             slots_[kMaxTools]{};
    const char*                schema_ptr_[kMaxTools]{};
    void*                      ctx_[kMaxTools]{};
};

} // namespace phyriad::catalog
// Made with my soul - Swately <3
