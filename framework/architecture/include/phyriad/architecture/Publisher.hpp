// framework/architecture/include/phyriad/architecture/Publisher.hpp
// L2a (P1) — typed publisher endpoint over `transport::Ring<T, Cap>`.
//
// Generalises `railway_network::Station<Event>` (shipped at P0) into a
// templated `Publisher<T, Cap>` that any `PodMessage` consumer can use.
//
// Pattern: same as the railway_network prototype — process-local named
// registry (`detail::RingChannelRegistry`) maps channel name to a
// `transport::Ring<T, Cap>*`. Multiple subscribers per channel (SPMC).
//
// Hot path is identical: `publish()` is one `try_send()` call into the
// underlying ring plus a drop-counter increment on overflow. No
// allocation, no locks, noexcept.
//
#pragma once

#include <phyriad/architecture/detail/RingChannelDetail.hpp>
#include <phyriad/hal/MemoryOrder.hpp>
#include <phyriad/schema/Error.hpp>
#include <phyriad/schema/PodMessage.hpp>
#include <phyriad/schema/SchemaHash.hpp>
#include <phyriad/transport/Ring.hpp>

#include <atomic>
#include <cstdint>
#include <expected>
#include <string_view>
#include <utility>

namespace phyriad::architecture {

template <schema::PodMessage T, std::size_t Cap = 1024>
class Publisher {
    static_assert(Cap > 0 && (Cap & (Cap - 1)) == 0,
                  "Publisher Cap must be a power of two (transport::Ring requirement)");

public:
    using value_type = T;
    static constexpr std::size_t capacity = Cap;

    // Construct a new named channel and return a Publisher to it.
    // Fails with AlreadyConnected if `name` is already taken in this
    // process for any type T'.
    [[nodiscard]] static std::expected<Publisher, phyriad::Error>
        create_named(std::string_view name) noexcept
    {
        if (name.empty()) {
            return std::unexpected(phyriad::Error{ErrorCode::InvalidArgument, 0, 0});
        }
        // Heap-allocate the typed ring (lifetime owned by the registry's
        // deleter via captureless function pointer).
        using Ring = transport::Ring<T, Cap>;
        auto* ring = new (std::nothrow) Ring();
        if (!ring) {
            return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
        }

        const uint64_t hash = schema::schema_hash<T>().low;
        auto* entry = detail::RingChannelRegistry::instance().create_or_null(
            name, hash, Cap, ring, &detail::ring_deleter_for<T, Cap>);
        if (!entry) {
            // Name taken — the registry already cleaned up `ring` via deleter.
            return std::unexpected(phyriad::Error{ErrorCode::AlreadyConnected, 0, 0});
        }

        return Publisher{entry};
    }

    Publisher() noexcept = default;
    Publisher(Publisher&& other) noexcept;
    Publisher& operator=(Publisher&& other) noexcept;
    Publisher(const Publisher&)            = delete;
    Publisher& operator=(const Publisher&) = delete;
    ~Publisher();

    [[nodiscard]] bool valid() const noexcept { return entry_ != nullptr; }

    // Non-blocking publish. Returns true unless this Publisher was
    // moved-from. On ring overflow, oldest unread slot is evicted and
    // `dropped_` counter increments — caller is never refused.
    bool publish(const T& msg) noexcept;

    [[nodiscard]] std::uint64_t published_count() const noexcept;
    [[nodiscard]] std::uint64_t drops_since_create() const noexcept;

private:
    explicit Publisher(detail::RingChannelEntry* e) noexcept : entry_(e) {}

    [[nodiscard]] transport::Ring<T, Cap>* ring() noexcept {
        return static_cast<transport::Ring<T, Cap>*>(entry_->ring_ptr);
    }

    detail::RingChannelEntry* entry_     = nullptr;
    std::atomic<std::uint64_t> published_{0};
    std::atomic<std::uint64_t> dropped_  {0};
};

// ── Out-of-class definitions ─────────────────────────────────────────────

template <schema::PodMessage T, std::size_t Cap>
inline Publisher<T, Cap>::Publisher(Publisher&& other) noexcept
    : entry_(other.entry_)
    , published_(hal::stat_load_relaxed(other.published_))
    , dropped_  (hal::stat_load_relaxed(other.dropped_))
{
    other.entry_ = nullptr;
}

template <schema::PodMessage T, std::size_t Cap>
inline Publisher<T, Cap>& Publisher<T, Cap>::operator=(Publisher&& other) noexcept {
    if (this == &other) return *this;
    if (entry_) detail::RingChannelRegistry::instance().release_entry(entry_);
    entry_ = other.entry_;
    hal::stat_store_relaxed(published_, hal::stat_load_relaxed(other.published_));
    hal::stat_store_relaxed(dropped_,   hal::stat_load_relaxed(other.dropped_));
    other.entry_ = nullptr;
    return *this;
}

template <schema::PodMessage T, std::size_t Cap>
inline Publisher<T, Cap>::~Publisher() {
    if (entry_) detail::RingChannelRegistry::instance().release_entry(entry_);
}

template <schema::PodMessage T, std::size_t Cap>
inline bool Publisher<T, Cap>::publish(const T& msg) noexcept {
    if (!entry_) return false;
    if (!ring()->try_send(msg)) {
        hal::stat_fetch_add_relaxed(dropped_, std::uint64_t{1});
        return true; // matches railway_network::Station::publish semantics
    }
    hal::stat_fetch_add_relaxed(published_, std::uint64_t{1});
    return true;
}

template <schema::PodMessage T, std::size_t Cap>
inline std::uint64_t Publisher<T, Cap>::published_count() const noexcept {
    return hal::stat_load_relaxed(published_);
}

template <schema::PodMessage T, std::size_t Cap>
inline std::uint64_t Publisher<T, Cap>::drops_since_create() const noexcept {
    return hal::stat_load_relaxed(dropped_);
}

} // namespace phyriad::architecture
// Made with my soul - Swately <3
