// framework/search/tests/minimax_test.cpp
// Correctness + pruning tests for FR-SEARCH-1 (minimax + alpha-beta) over Tic-Tac-Toe.
//
// Test 1: Ground truth — optimal play is a draw (value == 0).
// Test 2: Correctness oracle (D-13) — alpha-beta value AND best_move identical to plain.
// Test 3: Pruning benefit — alpha-beta evaluates strictly fewer nodes; counts printed.
// Test 4: Tactical correctness — take the win (X wins in one).
// Test 5: Tactical correctness — block the loss (X blocks O's threat).
//
// All deterministic (no RNG). Prints "[ OK ] N/N checks passed" and returns 0 on success.
// Spec: docs/canon/FR_SEARCH_IMPL.md §1.8.
#include <phyriad/search/Minimax.hpp>

#include <cstdint>
#include <cstdio>

using namespace phyriad::search;

// ── Tic-Tac-Toe game state ────────────────────────────────────────────────────
// cell[i]: 0 = empty, +1 = X, -1 = O. to_move: +1 = X, -1 = O.
struct TicState {
    int8_t cell[9];
    int8_t to_move;  // +1 or -1
};
static_assert(std::is_trivially_copyable_v<TicState>, "TicState must be trivially copyable");

namespace {

// ── Test harness ──────────────────────────────────────────────────────────────
int g_pass = 0;
int g_fail = 0;

#define SECTION(msg) std::printf("  § %s\n", (msg))
#define EXPECT(cond)                                                                \
    do { if (cond) { ++g_pass; }                                                    \
         else { ++g_fail; std::printf("  [FAIL] %s:%d: %s\n",                      \
                __FILE__, __LINE__, #cond); } } while (false)

// ── Game callbacks ────────────────────────────────────────────────────────────

// Check if any player has three in a row; returns +1 (X wins), -1 (O wins), 0 otherwise.
static int8_t winner(const TicState& s) noexcept {
    static const int lines[8][3] = {
        {0,1,2},{3,4,5},{6,7,8},  // rows
        {0,3,6},{1,4,7},{2,5,8},  // cols
        {0,4,8},{2,4,6}           // diags
    };
    for (int i = 0; i < 8; ++i) {
        int8_t a = s.cell[lines[i][0]];
        int8_t b = s.cell[lines[i][1]];
        int8_t c = s.cell[lines[i][2]];
        if (a != 0 && a == b && b == c) return a;
    }
    return 0;
}

// True if board is full.
static bool board_full(const TicState& s) noexcept {
    for (int i = 0; i < 9; ++i) if (s.cell[i] == 0) return false;
    return true;
}

float ttt_eval(const TicState& s, void*) noexcept {
    int8_t w = winner(s);
    if (w == 1)  return  1.0f;   // X wins (MAX)
    if (w == -1) return -1.0f;   // O wins (MIN)
    return 0.0f;
}

uint32_t ttt_moves(const TicState& s, void*) noexcept {
    if (winner(s) != 0) return 0u;   // terminal win/loss
    uint32_t n = 0u;
    for (int i = 0; i < 9; ++i) if (s.cell[i] == 0) ++n;
    return n;
}

void ttt_apply(const TicState& in, uint32_t k, TicState& out, void*) noexcept {
    out = in;
    // k is the index into empty cells (left-to-right scan).
    uint32_t idx = 0u;
    for (int i = 0; i < 9; ++i) {
        if (in.cell[i] == 0) {
            if (idx == k) { out.cell[i] = in.to_move; break; }
            ++idx;
        }
    }
    out.to_move = static_cast<int8_t>(-in.to_move);
}

bool ttt_terminal(const TicState& s, void*) noexcept {
    return winner(s) != 0 || board_full(s);
}

// Helper: empty Tic-Tac-Toe board, X to move.
TicState empty_board() noexcept {
    TicState s{};
    for (int i = 0; i < 9; ++i) s.cell[i] = 0;
    s.to_move = 1;
    return s;
}

// ── Tests ─────────────────────────────────────────────────────────────────────

// Test 1: Ground truth — from empty board, optimal play is a draw.
void test_ground_truth_draw() {
    SECTION("Test 1: empty board, max_depth=9 → value == 0 (forced draw)");
    TicState root = empty_board();
    MinimaxConfig cfg;
    cfg.max_depth  = 9u;
    cfg.alpha_beta = true;

    MinimaxResult r = minimax<TicState>(root, /*maximizing=*/true,
                                        ttt_eval, ttt_moves, ttt_apply, ttt_terminal,
                                        nullptr, cfg);

    EXPECT(r.value == 0.0f);
    EXPECT(r.best_move < 9u);
    EXPECT(!r.terminal);
    std::printf("    value=%.0f  best_move=%u  nodes=%u\n",
                static_cast<double>(r.value), r.best_move, r.nodes);
}

// Test 2: Correctness oracle — alpha-beta value AND best_move identical to plain.
// Test 3: Pruning benefit — alpha_beta strictly fewer nodes (printed).
void test_oracle_and_pruning() {
    SECTION("Test 2+3: alpha-beta correctness oracle (D-13) + pruning node-count");
    TicState root = empty_board();

    MinimaxConfig cfg_plain;
    cfg_plain.max_depth  = 9u;
    cfg_plain.alpha_beta = false;

    MinimaxConfig cfg_ab;
    cfg_ab.max_depth  = 9u;
    cfg_ab.alpha_beta = true;

    MinimaxResult rp = minimax<TicState>(root, /*maximizing=*/true,
                                          ttt_eval, ttt_moves, ttt_apply, ttt_terminal,
                                          nullptr, cfg_plain);

    MinimaxResult ra = minimax<TicState>(root, /*maximizing=*/true,
                                          ttt_eval, ttt_moves, ttt_apply, ttt_terminal,
                                          nullptr, cfg_ab);

    // Print both node counts so they are visible in stdout (required by §1.8 Test 3).
    std::printf("    plain nodes=%u   alpha-beta nodes=%u\n", rp.nodes, ra.nodes);

    // Test 2: value and best_move must be identical.
    EXPECT(ra.value     == rp.value);
    EXPECT(ra.best_move == rp.best_move);

    // Test 3: alpha-beta must evaluate strictly fewer nodes.
    EXPECT(ra.nodes < rp.nodes);
}

// Test 4: Tactical correctness — take the win.
// Board: X X . / . . . / . . .  (cells 0,1 are X; cell 2 is empty — X wins by playing 2).
// X to move; best_move should be the empty cell that completes row 0.
void test_take_the_win() {
    SECTION("Test 4: X wins in one — best_move is the winning cell, value == 1");
    //  X X .
    //  . . .
    //  . . .
    TicState root{};
    root.cell[0] = 1; root.cell[1] = 1; root.cell[2] = 0;
    for (int i = 3; i < 9; ++i) root.cell[i] = 0;
    root.to_move = 1;  // X to move

    MinimaxConfig cfg;
    cfg.max_depth  = 9u;
    cfg.alpha_beta = true;

    MinimaxResult r = minimax<TicState>(root, /*maximizing=*/true,
                                        ttt_eval, ttt_moves, ttt_apply, ttt_terminal,
                                        nullptr, cfg);

    // The only winning move for X is cell[2] (index 0 among empty cells = move 0).
    // Verify: value == 1 and the chosen move places X on cell 2 (the win).
    EXPECT(r.value == 1.0f);

    // Apply best_move and check that it produces an X-win.
    TicState after{};
    ttt_apply(root, r.best_move, after, nullptr);
    EXPECT(winner(after) == 1);

    std::printf("    value=%.0f  best_move=%u  nodes=%u\n",
                static_cast<double>(r.value), r.best_move, r.nodes);
}

// Test 5: Tactical correctness — block the loss.
// Board: . O O / . . . / X X .  (O threatens row 0; X threatens row 2).
// X to move; X must block O at cell 0, or X wins by completing row 2 (cell 8).
// Either way: value >= 0 (X is not lost) and best_move is legal.
void test_block_the_loss() {
    SECTION("Test 5: O threatens win — X blocks, value >= 0");
    //  . O O
    //  . . .
    //  X X .
    TicState root{};
    for (int i = 0; i < 9; ++i) root.cell[i] = 0;
    root.cell[1] = -1; root.cell[2] = -1;  // O in cells 1,2 (threatens cell 0)
    root.cell[6] =  1; root.cell[7] =  1;  // X in cells 6,7 (threatens cell 8)
    root.to_move = 1;  // X to move

    MinimaxConfig cfg;
    cfg.max_depth  = 9u;
    cfg.alpha_beta = true;

    MinimaxResult r = minimax<TicState>(root, /*maximizing=*/true,
                                        ttt_eval, ttt_moves, ttt_apply, ttt_terminal,
                                        nullptr, cfg);

    EXPECT(r.value >= 0.0f);
    EXPECT(r.best_move < 9u);

    // Verify the move is actually legal (lands on an empty cell).
    TicState after{};
    ttt_apply(root, r.best_move, after, nullptr);
    // The move should not have placed X on a non-empty cell.
    // Count non-zero cells: after should have exactly one more than before.
    int before_filled = 0, after_filled = 0;
    for (int i = 0; i < 9; ++i) {
        if (root.cell[i]  != 0) ++before_filled;
        if (after.cell[i] != 0) ++after_filled;
    }
    EXPECT(after_filled == before_filled + 1);

    std::printf("    value=%.0f  best_move=%u  nodes=%u\n",
                static_cast<double>(r.value), r.best_move, r.nodes);
}

} // namespace

int main() {
    std::printf("[minimax_test] phyriad_search — FR-SEARCH-1 adversarial minimax + alpha-beta\n");
    std::printf("------------------------------------------------------------------------------\n");
    test_ground_truth_draw();
    test_oracle_and_pruning();
    test_take_the_win();
    test_block_the_loss();
    std::printf("------------------------------------------------------------------------------\n");
    const int total = g_pass + g_fail;
    if (g_fail == 0) std::printf("[ OK ] %d/%d checks passed\n", g_pass, total);
    else             std::printf("[FAIL] %d/%d checks FAILED\n", g_fail, total);
    return g_fail ? 1 : 0;
}
// Made with my soul - Swately <3
