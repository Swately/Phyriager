// Throwaway offline harness (stdlib-only) — determine MotionSense's LIVE-correct
// yaw/pitch sign convention on a REAL rotation-only frame pair captured from the grifo.
//
// Compile (do NOT touch CMake):
//   g++ -std=c++23 -I brain/include brain/src/MotionSense.cpp logs/ms_harness.cpp -o logs/ms_harness
// Run:
//   logs/ms_harness  logs/ms_rot_pairs/pair00
//
// For each of 4 sign conventions it reports (i) a FINE moved-pixel residual count — the
// exact compensate->Sobel->threshold inner loop of MotionSense::feed, driven by the REAL
// MotionSense::build_homography under test — and (ii) feed()'s own region_count + total
// active-block size (production path). The CORRECT convention minimizes the residual on a
// pure-rotation pair. Grayscale/bilinear/Sobel are copied VERBATIM from MotionSense.cpp so
// only the homography sign differs between the four runs.
#include "voyager/MotionSense.hpp"
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cmath>
#include <vector>
#include <string>
#include <memory>

using phyriad::voyager::MotionSense;
static constexpr int W = MotionSense::kW, H = MotionSense::kH, N = MotionSense::kN;

static std::vector<std::uint8_t> read_blob(const std::string& p, size_t want) {
    FILE* f = std::fopen(p.c_str(), "rb");
    if (!f) { std::fprintf(stderr, "cannot open %s\n", p.c_str()); std::exit(2); }
    std::vector<std::uint8_t> v(want);
    size_t got = std::fread(v.data(), 1, want, f);
    std::fclose(f);
    if (got != want) { std::fprintf(stderr, "%s: read %zu want %zu\n", p.c_str(), got, want); std::exit(2); }
    return v;
}

// grayscale EXACTLY as MotionSense::feed (luma 77/150/29 >> 8).
static void grayscale(const std::uint8_t* rgb, std::uint8_t* g) {
    for (int i = 0; i < N; ++i) {
        const std::uint8_t* p = rgb + (size_t)i * 3u;
        g[i] = (std::uint8_t)((p[0]*77 + p[1]*150 + p[2]*29) >> 8);
    }
}
// bilinear EXACTLY as MotionSense::sample_bilinear.
static float sample_bilinear(const std::uint8_t* g, float x, float y) {
    if (x < 0.f) x = 0.f; else if (x > W-1.f) x = W-1.f;
    if (y < 0.f) y = 0.f; else if (y > H-1.f) y = H-1.f;
    int x0=(int)x, y0=(int)y;
    int x1=(x0+1<W)?x0+1:x0, y1=(y0+1<H)?y0+1:y0;
    float fx=x-x0, fy=y-y0;
    float a=g[y0*W+x0], b=g[y0*W+x1], c=g[y1*W+x0], d=g[y1*W+x1];
    float top=a+(b-a)*fx, bot=c+(d-c)*fx;
    return top+(bot-top)*fy;
}
// sobel |gx|+|gy| EXACTLY as MotionSense::sobel_mag.
static inline int sobel_mag(const std::uint8_t* g, int x, int y) {
    int i=y*W+x;
    int tl=g[i-W-1],tc=g[i-W],tr=g[i-W+1], ml=g[i-1],mr=g[i+1],
        bl=g[i+W-1],bc=g[i+W],br=g[i+W+1];
    int gx=(tr+2*mr+br)-(tl+2*ml+bl);
    int gy=(bl+2*bc+br)-(tl+2*tc+tr);
    return std::abs(gx)+std::abs(gy);
}

// Fine moved-pixel residual using the REAL build_homography (sign under test).
static long moved_pixels(const std::uint8_t* g_prev, const std::uint8_t* g_cur,
                         float yp, float pp, float yc, float pc) {
    float Hm[9];
    MotionSense::build_homography(yp, pp, yc, pc, Hm);
    static std::vector<std::uint8_t> comp(N);
    for (int y=0; y<H; ++y) for (int x=0; x<W; ++x) {
        int i=y*W+x; float up, vp;
        if (MotionSense::apply_homography(Hm, (float)x, (float)y, &up, &vp))
            comp[i]=(std::uint8_t)(sample_bilinear(g_prev, up, vp)+0.5f);
        else comp[i]=g_cur[i];
    }
    long moved=0;
    for (int y=1; y<H-1; ++y) for (int x=1; x<W-1; ++x)
        if (std::abs(sobel_mag(g_cur,x,y)-sobel_mag(comp.data(),x,y)) > MotionSense::kPixThresh)
            ++moved;
    return moved;
}

struct FeedOut { int regions; int total_blocks; };
// Production path: drive MotionSense::feed with (optionally negated) yaw/pitch.
static FeedOut feed_run(const std::uint8_t* rgb_prev, const std::uint8_t* rgb_cur,
                        float yp, float pp, float yc, float pc,
                        float* pos_prev, float* pos_cur) {
    auto ms = std::make_unique<MotionSense>();
    ms->feed(rgb_prev, W, H, 1u, yp, pp, pos_prev[0],pos_prev[1],pos_prev[2], 100);
    int n = ms->feed(rgb_cur, W, H, 2u, yc, pc, pos_cur[0],pos_cur[1],pos_cur[2], 101);
    int tb=0; const MotionSense::Region* rs=ms->regions();
    for (int i=0;i<n;++i) tb+=rs[i].size;
    return {n, tb};
}

int main(int argc, char** argv) {
    if (argc < 2) { std::fprintf(stderr, "usage: %s <pairdir>\n", argv[0]); return 1; }
    std::string dir = argv[1];
    auto rgb_prev = read_blob(dir+"/prev.rgb", (size_t)N*3);
    auto rgb_cur  = read_blob(dir+"/cur.rgb",  (size_t)N*3);
    float yp,pp,yc,pc, ppx,ppy,ppz, cpx,cpy,cpz;
    {
        FILE* f=std::fopen((dir+"/pair.txt").c_str(),"r");
        if(!f){std::fprintf(stderr,"no pair.txt\n");return 2;}
        if (std::fscanf(f,"%f %f %f %f %f %f %f %f %f %f",
                &yp,&pp,&yc,&pc,&ppx,&ppy,&ppz,&cpx,&cpy,&cpz)!=10){
            std::fprintf(stderr,"pair.txt parse fail\n"); return 2; }
        std::fclose(f);
    }
    float pos_prev[3]={ppx,ppy,ppz}, pos_cur[3]={cpx,cpy,cpz};
    float dyaw = std::fmod(yc-yp+540.f,360.f)-180.f;
    std::printf("pair %s\n  yaw %.3f -> %.3f (dyaw=%.3f)  pitch %.3f -> %.3f (dpitch=%.3f)\n",
                dir.c_str(), yp, yc, dyaw, pp, pc, pc-pp);
    std::printf("  dpos=%.4f\n", std::sqrt((cpx-ppx)*(cpx-ppx)+(cpy-ppy)*(cpy-ppy)+(cpz-ppz)*(cpz-ppz)));

    static std::vector<std::uint8_t> gp(N), gc(N);
    grayscale(rgb_prev.data(), gp.data());
    grayscale(rgb_cur.data(),  gc.data());

    struct Conv { const char* name; float sy, sp; };
    // sy/sp = sign multipliers applied to BOTH prev and cur yaw/pitch (the one-line fix site).
    Conv cs[4] = {
        {"(a) as-is           ", +1.f, +1.f},
        {"(b) yaw negated     ", -1.f, +1.f},
        {"(c) pitch negated   ", +1.f, -1.f},
        {"(d) both negated    ", -1.f, -1.f},
    };
    // Uncompensated baseline (no homography — raw frame diff) for scale reference.
    {
        float Hid[9]={1,0,0, 0,1,0, 0,0,1};
        static std::vector<std::uint8_t> comp(N);
        for(int i=0;i<N;++i) comp[i]=gp[i];
        long moved=0;
        for(int y=1;y<H-1;++y)for(int x=1;x<W-1;++x)
            if(std::abs(sobel_mag(gc.data(),x,y)-sobel_mag(comp.data(),x,y))>MotionSense::kPixThresh)++moved;
        (void)Hid;
        std::printf("  [reference] NO compensation (raw prev vs cur) moved_px = %ld\n", moved);
    }

    std::printf("  %-22s %12s %10s %12s\n","convention","moved_px","regions","tot_blocks");
    long best=-1; int bi=-1;
    long counts[4];
    for (int k=0;k<4;++k) {
        long moved = moved_pixels(gp.data(), gc.data(),
                                  cs[k].sy*yp, cs[k].sp*pp, cs[k].sy*yc, cs[k].sp*pc);
        FeedOut fo = feed_run(rgb_prev.data(), rgb_cur.data(),
                              cs[k].sy*yp, cs[k].sp*pp, cs[k].sy*yc, cs[k].sp*pc,
                              pos_prev, pos_cur);
        counts[k]=moved;
        std::printf("  %-22s %12ld %10d %12d\n", cs[k].name, moved, fo.regions, fo.total_blocks);
        if (best<0 || moved<best){best=moved;bi=k;}
    }
    std::printf("  WINNER: %s (moved_px=%ld)\n", cs[bi].name, best);
    // decisiveness: winner vs the next-lowest
    long second=-1; for(int k=0;k<4;++k) if(k!=bi && (second<0||counts[k]<second)) second=counts[k];
    std::printf("  decisiveness: winner=%ld  next=%ld  ratio=%.2fx\n",
                best, second, second>0? (double)second/ (best>0?best:1) : 0.0);

    // ── Threshold sweep for the WINNER: predict the region flood (active blocks >= kBlockMinPx)
    // vs the per-pixel threshold. This calibrates a rotation-scaled kPixThresh.
    {
        float sy=cs[bi].sy, sp=cs[bi].sp;
        float Hm[9]; MotionSense::build_homography(sy*yp, sp*pp, sy*yc, sp*pc, Hm);
        static std::vector<std::uint8_t> comp(N);
        for(int y=0;y<H;++y)for(int x=0;x<W;++x){int i=y*W+x;float up,vp;
            if(MotionSense::apply_homography(Hm,(float)x,(float)y,&up,&vp))
                comp[i]=(std::uint8_t)(sample_bilinear(gp.data(),up,vp)+0.5f);
            else comp[i]=gc[i];}
        // precompute abs sobel diff per interior pixel
        static std::vector<int> diff(N,0);
        for(int y=1;y<H-1;++y)for(int x=1;x<W-1;++x)
            diff[y*W+x]=std::abs(sobel_mag(gc.data(),x,y)-sobel_mag(comp.data(),x,y));
        const int GW=MotionSense::kGW, GH=MotionSense::kGH, B=MotionSense::kBlock;
        std::printf("  threshold sweep (winner=%s) — active blk = blocks with >=%d moved px:\n",
                    cs[bi].name, MotionSense::kBlockMinPx);
        int Ts[]={150,200,250,300,350,400,500,600,800};
        for(int t : Ts){
            std::vector<int> blk(GW*GH,0); long moved=0;
            for(int y=1;y<H-1;++y)for(int x=1;x<W-1;++x) if(diff[y*W+x]>t){++moved; ++blk[(y/B)*GW+(x/B)];}
            int ab=0; for(int q=0;q<GW*GH;++q) if(blk[q]>=MotionSense::kBlockMinPx) ++ab;
            std::printf("    T=%4d  moved_px=%6ld  active_blocks=%4d\n", t, moved, ab);
        }
    }
    return 0;
}
