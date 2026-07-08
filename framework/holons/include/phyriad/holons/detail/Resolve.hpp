// framework/holons/include/phyriad/holons/detail/Resolve.hpp
// phyriad::holons::detail — last-one-out parent resolution (STRATEGIES §8).
//
// When the worker that completes the FINAL fragment observes
// fragments_done == total_fragments, it is the last one out (fission). It has
// already written the reduced value into result_out (in claim_loop). This
// helper resolves the SINGLE parent waiter exactly once via the pool-agnostic
// callback the submitter wired into the Cooperation.
//
// The callback (resolve_fn) is the only coupling point to the pool; holons
// itself never names pool::detail::WaitersRegistry. In standalone tests the
// callback is null (no-op) or a test-owned recorder. Exactly-one-resolution is
// guaranteed by the §5.3 happens-before: only one worker ever sees
// new_total == total_fragments.
#pragma once
#include "../Cooperation.hpp"
#include <phyriad/hal/Arch.hpp>   // PHYRIAD_HOT
#include <cstdint>

namespace phyriad::holons::detail {

template <class T, uint32_t N>
PHYRIAD_HOT inline void resolve_parent(Cooperation<T, N>* co) noexcept {
    if (co->resolve_fn) co->resolve_fn(co->resolver_ctx, co->parent_task_id);
}

} // namespace phyriad::holons::detail
// Made with my soul - Swately <3
