// framework/holons/include_gpu/phyriad/holons/RoutingPolicy.hpp
// phyriad_holons_gpu — consumer-side ROUTING POLICY for the heterogeneous bridge.
//
// The gpu pillar owns the ARITHMETIC (gpu::break_even_decide) but takes NO opinion on
// which device runs which work (CANON.md principle 1 + the gpu non-goals: "where a kernel
// runs is the consumer's choice"). This header is that consumer choice: given the MEASURED
// GPU catalog + a work-item's arithmetic intensity, pick which devices to engage. It is
// the "orchestration by locality" the catalog enables — the CPU orchestrator routing each
// kind of work to the resource whose link cost it can amortise:
//   - The SUPERVISOR (highest measured compute throughput) always runs.
//   - Each ASSISTANT is engaged iff offloading a share to it PAYS over ITS link
//     (break_even_decide). An integrated GPU has a huge effective d2h bandwidth (shared
//     system RAM, ~zero-copy) so its gate opens at LOW arithmetic intensity; a discrete GPU
//     on a narrow link (the 1080 Ti's PCIe x4, ~5 GB/s measured) only opens at HIGH intensity.
// So as a workload moves transfer-bound -> compute-bound, the holon engages more devices,
// and the near-CPU resources (iGPU) engage before the far ones (x4 discrete). Pure policy
// over a POD catalog; no holons type is touched, so this stays a thin consumer helper.
//
// Requires a CHARACTERIZED catalog (GpuDescriptor::compute_gflops filled by the §8.5.2
// measurement harness). An uncharacterized catalog routes to the supervisor only — the
// honest default (mirrors break_even_decide's "degenerate inputs -> never offload").

#pragma once

#include <phyriad/gpu/GpuDescriptor.hpp>

#include <cstdint>

namespace phyriad::holons_gpu {

// Result of a routing decision over a GPU catalog. `engaged_mask` bit d set => device d
// participates; `supervisor` is the always-engaged primary; `count` is the popcount.
struct RouteResult {
    uint32_t engaged_mask = 0u;
    uint32_t supervisor   = 0u;
    uint32_t count        = 0u;

    [[nodiscard]] constexpr bool engaged(uint32_t d) const noexcept {
        return (engaged_mask & (1u << d)) != 0u;
    }
};

// Select which catalogued GPUs to engage for a work-item of the given arithmetic intensity
// (compute-units per result byte transferred back). `cat[0..n)` must be characterized
// (compute_gflops > 0); each assistant's link is its measured d2h bandwidth (the integrated
// device's is large => zero-copy => low-intensity gate). `threshold` is the minimum
// speedup-1 for an assistant to be worth engaging (default +2%, as in break_even_decide).
[[nodiscard]] inline RouteResult
select_participants(const gpu::GpuDescriptor* cat, uint32_t n,
                    double arithmetic_intensity, double threshold = 0.02) noexcept {
    RouteResult r{};
    if (cat == nullptr || n == 0u) return r;

    // Supervisor = highest measured compute throughput.
    uint32_t sup = 0u;
    for (uint32_t i = 1u; i < n; ++i)
        if (cat[i].compute_gflops > cat[sup].compute_gflops) sup = i;
    r.supervisor   = sup;
    r.engaged_mask = (1u << sup);
    r.count        = 1u;

    const double sup_flops = static_cast<double>(cat[sup].compute_gflops) * 1e9;
    if (sup_flops <= 0.0) return r;   // not characterized -> supervisor only (honest default)

    for (uint32_t i = 0u; i < n; ++i) {
        if (i == sup) continue;
        const double a_flops  = static_cast<double>(cat[i].compute_gflops) * 1e9;
        const double link_bps = static_cast<double>(cat[i].d2h_bw_gbps) * 1e9;
        const gpu::OffloadDecision d =
            gpu::break_even_decide(sup_flops, a_flops, link_bps, arithmetic_intensity, threshold);
        if (d.offload != 0u) { r.engaged_mask |= (1u << i); ++r.count; }
    }
    return r;
}

} // namespace phyriad::holons_gpu
// Made with my soul - Swately <3
