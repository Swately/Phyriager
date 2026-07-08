// apps/voyager_agent/src/FrameHiTap.cpp
// FrameHiTap implementation — brain-side SHM hi-res frame consumer (FR-PHYRIAGER-6).
//
// Mirrors FrameTap.cpp (FR-5 5a) for the framehi.v1 region.
// open() is non-fatal: returns false when the region is absent (mod not yet publishing
// hi-res frames — INSPECT gracefully degrades to SCOUT quality in that case).
#include "voyager/FrameHiTap.hpp"

namespace phyriad::voyager {

bool FrameHiTap::open(const char* name) noexcept {
    auto r = shm::FrameHiRegion::open(
        name ? name : shm::kFrameHiName,
        shm::kFrameHiMagic,
        shm::kFrameHiVersion);
    if (!r) return false;
    region_          = std::move(*r);
    frames_read      = 0u;
    seqlock_retries  = 0u;
    return true;
}

bool FrameHiTap::try_latest(shm::FrameHiPayload* out, shm::FrameHeader* hdr) noexcept {
    if (!out || !region_.is_open()) return false;

    if (region_.try_read_consistent(out)) {
        ++frames_read;
        if (hdr) {
            const shm::FrameHeader& src = region_.header();
            hdr->magic     = src.magic;
            hdr->version   = src.version;
            hdr->w         = src.w;
            hdr->h         = src.h;
            hdr->channels  = src.channels;
            hdr->game_tick = src.game_tick;
            hdr->stamp_ns  = src.stamp_ns;
            hdr->flip_v    = src.flip_v;
        }
        return true;
    }
    ++seqlock_retries;
    return false;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
