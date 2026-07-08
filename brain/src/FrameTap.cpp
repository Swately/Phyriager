// apps/voyager_agent/src/FrameTap.cpp
// FrameTap implementation — brain-side SHM frame consumer (FR-PHYRIAGER-5, slice 5a).
// See FrameTap.hpp for the contract.
//
// Reuses ipc::ShmRegion<FrameHeader, FramePayload> (D-12).
// Frame POD contract from ShmChannels.hpp (D-16).
// open() is non-fatal: returns false when the region is absent (mod 5b not yet deployed).
#include "voyager/FrameTap.hpp"

namespace phyriad::voyager {

bool FrameTap::open(const char* name) noexcept {
    auto r = shm::FrameRegion::open(
        name ? name : shm::kFrameName,
        shm::kFrameMagic,
        shm::kFrameVersion);
    if (!r) return false;           // region absent or magic/version mismatch — non-fatal
    region_          = std::move(*r);
    frames_read      = 0u;
    seqlock_retries  = 0u;
    return true;
}

bool FrameTap::try_latest(shm::FramePayload* out, shm::FrameHeader* hdr) noexcept {
    if (!out || !region_.is_open()) return false;

    if (region_.try_read_consistent(out)) {
        ++frames_read;
        // Copy scalar metadata fields individually — atomic members (seq, agent_pid)
        // cannot be portably memcpy'd, so we read only the plain data fields.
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

    // try_read_consistent exhausted its 3 internal spin attempts — write window
    // overlapped the read. Increment the D-11 counter and let the caller use its
    // prior snapshot.
    ++seqlock_retries;
    return false;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
