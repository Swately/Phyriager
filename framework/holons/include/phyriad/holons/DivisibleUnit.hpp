// framework/holons/include/phyriad/holons/DivisibleUnit.hpp
// phyriad::holons — the caller-owned divisible unit (STRATEGIES §12).
//
// DivisibleUnit<T,N> bundles the shared mind (Cooperation, OWNED here → the
// zero-alloc path never heap-allocates it, invariant §0.2), the SplittableRange,
// and the reduced-result storage. The caller holds the unit on its stack/arena
// for the duration of the wait; coop.result_out points at `result`.
//
//   auto unit = make_divisible<double, 64>(M, frag_fn, reduce_fn, &data);
//   uint64_t id;
//   if (pool.try_submit_divisible(unit, id, 8) == SubmitOutcome::OK) {
//       TaskResult r{};
//       if (pool.try_wait_result(id, r, 5s) == WaitOutcome::OK
//           && r.status == TaskStatus::SUCCESS)
//           use(unit.result);   // reduced, caller-owned storage
//   }
//
// LIFETIME: the unit MUST outlive the wait_result (the claim-tasks dereference
// &unit.coop). Destroying it early is a caller bug — the same contract as any
// ctx passed to try_submit (STRATEGIES §9).
#pragma once
#include "Cooperation.hpp"
#include "SplittableRange.hpp"
#include <cstdint>

namespace phyriad::holons {

template <class T, uint32_t N>
struct DivisibleUnit {
    Cooperation<T, N> coop;        // the shared mind, OWNED here → zero-alloc
    SplittableRange   range{};
    T                 result{};    // reduced output; coop.result_out points here

    DivisibleUnit() noexcept = default;

    // Address-stable: coop contains atomics and is pointed at by live tasks.
    DivisibleUnit(const DivisibleUnit&)            = delete;
    DivisibleUnit& operator=(const DivisibleUnit&) = delete;
    DivisibleUnit(DivisibleUnit&&)                 = delete;
    DivisibleUnit& operator=(DivisibleUnit&&)      = delete;
};

} // namespace phyriad::holons
// Made with my soul - Swately <3
