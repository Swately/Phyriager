// brain/tests/voyager_motion_test.cpp
// S10 gates for MotionSense (FG-adapted, CPU rotation-compensated motion/contour sense).
// Drives MotionSense directly with SYNTHETIC frames (no SHM / no game):
//   (a) pure-rotation pair (frame B = frame A reprojected by a KNOWN yaw/pitch delta, via the
//       SAME projection the compensator inverts) ⇒ ZERO regions      — THE compensation gate
//   (b) a bright blob translating on a textured background ⇒ exactly 1 region, centroid in
//       tolerance, dir sign correct (moving +x ⇒ dir ≈ 0)
//   (c) an identical pair (new seq, same pixels, stationary) ⇒ ZERO regions
//   (d) per-frame cost measured + PRINTED in µs (budget < 2000 µs; asserts only if wildly over)
//   (e) conf drops when the agent is fed a large position delta (translation-parallax gate)
//
// Not validated here: LIVE frames (needs the running game + capture hook) — synthetic only.
#include "voyager/MotionSense.hpp"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <vector>

using phyriad::voyager::MotionSense;

namespace {

constexpr int W = MotionSense::kW;   // 384
constexpr int H = MotionSense::kH;   // 216

int g_fail = 0;
void check(bool ok, const char* what) {
    std::printf("  [%s] %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) ++g_fail;
}

using Frame = std::vector<std::uint8_t>;   // W*H*3, row-major RGB

Frame make_frame() { return Frame(static_cast<std::size_t>(W) * H * 3, 0u); }

inline void put_gray(Frame& f, int x, int y, std::uint8_t v) {
    const std::size_t i = (static_cast<std::size_t>(y) * W + x) * 3u;
    f[i] = v; f[i + 1] = v; f[i + 2] = v;
}
inline std::uint8_t get_r(const Frame& f, int x, int y) {
    return f[(static_cast<std::size_t>(y) * W + x) * 3u];
}

// Clamped bilinear on the R channel — IDENTICAL formula to MotionSense::sample_bilinear so the
// rotation gate cancels EXACTLY (frame B built here == the compensator's warped-prev, pixel-for-pixel).
float sampleR(const Frame& f, float x, float y) {
    if (x < 0.0f) x = 0.0f; else if (x > W - 1.0f) x = W - 1.0f;
    if (y < 0.0f) y = 0.0f; else if (y > H - 1.0f) y = H - 1.0f;
    const int   x0 = static_cast<int>(x);
    const int   y0 = static_cast<int>(y);
    const int   x1 = (x0 + 1 < W) ? x0 + 1 : x0;
    const int   y1 = (y0 + 1 < H) ? y0 + 1 : y0;
    const float fx = x - static_cast<float>(x0);
    const float fy = y - static_cast<float>(y0);
    const float a = get_r(f, x0, y0), b = get_r(f, x1, y0);
    const float c = get_r(f, x0, y1), d = get_r(f, x1, y1);
    const float top = a + (b - a) * fx, bot = c + (d - c) * fx;
    return top + (bot - top) * fy;
}

// High-frequency binary noise → Sobel is large almost everywhere (so a REVEALED block is densely
// "active" and a flat patch covering it reads as motion). Deterministic hash of (x,y).
std::uint8_t noise_at(int x, int y) {
    std::uint32_t h = static_cast<std::uint32_t>(x) * 73856093u
                    ^ static_cast<std::uint32_t>(y) * 19349663u
                    ^ (static_cast<std::uint32_t>(x + y) * 83492791u);
    return ((h >> 13) & 1u) ? 235u : 20u;
}

// Smooth, edge-rich gray content for the rotation gate (smooth ⇒ warp/round residual is tiny).
Frame make_smooth() {
    Frame f = make_frame();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            const float s = 128.0f
                          + 60.0f * std::sin(x * 0.045f)
                          + 40.0f * std::sin(y * 0.060f)
                          + 25.0f * std::sin((x + y) * 0.030f);
            int v = static_cast<int>(s);
            if (v < 0) v = 0; else if (v > 255) v = 255;
            put_gray(f, x, y, static_cast<std::uint8_t>(v));
        }
    return f;
}

// Textured (noisy) background with a FLAT bright square blob at [bx,bx+S)×[by,by+S).
Frame make_blob(int bx, int by, int S) {
    Frame f = make_frame();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            put_gray(f, x, y, noise_at(x, y));
    for (int y = by; y < by + S && y < H; ++y)
        for (int x = bx; x < bx + S && x < W; ++x)
            put_gray(f, x, y, 128u);
    return f;
}

// Reproject A into the view at (yaw0+dyaw, pitch0+dpitch) using the SAME map MotionSense inverts.
Frame rotate_view(const Frame& A, float yaw0, float pitch0, float dyaw, float dpitch) {
    Frame B = make_frame();
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            float up, vp;
            MotionSense::reproject_prev(static_cast<float>(x), static_cast<float>(y),
                                        yaw0, pitch0, yaw0 + dyaw, pitch0 + dpitch, &up, &vp);
            const std::uint8_t s = static_cast<std::uint8_t>(sampleR(A, up, vp) + 0.5f);
            put_gray(B, x, y, s);
        }
    return B;
}

} // namespace

int main() {
    std::printf("== voyager_motion_test (S10 MotionSense) ==\n");
    auto ms = std::make_unique<MotionSense>();

    // ── (a) pure-rotation pair ⇒ ZERO regions (the compensation gate) ─────────────────────
    {
        const float yaw0 = 10.0f, pitch0 = -5.0f, dyaw = 4.0f, dpitch = 2.0f;
        Frame A = make_smooth();
        Frame B = rotate_view(A, yaw0, pitch0, dyaw, dpitch);
        // Stationary (same pos) ⇒ conf ≈ 1, so any residual WOULD surface as a region.
        ms->feed(A.data(), W, H, /*seq*/1u, yaw0,        pitch0,        0, 64, 0, /*tick*/100);
        const int n = ms->feed(B.data(), W, H, /*seq*/2u, yaw0 + dyaw, pitch0 + dpitch, 0, 64, 0, 101);
        std::printf("  (a) rotation-compensated regions = %d (expect 0)\n", n);
        check(n == 0, "pure-rotation pair yields zero regions");
    }

    // ── (b) translated blob ⇒ 1 region, centroid in tolerance, dir sign correct ───────────
    {
        auto b = std::make_unique<MotionSense>();
        const int S = 32, xa = 140, ya = 90;
        Frame A = make_blob(xa,          ya, S);
        Frame B = make_blob(xa + S,      ya, S);
        Frame C = make_blob(xa + 2 * S,  ya, S);
        b->feed(A.data(), W, H, 1u, 0, 0, 0, 64, 0, 100);   // prime
        const int nB = b->feed(B.data(), W, H, 2u, 0, 0, 0, 64, 0, 101);
        const MotionSense::Region rB = b->regions()[0];
        std::printf("  (b) frame B: n=%d  centroid=(%.1f,%.1f) size=%d mag=%.0f conf=%.2f\n",
                    nB, nB ? rB.cx : -1.f, nB ? rB.cy : -1.f, nB ? rB.size : 0,
                    nB ? rB.mag : 0.f, nB ? rB.conf : 0.f);
        check(nB == 1, "translated blob yields exactly one region");
        const float exp_cx = static_cast<float>(xa + S);      // midpoint of old∪new footprint
        const float exp_cy = static_cast<float>(ya + S / 2);
        check(nB == 1 && std::fabs(rB.cx - exp_cx) < 24.0f, "region centroid x within tolerance");
        check(nB == 1 && std::fabs(rB.cy - exp_cy) < 24.0f, "region centroid y within tolerance");

        const int nC = b->feed(C.data(), W, H, 3u, 0, 0, 0, 64, 0, 102);
        const MotionSense::Region rC = b->regions()[0];
        std::printf("  (b) frame C: n=%d  dir=%.3f rad (cos=%.2f, expect >0 for +x motion)\n",
                    nC, nC ? rC.dir : 0.f, nC ? std::cos(rC.dir) : 0.f);
        check(nC == 1, "third frame still one region");
        check(nC == 1 && std::cos(rC.dir) > 0.5f, "dir points +x (east) for rightward motion");
    }

    // ── (c) identical pair ⇒ ZERO regions ─────────────────────────────────────────────────
    {
        auto c = std::make_unique<MotionSense>();
        Frame A = make_blob(150, 90, 32);
        c->feed(A.data(), W, H, 1u, 0, 0, 0, 64, 0, 100);
        const int n = c->feed(A.data(), W, H, 2u, 0, 0, 0, 64, 0, 101);   // same pixels, new seq
        std::printf("  (c) identical pair regions = %d (expect 0)\n", n);
        check(n == 0, "identical frame pair yields zero regions");
    }

    // ── (d) per-frame cost (µs) — measured + printed; budget < 2000 µs ─────────────────────
    {
        auto d = std::make_unique<MotionSense>();
        Frame T = make_blob(120, 80, 40);   // dense worst-case-ish content (lots of active blocks)
        d->feed(T.data(), W, H, 1u, 0, 0, 0, 64, 0, 100);   // warmup / prime
        constexpr int N = 300;
        const auto t0 = std::chrono::steady_clock::now();
        volatile int sink = 0;
        for (int i = 0; i < N; ++i)
            // vary yaw slightly so the compensator warp is non-trivial each iter (full pipeline)
            sink += d->feed(T.data(), W, H, static_cast<std::uint64_t>(2 + i),
                            0.02f * i, 0.0f, 0, 64, 0, static_cast<std::uint64_t>(101 + i));
        const auto t1 = std::chrono::steady_clock::now();
        (void)sink;
        const double us = std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count()
                        / 1000.0 / N;
        std::printf("  (d) mean cost = %.1f µs/frame over %d frames (budget < 2000 µs)\n", us, N);
        check(us < 2000.0, "per-frame cost within the 2000 µs budget");
        check(us < 6000.0, "per-frame cost not WILDLY over budget (3x tripwire)");
    }

    // ── (e) conf drops with translation speed ─────────────────────────────────────────────
    {
        const int S = 32, xa = 140, ya = 90;
        Frame A = make_blob(xa,     ya, S);
        Frame B = make_blob(xa + S, ya, S);

        auto stat = std::make_unique<MotionSense>();
        stat->feed(A.data(), W, H, 1u, 0, 0, /*pos*/0, 64, 0, /*tick*/100);
        stat->feed(B.data(), W, H, 2u, 0, 0, /*pos*/0, 64, 0, /*tick*/101);   // Δpos = 0
        const float conf_stat = stat->region_count() ? stat->regions()[0].conf : -1.f;

        auto mov = std::make_unique<MotionSense>();
        mov->feed(A.data(), W, H, 1u, 0, 0, /*pos*/0.00f, 64, 0, 100);
        // +0.28 blocks over one tick (0.05 s) ≈ 5.6 m/s (a sprint) ⇒ conf strongly down.
        mov->feed(B.data(), W, H, 2u, 0, 0, /*pos*/0.28f, 64, 0, 101);
        const float conf_mov = mov->region_count() ? mov->regions()[0].conf : -1.f;

        std::printf("  (e) conf stationary = %.3f, conf moving = %.3f\n", conf_stat, conf_mov);
        check(conf_stat > 0.9f, "stationary confidence is high (~1)");
        check(conf_mov >= 0.0f && conf_mov < 0.5f, "moving confidence is low (<0.5)");
        check(conf_mov < conf_stat, "confidence drops with translation speed");
    }

    std::printf("== %s (%d failure%s) ==\n", g_fail ? "FAILED" : "OK", g_fail, g_fail == 1 ? "" : "s");
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
