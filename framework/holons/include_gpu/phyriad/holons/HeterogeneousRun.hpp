// framework/holons/include_gpu/phyriad/holons/HeterogeneousRun.hpp
// phyriad_holons_gpu — the COMFORTABLE entry point: run a divisible Cooperation auto-routed
// across the catalogued devices + CPU, in ONE call.
//
// Consolidates the capability-aware pipeline the bridge already provides into a single call:
// ROUTE (RoutingPolicy::select_participants over the MEASURED catalog + the work's arithmetic
// intensity), then LAUNCH nCpu CPU claim_loop workers + one run_gpu_participant per ENGAGED
// device, and join. The caller owns the Cooperation (sets total_items / frag_fn / reduce_fn /
// result_out / seed_snapshot) and the device streams + their characterized catalog (fill it
// once via gpu::measure_transfer_bw + a compute probe — §8.5.2). Advanced users still compose
// select_participants + run_gpu_participant + claim_loop by hand. CANON.md principle 4: a
// SIBLING bridge convenience (deps holons + gpu); holons itself stays gpu-free.

#pragma once

#include <phyriad/holons/Holons.hpp>          // holons::claim_loop, Cooperation
#include <phyriad/holons/GpuParticipant.hpp>  // run_gpu_participant, GpuFragmentFn
#include <phyriad/holons/RoutingPolicy.hpp>   // select_participants, RouteResult
#include <phyriad/gpu/GpuDescriptor.hpp>      // gpu::GpuDescriptor

#include <cstdint>
#include <thread>
#include <vector>

namespace phyriad::holons_gpu {

// Route the work over `catalog[0..n_dev)` for `arithmetic_intensity`, then run `co` on nCpu
// CPU workers + the ENGAGED devices' streams (streams[d] pairs with catalog[d]) and join.
// The result lands in co.result_out (the last participant out runs the reduce). COLD path —
// it spawns threads + allocates the join vector; the PER-FRAGMENT work stays zero-alloc
// inside claim_loop / the GPU body (CANON.md principle 10). Returns the RouteResult so the
// caller can see/log which devices ran. `co` must be fully configured before the call.
template <class T, uint32_t N>
RouteResult run_routed(holons::Cooperation<T, N>& co,
                       GpuFragmentFn<T> gpu_frag, void* frag_ctx,
                       const gpu::GpuDescriptor* catalog, gpu::Stream* const* streams,
                       uint32_t n_dev, double arithmetic_intensity,
                       uint32_t nCpu, uint32_t gpu_chunk) {
    const RouteResult r = select_participants(catalog, n_dev, arithmetic_intensity);
    uint32_t n_gpu = 0u;
    for (uint32_t d = 0u; d < n_dev; ++d) if (r.engaged(d)) ++n_gpu;

    // Pre-count every participant in the lifetime gate before any of them can complete().
    phyriad::hal::stat_store_relaxed(co.tasks_active, nCpu + n_gpu);

    std::vector<std::thread> threads;
    threads.reserve(nCpu + n_gpu);
    for (uint32_t t = 0u; t < nCpu; ++t)
        threads.emplace_back([&co] { holons::claim_loop<T, N>(&co); });
    for (uint32_t d = 0u; d < n_dev; ++d) {
        if (!r.engaged(d)) continue;
        gpu::Stream* const s = streams[d];                    // captured by value (stable ptr)
        threads.emplace_back([&co, gpu_frag, frag_ctx, s, gpu_chunk] {
            run_gpu_participant<T, N>(co, gpu_frag, frag_ctx, *s, gpu_chunk);
        });
    }
    for (auto& th : threads) th.join();
    return r;
}

} // namespace phyriad::holons_gpu
// Made with my soul - Swately <3
