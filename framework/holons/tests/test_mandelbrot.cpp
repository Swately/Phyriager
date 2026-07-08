// framework/holons/tests/test_mandelbrot.cpp
// The Mandelbrot SHOWCASE: a REAL float workload on the heterogeneous bridge, driven by the
// comfortable entry holons_gpu::run_routed. Each fragment's partial = Σ smooth-escape-time
// over its pixel range; the reduce sums them. Unlike the integer-exact frag_sum, the math is
// FLOAT, so the result diverges slightly (FMA / reassociation + the odd boundary pixel
// escaping one iteration apart) — the gate is "within float tolerance", NOT bit-exact. In
// fact even the Mock/CPU path diverges from a LINEAR reference: the fragmented reduce sums in
// a different order (float non-associativity), so tolerance applies EVERYWHERE. Mock phase
// runs in CI; the Vulkan phase runs the real SPIR-V kernel on each GPU (hardware-only).

#include <phyriad/holons/HeterogeneousRun.hpp>
#include <phyriad/holons/Holons.hpp>
#include <phyriad/gpu/GpuAll.hpp>
#include "../shaders/mandelbrot_spv.h"   // shaders::kMandelbrotSpv

#include <algorithm>
#include <cmath>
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

constexpr uint32_t kN = 8192u;
constexpr uint32_t WIDTH = 256u, HEIGHT = 256u, MAX_ITER = 256u;
constexpr uint32_t TOTAL = WIDTH * HEIGHT;          // 65536 pixels

// smooth escape-time — must match mandelbrot.comp op-for-op (so Mock==CPU exact, GPU≈CPU).
[[nodiscard]] float smooth_escape(uint32_t idx) noexcept {
    const uint32_t px = idx % WIDTH, py = idx / WIDTH;
    const float cx = -2.5f  + (3.5f * static_cast<float>(px)) / static_cast<float>(WIDTH);
    const float cy = -1.25f + (2.5f * static_cast<float>(py)) / static_cast<float>(HEIGHT);
    float zx = 0.0f, zy = 0.0f;
    uint32_t n = 0u;
    for (; n < MAX_ITER; ++n) {
        const float x2 = zx * zx, y2 = zy * zy;
        if (x2 + y2 > 4.0f) break;
        const float t = x2 - y2 + cx;
        zy = 2.0f * zx * zy + cy;
        zx = t;
    }
    if (n >= MAX_ITER) return static_cast<float>(MAX_ITER);
    const float mag = std::sqrt(zx * zx + zy * zy);
    return static_cast<float>(n) + 1.0f - std::log2(std::log2(std::max(mag, 1.0000001f)));
}

void cpu_mandel(uint32_t lo, uint32_t hi, void* /*ctx*/, float* out,
                std::span<std::byte> /*scratch*/) noexcept {
    float s = 0.0f; for (uint32_t i = lo; i < hi; ++i) s += smooth_escape(i); *out = s;
}
void reduce_sum_f(void* /*ctx*/, std::span<const float> parts, float* fin) noexcept {
    float s = 0.0f; for (float p : parts) s += p; *fin = s;
}

// Kernel push block — must match mandelbrot.comp's Push (40 B, 8-aligned).
struct MandelParams { uint64_t out; uint32_t base, count, per, total, width, height, max_iter, _pad; };
static_assert(phyriad::schema::PodMessage<MandelParams>);
static_assert(sizeof(MandelParams) == 40u);

void host_mandel(void* pv) noexcept {
    auto* p = static_cast<MandelParams*>(pv);
    auto* o = reinterpret_cast<float*>(p->out);
    for (uint32_t j = 0u; j < p->count; ++j) {
        const uint32_t f = p->base + j, lo = f * p->per;
        if (lo >= p->total) { o[j] = 0.0f; continue; }
        const uint32_t hi = (lo + p->per < p->total) ? (lo + p->per) : p->total;
        float s = 0.0f; for (uint32_t i = lo; i < hi; ++i) s += smooth_escape(i); o[j] = s;
    }
}

// GPU body ctx: the kernel handle + the Mandelbrot dims the fixed GpuFragmentFn signature
// does not carry. (The CPU side uses the constexpr dims directly.)
struct MandelCtx { gpu::KernelHandle k; };
gpu::Event gpu_mandel(uint32_t base, uint32_t count, uint32_t per, uint32_t total,
                      void* ctx, gpu::Stream& s, gpu::Buffer<float>& out) noexcept {
    const gpu::KernelHandle k = static_cast<const MandelCtx*>(ctx)->k;
    const MandelParams p{ s.device_address(out), base, count, per, total, WIDTH, HEIGHT, MAX_ITER, 0u };
    return gpu::dispatch(s, k, p, gpu::LaunchSpec{ (count + 63u) / 64u });
}

[[nodiscard]] float reference() noexcept {
    float s = 0.0f; for (uint32_t i = 0u; i < TOTAL; ++i) s += smooth_escape(i); return s;
}

// Run the Mandelbrot reduction on one device (+ nCpu CPU workers) via run_routed, return the
// reduced sum. A 1-entry catalog makes that device the supervisor (always engaged).
[[nodiscard]] float run_one(gpu::Stream* st, gpu::KernelHandle k, uint32_t nCpu) {
    Cooperation<float, kN> co;
    co.total_items = TOTAL; co.total_fragments = kN;
    co.frag_fn = &cpu_mandel; co.reduce_fn = &reduce_sum_f;
    float result = 0.0f; co.result_out = &result; co.parent_task_id = 0x4D41u;
    co.seed_snapshot = LoadSnapshot{ nCpu ? nCpu : 1u, nCpu ? nCpu : 1u, 0u };
    MandelCtx mctx{ k };
    gpu::GpuDescriptor cat[1] = {}; cat[0].compute_gflops = 1.0f; cat[0].d2h_bw_gbps = 1.0f;
    gpu::Stream* streams[1] = { st };
    (void)hgpu::run_routed<float, kN>(co, &gpu_mandel, &mctx, cat, streams, 1u,
                                      /*intensity=*/100.0, nCpu, /*gpu_chunk=*/256u);
    return result;
}
}  // namespace

int main() {
    std::printf("[test_mandelbrot] real float workload on the bridge (run_routed, tolerance gate)\n");
    std::printf("--------------------------------------------------------------------------\n");
    const float ref = reference();
    const float tol = 2e-3f;   // relative; float divergence + boundary pixels escaping 1 iter apart
    std::printf("  reference (CPU) Σ smooth-escape over %ux%u = %.3f\n", WIDTH, HEIGHT, ref);

    // ── Mock phase (host kernel == CPU reference → exact; the CI surface) ───────────
    gpu::Backend::instance().force_mock();
    gpu::Backend::instance().set_mock_latency_ticks(0);
    {
        gpu::Stream ms(0);
        EXPECT(ms.is_open());
        const gpu::KernelHandle host_k = gpu::register_kernel(&host_mandel);
        EXPECT(host_k.valid());
        const float r_gpu = run_one(&ms, host_k, 0u);     // host kernel only
        const float r_mix = run_one(&ms, host_k, 4u);     // CPU + host kernel
        const float e_gpu = std::fabs(r_gpu - ref) / std::fabs(ref);
        const float e_mix = std::fabs(r_mix - ref) / std::fabs(ref);
        // Even on the CPU, the FRAGMENTED reduce (per-fragment partials, then reduce) sums in a
        // different order than the LINEAR reference -> float non-associativity -> small divergence.
        // So the gate is tolerance EVERYWHERE; float reductions are order-dependent, not bit-exact.
        std::printf("  Mock  gpu=%.3f (rel err %.2e) mix=%.3f (rel err %.2e)\n", r_gpu, e_gpu, r_mix, e_mix);
        EXPECT(e_gpu < tol);
        EXPECT(e_mix < tol);
    }

    // ── Vulkan phase (real SPIR-V on each GPU → within tolerance; hardware-only) ────
    if (gpu::Backend::instance().try_use_vulkan()) {
        const gpu::KernelHandle k = gpu::register_spirv_kernel(
            hgpu::shaders::kMandelbrotSpv,
            sizeof(hgpu::shaders::kMandelbrotSpv) / sizeof(uint32_t),
            static_cast<uint32_t>(sizeof(MandelParams)));
        EXPECT(k.valid());
        const uint32_t nd = gpu::Backend::instance().device_count();
        gpu::GpuDescriptor descs[8] = {};
        const uint32_t ndesc = gpu::enumerate_gpus(descs, 8u);
        std::printf(" Vulkan backend: %u device(s)\n", nd);
        for (uint32_t d = 0u; d < nd; ++d) {
            gpu::Stream vs(d);
            if (!vs.is_open()) continue;
            const float r_gpu = run_one(&vs, k, 0u);
            const float r_mix = run_one(&vs, k, 4u);
            const float e_gpu = std::fabs(r_gpu - ref) / std::fabs(ref);
            const float e_mix = std::fabs(r_mix - ref) / std::fabs(ref);
            std::printf("  %-26s gpu=%.3f (rel err %.2e) mix=%.3f (rel err %.2e)\n",
                        (d < ndesc) ? descs[d].name : "(unknown)", r_gpu, e_gpu, r_mix, e_mix);
            EXPECT(e_gpu < tol);
            EXPECT(e_mix < tol);
        }
        gpu::Backend::instance().shutdown();
    } else {
        std::printf(" Vulkan backend: not available — SKIP (Mock proved the mechanism)\n");
    }

    std::printf("--------------------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[OK] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
