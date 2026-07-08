// framework/holons/include_gpu/phyriad/holons/GpuParticipant.hpp
// phyriad_holons_gpu — the holons↔gpu BRIDGE: a GPU participant on a Cooperation.
//
// CANON.md principle 4: this is a SIBLING bridge target (deps holons + gpu), NOT a
// member of either pillar. holons stays gpu-free (no gpu:: type in Cooperation — that
// would be the forbidden holons→gpu edge); the GPU body lives HERE. run_gpu_participant
// mirrors holons::claim_loop exactly but for a device: it claims COARSE chunks from
// the SAME claim_cursor, dispatches the GPU body, waits the gpu::Event, copies the
// per-fragment partials into the Cooperation's partial_results[], and complete()s.
// Every holons invariant is preserved by construction because it uses the SAME public
// API a CPU worker uses (claim / complete / participant_exit / reduce_fn):
//   - claim_cursor : relaxed fetch_add via co.claim() — disjoint fragments (§5.2)
//   - partial_results[f] : written by exactly one claimer (CPU body OR this GPU body)
//   - fragments_done : acq_rel via co.complete() — the last-one-out reduces (§5.3/§8)
//   - reduce : deterministic in index order (reduce_fn reads partials[0..total))
// See GPU_PILAR_MASTER_PLAN.md P3 + GPU_PILAR_IMPLEMENTATION_STRATEGIES.md §3.4/§8.

#pragma once

#include <phyriad/holons/Cooperation.hpp>
#include <phyriad/holons/detail/Resolve.hpp>
#include <phyriad/gpu/Backend.hpp>
#include <phyriad/gpu/dispatch.hpp>

#include <chrono>
#include <cstdint>
#include <span>

namespace phyriad::holons_gpu {

// The GPU body. Dispatch a kernel that computes ONE partial per fragment for the
// `count` fragments [base, base+count) into `out` (out[j] = the partial for fragment
// base+j), and return the recorded gpu::Event. The kernel must compute each
// fragment's partial over the SAME item sub-range the CPU frag_fn does —
// [f*per, min(f*per+per, total_items)) — so the partials are identical regardless of
// which device produced them (that identity is what makes the mixed reduce
// deterministic). The handle / pipeline lives in `ctx` (consumer-owned). Must return
// a real event (kEventNone would leave the chunk's fragments uncompleted).
template <class T>
using GpuFragmentFn = gpu::Event (*)(uint32_t base, uint32_t count, uint32_t per,
                                     uint32_t total_items, void* ctx,
                                     gpu::Stream& stream, gpu::Buffer<T>& out) noexcept;

// Run a GPU participant on `co` until the range is exhausted. P3b.2 — DOUBLE-BUFFERED
// PIPELINE: two staging buffers + two in-flight events let the GPU execute chunk N+1
// (and keep its queue fed) WHILE the CPU drains chunk N (copy partials + complete).
// This hides the ~40–50 µs submit+fence latency (bench_dispatch.cpp) that the serial
// "dispatch → wait → drain → next" loop paid between every chunk. Coarse grain still
// (slow-link assistant — impl-strategies §8.3); ONE stream, in-order (impl-strategies
// §8.4; multi-stream is a later refinement). Buffer reuse lags by 2 chunks while drain
// lags by 1, so a buffer is always fully drained before it is reused — no buffer race.
// The last one out runs the reduce (§8); the claim/complete accounting guarantees
// `done == total` cannot fire until every claimed chunk (including the GPU's in-flight
// one) is drained. participant_exit then resolves the single parent. Every holons
// invariant holds by construction — same public API a CPU worker uses (§5.2/§5.3/§8).
template <class T, uint32_t N>
void run_gpu_participant(holons::Cooperation<T, N>& co,
                         GpuFragmentFn<T> gpu_frag, void* frag_ctx,
                         gpu::Stream& stream, uint32_t gpu_chunk,
                         std::chrono::microseconds wait_budget = std::chrono::seconds(10)) noexcept {
    const uint32_t total = co.total_fragments;
    const uint32_t items = co.total_items;
    const uint32_t per   = (total != 0u) ? (items + total - 1u) / total : 0u;
    if (gpu_chunk == 0u) gpu_chunk = 1u;

    // Cold: TWO staging buffers sized for the coarsest chunk (the pipeline's depth-2
    // double buffer). The GPU writes partials here; we copy them out after completion.
    gpu::Buffer<T> buf[2] = { stream.alloc<T>(gpu_chunk), stream.alloc<T>(gpu_chunk) };
    if (buf[0].valid() && buf[1].valid()) {
        struct Slot { gpu::Event e{}; uint32_t base = 0u; uint32_t count = 0u; };
        Slot slot[2];

        // Claim the SAME cursor as CPU (§5.2) and dispatch into buf[s]. False == the
        // range is exhausted (no dispatch).
        auto claim_and_dispatch = [&](uint32_t s) noexcept -> bool {
            if (co.remaining_estimate() == 0u) { co.stop_seeking(); return false; }
            const uint32_t base = co.claim(gpu_chunk);
            if (base >= total) { co.stop_seeking(); return false; }
            const uint32_t hi = (base + gpu_chunk < total) ? (base + gpu_chunk) : total;
            if (hi >= total) co.stop_seeking();
            slot[s].base  = base;
            slot[s].count = hi - base;
            slot[s].e     = gpu_frag(base, slot[s].count, per, items, frag_ctx, stream, buf[s]);
            return true;
        };

        // Drain slot[s]: wait its event, copy its partials (disjoint by index — plain
        // stores ordered-before the release in complete(), §5.3), complete, maybe reduce.
        auto drain = [&](uint32_t s) noexcept {
            (void)gpu::wait_for(slot[s].e, wait_budget);
            for (uint32_t j = 0u; j < slot[s].count; ++j)
                co.partial_results[slot[s].base + j] = buf[s].device_ptr[j];
            const uint32_t done = co.complete(slot[s].count);   // acq_rel (§5.3)
            if (done == total) {                                 // last one out reduces (§8)
                co.reduce_fn(co.user_ctx,
                             std::span<const T>{co.partial_results.data(), total},
                             co.result_out);
                co.stop_seeking();
            }
        };

        if (claim_and_dispatch(0u)) {
            uint32_t cur = 0u;
            for (;;) {
                const uint32_t nxt = 1u - cur;
                const bool has_next = claim_and_dispatch(nxt);  // start N+1 before draining N
                drain(cur);                                      // GPU runs N+1 while we drain N
                if (!has_next) break;
                cur = nxt;
            }
        }
        stream.free(buf[0]);
        stream.free(buf[1]);
    } else {
        // Couldn't get both staging buffers — degrade gracefully: free whichever we got
        // and contribute nothing (the CPU workers cover every fragment; still correct).
        if (buf[0].valid()) stream.free(buf[0]);
        if (buf[1].valid()) stream.free(buf[1]);
    }

    // Release this participant's reference; whoever drives the gate to 0 resolves.
    if (co.participant_exit())
        holons::detail::resolve_parent(&co);
}

} // namespace phyriad::holons_gpu
// Made with my soul - Swately <3
