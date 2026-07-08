// framework/holons/include/phyriad/holons/SplittableRange.hpp
// phyriad::holons — the claimable index space (STRATEGIES §2).
//
// A thin value type describing the [0, total_items) problem space and the
// CURRENT granularity (total_fragments). v1 ships a flat range; recursive
// domains are the deferred v2 (STRATEGIES §21).
//
// The mapping fragment_id -> item sub-range is DETERMINISTIC: fragment `f`
// always owns the same [lo, hi) regardless of which worker runs it. This is
// what makes the reduce deterministic / bit-reproducible (STRATEGIES §6.1).
// Keeping total_fragments a mutable field (not a template param) is what keeps
// granularity dynamic (invariant §0.4).
#pragma once
#include <cstdint>
#include <utility>

namespace phyriad::holons {

struct SplittableRange {
    uint32_t total_items{0};       // M — the original problem size
    uint32_t total_fragments{0};   // current split count (<= N); set by the controller

    // Item sub-range [lo, hi) owned by `fragment_id`. Ceil-division: the last
    // fragment may be empty when M is not a multiple of total_fragments — the
    // fragment fn must tolerate lo == hi as a no-op (STRATEGIES §2 tail note).
    [[nodiscard]] constexpr std::pair<uint32_t, uint32_t>
    items_of(uint32_t fragment_id) const noexcept {
        if (total_fragments == 0u) return {0u, 0u};
        const uint32_t per = (total_items + total_fragments - 1u) / total_fragments;  // ceil
        const uint32_t lo  = fragment_id * per;
        if (lo >= total_items) return {total_items, total_items};   // empty trailing
        const uint32_t hi  = (lo + per < total_items) ? (lo + per) : total_items;
        return {lo, hi};
    }
};

} // namespace phyriad::holons
// Made with my soul - Swately <3
