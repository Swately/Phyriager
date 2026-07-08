// framework/architecture/src/detail/RingChannelRegistry.cpp
// L2a (P1) — implementation of the type-erased named-channel registry.
//
#include <phyriad/architecture/detail/RingChannelRegistry.hpp>

#include <mutex>
#include <utility>

namespace phyriad::architecture::detail {

// ── RingChannelEntry rule-of-five ────────────────────────────────────────

RingChannelEntry::RingChannelEntry(RingChannelEntry&& other) noexcept
    : schema_hash(other.schema_hash)
    , capacity(other.capacity)
    , ring_ptr(other.ring_ptr)
    , deleter(other.deleter)
    , name(std::move(other.name))
{
    other.ring_ptr = nullptr;
    other.deleter  = nullptr;
}

RingChannelEntry& RingChannelEntry::operator=(RingChannelEntry&& other) noexcept {
    if (this == &other) return *this;
    if (ring_ptr && deleter) deleter(ring_ptr);
    schema_hash    = other.schema_hash;
    capacity       = other.capacity;
    ring_ptr       = other.ring_ptr;
    deleter        = other.deleter;
    name           = std::move(other.name);
    other.ring_ptr = nullptr;
    other.deleter  = nullptr;
    return *this;
}

RingChannelEntry::~RingChannelEntry() {
    if (ring_ptr && deleter) deleter(ring_ptr);
}

// ── RingChannelRegistry ──────────────────────────────────────────────────

RingChannelRegistry& RingChannelRegistry::instance() noexcept {
    // C++23 magic-statics — thread-safe lazy init.
    static RingChannelRegistry inst;
    return inst;
}

RingChannelEntry*
RingChannelRegistry::create_or_null(std::string_view name,
                                     uint64_t          schema_hash,
                                     uint64_t          capacity,
                                     void*             ring_ptr,
                                     void (*deleter)(void*) noexcept) noexcept
{
    std::unique_lock<std::shared_mutex> lock(mtx_);
    if (entries_.find(name) != entries_.end()) {
        // Name taken; cleanup the just-allocated ring before returning.
        if (ring_ptr && deleter) deleter(ring_ptr);
        return nullptr;
    }
    auto entry          = std::make_unique<RingChannelEntry>();
    entry->schema_hash  = schema_hash;
    entry->capacity     = capacity;
    entry->ring_ptr     = ring_ptr;
    entry->deleter      = deleter;
    entry->name.assign(name.data(), name.size());
    RingChannelEntry* raw = entry.get();
    entries_.emplace(std::string{name.data(), name.size()}, std::move(entry));
    return raw;
}

RingChannelEntry* RingChannelRegistry::lookup(std::string_view name) noexcept {
    std::shared_lock<std::shared_mutex> lock(mtx_);
    auto it = entries_.find(name);
    if (it == entries_.end()) return nullptr;
    return it->second.get();
}

void RingChannelRegistry::release_entry(RingChannelEntry* entry) noexcept {
    if (!entry) return;
    std::unique_lock<std::shared_mutex> lock(mtx_);
    // Find by stored name (entry's address is stable inside unique_ptr).
    auto it = entries_.find(entry->name);
    if (it != entries_.end() && it->second.get() == entry) {
        // Entry's destructor invokes the deleter; just erase.
        entries_.erase(it);
    }
}

} // namespace phyriad::architecture::detail
// Made with my soul - Swately <3
