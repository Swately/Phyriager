// framework/holons/tests/test_run_routed.cpp
// Validates the comfortable bridge entry point holons_gpu::run_routed: route a divisible
// Cooperation over a MEASURED catalog + launch CPU workers + the ENGAGED GPU devices in ONE
// call. Mock backend + a SYNTHETIC catalog (no real GPU) -> runs in the gpu-Mock CI. The
// result must be exact on whatever subset the router engages, and the slow-link device must
// be dropped at transfer-bound intensity but kept at compute-bound intensity.

#include <phyriad/holons/HeterogeneousRun.hpp>
#include <phyriad/holons/Holons.hpp>
#include <phyriad/gpu/GpuAll.hpp>

#include <cstdint>
#include <cstdio>
#include <span>

using namespace phyriad::holons;
namespace gpu  = phyriad::gpu;
namespace hgpu = phyriad::holons_gpu;

namespace {
int g_pass = 0, g_fail = 0;
#define EXPECT(c) do { if (c) ++g_pass; else { ++g_fail; \
    std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (false)

constexpr uint32_t kN = 4096u;

// Trivial exact workload: each fragment's partial = Σ g(i) over its item range; g(i) = i.
[[nodiscard]] inline uint32_t g(uint32_t i) noexcept { return i; }

void cpu_frag(uint32_t lo, uint32_t hi, void* /*ctx*/, uint32_t* out,
              std::span<std::byte> /*scratch*/) noexcept {
    uint32_t s = 0u; for (uint32_t i = lo; i < hi; ++i) s += g(i); *out = s;
}
void reduce_sum(void* /*ctx*/, std::span<const uint32_t> parts, uint32_t* fin) noexcept {
    uint32_t s = 0u; for (uint32_t p : parts) s += p; *fin = s;
}

// Mock host kernel — the host-fn analogue (one partial per fragment over its item range).
struct FragParams { uint64_t out; uint32_t base, count, per, total; };
void host_kernel(void* pv) noexcept {
    auto* p = static_cast<FragParams*>(pv);
    auto* o = reinterpret_cast<uint32_t*>(p->out);
    for (uint32_t j = 0u; j < p->count; ++j) {
        const uint32_t f = p->base + j, lo = f * p->per;
        if (lo >= p->total) { o[j] = 0u; continue; }
        const uint32_t hi = (lo + p->per < p->total) ? (lo + p->per) : p->total;
        uint32_t s = 0u; for (uint32_t i = lo; i < hi; ++i) s += g(i); o[j] = s;
    }
}
gpu::Event gpu_frag(uint32_t base, uint32_t count, uint32_t per, uint32_t total,
                    void* ctx, gpu::Stream& s, gpu::Buffer<uint32_t>& out) noexcept {
    const gpu::KernelHandle k = *static_cast<const gpu::KernelHandle*>(ctx);
    const FragParams p{ s.device_address(out), base, count, per, total };
    return gpu::dispatch(s, k, p, gpu::LaunchSpec{ (count + 63u) / 64u });
}
}  // namespace

int main() {
    std::printf("[test_run_routed] comfortable bridge entry — route + launch in one call\n");
    std::printf("--------------------------------------------------------------------------\n");

    gpu::Backend::instance().force_mock();
    gpu::Backend::instance().set_mock_latency_ticks(0);
    gpu::KernelHandle host_k = gpu::register_kernel(&host_kernel);
    EXPECT(host_k.valid());

    // Synthetic MEASURED catalog: a fast supervisor + a zero-copy assistant (engages at low
    // intensity) + a narrow-link assistant (drops at low intensity). Indices pair with streams.
    gpu::GpuDescriptor cat[3] = {};
    cat[0].compute_gflops = 35.0f; cat[0].d2h_bw_gbps = 40.0f; cat[0].is_discrete = 1u;  // supervisor
    cat[1].compute_gflops = 10.0f; cat[1].d2h_bw_gbps = 73.0f; cat[1].is_discrete = 0u;  // zero-copy
    cat[2].compute_gflops = 19.0f; cat[2].d2h_bw_gbps =  5.0f; cat[2].is_discrete = 1u;  // narrow x4
    constexpr uint32_t SLOW_LINK = 2u;

    gpu::Stream s0(0), s1(0), s2(0);             // Mock streams (the synthetic devices)
    EXPECT(s0.is_open() && s1.is_open() && s2.is_open());
    gpu::Stream* streams[3] = { &s0, &s1, &s2 };

    constexpr uint32_t F = 2048u, per = 3u, M = F * per, nCpu = 4u, chunk = 64u;
    uint32_t ref = 0u; for (uint32_t i = 0u; i < M; ++i) ref += g(i);
    gpu::KernelHandle gk = host_k;               // stable ctx for the GPU body

    for (const double I : { 0.1, 100.0 }) {
        Cooperation<uint32_t, kN> co;
        co.total_items = M; co.total_fragments = F;
        co.frag_fn = &cpu_frag; co.reduce_fn = &reduce_sum;
        uint32_t result = 0u; co.result_out = &result; co.parent_task_id = 0xC0DEu;
        co.seed_snapshot = LoadSnapshot{ nCpu, nCpu, 0u };

        const hgpu::RouteResult r = hgpu::run_routed(
            co, &gpu_frag, &gk, cat, streams, 3u, I, nCpu, chunk);

        std::printf("  I=%6.1f -> %u GPU(s) engaged | result %s\n",
                    I, r.count, (result == ref) ? "CORRECT" : "WRONG");
        EXPECT(result == ref);                    // exact on whatever subset ran
    }

    // The router drops the narrow-link device at transfer-bound I, keeps it at compute-bound I.
    EXPECT(!hgpu::select_participants(cat, 3u, 0.1).engaged(SLOW_LINK));
    EXPECT( hgpu::select_participants(cat, 3u, 100.0).engaged(SLOW_LINK));

    std::printf("--------------------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
