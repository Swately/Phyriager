// framework/architecture/tests/pheromone_channel_test.cpp
// L2c — PheromoneChannel smoke tests:
//   1. deposit + read_cell round-trip
//   2. coordinate wrapping (out-of-range x/y mod GridSide)
//   3. read_gradient over a deposited cluster
//   4. decay_tick reduces all cells by lambda
//   5. float and uint32_t T both work
//
#include <phyriad/architecture/PheromoneChannel.hpp>

#include <cmath>
#include <cstdint>
#include <cstdio>

namespace pa = phyriad::architecture;

static int failures = 0;
#define EXPECT(cond, msg)                                                  \
    do {                                                                   \
        if (!(cond)) {                                                     \
            std::fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__);  \
            ++failures;                                                    \
        }                                                                  \
    } while (0)

// ── Test 1: deposit + read_cell round-trip ──────────────────────────────
static void test_deposit_read() {
    pa::PheromoneChannel<float, 64> ch{};
    EXPECT(ch.read_cell(10, 20) == 0.0f, "initial cell is zero");

    ch.deposit(10, 20, 5.0f);
    ch.deposit(10, 20, 3.0f);
    EXPECT(ch.read_cell(10, 20) == 8.0f, "deposit accumulates");

    ch.deposit(11, 20, 1.0f);
    EXPECT(ch.read_cell(11, 20) == 1.0f, "adjacent cell independent");
    EXPECT(ch.read_cell(10, 20) == 8.0f, "(10,20) unchanged");
}

// ── Test 2: coordinate wrapping ────────────────────────────────────────
static void test_coordinate_wrapping() {
    pa::PheromoneChannel<float, 64> ch{};

    // (66, 0) wraps to (2, 0) on a 64-side grid.
    ch.deposit(66, 0, 7.0f);
    EXPECT(ch.read_cell(2, 0) == 7.0f, "(66, 0) wraps to (2, 0)");
    EXPECT(ch.read_cell(66, 0) == 7.0f, "read also wraps");
}

// ── Test 3: read_gradient over a deposited cluster ──────────────────────
static void test_gradient() {
    pa::PheromoneChannel<float, 64> ch{};

    // Deposit a single hot cell at (10, 10).
    ch.deposit(10, 10, 100.0f);

    // Gradient at center should be highest (weight 1.0 on the center cell).
    const float g_center = ch.read_gradient(10, 10, /*radius=*/2);
    EXPECT(g_center >= 100.0f, "center gradient includes full center value");

    // Gradient one cell away includes the center weighted by 1/(1+1) = 0.5.
    const float g_off = ch.read_gradient(11, 10, /*radius=*/2);
    EXPECT(g_off >= 50.0f - 1.0f && g_off <= 50.0f + 50.0f,
           "off-center gradient sees center attenuated");

    // Gradient far away (radius 0 means just that single cell) is zero.
    const float g_far = ch.read_gradient(30, 30, /*radius=*/0);
    EXPECT(g_far == 0.0f, "far cell with radius 0 is zero");
}

// ── Test 4: decay_tick multiplies cells by lambda ───────────────────────
static void test_decay() {
    pa::PheromoneChannel<float, 64> ch{0.5f}; // half decay per tick

    ch.deposit(5, 5, 100.0f);
    ch.deposit(20, 30, 80.0f);

    ch.decay_tick();
    EXPECT(ch.read_cell(5, 5) == 50.0f, "decay halves (5,5)");
    EXPECT(ch.read_cell(20, 30) == 40.0f, "decay halves (20,30)");

    ch.decay_tick();
    EXPECT(ch.read_cell(5, 5) == 25.0f, "second decay halves again");
}

// ── Test 5: integral T (uint32_t) ───────────────────────────────────────
static void test_uint32_channel() {
    pa::PheromoneChannel<std::uint32_t, 64> ch{0.5f};

    ch.deposit(5, 5, 10u);
    ch.deposit(5, 5, 7u);
    EXPECT(ch.read_cell(5, 5) == 17u, "integer deposit accumulates");

    ch.decay_tick();
    EXPECT(ch.read_cell(5, 5) == 8u, "integer decay truncates (17*0.5=8)");

    // Decay all the way down — small values eventually reach 0.
    for (int i = 0; i < 10; ++i) ch.decay_tick();
    EXPECT(ch.read_cell(5, 5) == 0u, "integer decay reaches zero");
}

// ── Test 6: gradient consistency (deposit pattern reflects in gradient) ─
static void test_gradient_pattern() {
    pa::PheromoneChannel<float, 64> ch{};

    // Hot cluster at (10, 10) and (10, 11); cold elsewhere.
    ch.deposit(10, 10, 1000.0f);
    ch.deposit(10, 11, 1000.0f);

    const float g_at_cluster = ch.read_gradient(10, 10, /*radius=*/3);
    const float g_far        = ch.read_gradient(50, 50, /*radius=*/3);

    EXPECT(g_at_cluster > g_far * 10.0f,
           "gradient at hot cluster much higher than far-away cell");
}

int main() {
    test_deposit_read();
    test_coordinate_wrapping();
    test_gradient();
    test_decay();
    test_uint32_channel();
    test_gradient_pattern();

    if (failures == 0) {
        std::printf("architecture pheromone_channel_test: OK\n");
        return 0;
    }
    std::fprintf(stderr, "architecture pheromone_channel_test: %d FAILURES\n",
                 failures);
    return 1;
}
// Made with my soul - Swately <3
