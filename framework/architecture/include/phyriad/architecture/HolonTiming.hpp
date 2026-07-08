// framework/architecture/include/phyriad/architecture/HolonTiming.hpp
// §11 (DANZIG_DESIGN §11.2) — Per-holon tick-latency fact published to the
// "holon_timings" Category<HolonTiming, 256> by the Holarchy's timed-tick
// adapter. Area D3 of danzig reads this category once per frame to drive
// the fractal viz.
//
// Layout (40 bytes, alignas(8) — PodMessage-compliant):
//
//   uint32_t holon_id      — identity key (also used as FactKey in Category::put)
//   uint8_t  depth         — tree depth of this holon in the Holarchy
//   uint8_t  role          — dispatched Role (cast from Role enum)
//   uint16_t reserved      — zero; reserved for future pack
//   uint64_t last_tick_ns  — nanoseconds for the most-recent tick
//   uint64_t mean_tick_ns  — EWMA of tick latency (α = 0.1)
//   uint64_t total_ticks   — monotonically increasing counter since boot
//   uint64_t epoch_ns      — TSC-derived wall-ns at the start of this tick
//
// PHYRIAD_ASSERT_POD validates the static layout constraints in the same
// translation unit that includes this header.
//
#pragma once

#include <phyriad/schema/PodMessage.hpp>

#include <cstdint>
#include <type_traits>

namespace phyriad::architecture {

// ── HolonTiming POD ──────────────────────────────────────────────────────────
struct alignas(8) HolonTiming {
    std::uint32_t holon_id      = 0;  //  4  — same value as the Category FactKey
    std::uint8_t  depth         = 0;  //  1  — depth in Holarchy tree
    std::uint8_t  role          = 0;  //  1  — static_cast<uint8_t>(Role) at tick time
    std::uint16_t reserved      = 0;  //  2  — zero; reserved
    std::uint64_t last_tick_ns  = 0;  //  8  — ns for the last tick
    std::uint64_t mean_tick_ns  = 0;  //  8  — EWMA tick latency (α = 0.1)
    std::uint64_t total_ticks   = 0;  //  8  — total tick calls since Holarchy creation
    std::uint64_t epoch_ns      = 0;  //  8  — TSC-derived ns at the start of this tick
};                                    //     = 40 bytes total
static_assert(sizeof(HolonTiming) == 40,
              "HolonTiming POD layout drift — §11.2 requires exactly 40 bytes");
static_assert(std::is_trivially_copyable_v<HolonTiming>,
              "HolonTiming must be trivially copyable (PodMessage contract)");
static_assert(std::is_standard_layout_v<HolonTiming>,
              "HolonTiming must be standard-layout");

PHYRIAD_ASSERT_POD(HolonTiming);

} // namespace phyriad::architecture

// Made with my soul - Swately <3
