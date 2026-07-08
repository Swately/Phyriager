// framework/holons/include/phyriad/holons/ClaimLoop.hpp
// phyriad::holons — the work-assist claim loop (STRATEGIES §4, FOUNDATION §4.4).
//
// Each of the K claim-tasks is an ordinary pool Task whose fn is this
// captureless trampoline and whose ctx is the Cooperation<T,N>*. A worker that
// picks one up runs the loop: claim a chunk → work its fragments → publish
// completion → and, if it is the last one out, reduce + resolve. This is
// "four hands on one job".
//
// Key properties tied to the invariants:
//   - Self-enrollment is automatic (FOUNDATION §8.2.2 c): a finished worker that
//     picks up a claim-task (or is steered to one by the classifier) enters this
//     same loop. Claiming IS enrolling — no separate enroll handshake (red line
//     §16.10).
//   - Non-blocking, fragment-grained: a worker leaves only at a fragment
//     boundary (base >= total); it never preempts a sibling and never blocks.
//   - Wait-free except the last: every worker but the one observing
//     done == total simply returns; the last reduces and resolves (§8.2.4).
//   - A single claim-task suffices for CORRECTNESS (it will sweep the whole
//     range alone); K > 1 only adds parallelism.
#pragma once
#include "Cooperation.hpp"
#include "SplittableRange.hpp"
#include "Granularity.hpp"
#include "detail/Resolve.hpp"
#include <phyriad/hal/Arch.hpp>   // PHYRIAD_HOT
#include <cstddef>                // std::byte (scratch span)
#include <cstdint>
#include <span>

namespace phyriad::holons {

// ── claim_step — ONE claim → work → complete iteration (the shared body) ─────
// Returns true iff a chunk was claimed & worked (caller may loop for more),
// false once the range is exhausted. `per` (items per fragment) is CONSTANT for
// the unit and hoisted by the caller — the ~20-40 cycle ceil-divide must NOT run
// per fragment. `scratch` is this runner's disjoint slice (empty if none),
// reused across every fragment this call works (FR-HOLONS-1). The worker that
// completes the FINAL fragment runs the reduce exactly once (§8) and evaporates
// the help pheromone. always_inline so claim_loop's hot loop is byte-for-byte
// the pre-factor hand-inlined version.
template <class T, uint32_t N>
[[gnu::always_inline]] PHYRIAD_HOT inline bool
claim_step(Cooperation<T, N>* co, uint32_t total, uint32_t items,
           FragmentFn<T> frag, void* uctx, T* partials, uint32_t per,
           std::span<std::byte> scratch) noexcept {
    if (total == 0u) return false;
    const uint32_t remaining_est = co->remaining_estimate();
    if (remaining_est == 0u) { co->stop_seeking(); return false; } // nothing left to claim

    const LoadSnapshot snap = co->load_snapshot();              // live or seed (§3)
    const uint32_t chunk = claim_chunk(remaining_est, snap);
    const uint32_t base  = co->claim(chunk);                    // relaxed fetch_add (§5.2)
    if (base >= total) { co->stop_seeking(); return false; }    // range exhausted → leave

    const uint32_t hi = (base + chunk < total) ? (base + chunk) : total;
    if (hi >= total) co->stop_seeking();           // claimed the tail → stop luring help
    for (uint32_t f = base; f < hi; ++f) {
        const uint32_t lo  = f * per;
        // DISJOINT write to partials[f] (§5.2) — exactly one worker (armed OR
        // late-joining) ever owns index f, because claim_cursor partitions the
        // index space atomically. frag tolerates lo == ihi (empty trailing frag).
        if (lo >= items) { frag(items, items, uctx, &partials[f], scratch); continue; }
        const uint32_t ihi = (lo + per < items) ? (lo + per) : items;
        frag(lo, ihi, uctx, &partials[f], scratch);
    }

    const uint32_t done = co->complete(hi - base);              // acq_rel (§5.3)
    if (done == total) {                                        // work complete (§8)
        co->reduce_fn(uctx, std::span<const T>{partials, total}, co->result_out);
        co->stop_seeking();
    }
    return true;
}

// ── claim_loop — an ARMED claim-task: sweep until the range is exhausted ─────
// Pre-counted in the lifetime gate at submit; releases its one reference via
// participant_exit at the end. The last one out resolves the parent.
template <class T, uint32_t N>
PHYRIAD_HOT void claim_loop(void* ctx) noexcept {
    auto* co = static_cast<Cooperation<T, N>*>(ctx);
    const uint32_t      total    = co->total_fragments;
    const uint32_t      items    = co->total_items;
    const FragmentFn<T> frag     = co->frag_fn;
    void* const         uctx     = co->user_ctx;
    T* const            partials = co->partial_results.data();
    const uint32_t      per      = (total != 0u) ? (items + total - 1u) / total : 0u;

    // Acquire ONE disjoint scratch slice for this runner's whole lifetime and
    // reuse it across every fragment it claims (FR-HOLONS-1). Empty span when
    // scratch is disabled; released at exit so a later runner can reuse the slot.
    const uint32_t             slice = co->acquire_slice();
    const std::span<std::byte> scratch = co->scratch_for(slice);

    while (claim_step<T, N>(co, total, items, frag, uctx, partials, per, scratch)) { }

    co->release_slice(slice);

    // The LAST participant out (gate → 0) resolves the single parent waiter —
    // only then is the unit guaranteed free of in-flight participants (armed AND
    // late-joining) and safe for the caller to destroy.
    if (co->participant_exit())
        detail::resolve_parent(co);
}

// ── assist_once — a LATE-JOINING worker: donate ONE chunk, then leave ────────
// The AssistBoard trampoline (pool::AssistFn). An idle worker that sniffed the
// help pheromone and ACQUIRED one reference on the unit runs this: it claims a
// SINGLE chunk (donating that slice of compute), then releases its reference via
// participant_exit. Returning after one chunk lets the worker re-check its own
// task ring before assisting again, so a real task routed to it is not starved —
// it comes back next idle visit while the unit still seeks help. ctx == &co.
template <class T, uint32_t N>
PHYRIAD_HOT void assist_once(void* ctx) noexcept {
    auto* co = static_cast<Cooperation<T, N>*>(ctx);
    const uint32_t total = co->total_fragments;
    const uint32_t items = co->total_items;
    const uint32_t per   = (total != 0u) ? (items + total - 1u) / total : 0u;

    // A late-joiner is also a runner: take a disjoint slice for this visit so its
    // frag has the same zero-alloc working memory as an armed claim-task, then
    // release it before leaving (FR-HOLONS-1).
    const uint32_t             slice = co->acquire_slice();
    const std::span<std::byte> scratch = co->scratch_for(slice);

    (void)claim_step<T, N>(co, total, items, co->frag_fn, co->user_ctx,
                           co->partial_results.data(), per, scratch);

    co->release_slice(slice);

    if (co->participant_exit())
        detail::resolve_parent(co);
}

} // namespace phyriad::holons
// Made with my soul - Swately <3
