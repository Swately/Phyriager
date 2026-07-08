// framework/tools/tests/tools_concurrent_test.cpp
// tools pillar — P1 concurrency validation (dogma 3/15).
//
// Exercises the lock-free dispatch path against concurrent registration: R reader
// threads continuously dispatch a set of pre-registered tools while W writer threads
// concurrently register brand-new tools (relaxed-claim + release-commit). The test
// asserts that (a) every reader dispatch of an already-committed tool resolves
// (None + ok) — concurrent claims must never corrupt the acquire-scan of live slots,
// and (b) the final registered_count equals the pre-registered set plus the writers'
// successful registrations. HAL-clean: all synchronisation goes through phyriad::hal::*
// (no std::memory_order_* outside framework/hal/). ThreadSanitizer verification is the
// Linux/clang CI path; MinGW gcc lacks the TSan runtime (run here for correctness).
#include <phyriad/catalog/Catalog.hpp>
#include <phyriad/hal/MemoryOrder.hpp>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

namespace pt = phyriad::catalog;

namespace {
bool tool_ok(void* /*ctx*/, const char* /*args*/, char* out, std::size_t cap) noexcept {
    if (out != nullptr && cap != 0u) std::snprintf(out, cap, "{\"ok\":true}");
    return true;
}
pt::ToolDescriptor mk(const char* name) noexcept {
    pt::ToolDescriptor d{};
    std::strncpy(d.name, name, sizeof(d.name) - 1u);
    d.dispatch_fn = tool_ok;
    return d;
}
} // namespace

int main() {
    pt::ToolRegistry reg;

    constexpr int kPre        = 8;
    constexpr int kReaders    = 4;
    constexpr int kWriters    = 4;
    constexpr int kReadIters  = 50000;
    constexpr int kWriterEach = 20;   // 8 + 4*20 = 88 tools < kMaxTools(256)

    char nm[16];
    for (int i = 0; i < kPre; ++i) {
        std::snprintf(nm, sizeof(nm), "pre%d", i);
        if (!reg.register_tool(mk(nm), "{}").has_value()) {
            std::printf("tools_concurrent: FAIL (setup register %d)\n", i);
            return 1;
        }
    }

    std::atomic<bool> go{false};
    std::atomic<int>  read_ok{0};
    std::atomic<int>  read_bad{0};
    std::atomic<int>  reg_ok{0};

    std::vector<std::thread> threads;

    for (int t = 0; t < kReaders; ++t) {
        threads.emplace_back([&, t]() {
            while (!phyriad::hal::ctrl_load_acquire(go)) { /* spin until start */ }
            char out[64];
            for (int i = 0; i < kReadIters; ++i) {
                char want[16];
                std::snprintf(want, sizeof(want), "pre%d", (i + t) % kPre);
                pt::ToolArgs args{}; args.json_bytes = "{}";
                pt::ToolResult r{}; r.buf = out; r.buf_cap = sizeof(out);
                const auto code = reg.dispatch_by_name(want, args, r);
                if (code == phyriad::ErrorCode::None && r.ok)
                    phyriad::hal::stat_fetch_add_relaxed(read_ok, 1);
                else
                    phyriad::hal::stat_fetch_add_relaxed(read_bad, 1);
            }
        });
    }

    for (int t = 0; t < kWriters; ++t) {
        threads.emplace_back([&, t]() {
            while (!phyriad::hal::ctrl_load_acquire(go)) { /* spin until start */ }
            char wn[24];
            for (int i = 0; i < kWriterEach; ++i) {
                std::snprintf(wn, sizeof(wn), "w%d_%d", t, i);
                if (reg.register_tool(mk(wn), "{}").has_value())
                    phyriad::hal::stat_fetch_add_relaxed(reg_ok, 1);
            }
        });
    }

    phyriad::hal::ctrl_store_release(go, true);
    for (auto& th : threads) th.join();

    const int           reads_expected = kReaders * kReadIters;
    const int           reads_ok       = phyriad::hal::stat_load_relaxed(read_ok);
    const int           reads_bad      = phyriad::hal::stat_load_relaxed(read_bad);
    const int           regs           = phyriad::hal::stat_load_relaxed(reg_ok);
    const std::uint32_t final_count    = reg.registered_count();
    const std::uint32_t count_expected = static_cast<std::uint32_t>(kPre + regs);

    std::printf("tools_concurrent: reads ok=%d bad=%d (expect ok=%d, bad=0)\n",
                reads_ok, reads_bad, reads_expected);
    std::printf("tools_concurrent: writer regs ok=%d ; registered_count=%u (expect %u)\n",
                regs, final_count, count_expected);

    const bool ok = (reads_bad == 0) && (reads_ok == reads_expected) &&
                    (final_count == count_expected);
    std::printf("tools_concurrent: %s\n", ok ? "PASS" : "FAIL");
    return ok ? 0 : 1;
}
// Made with my soul - Swately <3
