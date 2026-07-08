// apps/voyager_agent/include/voyager/FrameHiTap.hpp
// Brain-side latest-value reader for phyriager.framehi.v1 (512×512 hi-res frame).
//
// FR-PHYRIAGER-6: the INSPECT mode tap.  Mirrors FrameTap (FR-5 5a) but wraps
// FrameHiRegion (ShmRegion<FrameHeader, FrameHiPayload>).
//
// The mod creates framehi.v1 and writes into it ONLY when RawCommand.inspect==1.
// The brain opens this region non-fatally (returns false when absent — INSPECT
// degrades to SCOUT quality when the mod has not yet deployed the hi-res capture).
//
// current_seq(): reads the seqlock counter so the VLM worker can implement the
// capture-handshake (wait for seq to advance ≥2 after setting inspect=1).
//
// D-2 zero-alloc; D-7 noexcept; D-12 reuses ipc::ShmRegion (same as FrameTap).
#pragma once
#include "voyager/ShmChannels.hpp"
#include <phyriad/hal/MemoryOrder.hpp>   // hal::stat_load_relaxed (D-8)
#include <cstdint>

namespace phyriad::voyager {

class FrameHiTap {
public:
    FrameHiTap() noexcept = default;

    // Attempt to open the hi-res frame region as consumer (non-fatal).
    // Returns false when the region is absent (mod hi-res capture not yet deployed).
    [[nodiscard]] bool open(const char* name = shm::kFrameHiName) noexcept;
    [[nodiscard]] bool is_open() const noexcept { return region_.is_open(); }

    // Read the latest consistent hi-res frame into *out.
    // Optionally copies scalar metadata into *hdr.
    // noexcept, zero-alloc (D-2/D-7).
    [[nodiscard]] bool try_latest(shm::FrameHiPayload* out,
                                   shm::FrameHeader*    hdr = nullptr) noexcept;

    // Read the current seqlock counter (relaxed; used for INSPECT handshake).
    // Returns 0 when the region is not open.
    [[nodiscard]] std::uint32_t current_seq() const noexcept {
        if (!region_.is_open()) return 0u;
        return phyriad::hal::stat_load_relaxed(region_.header().seq);
    }

    // Instrumentation counters.
    std::uint64_t frames_read     = 0u;
    std::uint64_t seqlock_retries = 0u;

private:
    shm::FrameHiRegion region_{};
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
