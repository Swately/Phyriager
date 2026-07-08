// framework/architecture/include/phyriad/architecture/PheromoneChannel.hpp
// L2c — pheromone channel: 2D grid with temporal decay.
//
// The third canonical coordination channel (after L2a RingChannel and
// L2b Blackboard). Implements stigmergic coordination via spatial+temporal
// markers: deposits add to a cell; reads sample a weighted gradient around
// a point; decay_tick multiplies all cells by lambda < 1.
//
// Distinct from `stigmergy::Field<T>` (single-cell SPMR latest-value)
// and `stigmergy::Pheromone<T, N>` (N agent-indexed slots, one writer
// per slot). PheromoneChannel is a 2D *grid* where any writer can
// deposit at any (x, y); the decay+gradient ops are new logic on top.
//
// Design rationale: see docs/planning/ARCHITECTURE_IMPLEMENTATION_STRATEGIES.md §4
// and docs/planning/WORKSPACE_EVENTS_HOLON_DESIGN.md §3 (HotFile +
// FailureMarker pheromones).
//
// Storage:
//   GridSide × GridSide cells, std::atomic<T>, default 64×64 = 4096
//   cells × 4 B (for float) = 16 KiB. Single contiguous std::array;
//   cache-line aligned at the outer struct (cells inside share lines
//   intentionally — stigmergic deposits are sparse + rare relative to
//   reads, so the false-sharing cost is amortised).
//
// Concurrency:
//   - deposit(x, y, v): single relaxed atomic fetch_add. Lock-free.
//     ~5 ns. Multiple writers can deposit at any cells concurrently.
//   - read_gradient(x, y, r): scan (2r+1)² cells with relaxed atomic
//     loads. Lock-free. ~200 ns for r=5 (~120 cells).
//   - decay_tick(): linear scan of all cells; relaxed CAS-loop or
//     simple multiply. Single-threaded call (typically by a
//     dedicated PheromonePrunerLogic holon — see
//     WORKSPACE_EVENTS_HOLON_DESIGN §3.6).
//
// Dogma compliance:
//   1. Zero alloc: ✓ — pre-allocated std::array; no heap on hot path.
//   2. POD T: ✓ via static_assert is_arithmetic_v<T>.
//   3. alignas: ✓ — outer struct is alignas(hal::kDestructivePad).
//   4. Lock-free atomics: ✓ — std::atomic<T> with relaxed ops via
//                          hal::stat_*_relaxed wrappers (dogma 8).
//   5. Static polymorphism: ✓ — template on T, GridSide.
//   6. noexcept: ✓ — all hot-path APIs.
//   8. HAL discipline: ✓ — all atomic accesses through hal::stat_*.
//   10. Address stability: ✓ — non-movable, non-copyable; pinned at
//                              construction site.
//
#pragma once

#include <phyriad/hal/Cacheline.hpp>
#include <phyriad/hal/MemoryOrder.hpp>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstddef>
#include <type_traits>

namespace phyriad::architecture {

// ── Default decay rate ───────────────────────────────────────────────────
// 0.95 per decay_tick. Half-life ≈ 13.5 ticks (log(0.5)/log(0.95)).
// For a 60 Hz sweep that's ~225 ms half-life — fast enough to track
// recent activity, slow enough that bursts pool visibly. Override at
// construction.
inline constexpr float kDefaultDecayLambda = 0.95f;

template <typename T, std::size_t GridSide = 64>
class alignas(hal::kDestructivePad) PheromoneChannel {
    static_assert(std::is_arithmetic_v<T>,
                  "PheromoneChannel<T>: T must be arithmetic (integer or float)");
    static_assert(GridSide > 0 && (GridSide & (GridSide - 1)) == 0,
                  "PheromoneChannel: GridSide must be a power of two");
    static_assert(std::atomic<T>::is_always_lock_free,
                  "PheromoneChannel<T>: std::atomic<T> must be always lock-free");

public:
    using value_type                    = T;
    static constexpr std::size_t grid_side = GridSide;
    static constexpr std::size_t grid_size = GridSide * GridSide;
    static constexpr std::size_t grid_mask = GridSide - 1;  // GridSide is pow-of-2

    explicit PheromoneChannel(float decay_lambda = kDefaultDecayLambda) noexcept
        : decay_lambda_(decay_lambda)
    {
        // Zero-init all cells.
        for (auto& c : cells_) hal::stat_store_relaxed(c, T{0});
    }

    // Non-copyable, non-movable — owned by a Holon's local state; lives
    // until the holarchy is destroyed.
    PheromoneChannel(const PheromoneChannel&)            = delete;
    PheromoneChannel(PheromoneChannel&&)                  = delete;
    PheromoneChannel& operator=(const PheromoneChannel&) = delete;
    PheromoneChannel& operator=(PheromoneChannel&&)      = delete;
    ~PheromoneChannel()                                   = default;

    // ── deposit — add `amount` to cell (x, y) ────────────────────────────
    // Coordinates wrap (mod GridSide) so callers don't need bound checks.
    // Multiple writers can deposit at any cells concurrently (lock-free).
    void deposit(std::uint32_t x, std::uint32_t y, T amount) noexcept {
        const std::size_t idx = cell_index(x, y);
        hal::stat_fetch_add_relaxed(cells_[idx], amount);
    }

    // ── read_cell — direct read of one cell (no gradient sampling) ───────
    [[nodiscard]] T read_cell(std::uint32_t x, std::uint32_t y) const noexcept {
        return hal::stat_load_relaxed(cells_[cell_index(x, y)]);
    }

    // ── read_gradient — weighted sum over a (2r+1)² neighborhood ────────
    // Weight: 1 / (1 + distance_squared). Cells outside [0, GridSide) wrap.
    // For r=0 returns just the center cell. For r=GridSide/2 covers the
    // entire grid.
    [[nodiscard]] T read_gradient(std::uint32_t x,
                                   std::uint32_t y,
                                   std::uint32_t radius) const noexcept
    {
        // Use float for the accumulator so we don't lose fractional weights
        // even when T is integral. Cast back to T at the end.
        float acc = 0.0f;
        const std::int32_t cx = static_cast<std::int32_t>(x & grid_mask);
        const std::int32_t cy = static_cast<std::int32_t>(y & grid_mask);
        const std::int32_t r  = static_cast<std::int32_t>(radius);

        for (std::int32_t dy = -r; dy <= r; ++dy) {
            for (std::int32_t dx = -r; dx <= r; ++dx) {
                const std::int32_t dist_sq = dx * dx + dy * dy;
                const float        weight  = 1.0f / static_cast<float>(1 + dist_sq);
                const std::uint32_t nx = static_cast<std::uint32_t>(cx + dx) & grid_mask;
                const std::uint32_t ny = static_cast<std::uint32_t>(cy + dy) & grid_mask;
                const T cell_val = hal::stat_load_relaxed(cells_[cell_index(nx, ny)]);
                acc += static_cast<float>(cell_val) * weight;
            }
        }
        return static_cast<T>(acc);
    }

    // ── decay_tick — multiply every cell by decay_lambda ────────────────
    // Single-threaded call. Caller (typically PheromonePrunerLogic) is
    // expected to invoke once per holarchy sweep.
    //
    // For integral T, the result is truncated to integer — this means
    // small values eventually decay to zero (sub-1 values truncate to 0).
    // For float T, decay is continuous.
    void decay_tick() noexcept {
        for (auto& cell : cells_) {
            const T old_val = hal::stat_load_relaxed(cell);
            const T new_val = static_cast<T>(static_cast<float>(old_val) * decay_lambda_);
            hal::stat_store_relaxed(cell, new_val);
        }
    }

    // ── set_decay_lambda — runtime tuning of the decay rate ─────────────
    void set_decay_lambda(float lambda) noexcept {
        decay_lambda_ = lambda;
    }

    [[nodiscard]] float decay_lambda() const noexcept { return decay_lambda_; }

private:
    // Map (x, y) to a flat array index. Both coordinates are masked
    // to GridSide-1 so out-of-range coordinates wrap cleanly.
    [[nodiscard]] static constexpr std::size_t cell_index(std::uint32_t x,
                                                           std::uint32_t y) noexcept
    {
        return (static_cast<std::size_t>(y & grid_mask) * GridSide)
             +  static_cast<std::size_t>(x & grid_mask);
    }

    std::array<std::atomic<T>, grid_size> cells_{};
    float                                 decay_lambda_{};
};

// Static asserts on the outer struct alignment + size for the default
// 64×64 float channel.
static_assert(alignof(PheromoneChannel<float, 64>) == hal::kDestructivePad);

} // namespace phyriad::architecture
// Made with my soul - Swately <3
