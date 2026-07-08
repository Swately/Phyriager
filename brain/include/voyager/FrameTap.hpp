// apps/voyager_agent/include/voyager/FrameTap.hpp
// Brain-side latest-value reader for the phyriager.frame.v1 SHM region.
//
// FR-PHYRIAGER-5, slice 5a: transport instrumentation.
// Wraps ipc::ShmRegion<FrameHeader, FramePayload> as a consumer with counters that
// gate the §5.5 Phyriad media-channel FR decision (D-11: measure, don't assume).
//
// Reuses ipc::ShmRegion (D-12). The frame POD contract lives in ShmChannels.hpp
// (D-16 single source). This header has NO world/GL handle — honesty is structural.
//
// Open is non-fatal: returns false when the region does not yet exist (the mod has not
// started slice 5b capture). The brain uses this to skip the frame pipeline gracefully
// until the capture hook is deployed.
#pragma once
#include "voyager/ShmChannels.hpp"

#include <cstdint>

namespace phyriad::voyager {

class FrameTap {
public:
    FrameTap() noexcept = default;

    // Attempt to open the named frame region as consumer. Non-fatal: returns false when
    // the region is not found (mod not yet publishing). Resets counters on open.
    [[nodiscard]] bool open(const char* name = shm::kFrameName) noexcept;
    [[nodiscard]] bool is_open() const noexcept { return region_.is_open(); }

    // Read the latest consistent frame into *out. Optionally copies scalar metadata into
    // *hdr (atomic fields are not copied). Returns true when a fresh frame was obtained.
    // On a torn seqlock read, increments seqlock_retries and returns false (caller may
    // retain its previous snapshot).
    //
    // noexcept, zero-alloc (D-2/D-7).
    [[nodiscard]] bool try_latest(shm::FramePayload* out,
                                  shm::FrameHeader*  hdr = nullptr) noexcept;

    // ── Instrumentation counters (D-11 — gate the §5.5 Phyriad FR decision) ────────
    // Single brain thread accesses these; no atomics needed.
    std::uint64_t frames_read     = 0u;  // successful try_read_consistent calls
    std::uint64_t seqlock_retries = 0u;  // failed try_read_consistent (all 3 torn reads)

private:
    shm::FrameRegion region_{};
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
