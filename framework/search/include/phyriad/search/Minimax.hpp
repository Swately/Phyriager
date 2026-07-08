// framework/search/include/phyriad/search/Minimax.hpp
// Adversarial (minimax + alpha-beta) search over an implicit game tree.
//
// FR-SEARCH-1 — two-player zero-sum perfect-information game, optimal move search.
// The game tree is never materialised — children are generated on the fly by callbacks.
// Optional alpha-beta pruning returns the SAME value + best_move with fewer nodes.
//
// Dogma compliance:
//   D-2/D-4  zero heap — recursion bounded by cfg.max_depth; children are stack-local.
//   D-7      noexcept boundary throughout.
//   D-8      GameState must be trivially copyable (static_assert enforced).
//   D-9      captureless fn-ptrs + void* ctx — no std::function, no captures.
//   D-13     alpha-beta correctness oracle (value AND best_move identical to plain).
//
// Spec: docs/canon/FR_SEARCH_IMPL.md §1.
#pragma once
#include <cstdint>
#include <type_traits>

namespace phyriad::search {

// Static value of `state` from the MAXIMIZING player's perspective
// (higher = better for MAX). For a terminal leaf this is the exact game outcome;
// at the depth cap it is a heuristic estimate.
template <class GameState>
using GameEvalFn     = float    (*)(const GameState&, void* ctx) noexcept;

// Number of legal moves from `state` (0 == terminal). Moves are indexed [0, n).
template <class GameState>
using GameMovesFn    = uint32_t (*)(const GameState&, void* ctx) noexcept;

// Writes into `out` the state after applying move index `k` to `in`.
template <class GameState>
using GameApplyFn    = void     (*)(const GameState& in, uint32_t k, GameState& out, void* ctx) noexcept;

// True if `state` is terminal (win/loss/draw). (A consumer may equivalently return
// 0 from GameMovesFn; both are checked.)
template <class GameState>
using GameTerminalFn = bool     (*)(const GameState&, void* ctx) noexcept;

inline constexpr uint32_t kNoMove = 0xFFFFFFFFu;

struct MinimaxConfig {
    uint32_t max_depth  = 64u;    ///< Ply cap. At depth 0, GameEvalFn is the heuristic leaf.
    bool     alpha_beta = true;   ///< Alpha-beta pruning (same result, fewer nodes).
};

struct MinimaxResult {
    float    value     = 0.0f;       ///< Minimax value of the root (MAX's perspective).
    uint32_t best_move = kNoMove;    ///< Optimal move index from root (kNoMove if terminal).
    uint32_t nodes     = 0u;         ///< Game-tree nodes evaluated (the Q7 pruning metric).
    bool     terminal  = false;      ///< True if the root itself is terminal.
};

/// Optimal move + minimax value from `root`. `maximizing` = is it MAX's turn at the
/// root. Returns the same value/move with or without `cfg.alpha_beta`; alpha-beta
/// only lowers `nodes`.
template <class GameState>
MinimaxResult minimax(const GameState& root, bool maximizing,
                      GameEvalFn<GameState>     eval,
                      GameMovesFn<GameState>    moves,
                      GameApplyFn<GameState>    apply,
                      GameTerminalFn<GameState> terminal,
                      void* ctx, const MinimaxConfig& cfg) noexcept;

// ── Implementation ────────────────────────────────────────────────────────────

namespace detail {

inline constexpr float kInf = 1e30f;

template <class GameState>
float minimax_rec(const GameState& s, bool maximizing, uint32_t depth,
                  float alpha, float beta, bool use_ab,
                  GameEvalFn<GameState> eval, GameMovesFn<GameState> moves,
                  GameApplyFn<GameState> apply, GameTerminalFn<GameState> term,
                  void* ctx, uint32_t& nodes) noexcept {
    ++nodes;
    if (depth == 0u || term(s, ctx)) return eval(s, ctx);
    const uint32_t nm = moves(s, ctx);
    if (nm == 0u) return eval(s, ctx);            // no moves == terminal

    if (maximizing) {
        float best = -kInf;
        for (uint32_t m = 0u; m < nm; ++m) {
            GameState child;                       // stack-local; trivially copyable
            apply(s, m, child, ctx);
            const float v = minimax_rec(child, false, depth - 1u, alpha, beta, use_ab,
                                        eval, moves, apply, term, ctx, nodes);
            if (v > best) best = v;
            if (use_ab) { if (best > alpha) alpha = best; if (alpha >= beta) break; }
        }
        return best;
    } else {
        float best = kInf;
        for (uint32_t m = 0u; m < nm; ++m) {
            GameState child;
            apply(s, m, child, ctx);
            const float v = minimax_rec(child, true, depth - 1u, alpha, beta, use_ab,
                                        eval, moves, apply, term, ctx, nodes);
            if (v < best) best = v;
            if (use_ab) { if (best < beta) beta = best; if (alpha >= beta) break; }
        }
        return best;
    }
}

} // namespace detail

template <class GameState>
MinimaxResult minimax(const GameState& root, bool maximizing,
                      GameEvalFn<GameState> eval, GameMovesFn<GameState> moves,
                      GameApplyFn<GameState> apply, GameTerminalFn<GameState> terminal,
                      void* ctx, const MinimaxConfig& cfg) noexcept {
    static_assert(std::is_trivially_copyable_v<GameState>,
        "phyriad::search::minimax: GameState must be trivially copyable (plain POD).");

    MinimaxResult r;
    const bool root_term = terminal(root, ctx) || moves(root, ctx) == 0u;
    if (root_term || cfg.max_depth == 0u) {
        r.value = eval(root, ctx); r.best_move = kNoMove; r.nodes = 1u;
        r.terminal = root_term; return r;
    }

    const uint32_t nm = moves(root, ctx);
    float    best       = maximizing ? -detail::kInf : detail::kInf;
    uint32_t best_move  = kNoMove;
    float    alpha = -detail::kInf, beta = detail::kInf;
    uint32_t nodes = 1u;                            // count the root

    // Explore EVERY root child (no root-level cutoff) so best_move is the true argmax.
    for (uint32_t m = 0u; m < nm; ++m) {
        GameState child;
        apply(root, m, child, ctx);
        const float v = detail::minimax_rec(child, !maximizing, cfg.max_depth - 1u,
                                            alpha, beta, cfg.alpha_beta,
                                            eval, moves, apply, terminal, ctx, nodes);
        if (maximizing) { if (v > best) { best = v; best_move = m; } if (cfg.alpha_beta && best > alpha) alpha = best; }
        else            { if (v < best) { best = v; best_move = m; } if (cfg.alpha_beta && best < beta ) beta  = best; }
    }
    r.value = best; r.best_move = best_move; r.nodes = nodes; r.terminal = false;
    return r;
}

} // namespace phyriad::search
// Made with my soul - Swately <3
