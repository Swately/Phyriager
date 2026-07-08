// apps/voyager_agent/tests/voyager_vision_test.cpp
// voyager_vision_test — FR-PHYRIAGER-5 encode pipeline + backend B digest tests.
//
// Backend A tests (encode_frame_b64_png — reused by the VLM describe worker):
//   T1 — solid-colour frame produces valid PNG→b64 output.
//   T2 — null/zero-capacity guard: returns 0, no crash.
//   T3 — flip_v=1 (GL bottom-up) produces different b64 from flip_v=0.
//
// Backend B tests (VLM describe worker + digest injection — 2026-05-31 pivot):
//   T4 — VLM describe body has "images" field and NO "tools" field (vision
//        models return HTTP 400 when tools is present — live finding).
//   T5 — when a VLM digest is available it appears as "vision: ..." in the
//        observation fragment that compose_prompt would inject.
//   T6 — empty digest → no "vision:" line injected.
//
// No Ollama, no SHM, no threads.  The VLM integration is exercised live.
#include "voyager/FrameAnalysis.hpp"
#include "voyager/ShmChannels.hpp"

#include <cstdio>
#include <cstring>
#include <cstdint>

using namespace phyriad::voyager;
using namespace phyriad::voyager::shm;

// Backend B test helpers — defined in VoyagerPlannerLogic.cpp; declared here.
namespace phyriad::voyager {
void vlm_test_set_digest(const char* digest) noexcept;
bool vlm_test_build_describe_body(const char* b64, char* out, std::size_t cap) noexcept;
bool vlm_test_observation_has_vision(const char* digest_to_set,
                                      char* out, std::size_t cap) noexcept;
} // namespace phyriad::voyager

namespace {
int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Fill the frame with a solid green (0,128,0) — easy to verify correctness.
static FramePayload make_solid_frame(uint8_t r, uint8_t g, uint8_t b) {
    FramePayload f{};
    for (std::size_t i = 0; i < frame::kBytes; i += frame::kC) {
        f.px[i+0] = r; f.px[i+1] = g; f.px[i+2] = b;
    }
    return f;
}
} // namespace

// T1 — base64 output is non-empty and starts with the PNG magic base64 prefix.
//      PNG signature bytes: {137,80,78,71,13,10,26,10}
//      Base64 of the first 6 bytes (first 8 input chars of b64): "iVBORw0K"
static void test_T1_encode_solid_frame() {
    static char b64[300000];
    FramePayload frame = make_solid_frame(0, 128, 0);   // solid green
    FrameHeader  hdr{};
    hdr.flip_v = 0;

    const int nb64 = encode_frame_b64_png(frame, &hdr, b64, sizeof(b64));
    check(nb64 > 0, "T1a: encode_frame_b64_png returns >0 chars for a solid frame");
    check(std::strncmp(b64, "iVBORw0K", 8) == 0,
          "T1b: first 8 b64 chars == PNG signature (iVBORw0K)");
    check(b64[nb64] == '\0', "T1c: output is NUL-terminated at the reported length");
    std::printf("  T1: %d b64 chars, head=%.16s\n", nb64, b64);
}

// T2 — null / zero-capacity guard: encode_frame_b64_png returns 0 and does not crash.
static void test_T2_null_guards() {
    static char b64[300000];
    FramePayload frame{};   // zero-initialised (all-black)
    FrameHeader  hdr{};

    // Null output buffer.
    int nb = encode_frame_b64_png(frame, &hdr, nullptr, sizeof(b64));
    check(nb == 0, "T2a: null out_b64 → returns 0 (no crash)");

    // Zero capacity.
    nb = encode_frame_b64_png(frame, &hdr, b64, 0u);
    check(nb == 0, "T2b: out_cap==0 → returns 0 (no crash)");

    // Valid call with null header (hdr is optional).
    nb = encode_frame_b64_png(frame, nullptr, b64, sizeof(b64));
    check(nb > 0, "T2c: null hdr is accepted (treated as flip_v=0)");
    check(std::strncmp(b64, "iVBORw0K", 8) == 0,
          "T2d: null hdr still produces a valid PNG prefix in b64");
}

// T3 — flip_v=1 produces different base64 than flip_v=0 for an asymmetric frame.
//      (A solid-colour frame would be identical flipped, so use a gradient.)
static void test_T3_flip() {
    static char b64_top[300000];
    static char b64_bot[300000];

    // Gradient: top rows are RED (255,0,0), bottom rows are BLUE (0,0,255).
    FramePayload frame{};
    const uint32_t half = frame::kH / 2u;
    for (uint32_t y = 0; y < frame::kH; ++y) {
        const bool top_half = (y < half);
        for (uint32_t x = 0; x < frame::kW; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * frame::kW + x) * frame::kC;
            frame.px[i+0] = top_half ? 255u : 0u;
            frame.px[i+1] = 0u;
            frame.px[i+2] = top_half ? 0u : 255u;
        }
    }

    FrameHeader hdr0{}; hdr0.flip_v = 0;
    FrameHeader hdr1{}; hdr1.flip_v = 1;

    const int n0 = encode_frame_b64_png(frame, &hdr0, b64_top, sizeof(b64_top));
    const int n1 = encode_frame_b64_png(frame, &hdr1, b64_bot, sizeof(b64_bot));

    check(n0 > 0 && n1 > 0, "T3a: both flip_v=0 and flip_v=1 encode successfully");
    check(std::strcmp(b64_top, b64_bot) != 0,
          "T3b: flip_v=1 (GL bottom-up) produces different b64 from flip_v=0 (asymmetric frame)");
    // Both must still start with the PNG magic.
    check(std::strncmp(b64_top, "iVBORw0K", 8) == 0, "T3c: flip_v=0 has PNG magic prefix");
    check(std::strncmp(b64_bot, "iVBORw0K", 8) == 0, "T3d: flip_v=1 has PNG magic prefix");
}

// ── T4 — VLM describe body has images, NO tools ────────────────────────────────
// qwen2.5-vl returns HTTP 400 on any request that includes "tools" — live finding
// 2026-05-31.  The VLM describe worker must NOT include "tools" in its body.
static void test_T4_vlm_body_no_tools() {
    char body[2048] = {};
    const bool ok = phyriad::voyager::vlm_test_build_describe_body("iVBORw0K", body, sizeof(body));
    check(ok, "T4a: vlm_test_build_describe_body returns true for valid b64 input");
    std::printf("  T4 body head: %.160s\n", body);
    check(std::strstr(body, "\"images\"") != nullptr,
          "T4b: VLM describe body contains '\"images\"' field (vision model needs the frame)");
    check(std::strstr(body, "\"tools\"") == nullptr,
          "T4c: VLM describe body has NO '\"tools\"' field (vision model cannot tool-call)");
    check(std::strstr(body, "\"stream\":false") != nullptr,
          "T4d: VLM describe body has 'stream:false' (single JSON response, not NDJSON)");
}

// ── T5 — digest injected as 'vision: ...' in the planner's user message ────────
static void test_T5_digest_injected() {
    char obs[256] = {};
    const bool has = phyriad::voyager::vlm_test_observation_has_vision(
        "dense forest, water ahead", obs, sizeof(obs));
    check(has, "T5a: non-empty VLM digest → vlm_test_observation_has_vision returns true");
    std::printf("  T5 injected fragment: %.120s\n", obs);
    check(std::strstr(obs, "vision:") != nullptr,
          "T5b: injected fragment contains 'vision:' prefix");
    check(std::strstr(obs, "forest") != nullptr,
          "T5c: injected fragment carries the VLM digest content");
}

// ── T6 — empty digest → no vision line ─────────────────────────────────────────
static void test_T6_no_digest_no_vision() {
    char obs[256] = {};
    const bool has = phyriad::voyager::vlm_test_observation_has_vision("", obs, sizeof(obs));
    check(!has, "T6a: empty digest → vlm_test_observation_has_vision returns false");
    check(std::strstr(obs, "vision:") == nullptr,
          "T6b: no 'vision:' in fragment when digest is empty");
}

int main() {
    std::puts("=== voyager_vision_test (FR-PHYRIAGER-5 encode + backend B digest) ===");
    test_T1_encode_solid_frame();
    test_T2_null_guards();
    test_T3_flip();
    test_T4_vlm_body_no_tools();
    test_T5_digest_injected();
    test_T6_no_digest_no_vision();
    if (failures == 0) {
        std::puts("\nvoyager_vision_test: all checks PASS.");
        return 0;
    }
    std::fprintf(stderr, "\nvoyager_vision_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
