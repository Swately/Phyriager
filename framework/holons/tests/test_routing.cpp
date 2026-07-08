// framework/holons/tests/test_routing.cpp
// Validates the consumer routing policy (holons_gpu::select_participants) over the rig's
// MEASURED catalog. As a workload moves transfer-bound -> compute-bound (rising arithmetic
// intensity), the holon engages MORE devices, and the zero-copy iGPU engages BEFORE the x4
// 1080 Ti — the locality hierarchy the author described, driven by gpu::break_even_decide.
// Pure logic over a hand-filled catalog (no GPU needed) -> runs in the gpu-Mock CI too.

#include <phyriad/holons/RoutingPolicy.hpp>

#include <cstdint>
#include <cstdio>

namespace gpu  = phyriad::gpu;
namespace hgpu = phyriad::holons_gpu;

namespace {
int g_pass = 0, g_fail = 0;
#define EXPECT(c) do { if (c) ++g_pass; else { ++g_fail; \
    std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (false)

gpu::GpuDescriptor mk(const char* nm, uint32_t vendor, uint8_t discrete,
                      float gflops, float d2h) noexcept {
    gpu::GpuDescriptor d{};
    std::snprintf(d.name, sizeof(d.name), "%s", nm);
    d.vendor_id      = vendor;
    d.is_discrete    = discrete;
    d.compute_gflops = gflops;   // here: G-work-units/s (67.1M-item workload throughput)
    d.d2h_bw_gbps    = d2h;      // measured host-buffer bandwidth
    return d;
}
}  // namespace

int main() {
    std::printf("[test_routing] capability-aware participant selection (measured catalog)\n");
    std::printf("--------------------------------------------------------------------------\n");

    // The rig, MEASURED: compute = 67.1M-item workload throughput; d2h = host-buffer BW.
    //   4090   ~35.3 G/s, 40.6 GB/s, discrete   (the supervisor)
    //   1080Ti ~19.2 G/s,  5.2 GB/s, discrete   (PCIe x4 — the FAR resource, the wall)
    //   iGPU   ~13.7 G/s, 73.0 GB/s, integrated (zero-copy — the NEAR resource)
    gpu::GpuDescriptor cat[3] = {
        mk("RTX 4090",    0x10DEu, 1u, 35.3f, 40.6f),
        mk("GTX 1080 Ti", 0x10DEu, 1u, 19.2f,  5.2f),
        mk("AMD iGPU",    0x1002u, 0u, 13.7f, 73.0f),
    };
    constexpr uint32_t IDX_4090 = 0u, IDX_1080 = 1u, IDX_IGPU = 2u;

    const double sweep[] = { 0.01, 0.1, 1.0, 10.0, 100.0, 1000.0 };
    std::printf("  intensity   engaged\n");
    for (const double I : sweep) {
        const hgpu::RouteResult r = hgpu::select_participants(cat, 3u, I);
        std::printf("  %8.2f   ", I);
        for (uint32_t d = 0u; d < 3u; ++d) if (r.engaged(d)) std::printf("%s  ", cat[d].name);
        std::printf("\n");
        EXPECT(r.engaged(IDX_4090));         // supervisor always engaged
        EXPECT(r.supervisor == IDX_4090);    // 4090 has the highest measured compute
    }

    // Transfer-bound intensity: the zero-copy iGPU pays, the x4 1080 Ti does NOT (its
    // result-transfer over the narrow link eats the win) — the hierarchy, concretely.
    {
        const hgpu::RouteResult lo = hgpu::select_participants(cat, 3u, 0.1);
        EXPECT(lo.engaged(IDX_IGPU));        // NEAR resource engaged
        EXPECT(!lo.engaged(IDX_1080));       // FAR x4 resource rejected
    }
    // Compute-bound intensity: the x4 1080 Ti now pays (transfer amortised) — all engage.
    {
        const hgpu::RouteResult hi = hgpu::select_participants(cat, 3u, 100.0);
        EXPECT(hi.engaged(IDX_1080));
        EXPECT(hi.engaged(IDX_IGPU));
        EXPECT(hi.count == 3u);
    }
    // The iGPU's engagement crossover is LOWER than the 1080 Ti's (near opens before far).
    {
        double i_igpu = 1e9, i_1080 = 1e9;
        for (double I = 0.001; I <= 1000.0; I *= 1.2) {
            const hgpu::RouteResult r = hgpu::select_participants(cat, 3u, I);
            if (i_igpu > 1e8 && r.engaged(IDX_IGPU)) i_igpu = I;
            if (i_1080 > 1e8 && r.engaged(IDX_1080)) i_1080 = I;
        }
        std::printf("  crossover: iGPU engages at I~%.3f, 1080Ti at I~%.3f\n", i_igpu, i_1080);
        EXPECT(i_igpu < i_1080);
    }
    // Uncharacterized catalog (no compute_gflops) -> supervisor only (honest default).
    {
        gpu::GpuDescriptor blank[2] = {};
        const hgpu::RouteResult r = hgpu::select_participants(blank, 2u, 100.0);
        EXPECT(r.count == 1u);
    }

    std::printf("--------------------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
