// framework/holons/include/phyriad/holons/Holons_make.hpp
// phyriad::holons — the ergonomic builder make_divisible (STRATEGIES §12).
//
// Initializes a caller-owned DivisibleUnit: wires the captureless frag/reduce
// fns and the item count into the Cooperation, and points result_out at the
// unit's own `result` storage. The DYNAMIC fields (total_fragments, K, the
// load snapshot, the completion + load-sampling callbacks) are filled in by
// PoolRuntime::try_submit_divisible at submit time — make_divisible only sets
// what is known up front, so the unit is inert until submitted.
//
// Returned by value is impossible (DivisibleUnit is address-stable / non-movable
// because it owns atomics). The builder therefore initializes a unit IN PLACE.
#pragma once
#include "DivisibleUnit.hpp"
#include "Cooperation.hpp"
#include <phyriad/hal/Cacheline.hpp>   // hal::kDestructivePad (scratch slice padding)
#include <cstddef>                     // std::byte
#include <cstdint>
#include <span>

namespace phyriad::holons {

// Initialize `unit` in place for a problem of `items` elements. The unit must
// outlive the subsequent submit + wait (it owns the shared mind).
//
// NOTE: takes the unit by reference rather than returning it by value (as the
// STRATEGIES §12 sketch implied). DivisibleUnit owns atomics and is therefore
// address-stable / non-movable, so a by-value factory is impossible — the
// caller allocates the unit (stack/arena) and the builder fills it. Documented
// in docs/reference/holons.md.
//
// Optional per-worker scratch arena (FR-HOLONS-1): pass a caller-owned
// `scratch_backing` and the `scratch_per_worker` byte size each running fragment
// gets. holons hands each concurrent runner a DISJOINT, cache-line-padded slice
// of the backing so an allocation-heavy frag reuses it across all its fragments
// — zero allocation inside the frag. The caller must size the backing for the
// worst case: scratch_backing.size() >= scratch_per_worker * pool.cpu_worker_count()
// (the count of concurrent runners — armed claim-tasks plus late-join assisters —
// can reach the CPU worker count). Under-sizing degrades gracefully to empty
// spans (validated at submit), never a crash. Pass `{}, 0` (the default) for
// frags that need no scratch.
template <class T, uint32_t N>
inline void make_divisible(DivisibleUnit<T, N>& unit,
                           uint32_t items,
                           FragmentFn<T> frag_fn,
                           ReduceFn<T>   reduce_fn,
                           void*         user_ctx          = nullptr,
                           std::span<std::byte> scratch_backing = {},
                           uint32_t      scratch_per_worker = 0u) noexcept {
    unit.range.total_items     = items;
    unit.range.total_fragments = 0u;       // chosen by the granularity controller at submit
    unit.coop.total_items      = items;
    unit.coop.total_fragments  = 0u;
    unit.coop.frag_fn          = frag_fn;
    unit.coop.reduce_fn        = reduce_fn;
    unit.coop.user_ctx         = user_ctx;
    unit.coop.result_out       = &unit.result;

    // Scratch arena setup. Pad the per-runner stride up to a kDestructivePad
    // multiple so two runners' slices never share a cache line (D-6). slice_cap
    // is resolved at submit (it needs the live worker count) and the backing is
    // validated there against scratch_stride * slice_cap.
    if (scratch_per_worker != 0u && !scratch_backing.empty()) {
        constexpr std::size_t pad = hal::kDestructivePad;
        const std::size_t stride =
            ((static_cast<std::size_t>(scratch_per_worker) + pad - 1u) / pad) * pad;
        unit.coop.scratch_base   = scratch_backing.data();
        unit.coop.scratch_stride = static_cast<uint32_t>(stride);
        unit.coop.scratch_total  = static_cast<uint32_t>(scratch_backing.size());
    } else {
        unit.coop.scratch_base   = nullptr;
        unit.coop.scratch_stride = 0u;
        unit.coop.scratch_total  = 0u;
    }
    unit.coop.slice_cap = 0u;   // resolved at submit (needs the worker count)
}

} // namespace phyriad::holons
// Made with my soul - Swately <3
