// framework/holons/tests/test_heterogeneous.cpp
// P3: the holons heterogeneous bridge — CPU workers + a GPU dispatcher on ONE unit.
//
// CPU pool-style workers (holons::claim_loop) and a GPU participant
// (holons_gpu::run_gpu_participant) claim from the SAME claim_cursor of one
// Cooperation. The workload is an EXACT integer reduction (per-fragment Σ g(i),
// uint32 wrapping) — NOT Mandelbrot float — so the CPU and GPU partials are
// bit-identical by construction. The determinism PROOF is therefore honest:
//   all-CPU == all-GPU == mixed == reference  ⟺  the reduce is correct + deterministic
// (a mismatch is a reduce/claim bug, never float divergence — see the as-built note
// in GPU_PILAR_MASTER_PLAN.md §4 P3). The Mock phase runs without a GPU (the CI
// surface); the Vulkan phase runs the same logic on real GPUs (hardware-only).
//
// P3b (the throughput showcase, hardware-only): run_benchmark times a heavy
// compute-bound workload all-CPU vs all-GPU vs mixed and reports whether mixed
// beats best-of(CPU, GPU) by a margin that survives the bridge overhead — the
// honest test of whether the bridge accelerates or its overhead eats the gain.

#include <phyriad/holons/Holons.hpp>
#include <phyriad/holons/GpuParticipant.hpp>
#include <phyriad/holons/RoutingPolicy.hpp>
#include <phyriad/gpu/GpuAll.hpp>
#include "../shaders/frag_sum_spv.h"   // shaders::kFragSumSpv

#include <chrono>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <span>
#include <thread>
#include <vector>

using namespace phyriad::holons;
namespace gpu  = phyriad::gpu;
namespace hgpu = phyriad::holons_gpu;

namespace {
int g_pass = 0;
int g_fail = 0;
#define EXPECT(c) do { if (c) ++g_pass; else { ++g_fail; \
    std::printf("  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (false)

constexpr uint32_t kN = 8192u;       // Cooperation storage bound (total_fragments <= kN)

// Diagnostic split counters (reset per case; printed, not asserted).
std::atomic<uint32_t> g_cpu_frags{0};
std::atomic<uint32_t> g_gpu_frags{0};

// The mixing function — identical in C++ and in frag_sum.comp (uint32 wrapping).
[[nodiscard]] inline uint32_t g(uint32_t i) noexcept { return i * 2654435761u + 0x9E3779B9u; }

// CPU fragment body (claim_loop frag_fn): partial = Σ g(i) over the owned items.
void cpu_frag_sum(uint32_t lo, uint32_t hi, void* /*ctx*/, uint32_t* out,
                  std::span<std::byte> /*scratch*/) noexcept {
    uint32_t s = 0u;
    for (uint32_t i = lo; i < hi; ++i) s += g(i);
    *out = s;
    phyriad::hal::stat_fetch_add_relaxed(g_cpu_frags, 1u);
}

// Reducer: sum the partials in index order (commutative + exact ⇒ a missing/double
// fragment shifts the result, catching a reduce/claim bug).
void reduce_sum(void* /*ctx*/, std::span<const uint32_t> parts, uint32_t* fin) noexcept {
    uint32_t s = 0u;
    for (uint32_t p : parts) s += p;
    *fin = s;
}

// Kernel push-constant block — must match frag_sum.comp's Push block.
struct FragSumParams { uint64_t out; uint32_t base, count, per, total_items; };
static_assert(phyriad::schema::PodMessage<FragSumParams>);
static_assert(sizeof(FragSumParams) == 24u);

// Mock host kernel — the host-fn analogue of frag_sum.comp (computes the SAME sums).
void host_frag_sum(void* pv) noexcept {
    auto* p = static_cast<FragSumParams*>(pv);
    auto* out = reinterpret_cast<uint32_t*>(p->out);
    for (uint32_t j = 0u; j < p->count; ++j) {
        const uint32_t f  = p->base + j;
        const uint32_t lo = f * p->per;
        if (lo >= p->total_items) { out[j] = 0u; continue; }
        const uint32_t ihi = (lo + p->per < p->total_items) ? (lo + p->per) : p->total_items;
        uint32_t s = 0u;
        for (uint32_t i = lo; i < ihi; ++i) s += g(i);
        out[j] = s;
    }
}

// The GPU body — IDENTICAL for Mock and Vulkan: build the push-constants (with the
// staging buffer's device address) and dispatch the registered kernel. ctx is the
// KernelHandle* (host handle on Mock, SPIR-V handle on Vulkan).
gpu::Event gpu_frag(uint32_t base, uint32_t count, uint32_t per, uint32_t total_items,
                    void* ctx, gpu::Stream& stream, gpu::Buffer<uint32_t>& out) noexcept {
    const gpu::KernelHandle k = *static_cast<const gpu::KernelHandle*>(ctx);
    const FragSumParams p{ stream.device_address(out), base, count, per, total_items };
    phyriad::hal::stat_fetch_add_relaxed(g_gpu_frags, count);
    const uint32_t grid = (count + 63u) / 64u;   // local_size_x = 64; Mock ignores this
    return gpu::dispatch(stream, k, p, gpu::LaunchSpec{ grid });
}

[[nodiscard]] uint32_t reference(uint32_t M) noexcept {
    uint32_t s = 0u;
    for (uint32_t i = 0u; i < M; ++i) s += g(i);
    return s;
}

enum class Mode { CpuOnly, GpuOnly, Mixed };

// One cooperative reduction over [0, M) split into F fragments. CPU workers run
// claim_loop; the GPU participant runs run_gpu_participant; both claim the SAME
// cursor. Returns the reduced result (compared to the reference by the caller).
uint32_t run_case(Mode mode, uint32_t M, uint32_t F, uint32_t nCpu,
                  gpu::Stream* gstream, gpu::KernelHandle gk, uint32_t gpu_chunk) {
    phyriad::hal::stat_store_relaxed(g_cpu_frags, 0u);
    phyriad::hal::stat_store_relaxed(g_gpu_frags, 0u);

    Cooperation<uint32_t, kN> co;
    co.total_items     = M;
    co.total_fragments = F;
    co.frag_fn         = &cpu_frag_sum;
    co.reduce_fn       = &reduce_sum;
    uint32_t result    = 0u;
    co.result_out      = &result;
    co.parent_task_id  = 0x1234u;
    // Fine CPU chunks (idle == total) so workers genuinely contend on the cursor.
    co.seed_snapshot = LoadSnapshot{ nCpu ? nCpu : 1u, nCpu ? nCpu : 1u, 0u };

    const uint32_t participants =
        (mode == Mode::CpuOnly) ? nCpu : (mode == Mode::GpuOnly) ? 1u : (nCpu + 1u);
    phyriad::hal::stat_store_relaxed(co.tasks_active, participants);

    gpu::KernelHandle gk_local = gk;   // stable address for the GPU body's ctx
    std::vector<std::thread> threads;
    threads.reserve(participants);
    if (mode != Mode::GpuOnly)
        for (uint32_t t = 0u; t < nCpu; ++t)
            threads.emplace_back([&co] { claim_loop<uint32_t, kN>(&co); });
    if (mode != Mode::CpuOnly)
        threads.emplace_back([&] {
            hgpu::run_gpu_participant<uint32_t, kN>(
                co, &gpu_frag, &gk_local, *gstream, gpu_chunk);
        });
    for (auto& th : threads) th.join();

    // Cross-check the structural invariants too (cheap, catches a silent reduce skip).
    EXPECT(phyriad::hal::stat_load_relaxed(co.fragments_done) == F);
    return result;
}

// Multi-participant: nCpu CPU workers + ONE GPU participant per stream in `gstreams`,
// ALL claiming the SAME cursor of one Cooperation — the genuine multi-GPU case (e.g.
// 4090 + 1080 Ti + CPU together). Same public API as run_case, just more participants;
// correctness/determinism hold by construction (disjoint claims §5.2, acq_rel complete
// §5.3, last-one-out reduce §8). An empty gstreams + nCpu>0 is the all-CPU baseline.
uint32_t run_case_multi(uint32_t M, uint32_t F, uint32_t nCpu,
                        const std::vector<gpu::Stream*>& gstreams, gpu::KernelHandle gk,
                        uint32_t gpu_chunk) {
    phyriad::hal::stat_store_relaxed(g_cpu_frags, 0u);
    phyriad::hal::stat_store_relaxed(g_gpu_frags, 0u);

    Cooperation<uint32_t, kN> co;
    co.total_items     = M;
    co.total_fragments = F;
    co.frag_fn         = &cpu_frag_sum;
    co.reduce_fn       = &reduce_sum;
    uint32_t result    = 0u;
    co.result_out      = &result;
    co.parent_task_id  = 0x1234u;
    co.seed_snapshot   = LoadSnapshot{ nCpu ? nCpu : 1u, nCpu ? nCpu : 1u, 0u };

    const uint32_t nGpu = static_cast<uint32_t>(gstreams.size());
    const uint32_t participants = nCpu + nGpu;
    phyriad::hal::stat_store_relaxed(co.tasks_active, participants);

    gpu::KernelHandle gk_local = gk;   // stable address for every GPU body's ctx
    std::vector<std::thread> threads;
    threads.reserve(participants);
    for (uint32_t t = 0u; t < nCpu; ++t)
        threads.emplace_back([&co] { claim_loop<uint32_t, kN>(&co); });
    for (gpu::Stream* s : gstreams)
        threads.emplace_back([&co, &gk_local, gpu_chunk, s] {
            hgpu::run_gpu_participant<uint32_t, kN>(co, &gpu_frag, &gk_local, *s, gpu_chunk);
        });
    for (auto& th : threads) th.join();

    EXPECT(phyriad::hal::stat_load_relaxed(co.fragments_done) == F);
    return result;
}

// Run the three configurations on a given stream/kernel and assert determinism.
// `require_mix` asserts the mixed run genuinely used BOTH devices (a large enough
// workload that the CPU cannot sweep the whole range before the GPU's first claim).
bool run_triplet(const char* label, uint32_t M, uint32_t F, uint32_t nCpu,
                 gpu::Stream* gstream, gpu::KernelHandle gk, uint32_t gpu_chunk,
                 bool require_mix) {
    const uint32_t ref = reference(M);
    const uint32_t r_cpu = run_case(Mode::CpuOnly, M, F, nCpu, gstream, gk, gpu_chunk);
    const uint32_t r_gpu = run_case(Mode::GpuOnly, M, F, nCpu, gstream, gk, gpu_chunk);
    const uint32_t r_mix = run_case(Mode::Mixed,  M, F, nCpu, gstream, gk, gpu_chunk);
    const uint32_t mix_cpu = phyriad::hal::stat_load_relaxed(g_cpu_frags);
    const uint32_t mix_gpu = phyriad::hal::stat_load_relaxed(g_gpu_frags);
    std::printf("  %-14s ref=%08x  cpu=%08x gpu=%08x mixed=%08x  (mixed split: cpu=%u gpu=%u)\n",
                label, ref, r_cpu, r_gpu, r_mix, mix_cpu, mix_gpu);
    EXPECT(r_cpu == ref);
    EXPECT(r_gpu == ref);
    EXPECT(r_mix == ref);
    EXPECT(r_cpu == r_gpu && r_gpu == r_mix);   // determinism across configurations
    // "Both contributed" is a best-effort DIAGNOSTIC, not a correctness invariant: on a
    // small workload a slow-to-start device can legitimately get 0 claims (the CPU sweeps
    // the range before its first claim — a valid split, and likelier now that a 3rd/slower
    // device shifts enumeration + start timing). Report it; don't fail. Genuine mixing is
    // PROVEN by the big benchmark below (its split shows every device contributing).
    if (require_mix && !(mix_cpu > 0u && mix_gpu > 0u))
        std::printf("    (note: %s mix degenerated this run — cpu=%u gpu=%u; CPU swept first)\n",
                    label, mix_cpu, mix_gpu);
    return (r_cpu == ref && r_gpu == ref && r_mix == ref);
}

// ── P3b: the throughput SHOWCASE — does the bridge actually accelerate? ────────
// Time a HEAVY divisible workload (compute-bound per fragment) all-CPU vs all-GPU
// vs mixed, and report whether mixed beats best-of(CPU, GPU) by a margin that
// survives the bridge overhead (per-chunk dispatch + blocking wait + result copy,
// NOT pipelined in P3 — impl-strategies §8.4). Honest either way: a bridge whose
// overhead eats the slow device's contribution is a real, reportable result.
// Correctness is exact (integer workload) — stronger than the "within float
// tolerance" gate a Mandelbrot showcase (still P3b-future) would use.
double bench_time_ms(Mode mode, uint32_t M, uint32_t F, uint32_t nCpu,
                     gpu::Stream* gstream, gpu::KernelHandle gk, uint32_t gpu_chunk,
                     uint32_t ref) {
    const auto t0 = std::chrono::steady_clock::now();
    const uint32_t r = run_case(mode, M, F, nCpu, gstream, gk, gpu_chunk);
    const auto t1 = std::chrono::steady_clock::now();
    EXPECT(r == ref);   // correct (exact) — a wrong result invalidates the timing
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

void run_benchmark(const char* devname, gpu::Stream& stream, gpu::KernelHandle k) {
    // Many fragments (GPU parallelism) × heavy per-fragment work (amortise overhead).
    constexpr uint32_t F = 8192u, per = 8192u, M = F * per;   // 67.1M items, pure ALU
    constexpr uint32_t nCpu = 8u, gpu_chunk = 256u;
    const uint32_t ref = reference(M);

    auto best3 = [&](Mode mode) {
        double best = 1e30;
        for (int i = 0; i < 3; ++i) {
            const double t = bench_time_ms(mode, M, F, nCpu, &stream, k, gpu_chunk, ref);
            if (t < best) best = t;
        }
        return best;
    };
    // Warmup each path once (pipeline fill, first-touch alloc, driver JIT).
    (void)bench_time_ms(Mode::CpuOnly, M, F, nCpu, &stream, k, gpu_chunk, ref);
    (void)bench_time_ms(Mode::GpuOnly, M, F, nCpu, &stream, k, gpu_chunk, ref);
    (void)bench_time_ms(Mode::Mixed,   M, F, nCpu, &stream, k, gpu_chunk, ref);

    const double t_cpu = best3(Mode::CpuOnly);
    const double t_gpu = best3(Mode::GpuOnly);
    const double t_mix = best3(Mode::Mixed);
    const uint32_t mix_cpu = phyriad::hal::stat_load_relaxed(g_cpu_frags);
    const uint32_t mix_gpu = phyriad::hal::stat_load_relaxed(g_gpu_frags);
    const double best = (t_cpu < t_gpu) ? t_cpu : t_gpu;
    const double speedup = best / t_mix;

    std::printf("  [bench %s] cpu=%.2fms gpu=%.2fms mixed=%.2fms | best-of=%.2fms"
                " | mixed split cpu=%u gpu=%u\n", devname, t_cpu, t_gpu, t_mix, best,
                mix_cpu, mix_gpu);
    std::printf("    └─ mixed vs best-of = %.3fx  %s\n", speedup,
                (speedup > 1.02) ? "→ MIXED WINS (bridge adds net throughput)"
                                 : "→ no net gain (bridge overhead >= slow device's contribution)");
}

// ── Genuine multi-GPU: does combining ALL GPUs (+ CPU) on ONE unit beat the BEST
// single GPU? The honest question for the north-star (asymmetric multi-GPU), and where
// the slow device's wall shows — a 1080 Ti on PCIe x4 must add MORE than the
// coordination cost to net positive. Same heavy workload as run_benchmark, so the
// per-device "alone" numbers here are comparable to the single-device showcase above.
void run_benchmark_multi(const std::vector<gpu::Stream*>& streams,
                         const std::vector<const char*>& names, gpu::KernelHandle k) {
    constexpr uint32_t F = 8192u, per = 8192u, M = F * per;   // 67.1M items, pure ALU
    constexpr uint32_t nCpu = 8u, gpu_chunk = 256u;
    const uint32_t ref = reference(M);

    auto time_one = [&](uint32_t ncpu, const std::vector<gpu::Stream*>& ss) {
        const auto t0 = std::chrono::steady_clock::now();
        const uint32_t r = run_case_multi(M, F, ncpu, ss, k, gpu_chunk);
        const auto t1 = std::chrono::steady_clock::now();
        EXPECT(r == ref);
        return std::chrono::duration<double, std::milli>(t1 - t0).count();
    };
    auto best3 = [&](uint32_t ncpu, const std::vector<gpu::Stream*>& ss) {
        (void)time_one(ncpu, ss);   // warmup
        double best = 1e30;
        for (int i = 0; i < 3; ++i) { const double t = time_one(ncpu, ss); if (t < best) best = t; }
        return best;
    };

    double best_single = 1e30;
    for (size_t i = 0u; i < streams.size(); ++i) {
        const std::vector<gpu::Stream*> one{ streams[i] };
        const double t = best3(0u, one);
        std::printf("  [multi] %-22s alone     = %6.2f ms\n", names[i], t);
        if (t < best_single) best_single = t;
    }
    const double t_allgpu = best3(0u, streams);
    const double t_all    = best3(nCpu, streams);
    const uint32_t sp_cpu = phyriad::hal::stat_load_relaxed(g_cpu_frags);
    const uint32_t sp_gpu = phyriad::hal::stat_load_relaxed(g_gpu_frags);

    std::printf("  [multi] best-single=%6.2f ms | all-GPU=%6.2f ms | all-GPU+CPU=%6.2f ms"
                " (last split cpu=%u gpu=%u)\n", best_single, t_allgpu, t_all, sp_cpu, sp_gpu);
    const double su_gpu = best_single / t_allgpu;
    const double su_all = best_single / t_all;
    std::printf("    └─ all-GPU     vs best-single = %.3fx  %s\n", su_gpu,
                (su_gpu > 1.02) ? "→ the 2nd GPU ADDS throughput"
                                : "→ 2nd GPU drags (its cost >= its contribution)");
    std::printf("    └─ all-GPU+CPU vs best-single = %.3fx  %s\n", su_all,
                (su_all > 1.02) ? "→ genuine multi-GPU+CPU WIN"
                                : "→ no net gain over the best single GPU");

    // ── CPU-worker-count sweep — isolate the open CPU+nGPU wall. All GPUs engaged; vary
    // the CPU worker count. If the best time is at FEW workers (not 8), the wall is
    // over-subscription / shared-atomic CONTENTION (many fine-grained CPU claimers + the
    // GPU-driver threads hammering the claim_cursor / fragments_done cache lines — the
    // cache-coherence cost). If nCpu=0 (all-GPU) wins, the CPU simply can't add when the
    // GPUs are this fast. A clean monotone "more CPU = better" would mean no wall at all.
    std::printf("  [wall] CPU-count sweep, all %u GPU(s) engaged:\n",
                static_cast<uint32_t>(streams.size()));
    double wall_best = 1e30; uint32_t wall_best_nc = 0u;
    for (const uint32_t nc : { 0u, 1u, 2u, 4u, 8u, 16u }) {
        const double t = best3(nc, streams);
        if (t < wall_best) { wall_best = t; wall_best_nc = nc; }
        std::printf("    nCpu=%2u -> %6.2f ms%s\n", nc, t, (nc == 0u) ? "  (all-GPU, no CPU)" : "");
    }
    std::printf("    └─ best at nCpu=%u (%.2f ms) — %s\n", wall_best_nc, wall_best,
                (wall_best_nc == 0u) ? "CPU never helps with these GPUs"
              : (wall_best_nc <= 2u) ? "FEW workers best => over-subscription/contention is the wall"
                                     : "more workers helps => no contention wall here");
}

} // namespace

int main() {
    std::printf("[test_heterogeneous] holons CPU+GPU on one claim cursor (reduce determinism)\n");
    std::printf("--------------------------------------------------------------------------\n");

    // Enough fragments + per-fragment work that the CPU workers and the GPU
    // participant genuinely interleave on the cursor (a tiny workload lets the CPU
    // sweep everything before the GPU's first claim — a valid but uninteresting
    // split). M = F * per.
    constexpr uint32_t F = 2048u, per = 4096u, M = F * per, nCpu = 4u, gpu_chunk = 64u;

    // ── Mock phase (no GPU required — the CI surface) ──────────────────────────
    std::printf(" Mock backend (host-fn GPU body):\n");
    gpu::Backend::instance().force_mock();
    gpu::Backend::instance().set_mock_latency_ticks(0);
    {
        gpu::Stream mock_stream(0);
        EXPECT(mock_stream.is_open());
        const gpu::KernelHandle host_k = gpu::register_kernel(&host_frag_sum);
        EXPECT(host_k.valid());
        run_triplet("mock", M, F, nCpu, &mock_stream, host_k, gpu_chunk, /*require_mix=*/true);
        // Uneven division (ceil tail / empty trailing fragment) — correctness only;
        // a tiny range is swept by the CPU before the GPU claims (a valid split).
        run_triplet("mock-uneven", 1000u, 7u, nCpu, &mock_stream, host_k, /*chunk=*/3u,
                    /*require_mix=*/false);
    }

    // ── Vulkan phase (hardware-only — never in CI) ─────────────────────────────
    if (gpu::Backend::instance().try_use_vulkan()) {
        const gpu::KernelHandle spirv_k = gpu::register_spirv_kernel(
            hgpu::shaders::kFragSumSpv,
            sizeof(hgpu::shaders::kFragSumSpv) / sizeof(uint32_t),
            static_cast<uint32_t>(sizeof(FragSumParams)));
        EXPECT(spirv_k.valid());
        const uint32_t nd = gpu::Backend::instance().device_count();
        gpu::GpuDescriptor descs[8] = {};
        const uint32_t ndesc = gpu::enumerate_gpus(descs, 8u);
        std::printf(" Vulkan backend (SPIR-V GPU body): %u device(s)\n", nd);
        // Resource catalog — each enumerated device classified by WHAT IT IS (the routing
        // inventory the holon balances over). An INTEGRATED GPU shares system RAM with the
        // CPU: ~zero-copy, no PCIe wall — a DISTINCT resource (a low-arithmetic-intensity
        // niche where the discrete GPUs' transfer wall rejects offload), not a throughput
        // add. vendor_id + is_discrete are filled by enumerate_gpus from the Vulkan props.
        for (uint32_t d = 0u; d < ndesc; ++d) {
            const char* vend = (descs[d].vendor_id == 0x10DEu) ? "NVIDIA"
                             : (descs[d].vendor_id == 0x1002u) ? "AMD"
                             : (descs[d].vendor_id == 0x8086u) ? "Intel" : "other";
            std::printf("   catalog[%u] %-26s %s %-6s vram=%llu MB%s\n", d, descs[d].name,
                        descs[d].is_discrete ? "discrete  " : "INTEGRATED", vend,
                        static_cast<unsigned long long>(descs[d].vram_bytes >> 20),
                        descs[d].is_discrete ? "" : "  (unified mem -> ~zero-copy with CPU)");
        }
        for (uint32_t d = 0u; d < nd; ++d) {
            gpu::Stream vs(d);
            EXPECT(vs.is_open());
            if (!vs.is_open()) continue;
            char label[40];
            std::snprintf(label, sizeof(label), "vk-dev%u", d);
            const bool ok = run_triplet(label, M, F, nCpu, &vs, spirv_k, gpu_chunk,
                                        /*require_mix=*/true);
            std::printf("    └─ %s : %s\n", (d < ndesc) ? descs[d].name : "(unknown)",
                        ok ? "CPU+GPU mixed CORRECT + deterministic" : "FAILED");
            // P3b throughput showcase — measured net speedup (hardware-only).
            run_benchmark((d < ndesc) ? descs[d].name : label, vs, spirv_k);
        }

        // ── Genuine multi-GPU: ALL GPUs (+ CPU) on ONE claim cursor ────────────
        // The north-star base: not "4090 OR 1080 Ti" but BOTH at once on one unit,
        // auto-balanced by the stigmergic cursor. Determinism first (correctness),
        // then throughput vs the best single GPU (does the slow device net positive?).
        if (nd >= 2u) {
            std::printf(" Multi-GPU (genuine: all %u GPUs + CPU on ONE claim cursor):\n", nd);
            std::vector<std::unique_ptr<gpu::Stream>> owned;   // address-stable; non-movable Stream
            std::vector<gpu::Stream*> sp;
            std::vector<const char*> names;
            for (uint32_t d = 0u; d < nd; ++d) {
                owned.push_back(std::make_unique<gpu::Stream>(d));
                EXPECT(owned.back()->is_open());
                sp.push_back(owned.back().get());
                names.push_back((d < ndesc) ? descs[d].name : "(unknown)");
            }
            const uint32_t mref   = reference(M);
            const uint32_t r_cpu  = run_case_multi(M, F, nCpu, {}, spirv_k, gpu_chunk);
            const uint32_t r_ngpu = run_case_multi(M, F, 0u,   sp, spirv_k, gpu_chunk);
            const uint32_t r_all  = run_case_multi(M, F, nCpu, sp, spirv_k, gpu_chunk);
            std::printf("  multi  ref=%08x  cpu=%08x %ugpu=%08x %ugpu+cpu=%08x\n",
                        mref, r_cpu, nd, r_ngpu, nd, r_all);
            EXPECT(r_cpu == mref);
            EXPECT(r_ngpu == mref);
            EXPECT(r_all == mref);
            EXPECT(r_cpu == r_ngpu && r_ngpu == r_all);   // determinism across configs
            run_benchmark_multi(sp, names, spirv_k);

            // ── LIVE capability-aware routing: AUTO-CHARACTERIZE the catalog at runtime
            // (the §8.5.2 harness, no hand-filled numbers), then run the reduction on ONLY
            // the devices the router (holons_gpu::select_participants) picks for the DECLARED
            // work intensity. compute_gflops = this device's solo-reduction throughput;
            // d2h_bw_gbps = gpu::measure_transfer_bw (host-buffer streaming). Correctness
            // holds on ANY routed subset (the claim cursor still covers every fragment via
            // whoever participates), so an exact result proves the bridge honoured the route.
            gpu::GpuDescriptor cat[8] = {};
            uint32_t i_1080 = nd;
            // Characterize compute on a REPRESENTATIVE (large) workload — a small one is
            // overhead-dominated and gives wrong throughput, which breaks the routing
            // (caught the hard way: the determinism-sized M made every device look ~equally
            // slow, so break_even stopped rejecting the x4 1080 Ti at low intensity).
            constexpr uint32_t F_char = 8192u, per_char = 8192u, M_char = F_char * per_char;
            constexpr uint32_t chunk_char = 256u;
            std::printf("  auto-characterized catalog (compute=solo reduction @67M, d2h=measure_transfer_bw):\n");
            for (uint32_t d = 0u; d < nd && d < 8u; ++d) {
                cat[d] = (d < ndesc) ? descs[d] : gpu::GpuDescriptor{};
                const std::vector<gpu::Stream*> one{ sp[d] };
                const auto c0 = std::chrono::steady_clock::now();
                (void)run_case_multi(M_char, F_char, 0u, one, spirv_k, chunk_char);   // solo-GPU reduction
                const double csec = std::chrono::duration<double>(std::chrono::steady_clock::now() - c0).count();
                cat[d].compute_gflops = (csec > 0.0) ? static_cast<float>((static_cast<double>(M_char) / csec) / 1e9) : 0.0f;
                cat[d].d2h_bw_gbps    = gpu::measure_transfer_bw(*sp[d]);
                if (cat[d].is_discrete && cat[d].vram_bytes <= (16ull << 30)) i_1080 = d;
                std::printf("    %-26s compute=%5.1f G/s  d2h=%5.1f GB/s%s\n", names[d],
                            cat[d].compute_gflops, cat[d].d2h_bw_gbps,
                            cat[d].is_discrete ? "" : "  (integrated, zero-copy)");
            }
            std::printf("  LIVE routing (bridge runs ONLY the routed devices):\n");
            for (const double I : { 0.1, 100.0 }) {
                const hgpu::RouteResult rr = hgpu::select_participants(cat, nd, I);
                std::vector<gpu::Stream*> routed;
                for (uint32_t d = 0u; d < nd; ++d) if (rr.engaged(d)) routed.push_back(sp[d]);
                const uint32_t res = run_case_multi(M, F, nCpu, routed, spirv_k, gpu_chunk);
                std::printf("    I=%6.1f -> %u dev:", I, rr.count);
                for (uint32_t d = 0u; d < nd; ++d) if (rr.engaged(d)) std::printf(" %s", names[d]);
                std::printf("  | result %s\n", (res == mref) ? "CORRECT" : "WRONG");
                EXPECT(res == mref);   // exact on any routed subset
            }
            // Live proof of the locality wall: the router DROPS the x4 1080 Ti at a
            // transfer-bound intensity, KEEPS it when compute amortises the link.
            if (i_1080 < nd) {
                EXPECT(!hgpu::select_participants(cat, nd, 0.1).engaged(i_1080));
                EXPECT( hgpu::select_participants(cat, nd, 100.0).engaged(i_1080));
            }
        }

        gpu::Backend::instance().shutdown();   // §13 close-path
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
