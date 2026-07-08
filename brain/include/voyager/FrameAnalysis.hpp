// apps/voyager_agent/include/voyager/FrameAnalysis.hpp
// FrameAnalysis — backend-swappable seam for the Vista-2 analysis layer (FR-PHYRIAGER-5 §5.3).
//
// Backend A ("Planner-that-sees", slice 5c): encode a FramePayload as PNG→base64 so the
// planner's /api/chat request to a VLM (e.g. qwen2.5-vl:7b) includes the player's current
// view.  The model is model-agnostic: set PHYRIAGER_OLLAMA_MODEL env to the VLM tag.
//
// encode_frame_b64_png: RGB frame → deflate-stored PNG → base64 (URL-safe chars, no wrapping).
// Returns the number of base64 characters written (0 on failure or empty frame).
//
// Implementation: uses the minimal stb_image_write.h subset vendorized at
// apps/voyager_agent/third_party/stb_image_write.h (original by Sean Barrett,
// Public Domain / MIT).  STB_IMAGE_WRITE_IMPLEMENTATION is defined in
// VoyagerPlannerLogic.cpp (the single TU that calls this function).
//
// Dogma compliance:
//   D-2 zero-alloc: encode runs in TU-static scratch buffers in VoyagerPlannerLogic.cpp.
//   D-9 noexcept:   encode_frame_b64_png is noexcept.
#pragma once
#include "voyager/ShmChannels.hpp"
#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

// Encode an arbitrary RGB pixel buffer (w×h×channels) into PNG (deflate stored) then
// base64-encode the PNG bytes into `out_b64` (NUL-terminated, no line wrapping).
//
// FR-PHYRIAGER-6: this is the dimensioned encoder shared by SCOUT (256²) and INSPECT
// (512² NATIVE — the hi-res frame is sent to the VLM at full resolution, not downsampled).
//
// pixels:   row-major RGB (or w×h×channels) buffer, w*h*channels bytes.
// w, h:     image dimensions in pixels.
// channels: 3 for RGB.
// flip_v:   true → walk rows in reverse (GL bottom-up → top-down PNG).
// out_b64:  caller-supplied buffer. 256² needs ≥ 280000 B; 512² needs ≥ 1_100_000 B.
// out_cap:  capacity of out_b64 in bytes (including NUL).
//
// Returns:  number of base64 chars written (>0 = success), 0 on failure (incl. a frame
//           whose PNG exceeds the TU-static scratch in VoyagerPlannerLogic.cpp).
// noexcept: encodes into TU-static scratch; never throws.
int encode_rgb_b64_png(const std::uint8_t* pixels,
                        std::uint32_t       w,
                        std::uint32_t       h,
                        std::uint32_t       channels,
                        bool                flip_v,
                        char*               out_b64,
                        std::size_t         out_cap) noexcept;

// Thin wrapper for the SCOUT path: encode a 256×256×3 FramePayload (uses flip_v from hdr).
// Returns the number of base64 chars written (0 on failure).
int encode_frame_b64_png(const shm::FramePayload& frame,
                          const shm::FrameHeader*   hdr,
                          char*                     out_b64,
                          std::size_t               out_cap) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
