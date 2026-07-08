// framework/holons/include_pool/phyriad/holons/Submit.hpp
// phyriad::holons — the pool submit bridge (STRATEGIES §7.1, FOUNDATION §8.2).
//
// holons::try_submit_divisible(pool, unit, id, K) is the entry point that fissions
// a divisible unit into K cooperating claim-tasks on the pool.
//
// WHY A FREE FUNCTION (deviation from STRATEGIES §23's
// `PoolRuntime::try_submit_divisible` method): a method would force `pool` to
// #include the holons headers, but holons is GATED OFF by default
// (HOLON_MASTER_PLAN §1.4) and depends on `pool` — a method creates a header
// cycle and breaks the gate. The free function lives in the (gated) holons
// pillar and drives the pool through its public surface only (reserve_task_id /
// resolve_divisible_parent / cpu_worker_count / metrics_snapshot / try_submit),
// so `pool` keeps ZERO dependency on `holons`. Documented in docs/reference/holons.md.
//
// WHY THIS FILE LIVES IN `include_pool/` NOT `include/` (Problem 1 of
// PILLAR_COMPOSABILITY_AUDIT): this header is the only one in the holons pillar
// that pulls `phyriad_pool`. Routing it through a sibling include dir lets the
// build expose two separate INTERFACE targets — `phyriad_holons` (standalone,
// no pool) and `phyriad_holons_pool` (this file + pool link). Consumers who only
// want Cooperation + ClaimLoop link the former; consumers who want the pool
// bridge link the latter. The header path `<phyriad/holons/Submit.hpp>` is
// unchanged for users.
//
// Mechanism (all on the calling thread; the unit owns the Cooperation → zero
// hot-path heap, invariant §0.2):
//   1. Build a LoadSnapshot from the pool's stigmergic fill signal (§7.2).
//   2. seed_fragments → co.total_fragments (dynamic granularity, §3).
//   3. Reserve ONE parent task_id; wire the completion + live-load callbacks.
//   4. Enqueue K tagged claim-tasks, each stamped with a distinct low-fill
//      worker via affinity_hint so the existing classifier spreads them to
//      distinct workers WITHOUT any classifier hot-path change (CCD/fusion
//      routing realized through the existing affinity path, §7.4).
//   5. Caller waits on the parent id via pool.try_wait_result; last-one-out
//      reduces + resolves it once (§8). Resolve-before-wait is handled by the
//      WaitersRegistry register↔resolve rendezvous (cached result).
#pragma once
#include <phyriad/pool/PoolRuntime.hpp>           // pool::PoolRuntime, Task, SubmitOutcome, kTaskFlagHolonClaim
// Absolute paths (not "DivisibleUnit.hpp" etc.) — this file lives in a
// sibling include_pool/ tree from the main holons headers; relative includes
// would not resolve. The phyriad_holons INTERFACE target supplies these.
#include <phyriad/holons/DivisibleUnit.hpp>
#include <phyriad/holons/Cooperation.hpp>
#include <phyriad/holons/Granularity.hpp>
#include <phyriad/holons/ClaimLoop.hpp>
#include <phyriad/holons/Holons_make.hpp>         // make_divisible — one-include ergonomics
#include <phyriad/hal/MemoryOrder.hpp>
#include <array>
#include <cstdint>
#include <span>

namespace phyriad::holons {

// A worker whose fill% is below this is considered idle for granularity sizing.
inline constexpr uint8_t kIdleFillThreshold = 10u;

namespace detail {

// Build a LoadSnapshot from a PoolMetrics fill snapshot (STRATEGIES §7.2).
[[nodiscard]] inline LoadSnapshot
snapshot_from_metrics(const pool::PoolMetrics& m, uint32_t total_workers) noexcept {
    LoadSnapshot s{};
    s.total_workers = total_workers;
    const uint32_t n = (total_workers < pool::kMaxTrackedWorkers)
                       ? total_workers : pool::kMaxTrackedWorkers;
    uint32_t idle = 0u, sum = 0u;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t f = m.ring_fill_pct[i];
        sum += f;
        if (f < kIdleFillThreshold) ++idle;
    }
    s.idle_workers  = idle;
    s.mean_fill_pct = n ? static_cast<uint8_t>(sum / n) : uint8_t{0};
    return s;
}

// Live-load sampling thunk wired into Cooperation::sample_load. Reads the pool's
// metrics field fresh so late-joining (self-enrolling) workers size their chunk
// to the CURRENT imbalance (§4, §8.2.2 c).
inline LoadSnapshot sample_pool_load(void* pool_ctx) noexcept {
    auto* p = static_cast<pool::PoolRuntime*>(pool_ctx);
    return snapshot_from_metrics(p->metrics_snapshot(), p->cpu_worker_count());
}

// Completion thunk wired into Cooperation::resolve_fn. The last-one-out resolves
// the single parent waiter exactly once (§8).
inline void resolve_pool_parent(void* pool_ctx, uint64_t parent_id) noexcept {
    static_cast<pool::PoolRuntime*>(pool_ctx)->resolve_divisible_parent(parent_id);
}

// ── Late-join gate thunks (wired into Cooperation::release_gate / evaporate_help)
// They route the unit's lifetime gate to the pool's STABLE AssistBoard slot, so
// the count survives even as the caller-owned unit nears destruction. gate_ctx is
// the Cooperation*, which carries the opaque (board, token) handle the submitter
// stored — keeping Cooperation free of any pool type name.
template <class T, uint32_t N>
inline bool board_release(void* gate_ctx, uint32_t n) noexcept {
    auto* co    = static_cast<Cooperation<T, N>*>(gate_ctx);
    auto* board = static_cast<pool::AssistBoard*>(co->gate_board);
    return board->release(pool::AssistBoard::Token{co->gate_token}, n);
}
template <class T, uint32_t N>
inline void board_evaporate(void* gate_ctx) noexcept {
    auto* co    = static_cast<Cooperation<T, N>*>(gate_ctx);
    auto* board = static_cast<pool::AssistBoard*>(co->gate_board);
    board->stop_seeking(pool::AssistBoard::Token{co->gate_token});
}

} // namespace detail

template <class T, uint32_t N>
[[nodiscard]] pool::SubmitOutcome
try_submit_divisible(pool::PoolRuntime& pool,
                     DivisibleUnit<T, N>& unit,
                     uint64_t& out_parent_id,
                     uint32_t max_parallelism      = 0u,
                     uint32_t min_fragment_items   = 1u) noexcept {
    auto& co = unit.coop;

    // ── 1. Live load → granularity ──────────────────────────────────────────
    const pool::PoolMetrics m = pool.metrics_snapshot();
    const uint32_t total_workers = pool.cpu_worker_count();
    const LoadSnapshot snap = detail::snapshot_from_metrics(m, total_workers);

    const GranularityPolicy policy{ min_fragment_items, max_parallelism };
    uint32_t frags = seed_fragments(co.total_items, policy, snap);
    // Clamp to the partial_results[N] storage bound. seed_fragments only clamps
    // to the useful-work threshold, which can exceed N at high worker counts /
    // tiny min_fragment_items — writing partial_results[f] for f >= N would be
    // out of bounds. N is the storage ceiling; the policy is everything else.
    if (frags > N) frags = N;

    // Reset the shared mind's hot atomics (unit may be reused across submits).
    hal::stat_store_relaxed(co.claim_cursor, uint32_t{0});
    hal::stat_store_relaxed(co.fragments_done, uint32_t{0});
    hal::stat_store_relaxed(co.slice_mask, uint64_t{0});   // free every scratch slice (reuse-safe)
    co.total_fragments        = frags;
    unit.range.total_items    = co.total_items;
    unit.range.total_fragments = frags;

    // ── Scratch arena (FR-HOLONS-1): resolve the slice cap + validate backing ──
    // Concurrent runners of this unit (armed claim-tasks AND late-join assisters)
    // never exceed the CPU worker count — each pool worker runs at most one runner
    // of a given unit at a time — and the free-list bitset holds <= 64 bits. So
    // slice_cap = min(total_workers, 64) gives every concurrent runner a disjoint
    // slice. If the caller under-sized the backing for that cap, degrade GRACEFULLY
    // to empty spans (disable scratch) rather than hand out overlapping slices or
    // crash (D-7 / D-20) — the unit still computes correctly, just without scratch.
    {
        uint32_t cap = (total_workers < 64u) ? total_workers : 64u;
        if (cap == 0u) cap = 1u;
        co.slice_cap = cap;
        const std::size_t need = static_cast<std::size_t>(co.scratch_stride) * cap;
        if (co.scratch_stride != 0u && co.scratch_total < need) {
            co.scratch_base   = nullptr;   // backing too small ⇒ empty spans for all frags
            co.scratch_stride = 0u;
        }
    }

    // ── 2. Parent id + completion / load callbacks ──────────────────────────
    out_parent_id      = pool.reserve_task_id();
    co.parent_task_id  = out_parent_id;
    co.resolve_fn      = &detail::resolve_pool_parent;
    co.resolver_ctx    = &pool;
    // Use the submit-time snapshot for chunk sizing (guided self-scheduling only
    // needs total_workers, which is constant). We deliberately do NOT wire a
    // live per-claim sampler: it would add a ~50 ns seqlock read to every claim
    // on the hot path for no balance benefit (the guided chunk shrinks from
    // `remaining`, not from a re-read load). sample_load stays null → cheap.
    co.sample_load     = nullptr;
    co.load_ctx        = nullptr;
    co.seed_snapshot   = snap;

    // ── 3. Empty unit (M == 0 or below threshold → 0 fragments) ──────────────
    // Reduce over an empty span (identity) and resolve the parent immediately.
    if (frags == 0u) {
        if (co.reduce_fn)
            co.reduce_fn(co.user_ctx,
                         std::span<const T>{co.partial_results.data(), 0u},
                         co.result_out);
        pool.resolve_divisible_parent(out_parent_id);
        return pool::SubmitOutcome::OK;
    }

    // ── 4. K = parallelism width, clamped to fragments and worker count ──────
    uint32_t want_k = max_parallelism ? max_parallelism : total_workers;
    if (want_k == 0u) want_k = 1u;
    uint32_t K = (want_k < frags) ? want_k : frags;
    if (total_workers && K > total_workers) K = total_workers;
    if (K == 0u) K = 1u;

    // ── 5. Pick K distinct target workers, lowest-fill first ─────────────────
    // Spread the K claim-tasks across DISTINCT workers via affinity_hint. This
    // matters: a burst of CPU_ANY submits CLUSTERS onto few workers because the
    // stigmergic fill field lags within the burst (measured: clustered routing
    // gave ~8× WORSE fork-join parallelism than a clean distinct spread). The
    // affinity_hint is a SOFT hint — the classifier (pick_from_) honours it only
    // if that worker is below the redistribute threshold, and otherwise falls
    // back to fill/CCD routing. So distinctness comes from the round-robin (not
    // from fill, immune to the lag), while a genuinely busy target is still
    // avoided. Choosing lowest-fill workers first prefers free hands under real
    // (pre-existing) imbalance. Stack-only — zero heap on the submit path.
    const uint32_t cand_n =
        (total_workers < pool::kMaxTrackedWorkers) ? total_workers : pool::kMaxTrackedWorkers;
    std::array<uint32_t, pool::kMaxTrackedWorkers> order{};
    for (uint32_t i = 0; i < cand_n; ++i) order[i] = i;
    for (uint32_t i = 1; i < cand_n; ++i) {        // insertion sort by ascending fill
        const uint32_t v = order[i];
        const uint8_t  vf = m.ring_fill_pct[v];
        uint32_t j = i;
        while (j > 0u && m.ring_fill_pct[order[j - 1u]] > vf) { order[j] = order[j - 1u]; --j; }
        order[j] = v;
    }

    // ── 6. Arm the lifetime gate (BEFORE any claim-task can run) ──────────────
    // The gate counts K participants and the last one out resolves the parent, so
    // the caller only wakes once every participant is done with &co (lifetime
    // safety — STRATEGIES §8). Prefer the pool's STABLE AssistBoard slot: putting
    // the gate in pool memory (not in this caller-owned unit) is what lets idle
    // workers spontaneously LATE-JOIN without racing the unit's destruction
    // (§8.2.2). reserve() does NOT yet advertise for help — we enable late-join
    // only after committing ≥1 armed task, so a fully-failed submit can release
    // the reservation with no latecomer ever attached. Board full ⇒ fall back to
    // the in-unit tasks_active gate (no late join; correctness unaffected).
    const pool::AssistBoard::Token tok = pool.assist_board().claim_slot();
    if (tok.valid()) {
        // Write the unit's gate handle/callbacks NOW (we know the token), then
        // commit: the commit release-store publishes these writes together with
        // fn/ctx, so any worker that later acquires this unit through the board
        // observes a fully-wired gate (recycle-safe — no post-publish write).
        co.gate_board     = &pool.assist_board();
        co.gate_token     = tok.idx;
        co.gate_ctx       = &co;
        co.release_gate   = &detail::board_release<T, N>;
        co.evaporate_help = &detail::board_evaporate<T, N>;
        pool.assist_board().commit(tok, &assist_once<T, N>, &co, K);
    } else {
        hal::stat_store_relaxed(co.tasks_active, K);
    }

    // ── 7. Enqueue K tagged claim-tasks ──────────────────────────────────────
    uint32_t submitted = 0u;
    for (uint32_t i = 0; i < K; ++i) {
        pool::Task t{};
        t.fn   = &claim_loop<T, N>;
        t.ctx  = &co;
        t.kind = pool::TaskKind::CPU_ANY;
        t.priority = pool::TaskPriority::HIGH;   // claim-tasks resist overflow drop
        if (cand_n > 0u)
            t.affinity_hint = order[i % cand_n]; // distinct worker (soft hint)
        pool::task_set_holon_claim(t);

        uint64_t cid = 0u;
        if (pool.try_submit(t, cid) == pool::SubmitOutcome::OK)
            ++submitted;
    }

    // Correctness needs at least one claim-task in flight (a single one sweeps
    // the whole range). Zero enqueued ⇒ the unit can never complete; release the
    // reservation (never advertised → no latecomer attached → &co is safe to
    // abandon) and report failure — the caller won't wait.
    if (submitted == 0u) {
        if (tok.valid()) (void)pool.assist_board().release(tok, K);
        return pool::SubmitOutcome::PoolFull;
    }

    // Now commit to late-join: advertise for help so idle workers may join the
    // in-flight unit and donate compute (the heart of work-assist — §8.2.2).
    if (tok.valid()) pool.assist_board().advertise(tok);

    // Reconcile dropped claim-tasks: each one that never enqueued will never run,
    // so release its pre-counted reference on its behalf. If that drains the gate
    // to 0 (every enqueued task already finished), resolve the parent here. Safe:
    // with submitted >= 1 a running task keeps the gate > 0 until its work is done.
    const uint32_t failed = K - submitted;
    if (failed > 0u) {
        bool last_out;
        if (tok.valid()) last_out = pool.assist_board().release(tok, failed);
        else             last_out =
            (hal::ctrl_fetch_sub_acqrel(co.tasks_active, failed) == failed);
        if (last_out) pool.resolve_divisible_parent(out_parent_id);
    }
    return pool::SubmitOutcome::OK;
}

} // namespace phyriad::holons
// Made with my soul - Swately <3
