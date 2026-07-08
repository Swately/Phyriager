// framework/holons/include/phyriad/holons/Cooperation.hpp
// phyriad::holons — the SHARED MIND artifact (STRATEGIES §1, FOUNDATION §8.2.3).
//
// Cooperation<T,N> is holons' first-class primitive — the analogue of
// stigmergy::Field. It is the only shared mutable state of a divisible unit:
// cache-aligned, single-writer-per-field on its hot atomics, and it lives in
// caller/arena memory reached through Task::ctx (NEVER inside Task — invariant
// §0.2). Several ordinary Tasks ("claim-tasks") point their ctx at the same
// Cooperation and contribute "four hands" to one job.
//
// Concurrency contract (the correctness core — STRATEGIES §5):
//   - claim_cursor   : RELAXED fetch_add. Partitions the index space; because
//                      fetch_add is atomic, no two workers get the same base,
//                      so every partial_results[f] is written by exactly one
//                      worker (disjoint by index → not a race). §5.2.
//   - fragments_done : ACQ_REL fetch_add. The RELEASE orders this worker's
//                      partial-stores before the RMW; the last-one-out's
//                      ACQUIRE (reading == total_fragments) synchronizes-with
//                      every writer's release-sequence entry, so the reduce
//                      read of all partials is race-free. §5.3.
//   - the two hot atomics live on SEPARATE kDestructivePad lines to stop
//      false-sharing / cross-CCD ping-pong (mirrors stigmergy::Pheromone::Slot).
//
// Pool-agnostic by design: completion (resolve_fn) and live-load sampling
// (sample_load) are captureless callbacks the submitter wires to the pool.
// With both null, Cooperation is drivable by manual threads (the unit tests).
#pragma once
#include <phyriad/hal/MemoryOrder.hpp>   // stat_fetch_add_relaxed, ctrl_fetch_add_acqrel, stat_load_relaxed
#include <phyriad/hal/Cacheline.hpp>     // hal::kDestructivePad
#include <phyriad/hal/Arch.hpp>          // PHYRIAD_HOT
#include "Granularity.hpp"               // LoadSnapshot
#include <array>
#include <atomic>
#include <bit>                           // std::countr_zero (slice free-list)
#include <cstddef>                       // std::byte (scratch arena)
#include <cstdint>
#include <span>
#include <type_traits>

namespace phyriad::holons {

// Per-fragment work fn and reducer — captureless, like Task::fn. Per-call user
// state travels through user_ctx.
//   frag_fn(lo, hi, user_ctx, &out, scratch)  — process items [lo, hi) of
//       [0, M), write the fragment's partial into *out. The claim loop computes
//       [lo, hi) from the DYNAMIC granularity (SplittableRange::items_of) and
//       passes it in — the fn cannot derive it itself because total_fragments is
//       only chosen at submit time. A trailing empty fragment arrives as
//       lo == hi (no-op).
//       `scratch` is a per-RUNNER, worker-DISJOINT byte span the frag may reuse
//       as working memory across every fragment that runner processes — so an
//       allocation-heavy frag runs ZERO-ALLOC inside the frag (FR-HOLONS-1).
//       The same slice is handed to every frag call by one runner and to no
//       other runner concurrently (single-writer-per-slice — §5/D-6). Frags that
//       need no scratch ignore it; it is empty unless the caller sized a backing
//       arena at submit (make_divisible's scratch_backing / scratch_per_worker).
//       (This deviates from STRATEGIES §23's under-specified
//        `(fragment_id, ctx, out)` signature, which gave the fn no way to know
//        its sub-range; documented in docs/reference/holons.md.)
//   reduce_fn(user_ctx, partials_in_index_order, &final)
template <class T>
using FragmentFn = void (*)(uint32_t /*lo*/, uint32_t /*hi*/, void* /*ctx*/,
                            T* /*out*/, std::span<std::byte> /*scratch*/) noexcept;
template <class T>
using ReduceFn   = void (*)(void* /*ctx*/, std::span<const T> /*partials*/,
                            T* /*final*/) noexcept;

template <class T, uint32_t N>
struct alignas(hal::kDestructivePad) Cooperation {
    static_assert(std::is_trivially_copyable_v<T>,
        "Cooperation<T>: T is stored in a POD array and reduced by a captureless fn");
    static_assert(N > 0u && N <= 65536u, "N is a storage upper bound, not the policy");

    // ── Hot atomics, each on its OWN cache line (limit cross-CCD ping-pong) ──
    alignas(hal::kDestructivePad) std::atomic<uint32_t> claim_cursor{0};    // relaxed (§5.2)
    alignas(hal::kDestructivePad) std::atomic<uint32_t> fragments_done{0};  // acq_rel (§5.3)
    // Live claim-task count. The parent is resolved (and the unit thereby made
    // safe to destroy) only when this hits 0 — i.e. when EVERY claim-task has
    // exited claim_loop, NOT merely when the work finished. This closes a
    // use-after-free: a unit could otherwise complete (fragments_done==total)
    // and be destroyed by the caller while some of its K claim-tasks were still
    // queued in worker rings, which would then corrupt whatever reused the
    // unit's storage. Set to K (planned claim-tasks) before any task runs.
    alignas(hal::kDestructivePad) std::atomic<uint32_t> tasks_active{0};    // acq_rel

    // ── Cold / set-once-before-submit ──
    uint32_t      total_fragments{0};   // current granularity (<= N); dynamic (§3)
    uint32_t      total_items{0};       // M — feeds SplittableRange::items_of
    uint64_t      parent_task_id{0};    // the ONE waiter resolved on fission (§8)
    void*         user_ctx{nullptr};
    FragmentFn<T> frag_fn{nullptr};
    ReduceFn<T>   reduce_fn{nullptr};
    T*            result_out{nullptr};  // caller-owned storage for the reduced value

    // ── Completion (pool-agnostic). Last-one-out calls resolve_fn to resolve
    //    the single parent waiter exactly once (STRATEGIES §8). Null in
    //    standalone tests that drive the loop by hand. ──
    void (*resolve_fn)(void* /*resolver_ctx*/, uint64_t /*parent_task_id*/) noexcept {nullptr};
    void* resolver_ctx{nullptr};

    // ── Live-load sampling (pool-agnostic, optional). When set, claim_chunk
    //    reads the live fill field at claim time → idle workers take finer
    //    chunks (work-assist). When null, seed_snapshot is used (static). ──
    LoadSnapshot (*sample_load)(void* /*load_ctx*/) noexcept {nullptr};
    void*        load_ctx{nullptr};
    LoadSnapshot seed_snapshot{};       // fallback when sample_load == null

    // ── Late-join lifetime gate (pool-agnostic, optional — STRATEGIES §8.2.2) ──
    // When release_gate is wired (the submitter points it at the pool's stable
    // AssistBoard), it REPLACES tasks_active as the resolve gate. EVERY
    // participant — the K armed claim-tasks AND any idle worker that
    // spontaneously LATE-JOINS through the board — is counted by this gate, and
    // whoever drives it to 0 resolves the parent. This is what makes self-
    // enrollment lifetime-safe: the gate lives in the pool's STABLE memory, not
    // in this caller-owned unit, so a latecomer can register without racing the
    // unit's destruction (the use-after-free tasks_active alone could not prevent
    // for late joiners). evaporate_help retracts the unit's "seeking help"
    // pheromone once the range is fully claimed. Both null ⇒ tasks_active is the
    // gate and there is no late join (standalone tests, board-full fallback).
    bool (*release_gate)(void* /*gate_ctx*/, uint32_t /*n*/) noexcept {nullptr};
    void (*evaporate_help)(void* /*gate_ctx*/) noexcept {nullptr};
    void* gate_ctx{nullptr};
    // Opaque handle to the pool's AssistBoard slot this unit occupies (set by the
    // submitter; read only by the wired gate thunks). Stored as void*+uint32 so
    // Cooperation names NO pool type and stays standalone-testable.
    void*    gate_board{nullptr};
    uint32_t gate_token{0xFFFF'FFFFu};

    // ── Per-fragment storage, indexed by fragment_id (disjoint writes, §5.2) ──
    std::array<T, N> partial_results{};

    // ── Per-worker scratch arena (FR-HOLONS-1) ─────────────────────────────────
    // A caller-owned byte backing threaded into each frag so allocation-heavy
    // parallel maps run zero-alloc inside the frag (D-2 extended to the consumer
    // boundary). Each concurrent RUNNER (an armed claim-task OR a late-joining
    // assister) acquires ONE disjoint, cache-line-padded slice for its whole
    // lifetime → single-writer-per-slice, no false sharing (D-4/D-6). All cold /
    // set-once at submit; the slice free-list (slice_mask) is the only hot atomic.
    std::byte* scratch_base{nullptr};   // caller-owned backing (null ⇒ no scratch)
    uint32_t   scratch_stride{0};       // padded bytes per runner slice (0 ⇒ none)
    uint32_t   scratch_total{0};        // total backing bytes (submit-time validation)
    uint32_t   slice_cap{0};            // max concurrent runners with a slice (<= 64)
    // Lock-free slice free-list: bit i set ⇒ slice i is in use. On its own
    // kDestructivePad line so claim/release CAS never false-shares the hot
    // claim_cursor / fragments_done counters above.
    alignas(hal::kDestructivePad) std::atomic<uint64_t> slice_mask{0};

    static constexpr uint32_t kNoSlice = 0xFFFF'FFFFu;  // "no slice" ⇒ empty span

    // Acquire a disjoint scratch slice for the calling runner. Returns the slice
    // index, or kNoSlice when scratch is disabled or no slice is free (cap <
    // live runners) — the caller then runs with an empty span. Lock-free CAS on
    // the free-list bitset (D-3). At most slice_cap (<= 64) bits are ever set.
    [[nodiscard]] PHYRIAD_HOT uint32_t acquire_slice() noexcept {
        if (scratch_stride == 0u || slice_cap == 0u) return kNoSlice;
        for (;;) {
            uint64_t       m    = hal::stat_load_relaxed(slice_mask);
            const uint64_t free = ~m;
            if (free == 0u) return kNoSlice;
            const uint32_t i = static_cast<uint32_t>(std::countr_zero(free));
            if (i >= slice_cap) return kNoSlice;
            if (slice_mask.compare_exchange_weak(m, m | (uint64_t{1} << i),
                    std::memory_order_acq_rel, std::memory_order_relaxed)) return i; // HAL: acq_rel CAS — claim a free scratch slice
        }
    }

    // Release the runner's slice back to the free-list. RELEASE so this runner's
    // writes to its slice are visible before the bit clears (a later acquirer of
    // the same index synchronizes-with this via the acq_rel claim above).
    PHYRIAD_HOT void release_slice(uint32_t i) noexcept {
        if (i != kNoSlice)
            slice_mask.fetch_and(~(uint64_t{1} << i), std::memory_order_release); // HAL: release — publish slice writes before freeing
    }

    // The byte span for a slice index — empty when there is no slice, scratch is
    // disabled, or no backing was provided. Padded stride ⇒ adjacent slices never
    // share a cache line (D-6).
    [[nodiscard]] PHYRIAD_HOT std::span<std::byte> scratch_for(uint32_t i) const noexcept {
        if (i == kNoSlice || scratch_stride == 0u || scratch_base == nullptr)
            return {};
        return std::span<std::byte>{
            scratch_base + static_cast<std::size_t>(i) * scratch_stride, scratch_stride };
    }

    // Claim a run of up to `chunk` fragment indices. Returns the base index.
    // [base, min(base+chunk, total_fragments)) is this worker's to execute.
    // base >= total_fragments ⇒ range exhausted. RELAXED is correct (§5.2).
    [[nodiscard]] PHYRIAD_HOT uint32_t claim(uint32_t chunk) noexcept {
        return hal::stat_fetch_add_relaxed(claim_cursor, chunk);
    }

    // Publish `count` completed fragments. Returns the NEW completed total.
    // MUST be acq_rel (this worker's partial_results stores precede it; the
    // last-one-out reads them). The caller observing new_total ==
    // total_fragments is the last one out (fission — §8).
    [[nodiscard]] PHYRIAD_HOT uint32_t complete(uint32_t count) noexcept {
        return hal::ctrl_fetch_add_acqrel(fragments_done, count) + count;
    }

    // Estimate of the unclaimed remainder, for the granularity controller.
    // Relaxed: an estimate only (§5.2). Saturates at 0 once exhausted.
    [[nodiscard]] PHYRIAD_HOT uint32_t remaining_estimate() const noexcept {
        const uint32_t claimed = hal::stat_load_relaxed(claim_cursor);
        return (claimed < total_fragments) ? (total_fragments - claimed) : 0u;
    }

    // The load snapshot to size the next chunk: live field if wired, else seed.
    [[nodiscard]] PHYRIAD_HOT LoadSnapshot load_snapshot() const noexcept {
        return sample_load ? sample_load(load_ctx) : seed_snapshot;
    }

    // Mark one claim-task as exited. Returns true iff THIS was the last one out
    // (count reached 0) — that caller resolves the parent. acq_rel so the last
    // exiter observes the completer's reduce (result_out) via the RMW chain.
    [[nodiscard]] PHYRIAD_HOT bool task_exit() noexcept {
        return hal::ctrl_fetch_sub_acqrel(tasks_active, uint32_t{1}) == 1u;
    }

    // Exit one participant (an armed claim-task or a late-joining assistant).
    // Returns true iff THIS was the last one out — that caller resolves the
    // parent. Routes through the pool's STABLE gate when late-join is enabled,
    // else the in-unit tasks_active (legacy / standalone). The late-join gate's
    // release is itself acq_rel, preserving the §8 happens-before (the last out
    // observes the completer's reduce of result_out).
    [[nodiscard]] PHYRIAD_HOT bool participant_exit() noexcept {
        return release_gate ? release_gate(gate_ctx, 1u) : task_exit();
    }

    // Retract the "seeking help" pheromone once the range is fully claimed — no
    // point luring more hands to a unit with nothing left to claim. Idempotent;
    // no-op when late-join is disabled. (STRATEGIES §8.2.2 — trail evaporation.)
    PHYRIAD_HOT void stop_seeking() noexcept {
        if (evaporate_help) evaporate_help(gate_ctx);
    }
};

} // namespace phyriad::holons
// Made with my soul - Swately <3
