// framework/architecture/src/detail/RingChannelRegistry.hpp
// L2a (P1) — process-local named-channel registry.
//
// Internal header. Generic over T via type-erasure on the channel pointer
// + schema_hash<T>() for runtime type validation. Lookup by name returns
// (schema_hash, void* ring_ptr) — the typed Publisher<T> / Subscriber<T>
// templates cast back after verifying the schema hash.
//
// This replaces railway_network's InProcRegistry (which was hardcoded to
// Event). Same pattern, generalised: std::map<name, RegistryEntry> with
// shared_mutex protection on create/lookup. Hot path (publish + drain)
// does NOT touch the registry — only construction does.
//
// Per the design rule (P1 supports a single backend — in-process via
// transport::Ring), SHM backend lands in P2+ via ipc::Ring composition.
//
#pragma once

#include <phyriad/schema/Error.hpp>

#include <cstdint>
#include <map>
#include <memory>
#include <shared_mutex>
#include <string>
#include <string_view>

namespace phyriad::architecture::detail {

// Type-erased registry entry. Holds:
//   - schema_hash : low 64 bits of schema_hash<T>(); name collisions
//                   between different T types fail with SchemaMismatch.
//   - capacity    : Ring<T, Cap>'s Cap, used to verify lookup matches.
//   - ring_ptr    : void* into the type-erased Ring instance (typed-back
//                   on lookup by the calling Publisher<T>/Subscriber<T>).
//   - deleter     : captureless function pointer that destroys the ring
//                   when the entry is erased.
struct RingChannelEntry {
    uint64_t schema_hash;
    uint64_t capacity;
    void*    ring_ptr;
    void (*deleter)(void*) noexcept;
    std::string name;

    RingChannelEntry()                                    = default;
    RingChannelEntry(const RingChannelEntry&)             = delete;
    RingChannelEntry& operator=(const RingChannelEntry&)  = delete;
    RingChannelEntry(RingChannelEntry&&) noexcept;
    RingChannelEntry& operator=(RingChannelEntry&&) noexcept;
    ~RingChannelEntry();
};

class RingChannelRegistry {
public:
    [[nodiscard]] static RingChannelRegistry& instance() noexcept;

    // Returns a pointer to the newly-created entry, or nullptr if `name`
    // is already taken. On success the ring becomes owned by the
    // registry; on caller release (via release_entry), the deleter is
    // invoked. Thread-safe.
    [[nodiscard]] RingChannelEntry* create_or_null(std::string_view name,
                                                    uint64_t         schema_hash,
                                                    uint64_t         capacity,
                                                    void*            ring_ptr,
                                                    void (*deleter)(void*) noexcept) noexcept;

    // Lookup an existing entry by name. Returns nullptr if not found.
    // The caller MUST validate (schema_hash, capacity) before casting
    // ring_ptr — RingChannelRegistry does not enforce types.
    [[nodiscard]] RingChannelEntry* lookup(std::string_view name) noexcept;

    // Release an entry. Calls its deleter. Idempotent on null.
    void release_entry(RingChannelEntry* entry) noexcept;

private:
    RingChannelRegistry()                                       = default;
    RingChannelRegistry(const RingChannelRegistry&)             = delete;
    RingChannelRegistry& operator=(const RingChannelRegistry&)  = delete;

    mutable std::shared_mutex                                            mtx_;
    std::map<std::string, std::unique_ptr<RingChannelEntry>, std::less<>> entries_;
};

} // namespace phyriad::architecture::detail
// Made with my soul - Swately <3
