// framework/architecture/tests/blackboard_stress_test.cpp
// L2b (P2) — multi-thread stress test.
//
// Validation gate from BLACKBOARD_DESIGN.md §10.3 + ARCHITECTURE_MASTER_PLAN
// §6 P2: reader p99 ≤ 200 ns under 100 concurrent writers, ZERO torn reads
// observed by any reader over the full run.
//
// The "torn read" assertion is the load-bearing correctness check. Every
// fact carries a checksum derived from (key_echo, value, magic) — a reader
// that returns a fact with a mismatched checksum has observed a partially-
// written slot, which the seqlock protocol must never allow.
//
// The "p99 ≤ 200 ns" assertion is reported but NOT enforced — the floor
// depends on hardware (CCD layout, memory clock). The build invokes this
// test with -O3 -march=native per CMakeLists; the gate is one measurement
// to compare against the design's published target, not a CI block.
//
// CLI:
//   --short    : tiny scenario for CI (4w × 4r, 1 s, 64-slot category)
//   --medium   : moderate (16w × 16r, 5 s, 128-slot category) — default
//   --full     : design's published gate (100w × 100r, 30 s, 256-slot category)
//   --writers N
//   --readers N
//   --seconds N
//   --slots N      (must be power of two ≤ 4096)
//   --keyspace N   (number of distinct fact keys to cycle through)
//

#include <phyriad/architecture/Blackboard.hpp>
#include <phyriad/architecture/Substrate.hpp>
#include <phyriad/hal/MemoryOrder.hpp>
#include <phyriad/hal/Timestamp.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace pa = phyriad::architecture;

// ─────────────────────────────────────────────────────────────────────────────
// StressFact — 32 B POD with an embedded checksum so readers can prove a
// returned fact was produced atomically (no torn read possible without the
// checksum mismatching).
// ─────────────────────────────────────────────────────────────────────────────
struct StressFact {
    uint64_t key_echo;     // must equal the FactKey under which we were put
    uint64_t writer_id;    // which writer thread published this version
    uint64_t version;      // monotonically increasing per (writer, key) pair
    uint64_t checksum;     // = key_echo ^ writer_id ^ version ^ kMagic
};
static_assert(phyriad::schema::PodMessage<StressFact>);
static_assert(sizeof(StressFact) == 32);

inline constexpr uint64_t kStressMagic = 0xC0FFEE0DEADC0DE5ull;

static StressFact make_fact(uint64_t key, uint64_t writer, uint64_t version) noexcept {
    StressFact f{};
    f.key_echo  = key;
    f.writer_id = writer;
    f.version   = version;
    f.checksum  = key ^ writer ^ version ^ kStressMagic;
    return f;
}

static bool validate_fact(uint64_t key, const StressFact& f) noexcept {
    if (f.key_echo != key) return false;
    const uint64_t expected =
        f.key_echo ^ f.writer_id ^ f.version ^ kStressMagic;
    return f.checksum == expected;
}

// ─────────────────────────────────────────────────────────────────────────────
// Per-thread counters. Pad each to a cache line to avoid false sharing
// across writers/readers (this matters when measuring p99 latency).
// ─────────────────────────────────────────────────────────────────────────────
struct alignas(phyriad::hal::kDestructivePad) WriterStats {
    uint64_t puts_ok      = 0;
    uint64_t puts_full    = 0;   // ResourceExhausted
    uint64_t removes_ok   = 0;
};

struct alignas(phyriad::hal::kDestructivePad) ReaderStats {
    uint64_t gets_attempted = 0;
    uint64_t gets_hit       = 0;
    uint64_t torn_reads     = 0;  // MUST be 0 for correctness
    // Latency samples (ns); pre-reserved to avoid alloc in the hot loop.
    std::vector<uint64_t> latency_samples_ns;
};

// ─────────────────────────────────────────────────────────────────────────────
// Run config
// ─────────────────────────────────────────────────────────────────────────────
struct Config {
    int      writers          = 16;
    int      readers          = 16;
    int      seconds          = 5;
    uint64_t key_space        = 256;        // number of distinct keys cycled
    uint64_t latency_samples  = 200'000;    // per reader
    bool     full_scenario    = false;
    bool     short_scenario   = false;
    const char* tag           = "medium";
};

template <std::size_t SlotCount>
static int run_with_slot_count(const Config& cfg);

// ─────────────────────────────────────────────────────────────────────────────
// p-percentile from a sorted vector. Linear interp avoided — nearest rank.
// ─────────────────────────────────────────────────────────────────────────────
static uint64_t percentile(std::vector<uint64_t>& samples, double p) {
    if (samples.empty()) return 0;
    std::sort(samples.begin(), samples.end());
    const std::size_t idx = static_cast<std::size_t>(p * (samples.size() - 1));
    return samples[idx];
}

// ─────────────────────────────────────────────────────────────────────────────
// Writer thread
// ─────────────────────────────────────────────────────────────────────────────
template <typename CategoryT>
static void writer_thread(CategoryT*           cat,
                          uint64_t              writer_id,
                          uint64_t              key_space,
                          std::atomic<bool>&    stop_flag,
                          WriterStats*          stats) noexcept
{
    std::mt19937_64 rng(writer_id * 0x9E3779B97F4A7C15ull);
    std::uniform_int_distribution<uint64_t> key_dist(1, key_space);
    std::uniform_int_distribution<int>       op_dist(0, 99);
    uint64_t version = 0;

    while (!stop_flag.load(std::memory_order_relaxed)) {  // HAL: relaxed flag read — stop_flag is publish-only, no synchronisation of payload required
        const uint64_t k = key_dist(rng);
        const int      op = op_dist(rng);
        if (op < 90) {
            // 90% puts.
            ++version;
            const StressFact f = make_fact(k, writer_id, version);
            if (cat->put(k, f, /*ttl=*/0)) {
                ++stats->puts_ok;
            } else {
                ++stats->puts_full;
            }
        } else {
            // 10% removes.
            if (cat->remove(k)) ++stats->removes_ok;
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Reader thread
// ─────────────────────────────────────────────────────────────────────────────
template <typename CategoryT>
static void reader_thread(const CategoryT*     cat,
                          uint64_t              reader_id,
                          uint64_t              key_space,
                          std::atomic<bool>&    stop_flag,
                          ReaderStats*          stats,
                          uint64_t              latency_target) noexcept
{
    std::mt19937_64 rng(reader_id * 0xBF58476D1CE4E5B9ull + 1);
    std::uniform_int_distribution<uint64_t> key_dist(1, key_space);

    // Warm tsc_freq cache before the measurement loop.
    (void)phyriad::hal::calibrate_tsc_freq();

    while (!stop_flag.load(std::memory_order_relaxed)) {  // HAL: relaxed flag read — same rationale as writer's stop_flag
        const uint64_t k = key_dist(rng);

        const uint64_t t0 = phyriad::hal::rdtsc();
        const auto got = cat->get(k);
        const uint64_t t1 = phyriad::hal::rdtsc();

        ++stats->gets_attempted;
        if (got) {
            ++stats->gets_hit;
            // The load-bearing correctness assertion: a hit must validate.
            // ANY mismatch is a torn read = correctness bug.
            if (!validate_fact(k, *got)) ++stats->torn_reads;
            // Only record latencies of hits — misses are O(N) full scans
            // and would skew the distribution towards the scan cost rather
            // than the typical access latency.
            if (stats->latency_samples_ns.size() < latency_target) {
                const uint64_t cyc = t1 - t0;
                stats->latency_samples_ns.push_back(
                    phyriad::hal::tsc_to_ns(cyc));
            }
        }
    }
}

// ─────────────────────────────────────────────────────────────────────────────
// Driver
// ─────────────────────────────────────────────────────────────────────────────
template <std::size_t SlotCount>
static int run_with_slot_count(const Config& cfg) {
    using Cat = pa::Category<StressFact, SlotCount>;

    // Unique namespace per run so repeated invocations don't collide.
    using namespace std::chrono;
    const auto ts = duration_cast<nanoseconds>(
        steady_clock::now().time_since_epoch()).count();
    char ns_buf[64];
    std::snprintf(ns_buf, sizeof(ns_buf), "bb-stress-%lld",
                  static_cast<long long>(ts) & 0xFFFFFFFF);
    auto sub = pa::Substrate::create(ns_buf, 1).value();

    auto cat_or = Cat::create_or_open(sub, "stress");
    if (!cat_or) {
        std::fprintf(stderr, "stress: create_or_open failed (code=%u)\n",
                     static_cast<unsigned>(cat_or.error().code));
        return 2;
    }
    Cat cat = std::move(*cat_or);

    std::vector<WriterStats> wstats(cfg.writers);
    std::vector<ReaderStats> rstats(cfg.readers);
    for (auto& r : rstats) r.latency_samples_ns.reserve(cfg.latency_samples);

    std::atomic<bool> stop_flag{false};
    std::vector<std::thread> writers, readers;
    writers.reserve(cfg.writers);
    readers.reserve(cfg.readers);

    for (int i = 0; i < cfg.writers; ++i) {
        writers.emplace_back(writer_thread<Cat>,
                              &cat,
                              static_cast<uint64_t>(i + 1),
                              cfg.key_space,
                              std::ref(stop_flag),
                              &wstats[i]);
    }
    for (int i = 0; i < cfg.readers; ++i) {
        readers.emplace_back(reader_thread<Cat>,
                              &cat,
                              static_cast<uint64_t>(i + 1),
                              cfg.key_space,
                              std::ref(stop_flag),
                              &rstats[i],
                              cfg.latency_samples);
    }

    std::printf("blackboard_stress[%s]: writers=%d readers=%d "
                "slots=%zu key_space=%llu duration=%ds\n",
                cfg.tag, cfg.writers, cfg.readers, SlotCount,
                static_cast<unsigned long long>(cfg.key_space), cfg.seconds);
    std::fflush(stdout);

    const auto t_start = steady_clock::now();
    std::this_thread::sleep_for(seconds(cfg.seconds));
    stop_flag.store(true, std::memory_order_release);  // HAL: release publish of stop flag — paired with workers' relaxed reads + thread join

    for (auto& t : writers) t.join();
    for (auto& t : readers) t.join();
    const auto t_end = steady_clock::now();
    const double wall_sec = duration<double>(t_end - t_start).count();

    // ── Aggregate stats ────────────────────────────────────────────────
    uint64_t total_puts = 0, total_puts_full = 0, total_removes = 0;
    for (const auto& w : wstats) {
        total_puts      += w.puts_ok;
        total_puts_full += w.puts_full;
        total_removes   += w.removes_ok;
    }

    uint64_t total_gets = 0, total_hits = 0, total_torn = 0;
    std::vector<uint64_t> all_latencies;
    all_latencies.reserve(cfg.readers * cfg.latency_samples);
    for (auto& r : rstats) {
        total_gets += r.gets_attempted;
        total_hits += r.gets_hit;
        total_torn += r.torn_reads;
        all_latencies.insert(all_latencies.end(),
                             r.latency_samples_ns.begin(),
                             r.latency_samples_ns.end());
    }

    const uint64_t p50  = percentile(all_latencies, 0.50);
    const uint64_t p95  = percentile(all_latencies, 0.95);
    const uint64_t p99  = percentile(all_latencies, 0.99);
    const uint64_t p999 = percentile(all_latencies, 0.999);

    std::printf("\n── results ───────────────────────────────────────────────\n");
    std::printf("wall                 : %.2f s\n", wall_sec);
    std::printf("puts ok              : %llu (%.2f M/s)\n",
                static_cast<unsigned long long>(total_puts),
                total_puts / wall_sec / 1e6);
    std::printf("puts full            : %llu (%.2f %%)\n",
                static_cast<unsigned long long>(total_puts_full),
                100.0 * static_cast<double>(total_puts_full) /
                    static_cast<double>(std::max<uint64_t>(1, total_puts + total_puts_full)));
    std::printf("removes ok           : %llu\n",
                static_cast<unsigned long long>(total_removes));
    std::printf("gets attempted       : %llu (%.2f M/s)\n",
                static_cast<unsigned long long>(total_gets),
                total_gets / wall_sec / 1e6);
    std::printf("gets hit             : %llu (hit rate %.1f %%)\n",
                static_cast<unsigned long long>(total_hits),
                100.0 * static_cast<double>(total_hits) /
                    static_cast<double>(std::max<uint64_t>(1, total_gets)));
    std::printf("latency samples used : %zu\n", all_latencies.size());
    std::printf("get latency p50      : %llu ns\n",
                static_cast<unsigned long long>(p50));
    std::printf("get latency p95      : %llu ns\n",
                static_cast<unsigned long long>(p95));
    std::printf("get latency p99      : %llu ns   (design target ≤ 200 ns)\n",
                static_cast<unsigned long long>(p99));
    std::printf("get latency p99.9    : %llu ns\n",
                static_cast<unsigned long long>(p999));
    std::printf("global_write_epoch   : %llu\n",
                static_cast<unsigned long long>(cat.global_write_epoch()));
    std::printf("live_count at end    : %zu\n", cat.live_count());
    std::printf("torn reads observed  : %llu  ── MUST BE 0\n",
                static_cast<unsigned long long>(total_torn));
    std::printf("──────────────────────────────────────────────────────────\n");

    if (total_torn != 0) {
        std::fprintf(stderr,
            "FAIL: %llu torn reads — seqlock invariant violated\n",
            static_cast<unsigned long long>(total_torn));
        return 1;
    }
    if (total_hits == 0) {
        std::fprintf(stderr,
            "FAIL: zero get-hits — readers never observed any put\n");
        return 1;
    }
    std::printf("blackboard_stress[%s]: OK (zero torn reads)\n", cfg.tag);
    return 0;
}

// ─────────────────────────────────────────────────────────────────────────────
// CLI
// ─────────────────────────────────────────────────────────────────────────────
static void apply_scenario(Config& cfg) {
    if (cfg.short_scenario) {
        cfg.writers = 4;  cfg.readers = 4;  cfg.seconds = 1;
        cfg.key_space = 64;  cfg.latency_samples = 50'000;
        cfg.tag = "short";
    } else if (cfg.full_scenario) {
        cfg.writers = 100; cfg.readers = 100; cfg.seconds = 30;
        cfg.key_space = 256; cfg.latency_samples = 500'000;
        cfg.tag = "full";
    }
}

int main(int argc, char** argv) {
    Config cfg;
    std::size_t slots = 128;  // default for --medium

    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--short")        cfg.short_scenario = true;
        else if (a == "--full")    cfg.full_scenario  = true;
        else if (a == "--medium")  { /* default */ }
        else if (a == "--writers"  && i + 1 < argc) cfg.writers   = std::atoi(argv[++i]);
        else if (a == "--readers"  && i + 1 < argc) cfg.readers   = std::atoi(argv[++i]);
        else if (a == "--seconds"  && i + 1 < argc) cfg.seconds   = std::atoi(argv[++i]);
        else if (a == "--keyspace" && i + 1 < argc) cfg.key_space = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--slots"    && i + 1 < argc) slots          = std::strtoull(argv[++i], nullptr, 10);
        else {
            std::fprintf(stderr,
                "unknown arg: %s\n"
                "usage: %s [--short|--medium|--full] [--writers N] [--readers N]\n"
                "          [--seconds N] [--keyspace N] [--slots {64|128|256|512|1024}]\n",
                a.c_str(), argv[0]);
            return 2;
        }
    }
    apply_scenario(cfg);

    // Pick the slot count at compile time (Category is templated on SlotCount).
    // Default --short uses 64; --medium 128; --full 256. The --slots flag
    // overrides.
    if (slots == 128 && cfg.short_scenario) slots = 64;
    if (slots == 128 && cfg.full_scenario)  slots = 256;

    switch (slots) {
        case 64:   return run_with_slot_count<64>(cfg);
        case 128:  return run_with_slot_count<128>(cfg);
        case 256:  return run_with_slot_count<256>(cfg);
        case 512:  return run_with_slot_count<512>(cfg);
        case 1024: return run_with_slot_count<1024>(cfg);
        default:
            std::fprintf(stderr,
                "stress: --slots must be one of {64, 128, 256, 512, 1024}\n");
            return 2;
    }
}
// Made with my soul - Swately <3
