// framework/tools/src/ToolRegistry.cpp
// tools pillar — ToolRegistry implementation (claim/commit + lock-free dispatch).
//
// Registration: relaxed fetch_add claims a slot index; plain stores fill the slot;
// a per-slot ctrl release-store publishes it. Dispatch: acquire-load the count to
// bound an O(N) scan, acquire-load each slot's committed flag (synchronises-with the
// registrar's release so the filled fields are visible), strcmp the name, gate the
// schema hash (dogma 12), then call the captureless dispatch_fn. All atomics route
// through phyriad::hal::* (dogma 5/8); error JSON is written only on the cold error
// path via snprintf. No allocation anywhere (dogma 2).
#include <phyriad/catalog/ToolRegistry.hpp>

#include <phyriad/hal/MemoryOrder.hpp>

#include <cstdio>
#include <cstring>

namespace phyriad::catalog {

namespace {

// Portable bounded NUL length (avoids strnlen portability gaps across MSVC/MinGW).
[[nodiscard]] std::uint32_t nul_len(const char* p, std::uint32_t cap) noexcept {
    std::uint32_t i = 0u;
    if (p == nullptr) return 0u;
    while (i < cap && p[i] != '\0') ++i;
    return i;
}

} // namespace

ToolRegistry& ToolRegistry::instance() noexcept {
    static ToolRegistry reg;   // §8.Q2: first-call-init, SIOF-safe.
    return reg;
}

std::uint32_t ToolRegistry::live_count_() const noexcept {
    std::uint32_t n = hal::ctrl_load_acquire(count_);
    return n > static_cast<std::uint32_t>(kMaxTools)
               ? static_cast<std::uint32_t>(kMaxTools)
               : n;
}

std::uint32_t ToolRegistry::find_index_(const char* name) const noexcept {
    if (name == nullptr) return kNoSlot;
    const std::uint32_t n = live_count_();
    for (std::uint32_t i = 0u; i < n; ++i) {
        if (hal::ctrl_load_acquire(committed_[i]) == 0u) continue;
        if (std::strncmp(slots_[i].name, name, sizeof(slots_[i].name)) == 0) return i;
    }
    return kNoSlot;
}

std::expected<ToolHandle, phyriad::Error>
ToolRegistry::register_tool(const ToolDescriptor& desc,
                            const char*           schema_json_ptr,
                            void*                 ctx) noexcept {
    // Duplicate-name guard (cold path). Registration is init-time + effectively
    // sequential; the scan-then-claim race under truly-concurrent registration is
    // documented as out-of-scope for v0.
    if (find_index_(desc.name) != kNoSlot) {
        return std::unexpected(phyriad::Error{phyriad::ErrorCode::AlreadyConnected, 0u, 0u});
    }

    const std::uint32_t idx = hal::stat_fetch_add_relaxed(count_, 1u);
    if (idx >= static_cast<std::uint32_t>(kMaxTools)) {
        return std::unexpected(phyriad::Error{phyriad::ErrorCode::ResourceExhausted, 0u, 0u});
    }

    slots_[idx]      = desc;             // 376 B POD copy (cold path)
    schema_ptr_[idx] = schema_json_ptr;
    ctx_[idx]        = ctx;
    hal::ctrl_store_release(committed_[idx], 1u);  // publish — makes the slot visible

    return ToolHandle{idx};
}

bool ToolRegistry::unregister_tool(const char* name) noexcept {
    const std::uint32_t idx = find_index_(name);
    if (idx == kNoSlot) return false;
    // Tombstone: dispatch/find now skip the slot. The slot is not reclaimed.
    hal::ctrl_store_release(committed_[idx], 0u);
    return true;
}

const ToolDescriptor* ToolRegistry::find_by_name(const char* name) const noexcept {
    const std::uint32_t idx = find_index_(name);
    return idx == kNoSlot ? nullptr : &slots_[idx];
}

const ToolDescriptor* ToolRegistry::find_by_capability(CapabilityTag tag) const noexcept {
    const std::uint32_t want = static_cast<std::uint32_t>(tag);
    const std::uint32_t n    = live_count_();
    for (std::uint32_t i = 0u; i < n; ++i) {
        if (hal::ctrl_load_acquire(committed_[i]) == 0u) continue;
        if (slots_[i].capability_tag == want) return &slots_[i];
    }
    return nullptr;
}

const ToolDescriptor* ToolRegistry::find_by_schema_hash(schema::Hash128 h) const noexcept {
    const std::uint32_t n = live_count_();
    for (std::uint32_t i = 0u; i < n; ++i) {
        if (hal::ctrl_load_acquire(committed_[i]) == 0u) continue;
        if (slots_[i].args_schema_hash == h) return &slots_[i];
    }
    return nullptr;
}

phyriad::ErrorCode
ToolRegistry::dispatch_by_name(const char* name, const ToolArgs& args,
                               ToolResult& result) const noexcept {
    result.ok            = false;
    result.bytes_written = 0u;

    const std::uint32_t idx = find_index_(name);
    if (idx == kNoSlot) {
        if (result.buf != nullptr && result.buf_cap != 0u) {
            std::snprintf(result.buf, result.buf_cap,
                          "{\"ok\":false,\"error\":\"tool not found: %s\"}",
                          name != nullptr ? name : "(null)");
            result.bytes_written = nul_len(result.buf, result.buf_cap);
        }
        return phyriad::ErrorCode::Unavailable;
    }

    const ToolDescriptor& d = slots_[idx];

    // Dogma 12 — schema-hash gate. A non-zero descriptor hash must match the caller.
    if (!d.args_schema_hash.is_zero() && d.args_schema_hash != args.schema_hash) {
        if (result.buf != nullptr && result.buf_cap != 0u) {
            std::snprintf(result.buf, result.buf_cap,
                          "{\"ok\":false,\"error\":\"SchemaMismatch: %s\"}", name);
            result.bytes_written = nul_len(result.buf, result.buf_cap);
        }
        return phyriad::ErrorCode::SchemaMismatch;
    }

    const bool ok = (d.dispatch_fn != nullptr)
                        ? d.dispatch_fn(ctx_[idx], args.json_bytes, result.buf, result.buf_cap)
                        : false;
    result.ok            = ok;
    result.bytes_written = nul_len(result.buf, result.buf_cap);
    return phyriad::ErrorCode::None;
}

phyriad::ErrorCode
ToolRegistry::dispatch_by_hash(schema::Hash128 args_schema_hash, const ToolArgs& args,
                               ToolResult& result) const noexcept {
    result.ok            = false;
    result.bytes_written = 0u;

    const ToolDescriptor* d = find_by_schema_hash(args_schema_hash);
    if (d == nullptr) {
        if (result.buf != nullptr && result.buf_cap != 0u) {
            std::snprintf(result.buf, result.buf_cap,
                          "{\"ok\":false,\"error\":\"tool not found by schema hash\"}");
            result.bytes_written = nul_len(result.buf, result.buf_cap);
        }
        return phyriad::ErrorCode::Unavailable;
    }
    // The hash itself is the key here, so the gate is implicit; still honour an
    // explicit caller hash mismatch defensively.
    if (!d->args_schema_hash.is_zero() && d->args_schema_hash != args.schema_hash) {
        if (result.buf != nullptr && result.buf_cap != 0u) {
            std::snprintf(result.buf, result.buf_cap,
                          "{\"ok\":false,\"error\":\"SchemaMismatch (by hash)\"}");
            result.bytes_written = nul_len(result.buf, result.buf_cap);
        }
        return phyriad::ErrorCode::SchemaMismatch;
    }

    // Locate the slot index to fetch its ctx (find_by_schema_hash returned a slot ptr).
    const std::uint32_t idx = static_cast<std::uint32_t>(d - &slots_[0]);
    const bool ok = (d->dispatch_fn != nullptr)
                        ? d->dispatch_fn(ctx_[idx], args.json_bytes, result.buf, result.buf_cap)
                        : false;
    result.ok            = ok;
    result.bytes_written = nul_len(result.buf, result.buf_cap);
    return phyriad::ErrorCode::None;
}

std::size_t ToolRegistry::snapshot_catalog(ToolDescriptor* out, std::size_t max) const noexcept {
    if (out == nullptr || max == 0u) return 0u;
    const std::uint32_t n   = live_count_();
    std::size_t         got = 0u;
    for (std::uint32_t i = 0u; i < n && got < max; ++i) {
        if (hal::ctrl_load_acquire(committed_[i]) == 0u) continue;
        out[got] = slots_[i];   // POD copy
        ++got;
    }
    return got;
}

void ToolRegistry::iter_descriptors(void* user, IterFn cb) const noexcept {
    if (cb == nullptr) return;
    const std::uint32_t n = live_count_();
    for (std::uint32_t i = 0u; i < n; ++i) {
        if (hal::ctrl_load_acquire(committed_[i]) == 0u) continue;
        cb(user, slots_[i].name, schema_ptr_[i]);
    }
}

std::uint32_t ToolRegistry::registered_count() const noexcept {
    // Count committed (live) slots, not claimed indices — so the count is accurate
    // after unregister tombstones a slot. O(N), introspection/cold path.
    const std::uint32_t n = live_count_();
    std::uint32_t live = 0u;
    for (std::uint32_t i = 0u; i < n; ++i) {
        if (hal::ctrl_load_acquire(committed_[i]) != 0u) ++live;
    }
    return live;
}

} // namespace phyriad::catalog
// Made with my soul - Swately <3
