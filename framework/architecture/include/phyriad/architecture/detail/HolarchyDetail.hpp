// framework/architecture/include/phyriad/architecture/detail/HolarchyDetail.hpp
// L4 (P4) + §11 (arc 14) — Internal types for `Holarchy<Root, MaxHolons>`:
//   - `SlotEntry`                    — 128-byte per-holon metadata + adapters.
//   - `FixedSweepStack<N>`           — pre-allocated stack for iterative DFS.
//   - `tick_adapter_for<Logic>`      — captureless free-function adapter (dogma 9).
//   - `destroy_adapter_for<Logic>`   — captureless destructor adapter.
//   - `TimedTickAdapterFn`           — §11 timed-tick adapter type alias.
//   - `tick_timed_adapter_for<Logic>`— §11 RDTSC-measuring + EWMA + Category put.
//
// Not part of the public API. Include `Holarchy.hpp` instead.
//
#pragma once

#include <phyriad/architecture/Blackboard.hpp>    // Category<F,N> + FactKey
#include <phyriad/architecture/HolonContext.hpp>
#include <phyriad/architecture/HolonTiming.hpp>   // §11 POD
#include <phyriad/hal/Cacheline.hpp>
#include <phyriad/hal/Timestamp.hpp>              // hal::rdtsc, hal::tsc_to_ns

#include <array>
#include <cstddef>
#include <cstdint>

namespace phyriad::architecture::detail {

// ── Adapter signatures ───────────────────────────────────────────────────────
// `TickAdapterFn` and `DestroyAdapterFn` now live in HolonContext.hpp (they
// are the type-erased plumbing both `Holarchy` slots and `HolonHandle` use).
// Including HolonContext.hpp at the top of this file is sufficient — the
// aliases reach this namespace through the same `detail::` scope.
//
// `TimedTickAdapterFn` (§11) — takes a `void* slot_ptr` (pointer to the
// SlotEntry owning this holon) so the adapter can read/write per-slot EWMA
// state and call `Category<HolonTiming,256>::put`. Distinct from TickAdapterFn
// to preserve the existing API without breaking callers (HolonHandle, infra
// registry) that know nothing about per-slot timing state.
using TimedTickAdapterFn = void (*)(void* slot_ptr, const Task&, Role,
                                    std::uint64_t, TickResult*) noexcept;

// ── SlotEntry — one 128-byte cache line per holon ───────────────────────────
// §11 (arc 14): timing fields occupy the first 40 bytes of the former
// `reserved[88]` area.  The static_assert below verifies total == 128.
struct alignas(hal::kDestructivePad) SlotEntry {
    // ── Core identity + structural fields ────────────────────────────── [0–39]
    HolonId            id                = kInvalidHolonId;  //  4
    HolonId            parent_id         = kInvalidHolonId;  //  4
    std::uint8_t       depth             = 0;                //  1
    std::uint8_t       flags             = 0;                //  1
    std::uint16_t      logic_size        = 0;                //  2
    std::uint16_t      children_count    = 0;                //  2
    std::uint16_t      children_offset   = 0;                //  2  index into flat children_storage_
    void*              holon_ptr         = nullptr;          //  8
    TickAdapterFn      tick_adapter      = nullptr;          //  8
    DestroyAdapterFn   destroy_adapter   = nullptr;          //  8
    // ── §11 timing fields — populated when Holarchy::timing_enabled_ ─ [40–79]
    TimedTickAdapterFn timed_tick_adapter = nullptr;          //  8
    void*              timing_category    = nullptr;          //  8  Category<HolonTiming,256>*
    std::uint64_t      mean_tick_ns       = 0;                //  8  EWMA state
    std::uint64_t      total_ticks        = 0;                //  8  monotonic counter
    std::uint64_t      last_tick_ns       = 0;                //  8  most recent measurement
    // ── Remaining reserved pad ───────────────────────────────────────── [80–127]
    std::uint8_t       reserved[48]       = {};               // 48 → total 128
};
static_assert(sizeof(SlotEntry) == 128,
              "SlotEntry must be exactly one cache line (128 B)");
static_assert(alignof(SlotEntry) == hal::kDestructivePad);

// ── Captureless adapter free functions ──────────────────────────────────────
// A unique specialisation is instantiated per Logic type; its address is a
// captureless function pointer (dogma 9). Different Logic types → different
// code addresses → the slot's tick_adapter pointer uniquely identifies Logic.
template <HolonLogic Logic>
void tick_adapter_for(void* holon_ptr, const Task& task, Role role,
                      std::uint64_t sweep_index, TickResult* out) noexcept
{
    auto* h = static_cast<Holon<Logic>*>(holon_ptr);
    *out = h->tick_once(task, role, sweep_index);
}

template <HolonLogic Logic>
void destroy_adapter_for(void* holon_ptr) noexcept {
    auto* h = static_cast<Holon<Logic>*>(holon_ptr);
    h->~Holon<Logic>();
}

// ── §11 timed-tick adapter — measures RDTSC, updates EWMA, publishes fact ───
// Invoked by `Holarchy::sweep()` when `timing_enabled_` is true (instead of
// the plain `tick_adapter_for`). Takes `slot_ptr` (SlotEntry*) so it can:
//   1. Access the holon via `slot->holon_ptr`.
//   2. Read/write per-slot EWMA state (`mean_tick_ns`, `total_ticks`, etc.).
//   3. Publish a `HolonTiming` fact to `Category<HolonTiming,256>*
//      (slot->timing_category)`.
//
// EWMA: mean_new = (mean * 9 + elapsed) / 10  (α = 0.1, integer arithmetic).
// HAL discipline: all timing via hal::rdtsc() + hal::tsc_to_ns() — no
// std::chrono, no std::memory_order_*.
template <HolonLogic Logic>
void tick_timed_adapter_for(void* slot_ptr, const Task& task, Role role,
                             std::uint64_t sweep_index, TickResult* out) noexcept
{
    auto* slot = static_cast<SlotEntry*>(slot_ptr);
    auto* h    = static_cast<Holon<Logic>*>(slot->holon_ptr);

    // TSC before tick — used for elapsed + epoch_ns.
    const hal::tsc_t t0      = hal::rdtsc();
    const std::uint64_t epoch_ns = hal::tsc_to_ns(t0);

    *out = h->tick_once(task, role, sweep_index);

    const std::uint64_t elapsed_ns = hal::tsc_to_ns(hal::rdtsc() - t0);

    // Update per-slot EWMA (single-threaded: Holarchy::sweep is not concurrent).
    const std::uint64_t new_mean =
        (slot->mean_tick_ns * 9u + elapsed_ns) / 10u;
    slot->mean_tick_ns  = new_mean;
    slot->total_ticks  += 1u;
    slot->last_tick_ns  = elapsed_ns;

    // Publish to Category (timing_category is non-null when timing is enabled).
    if (slot->timing_category) {
        HolonTiming ht{};
        ht.holon_id     = slot->id;
        ht.depth        = slot->depth;
        ht.role         = static_cast<std::uint8_t>(role);
        ht.last_tick_ns = elapsed_ns;
        ht.mean_tick_ns = new_mean;
        ht.total_ticks  = slot->total_ticks;
        ht.epoch_ns     = epoch_ns;

        auto* cat =
            static_cast<Category<HolonTiming, 256>*>(slot->timing_category);
        cat->put(static_cast<FactKey>(slot->id), ht);
    }
}

// ── FixedSweepStack<MaxHolons> — pre-allocated DFS stack ───────────────────
struct SweepStackFrame {
    HolonId id      = kInvalidHolonId;
    bool    visited = false;
};

template <std::size_t MaxHolons>
class FixedSweepStack {
public:
    // Generous bound: MaxHolons * 2 frames covers any tree up to MaxHolons nodes.
    static constexpr std::size_t kCapacity = MaxHolons * 2;

    bool push(SweepStackFrame f) noexcept {
        if (top_ >= kCapacity) return false;
        frames_[top_++] = f;
        return true;
    }
    [[nodiscard]] SweepStackFrame& back() noexcept  { return frames_[top_ - 1]; }
    void pop()                             noexcept  { --top_; }
    [[nodiscard]] bool empty()       const noexcept  { return top_ == 0; }
    void clear()                           noexcept  { top_ = 0; }

private:
    std::array<SweepStackFrame, kCapacity> frames_{};
    std::size_t                            top_ = 0;
};

} // namespace phyriad::architecture::detail
// Made with my soul - Swately <3
