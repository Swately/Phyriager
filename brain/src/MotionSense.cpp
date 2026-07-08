// brain/src/MotionSense.cpp
// S10 MotionSense — FG-adapted motion / contour sense (CPU). See MotionSense.hpp for the full
// derivation of the pure-rotation homography, the compensate-before-Sobel rationale, and the
// translation-parallax honest wall. This file is the numerics.
#include "voyager/MotionSense.hpp"

#include <cmath>
#include <cstdint>

namespace phyriad::voyager {

namespace {

constexpr float kPi = 3.14159265358979323846f;

// Row-major 3×3 multiply: out = a · b. (Used once per frame — clarity over micro-opt.)
void mat3_mul(const float a[9], const float b[9], float out[9]) noexcept {
    for (int r = 0; r < 3; ++r)
        for (int c = 0; c < 3; ++c)
            out[r * 3 + c] = a[r * 3 + 0] * b[0 * 3 + c]
                           + a[r * 3 + 1] * b[1 * 3 + c]
                           + a[r * 3 + 2] * b[2 * 3 + c];
}

// World-from-camera rotation R_wc(yaw,pitch) = Ry(yaw)·Rx(pitch) in the camera frame
// (+x right, +y down, +z forward). Derived closed-form (see MotionSense.hpp):
//   [ cθ,     sθ·sφ,  sθ·cφ ]
//   [ 0,      cφ,    -sφ    ]
//   [ -sθ,    cθ·sφ,  cθ·cφ ]
void rot_wc(float yaw_deg, float pitch_deg, float out[9]) noexcept {
    const float th = yaw_deg   * (kPi / 180.0f);
    const float ph = pitch_deg * (kPi / 180.0f);
    const float ct = std::cos(th), st = std::sin(th);
    const float cp = std::cos(ph), sp = std::sin(ph);
    out[0] = ct;      out[1] = st * sp;  out[2] = st * cp;
    out[3] = 0.0f;    out[4] = cp;       out[5] = -sp;
    out[6] = -st;     out[7] = ct * sp;  out[8] = ct * cp;
}

// Focal length in pixels from the vertical FOV: f = (H/2) / tan(FOV_v / 2).
float focal_px() noexcept {
    return (static_cast<float>(MotionSense::kH) * 0.5f)
         / std::tan(MotionSense::kFovVDeg * 0.5f * (kPi / 180.0f));
}

// Clamped bilinear sample of a gray buffer (kW×kH). Out-of-range coords clamp to the border
// (the newly-revealed image edge under rotation is clamp-extrapolated — see the honest wall).
float sample_bilinear(const std::uint8_t* g, float x, float y) noexcept {
    if (x < 0.0f) x = 0.0f; else if (x > MotionSense::kW - 1.0f) x = MotionSense::kW - 1.0f;
    if (y < 0.0f) y = 0.0f; else if (y > MotionSense::kH - 1.0f) y = MotionSense::kH - 1.0f;
    const int   x0 = static_cast<int>(x);
    const int   y0 = static_cast<int>(y);
    const int   x1 = (x0 + 1 < MotionSense::kW) ? x0 + 1 : x0;
    const int   y1 = (y0 + 1 < MotionSense::kH) ? y0 + 1 : y0;
    const float fx = x - static_cast<float>(x0);
    const float fy = y - static_cast<float>(y0);
    const float a = g[y0 * MotionSense::kW + x0];
    const float b = g[y0 * MotionSense::kW + x1];
    const float c = g[y1 * MotionSense::kW + x0];
    const float d = g[y1 * MotionSense::kW + x1];
    const float top = a + (b - a) * fx;
    const float bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}

// Sobel edge magnitude approx (|gx|+|gy|) at interior pixel (x,y) of a gray buffer.
inline int sobel_mag(const std::uint8_t* g, int x, int y) noexcept {
    const int i = y * MotionSense::kW + x;
    const int tl = g[i - MotionSense::kW - 1], tc = g[i - MotionSense::kW], tr = g[i - MotionSense::kW + 1];
    const int ml = g[i - 1],                                                  mr = g[i + 1];
    const int bl = g[i + MotionSense::kW - 1], bc = g[i + MotionSense::kW], br = g[i + MotionSense::kW + 1];
    const int gx = (tr + 2 * mr + br) - (tl + 2 * ml + bl);
    const int gy = (bl + 2 * bc + br) - (tl + 2 * tc + tr);
    return std::abs(gx) + std::abs(gy);
}

} // namespace

// ── Exposed projection ──────────────────────────────────────────────────────────────────
void MotionSense::build_homography(float yaw_prev_deg, float pitch_prev_deg,
                                   float yaw_cur_deg,  float pitch_cur_deg,
                                   float out_h[9]) noexcept {
    const float f   = focal_px();
    const float cx0 = static_cast<float>(kW) * 0.5f;
    const float cy0 = static_cast<float>(kH) * 0.5f;

    float Rp[9], Rc[9];
    rot_wc(yaw_prev_deg, pitch_prev_deg, Rp);
    rot_wc(yaw_cur_deg,  pitch_cur_deg,  Rc);

    // R_delta = R_wc(prev)^T · R_wc(cur)  (prev-camera-from-current-camera).
    float Rpt[9] = { Rp[0], Rp[3], Rp[6], Rp[1], Rp[4], Rp[7], Rp[2], Rp[5], Rp[8] };
    float Rd[9];
    mat3_mul(Rpt, Rc, Rd);

    // H = K · R_delta · K^{-1}.
    const float K[9]    = { f, 0.0f, cx0,  0.0f, f, cy0,  0.0f, 0.0f, 1.0f };
    const float Kinv[9] = { 1.0f / f, 0.0f, -cx0 / f,  0.0f, 1.0f / f, -cy0 / f,  0.0f, 0.0f, 1.0f };
    float M[9];
    mat3_mul(Rd, Kinv, M);
    mat3_mul(K,  M,    out_h);
}

bool MotionSense::apply_homography(const float h[9], float u, float v,
                                   float* u_prev, float* v_prev) noexcept {
    const float a = h[0] * u + h[1] * v + h[2];
    const float b = h[3] * u + h[4] * v + h[5];
    const float c = h[6] * u + h[7] * v + h[8];
    if (c <= 1e-6f) return false;   // ray behind the image plane — no data
    *u_prev = a / c;
    *v_prev = b / c;
    return true;
}

bool MotionSense::reproject_prev(float u, float v,
                                 float yaw_prev_deg, float pitch_prev_deg,
                                 float yaw_cur_deg,  float pitch_cur_deg,
                                 float* u_prev, float* v_prev) noexcept {
    float h[9];
    build_homography(yaw_prev_deg, pitch_prev_deg, yaw_cur_deg, pitch_cur_deg, h);
    return apply_homography(h, u, v, u_prev, v_prev);
}

// ── The per-frame pipeline ────────────────────────────────────────────────────────────────
int MotionSense::feed(const std::uint8_t* rgb, std::uint32_t w, std::uint32_t h, std::uint64_t seq,
                      float yaw_deg, float pitch_deg,
                      float px, float py, float pz, std::uint64_t tick) noexcept {
    processed_ = false;

    // Guard: only the fixed 384×216 SCOUT frame is supported (fixed buffers, D-4).
    if (!rgb || w != static_cast<std::uint32_t>(kW) || h != static_cast<std::uint32_t>(kH))
        return 0;

    // New-frame gate: a repeated seq returns the prior result WITHOUT recomputing (the caller
    // may poll freely; MotionSense runs its cost only on a genuinely new frame).
    if (have_seq_ && seq == last_seq_) return n_regions_;

    // Pass 1 — grayscale the RGB into the next ping-pong buffer.
    // Luma weights sum to 256 (77+150+29): for a gray source (R=G=B) this is EXACT identity.
    const int      nxt   = cur_ ^ 1;
    std::uint8_t*  g_new = gray_[nxt];
    for (int i = 0; i < kN; ++i) {
        const std::uint8_t* p = rgb + static_cast<std::size_t>(i) * 3u;
        g_new[i] = static_cast<std::uint8_t>((p[0] * 77 + p[1] * 150 + p[2] * 29) >> 8);
    }

    // First frame: nothing to diff — prime the prev buffers + pose and report no motion.
    if (!have_prev_) {
        have_prev_ = true;
        have_seq_  = true;
        last_seq_  = seq;
        cur_       = nxt;
        prev_yaw_ = yaw_deg;  prev_pitch_ = pitch_deg;
        prev_px_ = px;  prev_py_ = py;  prev_pz_ = pz;  prev_tick_ = tick;
        n_regions_ = 0;
        prevc_n_   = 0;
        processed_ = true;
        return 0;
    }

    const std::uint8_t* g_prev = gray_[cur_];   // the previous frame's gray

    // Inter-frame angular displacement Δrot (deg) — drives the rotation-scaled threshold below.
    // Yaw wraps to the shortest arc (Minecraft yaw is unbounded and can cross ±180). LIVE-VERIFIED
    // sign convention (raw Ry(yaw)·Rx(pitch), no flip) — see MotionSense.hpp's SIGN-CONVENTION note.
    float dyaw = yaw_deg - prev_yaw_;
    dyaw -= 360.0f * std::floor((dyaw + 180.0f) / 360.0f);   // → (-180, 180]
    const float dpitch = pitch_deg - prev_pitch_;
    const float drot   = std::sqrt(dyaw * dyaw + dpitch * dpitch);
    float rot_term = kRotThreshGain * drot;
    if (rot_term > kRotThreshCap) rot_term = kRotThreshCap;
    const int thresh_eff = kPixThresh + static_cast<int>(rot_term);   // Δrot=0 ⇒ base kPixThresh

    // Pass 2 — compensate the KNOWN rotation: warp g_prev into the current view via H.
    float H[9];
    build_homography(prev_yaw_, prev_pitch_, yaw_deg, pitch_deg, H);
    for (int y = 0; y < kH; ++y) {
        for (int x = 0; x < kW; ++x) {
            const int i = y * kW + x;
            float up, vp;
            if (apply_homography(H, static_cast<float>(x), static_cast<float>(y), &up, &vp))
                comp_[i] = static_cast<std::uint8_t>(sample_bilinear(g_prev, up, vp) + 0.5f);
            else
                comp_[i] = g_new[i];   // no-data → zero diff (no false motion)
        }
    }

    // Pass 3 — Sobel-edge diff (|Sobel(cur) − Sobel(comp)|), thresholded, into the block grid.
    for (int i = 0; i < kNBlocks; ++i) { blk_px_[i] = 0u; blk_sum_[i] = 0u; }
    for (int y = 1; y < kH - 1; ++y) {
        const int by = y / kBlock;
        for (int x = 1; x < kW - 1; ++x) {
            const int d = std::abs(sobel_mag(g_new, x, y) - sobel_mag(comp_, x, y));
            if (d > thresh_eff) {   // rotation-scaled: base kPixThresh + kRotThreshGain·Δrot (capped)
                const int b = by * kGW + (x / kBlock);
                ++blk_px_[b];
                blk_sum_[b] += static_cast<std::uint32_t>(d);
            }
        }
    }

    // Pass 4 — connected components (4-conn) over ACTIVE blocks (blk_px_ ≥ kBlockMinPx).
    for (int i = 0; i < kNBlocks; ++i) blk_label_[i] = -1;
    struct Comp { int nblk; double spx, sdiff, scx, scy; };
    constexpr int kMaxComp = 64;                 // bounded scratch (D-4); extra tiny blobs drop
    Comp comps[kMaxComp];
    int  ncomp = 0;

    for (int b0 = 0; b0 < kNBlocks; ++b0) {
        if (blk_px_[b0] < static_cast<std::uint16_t>(kBlockMinPx) || blk_label_[b0] >= 0) continue;
        if (ncomp >= kMaxComp) break;
        const int label = ncomp;
        Comp cc{0, 0.0, 0.0, 0.0, 0.0};
        int sp = 0;
        cc_stack_[sp++] = b0;
        blk_label_[b0]  = static_cast<std::int16_t>(label);
        while (sp > 0) {
            const int b  = cc_stack_[--sp];
            const int bx = b % kGW, by = b / kGW;
            const double pxn = static_cast<double>(blk_px_[b]);
            cc.nblk  += 1;
            cc.spx   += pxn;
            cc.sdiff += static_cast<double>(blk_sum_[b]);
            cc.scx   += pxn * (bx * kBlock + kBlock * 0.5);
            cc.scy   += pxn * (by * kBlock + kBlock * 0.5);
            // 4-connected neighbours
            const int nb[4] = { (bx > 0)       ? b - 1   : -1,
                                (bx < kGW - 1) ? b + 1   : -1,
                                (by > 0)       ? b - kGW : -1,
                                (by < kGH - 1) ? b + kGW : -1 };
            for (int k = 0; k < 4; ++k) {
                const int n = nb[k];
                if (n < 0) continue;
                if (blk_px_[n] >= static_cast<std::uint16_t>(kBlockMinPx) && blk_label_[n] < 0) {
                    blk_label_[n] = static_cast<std::int16_t>(label);
                    cc_stack_[sp++] = n;
                }
            }
        }
        comps[ncomp++] = cc;
    }

    // Select the largest kMaxRegions components by block count (partial selection sort).
    int order[kMaxComp];
    for (int i = 0; i < ncomp; ++i) order[i] = i;
    const int keep = (ncomp < kMaxRegions) ? ncomp : kMaxRegions;
    for (int i = 0; i < keep; ++i) {
        int best = i;
        for (int j = i + 1; j < ncomp; ++j)
            if (comps[order[j]].nblk > comps[order[best]].nblk) best = j;
        const int t = order[i]; order[i] = order[best]; order[best] = t;
    }

    // Translation-speed → confidence (shared by all regions this frame; the honest wall).
    const double dpx = static_cast<double>(px) - prev_px_;
    const double dpy = static_cast<double>(py) - prev_py_;
    const double dpz = static_cast<double>(pz) - prev_pz_;
    const double dist = std::sqrt(dpx * dpx + dpy * dpy + dpz * dpz);
    const double dt_s = (tick > prev_tick_) ? (static_cast<double>(tick - prev_tick_) / 20.0)
                                            : (1.0 / 20.0);
    const double speed = dist / dt_s;
    const double sr    = speed / static_cast<double>(kSpeedRef);
    const float  conf  = static_cast<float>(1.0 / (1.0 + sr * sr));

    // Build the reported regions; track dir against the PREVIOUS processed frame's centroids.
    n_regions_ = keep;
    for (int r = 0; r < keep; ++r) {
        const Comp& cc = comps[order[r]];
        const float cx = static_cast<float>(cc.scx / (cc.spx > 0.0 ? cc.spx : 1.0));
        const float cy = static_cast<float>(cc.scy / (cc.spx > 0.0 ? cc.spx : 1.0));
        Region& out = regions_[r];
        out.cx   = cx;
        out.cy   = cy;
        out.size = cc.nblk;
        out.mag  = static_cast<float>(cc.sdiff / (cc.spx > 0.0 ? cc.spx : 1.0));
        out.conf = conf;
        out.dir  = 0.0f;
        // Centroid-drift direction: nearest prev-frame region within kTrackRadius.
        float best_d2 = kTrackRadius * kTrackRadius;
        int   best_j  = -1;
        for (int j = 0; j < prevc_n_; ++j) {
            const float ddx = cx - prevc_x_[j];
            const float ddy = cy - prevc_y_[j];
            const float d2  = ddx * ddx + ddy * ddy;
            if (d2 < best_d2) { best_d2 = d2; best_j = j; }
        }
        if (best_j >= 0) {
            const float ddx = cx - prevc_x_[best_j];
            const float ddy = cy - prevc_y_[best_j];
            if (ddx != 0.0f || ddy != 0.0f) out.dir = std::atan2(ddy, ddx);
        }
    }

    // Save this frame's centroids for the NEXT frame's dir tracking.
    prevc_n_ = keep;
    for (int r = 0; r < keep; ++r) { prevc_x_[r] = regions_[r].cx; prevc_y_[r] = regions_[r].cy; }

    // Roll cross-frame state forward.
    cur_        = nxt;
    prev_yaw_   = yaw_deg;  prev_pitch_ = pitch_deg;
    prev_px_    = px;  prev_py_ = py;  prev_pz_ = pz;  prev_tick_ = tick;
    last_seq_   = seq;
    have_seq_   = true;
    processed_  = true;
    return n_regions_;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
