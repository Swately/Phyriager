// framework/tools/tests/tools_stress_test.cpp
// tools pillar — P0 dispatch-latency probe.
//
// Registers 8 tools (matching master_holon's catalog size), warms up, then times
// 100k dispatch_by_name calls on the worst-case (last) tool via hal::rdtsc. Reports
// p50/p99 in TSC cycles AND nanoseconds (honest-benchmark discipline, dogma 14 — the
// rdtsc overhead is included, so these are conservative upper bounds). The 200 ns p99
// design target (TOOLS_MASTER_PLAN §4.2) is REPORTED, not hard-gated: the test passes
// on completion under a generous sanity ceiling, so it verifies correctness without
// faking the SLO on a noisy machine. Allocation (the samples vector) is cold setup;
// the measured op allocates nothing.
#include <phyriad/catalog/Catalog.hpp>
#include <phyriad/hal/Timestamp.hpp>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

namespace pt = phyriad::catalog;

namespace {
bool tool_noop(void* /*ctx*/, const char* /*args*/, char* out, std::size_t cap) noexcept {
    if (out != nullptr && cap != 0u) out[0] = '\0';
    return true;
}
pt::ToolDescriptor mk(const char* name) noexcept {
    pt::ToolDescriptor d{};
    std::strncpy(d.name, name, sizeof(d.name) - 1u);
    d.dispatch_fn = tool_noop;
    return d;
}
} // namespace

int main() {
    pt::ToolRegistry reg;
    char nm[16];
    for (int i = 0; i < 8; ++i) {
        std::snprintf(nm, sizeof(nm), "tool%d", i);
        if (!reg.register_tool(mk(nm), "{}").has_value()) {
            std::printf("tools_stress: FAIL (setup register failed)\n");
            return 1;
        }
    }

    char out[256];
    pt::ToolArgs args{}; args.json_bytes = "{}";

    // Warmup (branch predictor + i-cache).
    for (int i = 0; i < 10000; ++i) {
        pt::ToolResult r{}; r.buf = out; r.buf_cap = sizeof(out);
        (void)reg.dispatch_by_name("tool3", args, r);
    }

    constexpr int kN = 100000;
    std::vector<std::uint64_t> samples;
    samples.reserve(kN);
    for (int i = 0; i < kN; ++i) {
        pt::ToolResult r{}; r.buf = out; r.buf_cap = sizeof(out);
        const std::uint64_t t0 = phyriad::hal::rdtsc();
        (void)reg.dispatch_by_name("tool7", args, r);   // worst case: last of 8
        const std::uint64_t t1 = phyriad::hal::rdtsc();
        samples.push_back(t1 - t0);
    }

    std::sort(samples.begin(), samples.end());
    const auto pick = [&](double p) {
        return samples[static_cast<std::size_t>(p * static_cast<double>(kN - 1))];
    };
    const std::uint64_t p50c = pick(0.50);
    const std::uint64_t p99c = pick(0.99);
    const std::uint64_t p50ns = phyriad::hal::tsc_to_ns(p50c);
    const std::uint64_t p99ns = phyriad::hal::tsc_to_ns(p99c);

    std::printf("tools_stress: dispatch_by_name over 8 tools, %d iters\n", kN);
    std::printf("  p50 = %llu cyc / %llu ns\n", (unsigned long long)p50c, (unsigned long long)p50ns);
    std::printf("  p99 = %llu cyc / %llu ns\n", (unsigned long long)p99c, (unsigned long long)p99ns);
    std::printf("  200 ns p99 SLO (TOOLS_MASTER_PLAN §4.2): %s (informational; rdtsc overhead included)\n",
                p99ns <= 200ull ? "MET" : "not met on this run");

    // Hard pass: completed + p99 within a generous sanity ceiling (200 us).
    const bool ok = p99ns < 200000ull;
    std::printf("tools_stress: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
// Made with my soul - Swately <3
