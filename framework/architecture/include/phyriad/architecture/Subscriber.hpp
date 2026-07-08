// framework/architecture/include/phyriad/architecture/Subscriber.hpp
// L2a (P1) — typed subscriber endpoint over `transport::Ring<T, Cap>`.
//
// Generalises `railway_network::Subscriber` (shipped at P0, hardcoded to
// Event) into a templated `Subscriber<T, Cap>` for any `PodMessage` T.
//
// Pattern: attach by name + (T, Cap) — the registry looks up the named
// channel; the Subscriber verifies the `schema_hash<T>()` matches what
// the Publisher registered. Mismatch → `SchemaMismatch` error.
//
// Multiple Subscribers per channel supported (transport::Ring is SPMC).
// Each Subscriber owns its own `RingHandle` and a stable `next_seq` cursor.
//
#pragma once

#include <phyriad/architecture/detail/RingChannelRegistry.hpp>
#include <phyriad/schema/Error.hpp>
#include <phyriad/schema/PodMessage.hpp>
#include <phyriad/schema/SchemaHash.hpp>
#include <phyriad/transport/Ring.hpp>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string_view>

namespace phyriad::architecture {

template <schema::PodMessage T, std::size_t Cap = 1024>
class Subscriber {
    static_assert(Cap > 0 && (Cap & (Cap - 1)) == 0,
                  "Subscriber Cap must be a power of two");

public:
    using value_type = T;
    static constexpr std::size_t capacity = Cap;

    // Attach to an existing named channel. Fails with:
    //   - InvalidArgument if name is empty
    //   - Unavailable      if no channel with that name exists
    //   - SchemaMismatch   if a channel exists but with a different (T, Cap)
    //   - ResourceExhausted if the underlying ring has run out of reader
    //                       slots (transport::Ring::subscribe limit)
    [[nodiscard]] static std::expected<Subscriber, phyriad::Error>
        attach_named(std::string_view name) noexcept;

    Subscriber() noexcept = default;
    Subscriber(Subscriber&& other) noexcept;
    Subscriber& operator=(Subscriber&& other) noexcept;
    Subscriber(const Subscriber&)            = delete;
    Subscriber& operator=(const Subscriber&) = delete;
    ~Subscriber();

    [[nodiscard]] bool valid() const noexcept { return entry_ != nullptr; }

    // Drain up to `max_events` into out. Never blocks. Returns count.
    [[nodiscard]] std::size_t drain(T* out, std::size_t max_events) noexcept;

    // Single-event try-receive. Returns true iff a message was written
    // into *out.
    [[nodiscard]] bool try_receive(T* out) noexcept;

private:
    Subscriber(detail::RingChannelEntry* e,
                std::uint32_t reader_id,
                std::int64_t  next_seq) noexcept
        : entry_(e), reader_id_(reader_id), next_seq_(next_seq) {}

    [[nodiscard]] transport::Ring<T, Cap>* ring() noexcept {
        return static_cast<transport::Ring<T, Cap>*>(entry_->ring_ptr);
    }

    detail::RingChannelEntry* entry_     = nullptr;
    std::uint32_t              reader_id_= 0xFFFFFFFFu;
    std::int64_t               next_seq_ = 0;
};

// ── Out-of-class definitions ─────────────────────────────────────────────

template <schema::PodMessage T, std::size_t Cap>
inline std::expected<Subscriber<T, Cap>, phyriad::Error>
Subscriber<T, Cap>::attach_named(std::string_view name) noexcept
{
    if (name.empty()) {
        return std::unexpected(phyriad::Error{ErrorCode::InvalidArgument, 0, 0});
    }
    auto* entry = detail::RingChannelRegistry::instance().lookup(name);
    if (!entry) {
        return std::unexpected(phyriad::Error{ErrorCode::Unavailable, 0, 0});
    }
    // Validate schema and capacity match this Subscriber's (T, Cap).
    if (entry->schema_hash != schema::schema_hash<T>().low) {
        return std::unexpected(phyriad::Error{ErrorCode::SchemaMismatch, 0, 0});
    }
    if (entry->capacity != Cap) {
        return std::unexpected(phyriad::Error{ErrorCode::SchemaMismatch, 0, 0});
    }

    auto* r       = static_cast<transport::Ring<T, Cap>*>(entry->ring_ptr);
    auto  handle  = r->subscribe();
    if (!handle.valid()) {
        return std::unexpected(phyriad::Error{ErrorCode::ResourceExhausted, 0, 0});
    }
    return Subscriber{entry, handle.reader_id, handle.next_seq};
}

template <schema::PodMessage T, std::size_t Cap>
inline Subscriber<T, Cap>::Subscriber(Subscriber&& other) noexcept
    : entry_(other.entry_), reader_id_(other.reader_id_), next_seq_(other.next_seq_)
{
    other.entry_     = nullptr;
    other.reader_id_ = 0xFFFFFFFFu;
    other.next_seq_  = 0;
}

template <schema::PodMessage T, std::size_t Cap>
inline Subscriber<T, Cap>& Subscriber<T, Cap>::operator=(Subscriber&& other) noexcept {
    if (this == &other) return *this;
    if (entry_) {
        transport::RingHandle h{reader_id_, next_seq_};
        ring()->unsubscribe(h);
    }
    entry_           = other.entry_;
    reader_id_       = other.reader_id_;
    next_seq_        = other.next_seq_;
    other.entry_     = nullptr;
    other.reader_id_ = 0xFFFFFFFFu;
    other.next_seq_  = 0;
    return *this;
}

template <schema::PodMessage T, std::size_t Cap>
inline Subscriber<T, Cap>::~Subscriber() {
    if (entry_) {
        transport::RingHandle h{reader_id_, next_seq_};
        ring()->unsubscribe(h);
    }
}

template <schema::PodMessage T, std::size_t Cap>
inline std::size_t Subscriber<T, Cap>::drain(T* out, std::size_t max_events) noexcept {
    if (!entry_ || out == nullptr || max_events == 0) return 0;
    transport::RingHandle h{reader_id_, next_seq_};
    std::size_t n = 0;
    while (n < max_events) {
        T msg;
        if (!ring()->try_receive(h, msg)) break;
        out[n++] = msg;
    }
    next_seq_ = h.next_seq;
    return n;
}

template <schema::PodMessage T, std::size_t Cap>
inline bool Subscriber<T, Cap>::try_receive(T* out) noexcept {
    if (!entry_ || out == nullptr) return false;
    transport::RingHandle h{reader_id_, next_seq_};
    const bool ok = ring()->try_receive(h, *out);
    next_seq_ = h.next_seq;
    return ok;
}

} // namespace phyriad::architecture
// Made with my soul - Swately <3
