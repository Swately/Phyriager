// framework/holons/include/phyriad/holons/Granularity.hpp
// phyriad::holons — the dynamic granularity controller (STRATEGIES §3).
//
// A pure function of the live load snapshot — no state, no heap — answering
// two questions:
//   - at SUBMIT:  how many fragments to seed (seed_fragments).
//   - at CLAIM:   how big a chunk this worker should grab (claim_chunk).
//
// This is the engine of the whole pillar (FOUNDATION §8.2.1): granularity is
// DYNAMIC, never a fixed compile-time N. It collapses to coarse on balanced
// loads (criterion 3: ≤10% regression — STRATEGIES §3.2) and shrinks the tail
// when idle workers appear so the freed hands have claimable sub-ranges.
//
// Header-only, dependency-light (only <cstdint> + the HOT hint): the controller
// is testable in isolation against a mock LoadSnapshot, before any pool wiring.
//
// Invariants upheld (STRATEGIES §0):
//   §0.4 — granularity is dynamic and threshold-clamped (never below
//          min_fragment_items; a fixed N is forbidden as the policy).
//   §0.7 — claim_chunk is noexcept and on the work path.
#pragma once
#include <phyriad/hal/Arch.hpp>   // PHYRIAD_HOT
#include <cstdint>

namespace phyriad::holons {

// The caller's knobs. min_fragment_items is the useful-work-threshold clamp
// (FOUNDATION §2.3): a fragment finer than this turns useful work into pure
// coordination overhead, so the controller never splits below it.
struct GranularityPolicy {
    uint32_t min_fragment_items{1};  // useful-work-threshold clamp
    uint32_t max_parallelism{0};     // caller hint; 0 = "up to worker count"
};

// Built from the existing pool stigmergic signals (STRATEGIES §7.2): a snapshot
// of fill_pheromone_ / metrics_field_. No new pheromone in v1.
struct LoadSnapshot {
    uint32_t idle_workers{0};   // workers below a low fill threshold
    uint32_t total_workers{0};
    uint8_t  mean_fill_pct{0};
};

// At submit: how many fragments to seed. We OVER-DECOMPOSE — seed as fine as
// the useful-work threshold allows (capped to the storage bound N at the call
// site). Over-decomposition is cheap for holons (a fragment is a `fetch_add`
// claim, NOT a pool task — so fine granularity costs ~ns of coordination, not a
// pipeline round-trip per fragment as manual fragmentation would). Fine seeding
// is what lets the shared cursor interleave consecutive fragments across workers
// and balance a clustered long-tailed region; the guided `claim_chunk` keeps the
// *coordination* cost low on balanced loads (coarse early claims).
[[nodiscard]] inline uint32_t
seed_fragments(uint32_t total_items, const GranularityPolicy& p,
               const LoadSnapshot& s) noexcept {
    (void)s;
    if (total_items == 0u) return 0u;
    const uint32_t min_items = p.min_fragment_items ? p.min_fragment_items : 1u;
    // Finest split the useful-work threshold permits. The caller clamps to N.
    const uint32_t max_frags = (total_items + min_items - 1u) / min_items;
    return max_frags < 1u ? 1u : max_frags;
}

// Guided self-scheduling factor: how many claims per worker (roughly). Higher =
// finer chunks = better load balance on clustered/long-tailed work, at the cost
// of more (cheap) fetch_add claims. 8 balances both well in practice; the exact
// curve is tuned against the Phase-1 benchmark, not guessed.
inline constexpr uint32_t kGuidedFactor = 8u;

// At claim time: chunk size for the next claim by `this` worker — guided
// self-scheduling (Polychronopoulos & Kuck): chunk shrinks geometrically as the
// remainder shrinks, so early claims are coarse (low coordination overhead) and
// the tail is fine (good balance). Dividing by total_workers × kGuidedFactor
// makes the tail fine enough to spread a clustered hot region across workers via
// the shared cursor. Never returns 0 when work remains.
[[nodiscard]] PHYRIAD_HOT inline uint32_t
claim_chunk(uint32_t remaining_est, const LoadSnapshot& s) noexcept {
    if (remaining_est == 0u) return 1u;
    const uint32_t p = s.total_workers ? s.total_workers : 1u;
    const uint32_t denom = p * kGuidedFactor;
    const uint32_t chunk = (remaining_est + denom - 1u) / denom;  // ceil(rem / (P·G))
    return chunk ? chunk : 1u;
}

} // namespace phyriad::holons
// Made with my soul - Swately <3
