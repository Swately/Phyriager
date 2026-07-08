// framework/architecture/include/phyriad/architecture/AtomicView.hpp
// L1 — HAL-routed accessor for a std::atomic<T> living inside SHM.
//
// `AtomicView<T>` is a thin non-owning wrapper around `std::atomic<T>&` that
// forces every operation through `phyriad::hal::*` wrappers, enforcing dogma
// 8 (HAL discipline) at the consumer side. Any architecture-pillar consumer
// touching atomics goes through this view instead of calling
// `std::memory_order_*` directly.
//
// AtomicView is non-owning. The referent (a std::atomic<T> field in some
// SHM segment's Header or Payload) must outlive every AtomicView built
// from it.
//
#pragma once

#include <phyriad/hal/MemoryOrder.hpp>

#include <atomic>
#include <cstdint>
#include <type_traits>

namespace phyriad::architecture {

template <typename T>
class AtomicView {
    static_assert(std::is_trivially_copyable_v<T>,
                  "AtomicView<T> requires trivially copyable T");

public:
    using value_type = T;

    explicit AtomicView(std::atomic<T>& ref) noexcept : ref_(ref) {}

    AtomicView(const AtomicView&)            = default;
    AtomicView(AtomicView&&) noexcept        = default;
    AtomicView& operator=(const AtomicView&) = delete;
    AtomicView& operator=(AtomicView&&)      = delete;
    ~AtomicView()                            = default;

    // ── Reads ────────────────────────────────────────────────────────────
    [[nodiscard]] T load_relaxed() const noexcept {
        return hal::stat_load_relaxed(ref_);
    }

    [[nodiscard]] T load_acquire() const noexcept {
        return hal::seq_load_acquire(ref_);
    }

    // ── Writes ───────────────────────────────────────────────────────────
    template <typename U = T>
    void store_relaxed(U v) noexcept {
        hal::stat_store_relaxed(ref_, v);
    }

    template <typename U = T>
    void store_release(U v) noexcept {
        hal::seq_store_release(ref_, v);
    }

    // ── Read-modify-write ────────────────────────────────────────────────
    template <typename U = T>
    [[nodiscard]] T fetch_add_relaxed(U delta) noexcept {
        return hal::stat_fetch_add_relaxed(ref_, delta);
    }

private:
    std::atomic<T>& ref_;
};

} // namespace phyriad::architecture
// Made with my soul - Swately <3
