// brain/tests/voyager_navsolvers_test.cpp
// PF1 v2 — the oracle for the invocable stall-breakers (NavSolvers.hpp).
//
// Every fixture is a SYNTHETIC localmap built with the same helper pattern the nav tests use
// (voyager_localnav_test.cpp:44-72): origin (0,0,0) so local == world, the agent at local kRMax.
// The agent's stand cell is kWalkable, the cell above it is its HEAD ROOM (kWalkable means "solid
// floor + 2 blocks of head room" — ShmChannels.hpp:558-560), so a ceiling starts at feet+2.
//
// Covered:
//   T1  status_name + SolverState is self-arming (a zeroed struct is an armed struct)
//   T2  (a) sealed pocket, tier >= 1 -> a real DIG command (staircase), then Arrived two ways
//   T3  (b) the SAME pocket at tier 0 -> walk-only, never attacks, honest NoPath
//   T4  (c) dig_to through a 3-block wall -> digs it, advances, Arrived
//   T5  (d) the stall detector -> Stalled at ~3 s frozen while commanding a real route
//   T6  the dig_to arrival objective at its boundaries
//   T7  D-2 zero-alloc on the solver hot path
//
// EVERY assertion here was MEASURED first (a throwaway probe printed the real NavResult/RawCommand
// before any expectation was written down); nothing is asserted from what the engine "should" do.
// Two measured facts are recorded in-line where they surprised the author — see T2 and T3.
#include "voyager/NavSolvers.hpp"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>

// ── zero-alloc instrumentation (D-2), same shape as voyager_localnav_test.cpp:17-25 ────────────
namespace { std::size_t g_allocs = 0; bool g_count = false; }
void* operator new  (std::size_t n)          { if (g_count) ++g_allocs; return std::malloc(n ? n : 1); }
void* operator new[](std::size_t n)          { if (g_count) ++g_allocs; return std::malloc(n ? n : 1); }
void  operator delete  (void* p) noexcept    { std::free(p); }
void  operator delete[](void* p) noexcept    { std::free(p); }
void  operator delete  (void* p, std::size_t) noexcept { std::free(p); }
void  operator delete[](void* p, std::size_t) noexcept { std::free(p); }

using namespace phyriad::voyager;
namespace lm = phyriad::voyager::shm::localmap;
namespace bk = phyriad::voyager::shm::block;
namespace sh = phyriad::voyager::shm;
namespace ns = phyriad::voyager::navsolve;

namespace {

int failures = 0;
void check(bool cond, const char* what) {
    if (!cond) { std::fprintf(stderr, "FAIL: %s\n", what); ++failures; }
    else        { std::fprintf(stdout, "PASS: %s\n", what); }
}

// Big PODs live in BSS, never on the stack (the localmap cube is ~235 KiB, the arena 164 KiB).
sh::LocalMapPayload g_m;
NavArena            g_arena;

constexpr int A = lm::kRMax;   // 24 — the agent's local coord on every axis (origin = agent - kRMax)

inline std::size_t idx(int lx, int ly, int lz) {
    return (static_cast<std::size_t>(ly) * lm::kSide + lz) * lm::kSide + lx;
}
void put(int lx, int ly, int lz, std::uint8_t v, std::uint8_t light = 0u) {
    if (lx < 0 || lx >= lm::kSide || ly < 0 || ly >= lm::kSide || lz < 0 || lz >= lm::kSide) return;
    g_m.cell[idx(lx, ly, lz)] = v; g_m.light[idx(lx, ly, lz)] = light;
}
std::uint8_t cat_at(int lx, int ly, int lz) {
    return static_cast<std::uint8_t>(g_m.cell[idx(lx, ly, lz)] & lm::kCatMask);
}
constexpr std::uint8_t WALK = lm::kWalkable;   // 0x80 — AIR (cat 0) + the stand-here flag

void clear_map() {
    std::memset(&g_m, 0, sizeof(g_m));          // all UNKNOWN (byte 0) — the honest default
    g_m.origin_x = 0; g_m.origin_y = 0; g_m.origin_z = 0;
    g_m.active_r = static_cast<std::uint32_t>(lm::kRMax);
}

sh::RawPerception perc(float x, float y, float z, float yaw = 0.0f) {
    sh::RawPerception p{};
    p.px = x; p.py = y; p.pz = z; p.yaw = yaw;
    p.health = 20.0f; p.food = 20u;
    p.vitals.air = 300; p.vitals.can_see_sky = 0;   // underground until a fixture says otherwise
    return p;
}

// Reset the nav's PROCESS-GLOBAL state between tests (LocalNav keeps the pick tier and the
// TOUCH-NAV learned-block ring in file statics — a leaked tier would silently change a later test).
void nav_reset() { local_nav_set_pick_tier(0); local_nav_clear_blocked(); }

// ── Fixture 1: a sealed pocket inside solid stone, with a 3-deep ceiling above the head ───────
// feet = A (kWalkable), head = A+1 (air), ceiling = A+2..A+4 (stone), open sky above that.
void build_pocket() {
    clear_map();
    for (int y = A - 3; y <= A + 10; ++y)
        for (int x = A - 3; x <= A + 3; ++x)
            for (int z = A - 3; z <= A + 3; ++z)
                put(x, y, z, bk::STONE, 2);
    put(A, A,     A, WALK,    3);     // the stand cell
    put(A, A + 1, A, bk::AIR, 3);     // head room
    for (int y = A + 5; y <= A + 10; ++y)   // daylight above the 3-deep ceiling
        for (int x = A - 3; x <= A + 3; ++x)
            for (int z = A - 3; z <= A + 3; ++z)
                put(x, y, z, WALK, 15);
}

// ── Fixture 2: a straight corridor blocked by a 3-block stone wall ────────────────────────────
// walkable A-1..A+1, WALL at A+2..A+4, walkable A+5..A+8, all at foot level A, along z = A.
constexpr int kWallLo = A + 2, kWallHi = A + 4;
constexpr float kTargetX = static_cast<float>(A + 6) + 0.5f;
void build_corridor() {
    clear_map();
    for (int x = A - 1; x <= A + 8; ++x) {
        put(x, A - 1, A, bk::STONE, 4);   // floor
        put(x, A + 1, A, bk::AIR,   6);   // head room
    }
    for (int x = A - 1; x <= A + 1; ++x) put(x, A, A, WALK, 6);
    for (int x = kWallLo; x <= kWallHi; ++x) put(x, A, A, bk::STONE, 4);
    for (int x = A + 5; x <= A + 8; ++x) put(x, A, A, WALK, 6);
}

// ── T1 ────────────────────────────────────────────────────────────────────────────────────────
void test_contract() {
    std::puts("--- T1: status vocabulary + a zeroed SolverState is an ARMED SolverState ---");
    check(std::strcmp(ns::status_name(ns::SolveStatus::Driving), "driving") == 0, "t1-1: status_name(Driving)");
    check(std::strcmp(ns::status_name(ns::SolveStatus::Arrived), "arrived") == 0, "t1-2: status_name(Arrived)");
    check(std::strcmp(ns::status_name(ns::SolveStatus::NoPath),  "no_path") == 0, "t1-3: status_name(NoPath)");
    check(std::strcmp(ns::status_name(ns::SolveStatus::Stalled), "stalled") == 0, "t1-4: status_name(Stalled)");

    // `SolverState st{}` IS the whole reset the supervisor must perform when a step arms.
    ns::SolverState st{};
    check(!st.primed && st.stall_ticks == 0u && st.total_ticks == 0u,
          "t1-5: a value-initialised SolverState is unprimed (arming == zeroing)");

    build_corridor();
    auto p = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    sh::RawCommand cmd{};
    (void)ns::solve_dig_to(kTargetX, static_cast<float>(A), A + 0.5f, p, g_m, 2u, g_arena, st, cmd);
    check(st.primed && st.start_py == static_cast<float>(A) && st.last_py == static_cast<float>(A),
          "t1-6: the first call primes the anchors from live perception");
    check(st.total_ticks == 1u, "t1-7: total_ticks counts driving ticks");
    nav_reset();
}

// ── T2 (a) ────────────────────────────────────────────────────────────────────────────────────
void test_escape_digs_and_arrives() {
    std::puts("--- T2 (a): sealed pocket, tier >= 1 -> a real DIG, then Arrived two ways ---");
    build_pocket();
    auto p = perc(A + 0.5f, static_cast<float>(A), A + 0.5f, /*yaw=*/0.0f);   // yaw 0 => facing +Z
    ns::SolverState st{};
    sh::RawCommand cmd{};

    const ns::SolveStatus s = ns::solve_escape_up(p, g_m, /*pick_tier=*/2u, g_arena, st, cmd);
    check(s == ns::SolveStatus::Driving, "t2-1: a boxed agent with a pickaxe is Driving, not stuck");
    check(cmd.attack == 1u,     "t2-2: it MINES (attack=1) — the stall-breaker's whole point");
    check(cmd.has_move == 0u,   "t2-3: has_move=0 — never walk into unbroken rock");
    check(cmd.walk == 0u,       "t2-4: walk=0 on a dig step");
    check(cmd.hold_slot == 0x40u, "t2-5: hold_slot 0x40 asks the mod for the best pickaxe");
    check(cmd.jump == 0u,       "t2-6: jump=0 — no hopping while mining in place (our explicit clear)");

    // MEASURED, and recorded because it contradicts the naive expectation of a NEGATIVE pitch:
    // the route out of a 2-high pocket is not a vertical shaft, it is a STAIRCASE — the engine digs
    // the head-level cell one step FORWARD, at local (A, A+1, A+1), and the aim math therefore
    // points forward (yaw ~ 0 = +Z, the facing) and slightly DOWN (pitch ~ +31).
    // Pitch is positive because LocalNav writes step_y as the block's BOTTOM face while step_x/step_z
    // get the +0.5f cell centre (LocalNav.cpp:546-547, :890-891, :973-974, :1066-1067), so the aim
    // sits ~0.5 blocks low. That is PRE-EXISTING engine behaviour shared verbatim with the brain's
    // live dig paths (phyriager_brain.cpp:1418-1424, :2178-2184); this module copies it faithfully
    // rather than silently diverging from the code that is proven in the field.
    check(std::fabs(cmd.yaw) < 1.0f, "t2-7: aims FORWARD (yaw ~ 0 = +Z) at the staircase cell");
    check(cmd.pitch > 0.0f && cmd.pitch < 90.0f,
          "t2-8: pitch is the measured +31 staircase aim (step_y = block BOTTOM — engine quirk, cited)");

    // Arrived #1 — the sky. An honest perception update: the mod raises can_see_sky once the column
    // above the agent is clear.
    p.vitals.can_see_sky = 1;
    check(ns::solve_escape_up(p, g_m, 2u, g_arena, st, cmd) == ns::SolveStatus::Arrived,
          "t2-9: can_see_sky != 0 => Arrived");

    // Arrived #2 — the y gain, with the sky STILL hidden (the objective's second disjunct alone).
    // Progressive fixture: each phase opens one ceiling cell and stands the agent one block higher,
    // simulating the perception updates that follow its own mining.
    build_pocket();
    auto q = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st2{};
    sh::RawCommand cmd2{};
    ns::SolveStatus last = ns::solve_escape_up(q, g_m, 2u, g_arena, st2, cmd2);   // primes start_py = A
    check(last == ns::SolveStatus::Driving && st2.start_py == static_cast<float>(A),
          "t2-10: the y-gain baseline is captured at arm");
    int phases = 0;
    for (int k = 1; k <= 10 && last != ns::SolveStatus::Arrived; ++k) {
        put(A, A + 1 + k, A, WALK, 8);                  // the cell it just mined becomes standable
        q.py = static_cast<float>(A + k);               // and it rises into it
        last = ns::solve_escape_up(q, g_m, 2u, g_arena, st2, cmd2);
        ++phases;
    }
    check(last == ns::SolveStatus::Arrived, "t2-11: 8 blocks of y gained => Arrived (sky still 0)");
    check(q.vitals.can_see_sky == 0, "t2-12: ...and it got there WITHOUT the sky disjunct");
    check(phases == 8, "t2-13: it arrives at exactly the 8th block of gain, not before");
    std::printf("  [t2] arrived after %d phases at py=%.1f (start %.1f)\n",
                phases, static_cast<double>(q.py), static_cast<double>(st2.start_py));
    nav_reset();
}

// ── T3 (b) ────────────────────────────────────────────────────────────────────────────────────
void test_escape_walk_only_is_honest() {
    std::puts("--- T3 (b): the SAME pocket at tier 0 -> walk-only, never digs, honest NoPath ---");
    build_pocket();

    // THE CONTRAST THAT MAKES THIS TEST MEAN SOMETHING (measured): local_nav_escape hands back a
    // DIG route even at tier 0 — its Step-5 boxed fallback never consults s_pick_tier
    // (LocalNav.cpp:851-893). A solver that called it unconditionally would command a bare-handed
    // agent to mine stone, then blame the physics with Stalled when nothing moved.
    local_nav_set_pick_tier(0);
    const NavResult esc0 = local_nav_escape(g_m, A + 0.5f, static_cast<float>(A), A + 0.5f, g_arena);
    check(esc0.has_path && esc0.dig_step,
          "t3-1: local_nav_escape offers a DIG even at tier 0 (the trap this solver must not fall into)");

    auto p = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st{};
    sh::RawCommand cmd{};
    bool ever_attacked = false, ever_moved = false;
    ns::SolveStatus s = ns::SolveStatus::Driving;
    int driving_ticks = 0;
    for (int t = 1; t <= static_cast<int>(ns::kStallTicks); ++t) {
        std::memset(&cmd, 0, sizeof(cmd));
        s = ns::solve_escape_up(p, g_m, /*pick_tier=*/0u, g_arena, st, cmd);
        if (cmd.attack)   ever_attacked = true;
        if (cmd.has_move) ever_moved = true;
        if (s == ns::SolveStatus::Driving) ++driving_ticks;
        else break;
    }
    check(!ever_attacked, "t3-2: tier 0 NEVER emits a dig — walk-only means walk-only");
    check(!ever_moved,    "t3-3: no phantom walk either; it looks around instead (reveal, not pretend)");
    check(s == ns::SolveStatus::NoPath,
          "t3-4: after the reveal budget the verdict is NoPath — 'the map offers nothing', honestly");
    check(driving_ticks == static_cast<int>(ns::kStallTicks) - 1,
          "t3-5: it spends the whole budget revealing before giving up (no instant surrender)");
    std::printf("  [t3] drove %d reveal ticks then reported %s\n", driving_ticks, ns::status_name(s));
    nav_reset();
}

// ── T4 (c) ────────────────────────────────────────────────────────────────────────────────────
void test_dig_to_through_a_wall() {
    std::puts("--- T4 (c): dig_to through a 3-block wall -> mines it, advances, Arrived ---");
    build_corridor();
    auto p = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st{};
    sh::RawCommand cmd{};
    const float ty = static_cast<float>(A), tz = A + 0.5f;

    int digs = 0, walks = 0, ticks = 0;
    ns::SolveStatus s = ns::SolveStatus::Driving;
    for (; ticks < 200; ++ticks) {
        std::memset(&cmd, 0, sizeof(cmd));
        s = ns::solve_dig_to(kTargetX, ty, tz, p, g_m, /*pick_tier=*/2u, g_arena, st, cmd);
        if (s != ns::SolveStatus::Driving) break;
        if (cmd.attack == 1u && cmd.has_move == 0u) {
            // Fixture physics: the commanded swing breaks the nearest remaining wall block.
            ++digs;
            for (int x = kWallLo; x <= kWallHi; ++x)
                if (cat_at(x, A, A) == bk::STONE) { put(x, A, A, WALK, 6); break; }
        } else if (cmd.has_move == 1u) {
            ++walks;
            p.px = cmd.move_x; p.pz = cmd.move_z;   // walk to the commanded waypoint
        }
    }
    check(s == ns::SolveStatus::Arrived, "t4-1: it reaches the far side => Arrived");
    check(digs >= 3, "t4-2: it mined through all THREE wall blocks (never routed around — there is no around)");
    check(walks > 0, "t4-3: and it WALKED the open stretches (dig only where it must)");
    const float fh = std::sqrt((kTargetX - p.px) * (kTargetX - p.px) + (tz - p.pz) * (tz - p.pz));
    check(fh <= ns::kArriveHoriz, "t4-4: the final position really satisfies the arrival objective");
    std::printf("  [t4] %d ticks: %d digs, %d walks, final px=%.2f (target %.2f, horiz %.2f)\n",
                ticks, digs, walks, static_cast<double>(p.px), static_cast<double>(kTargetX),
                static_cast<double>(fh));

    // The wall really is gone — the fixture was mutated by the solver's own commands, not by the test.
    int remaining = 0;
    for (int x = kWallLo; x <= kWallHi; ++x) if (cat_at(x, A, A) == bk::STONE) ++remaining;
    check(remaining == 0, "t4-5: no wall block left standing");
    nav_reset();
}

// ── T5 (d) ────────────────────────────────────────────────────────────────────────────────────
void test_stall_detector() {
    std::puts("--- T5 (d): commanding a real route with a frozen position -> Stalled ---");
    build_corridor();
    auto p = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st{};
    sh::RawCommand cmd{};
    const float ty = static_cast<float>(A), tz = A + 0.5f;

    // Sanity: a route DOES exist here, so the honest verdict must be Stalled (the world refused a
    // real command), never NoPath (which would blame the map for a physics failure).
    std::memset(&cmd, 0, sizeof(cmd));
    const ns::SolveStatus first = ns::solve_dig_to(kTargetX, ty, tz, p, g_m, 2u, g_arena, st, cmd);
    check(first == ns::SolveStatus::Driving && cmd.has_move == 1u,
          "t5-1: the fixture really does offer a route (so Stalled != NoPath here)");

    ns::SolveStatus s = first;
    int t = 1;
    for (; t < 400 && s == ns::SolveStatus::Driving; ++t) {
        std::memset(&cmd, 0, sizeof(cmd));
        s = ns::solve_dig_to(kTargetX, ty, tz, p, g_m, 2u, g_arena, st, cmd);   // p NEVER changes
    }
    check(s == ns::SolveStatus::Stalled, "t5-2: a frozen agent under a live route => Stalled");
    check(t == static_cast<int>(ns::kStallTicks),
          "t5-3: ...at exactly kStallTicks (~3 s @ 20 Hz), not earlier and not never");
    std::printf("  [t5] stalled on tick %d (kStallTicks=%u)\n", t, (unsigned)ns::kStallTicks);

    // The mirror image: an agent that keeps making real progress must NEVER be declared stalled,
    // however long it runs. This is what forces last_p* to be a re-anchoring PROGRESS anchor rather
    // than a fixed arm-time snapshot.
    build_corridor();
    auto q = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st2{};
    sh::RawCommand cmd2{};
    bool stalled_anywhere = false;
    for (int k = 0; k < 300; ++k) {
        std::memset(&cmd2, 0, sizeof(cmd2));
        const ns::SolveStatus r = ns::solve_dig_to(kTargetX, ty, tz, q, g_m, 0u, g_arena, st2, cmd2);
        if (r == ns::SolveStatus::Stalled) { stalled_anywhere = true; break; }
        if ((k % 20) == 19) q.px += (((k / 20) % 2) == 0) ? 0.30f : -0.30f;   // real, > kProgressEps
    }
    check(!stalled_anywhere,
          "t5-4: an agent that keeps displacing is never declared Stalled (the anchor re-anchors)");
    nav_reset();
}

// ── T6 ────────────────────────────────────────────────────────────────────────────────────────
void test_dig_to_objective_boundaries() {
    std::puts("--- T6: the dig_to arrival objective at its stated boundaries ---");
    build_corridor();
    const float tx = A + 0.5f, ty = static_cast<float>(A), tz = A + 0.5f;

    auto run = [&](float px, float py, float pz) {
        auto p = perc(px, py, pz);
        ns::SolverState st{}; sh::RawCommand cmd{};
        return ns::solve_dig_to(tx, ty, tz, p, g_m, 2u, g_arena, st, cmd);
    };
    check(run(tx, ty, tz) == ns::SolveStatus::Arrived, "t6-1: standing on the target => Arrived");
    check(run(tx + 1.4f, ty, tz) == ns::SolveStatus::Arrived,
          "t6-2: 1.4 blocks away (< 1.5) => Arrived");
    check(run(tx + 1.6f, ty, tz) != ns::SolveStatus::Arrived,
          "t6-3: 1.6 blocks away (> 1.5) => NOT arrived — the radius is real");
    check(run(tx, ty + 1.0f, tz) == ns::SolveStatus::Arrived, "t6-4: |dy| = 1 => Arrived (inclusive)");
    check(run(tx, ty + 2.0f, tz) != ns::SolveStatus::Arrived,
          "t6-5: |dy| = 2 => NOT arrived — horizontal alone is not arrival");
    check(run(tx, ty - 2.0f, tz) != ns::SolveStatus::Arrived, "t6-6: ...symmetric below the target");
    nav_reset();
}

// ── T7 ────────────────────────────────────────────────────────────────────────────────────────
void test_zero_alloc() {
    std::puts("--- T7: D-2 zero-alloc on the solver hot path ---");
    build_pocket();
    auto p = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st{};
    sh::RawCommand cmd{};
    // Warm anything lazy OUTSIDE the counted window.
    (void)ns::solve_escape_up(p, g_m, 2u, g_arena, st, cmd);

    build_corridor();
    auto q = perc(A + 0.5f, static_cast<float>(A), A + 0.5f);
    ns::SolverState st2{};
    (void)ns::solve_dig_to(kTargetX, static_cast<float>(A), A + 0.5f, q, g_m, 2u, g_arena, st2, cmd);

    g_allocs = 0; g_count = true;
    volatile int sink = 0;
    for (int i = 0; i < 16; ++i) {
        sink += static_cast<int>(ns::solve_escape_up(p, g_m, 2u, g_arena, st, cmd));
        sink += static_cast<int>(ns::solve_dig_to(kTargetX, static_cast<float>(A), A + 0.5f,
                                                  q, g_m, 2u, g_arena, st2, cmd));
    }
    g_count = false;
    (void)sink;
    std::printf("  [t7] allocations across 32 solver calls = %zu\n", g_allocs);
    check(g_allocs == 0u, "t7-1: the solvers allocate NOTHING per tick (D-2)");
    nav_reset();
}

}  // namespace

int main() {
    std::puts("=== voyager_navsolvers_test (PF1 v2 — invocable stall-breakers) ===");

    nav_reset();
    test_contract();
    test_escape_digs_and_arrives();
    test_escape_walk_only_is_honest();
    test_dig_to_through_a_wall();
    test_stall_detector();
    test_dig_to_objective_boundaries();
    test_zero_alloc();

    if (failures == 0) { std::puts("\nvoyager_navsolvers_test: all checks PASS."); return 0; }
    std::fprintf(stderr, "\nvoyager_navsolvers_test: %d check(s) FAILED.\n", failures);
    return 1;
}
// Made with my soul - Swately <3
