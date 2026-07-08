// brain/include/voyager/MotionSense.hpp
// S10 — MotionSense: FG-adapted motion / contour perception for Phyriager's regime.
//
// ADAPTATION, NOT TRANSPLANT ([feedback-adapt-not-transplant], ADVANCEMENT_GRAPH §S10):
// this re-derives PhyriadFG's two mechanisms — the Sobel EDGE FIELD and the GME
// (global-motion-estimation) OBJECT/BACKGROUND separation — for a completely different
// operating point. It shares NO code with FG (no Vulkan, no vendored FG source).
//
//   FG regime                         Phyriager regime (here)
//   ---------------------------------  ------------------------------------------------
//   1080p+ @ 60-240 Hz, GPU compute    384×216 RGB @ ~5 Hz, CPU-only, fixed buffers
//   camera motion ESTIMATED (GME)      camera rotation is KNOWN (perception yaw/pitch)
//   optical-flow warp                  closed-form pure-rotation homography (exact)
//
// WHY KNOWN-ROTATION MAKES THIS TRACTABLE: FG spends most of its motion budget ESTIMATING
// the global camera transform so it can subtract it and keep only object motion. Here the
// brain already KNOWS the camera's yaw/pitch at each tick (it is what the brain COMMANDED,
// echoed back in the perception snapshot). So the global rotation is not estimated — it is
// reprojected EXACTLY. What survives the subtraction is residual motion: things that moved
// in the world (mobs, dropped items, the swung tool) and translation parallax.
//
// ── THE MATH (documented so it can be verified first-hand) ──────────────────────────────
// Pinhole camera, principal point at the image centre (cx0,cy0)=(W/2,H/2), square pixels.
// Vertical FOV = kFovVDeg (110°, Minecraft "Quake Pro" — the capture FOV); the focal length
// in pixels is  f = (H/2) / tan(FOV_v/2).  Horizontal FOV follows from the 16:9 aspect
// (fx == fy == f; the wider W/2 span gives the wider horizontal angle — no separate fx).
//
// Camera frame: +x right, +y DOWN (image-v grows downward), +z FORWARD into the scene
// (right-handed: x×y = z). World-from-camera rotation for a look (yaw θ, pitch φ):
//     R_wc(θ,φ) = Ry(θ) · Rx(φ)
//     Ry(θ) = [[ cθ, 0, sθ],[0,1,0],[-sθ,0, cθ]]   (yaw about the y/down axis)
//     Rx(φ) = [[1,0,0],[0, cφ,-sφ],[0, sφ, cφ]]    (pitch about the x/right axis)
// A pure camera rotation from the PREVIOUS look to the CURRENT look maps a current-frame
// ray d_cur into the previous camera frame by
//     R_delta = R_wc(prev)^T · R_wc(cur)          (prev-camera-from-current-camera)
// and the corresponding PIXEL homography (current pixel → previous pixel) is
//     H = K · R_delta · K^{-1},   K = [[f,0,cx0],[0,f,cy0],[0,0,1]]
// For a current pixel (u,v):  [a,b,c]^T = H·[u,v,1]^T,  (u_prev,v_prev) = (a/c, b/c).
// H is rebuilt ONCE per frame (a 3×3 product); the per-pixel cost is 6 mul + 2 div.
// reproject_prev() below IS this map, exposed so the gate test can synthesize an exact
// rotation-warped frame pair with the SAME projection the compensator inverts.
//
// SIGN-CONVENTION — YAW LIVE-VERIFIED (2026-07-08), PITCH STILL UNVALIDATED. The gate test
// only proves SELF-consistency (the compensator exactly inverts a pair synthesized with this
// same R_wc, so it passes for ANY internally-consistent sign). To break the ambiguity, a REAL
// rotation-only frame pair was captured from the live grifo (raw SHM RGB — flip_v==0, so what
// MotionSense consumes matches /frame.png — tick-aligned with the perception yaw/pitch) and the
// four sign conventions were scored by residual moved-pixel count on a pure +45° yaw whip
// (dyaw=45.000, dpitch=0.000, dpos=0.0000). Lower = better; the CORRECT convention aligns
// prev→cur and minimises the residual:
//     no compensation .............. 3582 moved px   (raw prev vs cur, scale reference)
//     (a) as-is  Ry(+yaw)·Rx(+pitch)  1511 moved px   ← WINNER (halves the residual)
//     (b) yaw negated ............... 2397 moved px   (warps the WRONG way — worse)
//     (c) pitch negated ............. 1511 moved px   (== (a): dpitch=0 here, so no-op)
//     (d) both negated .............. 2397 moved px   (== (b))
// So the RAW-Minecraft convention Ry(yaw)·Rx(pitch) is correct for YAW — NO sign flip. PITCH
// could NOT be live-verified: this agent holds pitch at 0 (level) and rotates in discrete 45°
// yaw steps, so every captured pair had dpitch==0. The pitch sign is left as-is (unchanged, no
// evidence against it; flipping it blind would be unjustified) and remains a live-open gap.
// The FOV (kFovVDeg) is likewise the assumed capture value, not a measured one.
//
// ── THE ROTATION-RESIDUAL WALL (why the winner still needed a threshold fix) ──────────────
// Even the CORRECT sign left 1511 residual moved px on that 45° whip — enough to flood all 16
// reported regions (62 active blocks) at conf=1.0, the exact "full-field CENTRAL bursts" symptom
// seen in telemetry. This residual is NOT object motion: a 45°-in-~170 ms whip warps sharp MC
// texture so far that bilinear resampling cannot reproduce the current frame's edges (plus a
// band of newly-revealed / disoccluded border), leaving a large, IRREDUCIBLE per-pixel Sobel
// difference across the whole frame — central, because interior sharp texture dominates it.
// Measured threshold sweep on that real pair (winner convention, active blocks = blocks with
// ≥ kBlockMinPx moved px):  T=150→64,  T=250→21,  T=300→11,  T=350→1,  T=500→0.
// FIX: the per-pixel threshold rises with the inter-frame angular displacement Δrot (deg) —
//   thresh_eff = kPixThresh + min(kRotThreshGain·Δrot, kRotThreshCap)
// so a fast whip (Δrot≈45° → thresh_eff≈510) rejects the resampling flood while a stationary /
// slowly-panning view keeps the sensitive base threshold. This is the rotation analogue of the
// translation-speed conf wall below (the "stop to look" reflex extended to "don't whip your view
// and expect to spot a mob"): what SURVIVES the raised threshold under rotation is a genuinely
// strong edge-difference, so its conf is left intact rather than double-penalised. Calibrated
// from ONE real operating point (45° — this agent's atomic look-around step); the slope is a
// linear fit through (0°,150) and (45°,~510), not a multi-angle measurement (honest gap).
//
// PIPELINE ORDER — a deliberate departure from the FG arrow order, DOCUMENTED:
// FG (and the §S10 sketch) reads "grayscale → Sobel → compensate → diff". We compensate
// BEFORE Sobel instead — warp the previous GRAY frame into the current view, THEN Sobel
// both. Reason: image warping does NOT commute with the Sobel operator (Sobel of a warped
// image ≠ warp of the Sobel field), so warping the edge field leaks a resampling residual
// straight through the compensation gate. Warping gray first makes the known-rotation
// cancellation EXACT: for a pure rotation the compensated-prev-gray equals the current
// gray pixel-for-pixel (identical bilinear taps of the same source), so both Sobel fields
// are identical and the diff is exactly zero → zero regions. Still an "edge field" motion
// signal (Sobel of the rotation-aligned difference); the object/background separation is
// preserved.
//
//   per NEW frame.v1 seq:
//     grayscale(rgb)                    → gray_cur
//     warp gray_prev by H (bilinear)    → gray_comp      (compensate the KNOWN rotation)
//     |Sobel(gray_cur) − Sobel(gray_comp)| per pixel, thresholded
//     accumulate into an 8×8-block grid → connected components (4-conn, fixed caps, D-4)
//     → regions {cx,cy (frame px), size (blocks), mag, dir, conf}
//
// ── THE HONEST WALL (confidence gating) ─────────────────────────────────────────────────
// Rotation is compensated EXACTLY. TRANSLATION parallax is NOT — when the agent walks, the
// world shifts by an amount that depends on each pixel's (unknown) depth, which a pure-
// rotation homography cannot undo. So a moving camera smears background parallax into the
// residual and manufactures false regions. `conf` scales DOWN with the agent's translation
// SPEED (|Δpos|/Δt): conf ≈ 1 when stationary, decaying toward 0 while sprinting. This is
// the machine analogue of "stop to look" — the OBSERVE→DECIDE→COMMIT cycle's stationary
// phase is exactly when MotionSense is trustworthy. Consumers should weight regions by conf
// (a low-conf region while moving is probably parallax, not a mob).
//
// Dogmas: fixed buffers sized for 384×216 (D-4 caps); zero heap on the steady path (all
// buffers are members — D-2/D-7); noexcept (D-9); runs ONLY on a new frame seq (the caller
// gates the ~5 Hz cadence). Budget < 2 ms/frame CPU (measured + printed by the test).
#pragma once
#include <cstdint>

namespace phyriad::voyager {

class MotionSense {
public:
    // ── Fixed geometry (D-4). The SCOUT frame is 384×216 RGB (ShmChannels frame::kW/kH). ──
    static constexpr int kW      = 384;
    static constexpr int kH      = 216;
    static constexpr int kN      = kW * kH;          // 82944 pixels
    static constexpr int kBlock  = 8;                // coarse connected-component grid cell (px)
    static constexpr int kGW     = kW / kBlock;      // 48 grid columns
    static constexpr int kGH     = kH / kBlock;      // 27 grid rows
    static constexpr int kNBlocks = kGW * kGH;       // 1296 grid cells
    static constexpr int kMaxRegions = 16;           // reported-region cap (D-4)

    // Capture FOV (vertical) — Minecraft "Quake Pro". The one geometry tunable.
    static constexpr float kFovVDeg = 110.0f;

    // Tuning (all fixed; see MotionSense.cpp for the rationale on each).
    static constexpr int   kPixThresh   = 150;   // base per-pixel |Δedge| above this = "moved" (Δrot=0)
    static constexpr int   kBlockMinPx  = 10;    // moved-px in an 8×8 block (of 64) to call it active
    static constexpr int   kMinBlocks   = 1;     // smallest reported region (blocks)
    static constexpr float kTrackRadius = 64.0f; // px: match a region to a prev-frame region for dir
    static constexpr float kSpeedRef    = 2.5f;  // m/s: conf = 1/(1+(speed/kSpeedRef)^2)
    // Rotation-scaled threshold (LIVE-CALIBRATED — see "THE ROTATION-RESIDUAL WALL" above):
    // thresh_eff = kPixThresh + min(kRotThreshGain·Δrot_deg, kRotThreshCap). A fast camera whip
    // leaves an irreducible resampling+disocclusion residual on sharp texture; without this it
    // floods the frame with false CENTRAL regions (measured: 45° whip → 62 blocks, all 16 regions).
    static constexpr float kRotThreshGain = 8.0f;   // + per-pixel threshold per degree of Δrot
    static constexpr float kRotThreshCap  = 480.0f; // cap on the rotation term (≈ a 60° whip)

    struct Region {
        float cx, cy;   // centroid in FRAME pixels
        int   size;     // number of active 8×8 blocks in the component
        float mag;      // mean per-pixel |Δedge| over the component's moved pixels
        float dir;      // motion direction in radians (atan2(dy,dx)); 0 when not trackable
        float conf;     // 0..1 confidence — scaled DOWN by the agent's translation speed
    };

    MotionSense() noexcept = default;
    MotionSense(const MotionSense&)            = delete;   // large fixed buffers; non-copyable
    MotionSense& operator=(const MotionSense&) = delete;

    // Feed one frame. Does real work ONLY when `seq` differs from the last processed seq
    // (a repeated seq returns the prior result untouched — the caller may poll freely).
    // On a new seq: grayscale → rotation-compensate the prev frame → Sobel-edge diff →
    // block-cluster → regions. The FIRST new frame has no predecessor, so it yields 0
    // regions (it only primes the prev buffers). Returns the number of regions found.
    //
    //   rgb        : row-major RGB, w*h*3 bytes (FramePayload::px)
    //   w,h        : must equal kW,kH (fixed buffers); a mismatch is a no-op returning 0
    //   seq        : monotonic frame id (frame stamp_ns / game_tick) — the new-frame gate
    //   yaw_deg,pitch_deg : the camera look at capture (perception snapshot) — the KNOWN rotation
    //   px,py,pz   : the agent's world position — for the translation-speed conf gate
    //   tick       : game tick (for Δt in the speed estimate; 20 ticks = 1 s)
    //
    // noexcept, zero-alloc steady state (D-2/D-7/D-9).
    int feed(const std::uint8_t* rgb, std::uint32_t w, std::uint32_t h, std::uint64_t seq,
             float yaw_deg, float pitch_deg,
             float px, float py, float pz, std::uint64_t tick) noexcept;

    // Results of the LAST processed frame.
    int           region_count()  const noexcept { return n_regions_; }
    const Region* regions()        const noexcept { return regions_; }
    // True iff the most recent feed() actually processed a new frame (vs skipped a repeat).
    bool          processed_last() const noexcept { return processed_; }

    // ── Exposed projection (so tests can build an EXACT rotation-warped pair) ────────────
    // The 3×3 pixel homography H = K·R_delta·K^{-1} for a pure camera rotation from
    // (yaw_prev,pitch_prev) to (yaw_cur,pitch_cur), row-major into out_h[9].
    static void build_homography(float yaw_prev_deg, float pitch_prev_deg,
                                 float yaw_cur_deg,  float pitch_cur_deg,
                                 float out_h[9]) noexcept;
    // Apply H to a current-frame pixel (u,v). Writes the previous-frame subpixel location.
    // Returns false when the ray falls behind the image plane (c ≤ 0) — a no-data pixel.
    static bool apply_homography(const float h[9], float u, float v,
                                 float* u_prev, float* v_prev) noexcept;
    // Convenience: build_homography + apply_homography in one call (used by the gate test to
    // synthesize frame B from frame A with the identical map the compensator inverts).
    static bool reproject_prev(float u, float v,
                               float yaw_prev_deg, float pitch_prev_deg,
                               float yaw_cur_deg,  float pitch_cur_deg,
                               float* u_prev, float* v_prev) noexcept;

private:
    // Ping-pong gray buffers: gray_[cur_^0..1] this frame, gray_[cur_^1] the previous frame.
    std::uint8_t gray_[2][kN] = {};
    std::uint8_t comp_[kN]    = {};   // the rotation-compensated previous gray (bilinear warp)
    int          cur_         = 0;    // index of the current gray buffer

    // Per-block accumulators (rebuilt each processed frame).
    std::uint16_t blk_px_[kNBlocks]   = {};   // moved-pixel count in the block
    std::uint32_t blk_sum_[kNBlocks]  = {};   // sum of |Δedge| over moved pixels
    std::int16_t  blk_label_[kNBlocks] = {};  // connected-component label (-1 = none)
    int           cc_stack_[kNBlocks] = {};   // flood-fill stack (bounded by kNBlocks)

    // Reported regions of the last processed frame.
    Region        regions_[kMaxRegions] = {};
    int           n_regions_ = 0;

    // Cross-frame state.
    bool          have_prev_  = false;   // a previous frame has been grayscaled
    bool          have_seq_   = false;   // last_seq_ is meaningful
    std::uint64_t last_seq_   = 0u;
    float         prev_px_ = 0.0f, prev_py_ = 0.0f, prev_pz_ = 0.0f;
    std::uint64_t prev_tick_  = 0u;
    float         prev_yaw_ = 0.0f, prev_pitch_ = 0.0f;
    bool          processed_  = false;

    // Previous processed frame's region centroids (for dir tracking).
    float         prevc_x_[kMaxRegions] = {};
    float         prevc_y_[kMaxRegions] = {};
    int           prevc_n_ = 0;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
