// framework/search/include/phyriad/search/Plan.hpp
// AND-OR backward planning (P2) over a typed search::Graph — the tech-tree case.
//
// To make a goal item, walk the graph BACKWARD: an OR node (an item) is obtainable
// if ANY of its producer edges leads to an obtainable producer; an AND node (a
// recipe) is obtainable iff ALL its ingredient edges are. `satisfied_fn` = "the
// agent already has this" (a leaf — no step needed). The solve is a memoized,
// cycle-safe backward DFS (state UNKNOWN/SOLVING/SOLVED/UNREACHABLE in scratch_),
// emitting a POST-ORDER plan (ingredients before the result). The cost-aware
// variant picks the cheapest OR branch via a captureless WeightFn on the producer
// edge. An unreachable goal returns false — an honest "no plan", never a partial
// one. All state in the caller's arena (D-2); noexcept. Node kind is a caller
// projection (KindFn) because the pillar does not fix the Node POD layout — same
// pattern as SatisfiedFn. Contract: SEARCH_MASTER_PLAN §4 P2/§5 + SEARCH_IMPLEMENTATION_STRATEGIES §3.
#pragma once

#include <phyriad/search/Search.hpp>   // WeightFn, NodeId, kInvalidNode, kUnreachedDist, SearchArena

#include <cstdint>

namespace phyriad::search {

// One ordered plan step: "make `make` via recipe `via_recipe`". For a base item
// obtained without a recipe, via_recipe == kInvalidNode. Steps are emitted in
// post-order (every ingredient's step precedes the step that consumes it).
struct PlanStep { NodeId make; NodeId via_recipe; };

// Node role in the AND-OR graph (a caller projection — see file header).
enum class NodeKind : std::uint8_t { OrItem = 0, AndRecipe = 1 };

// "Does the agent already have this?" — a leaf; true ⇒ no step needed.
using SatisfiedFn = bool (*)(NodeId, void* ctx) noexcept;
// Role of a node (OR item vs AND recipe).
using KindFn      = NodeKind (*)(NodeId, void* ctx) noexcept;
// WeightFn (cost on a producer edge) is reused from Search.hpp.

namespace detail {

enum : std::uint32_t { kPlanUnknown = 0u, kPlanSolving = 1u, kPlanSolved = 2u, kPlanUnreachable = 3u };

template <class G, std::uint32_t MaxN>
struct PlanCtx {
    const G*           g;
    SatisfiedFn        sat;
    KindFn             kind;
    WeightFn           w;        // nullptr ⇒ first-obtainable producer; else cheapest
    void*              user;
    SearchArena<MaxN>* a;
    PlanStep*          steps;    // capacity must be >= g.node_count()
    std::uint32_t      count;
};

// Returns the cost of obtaining `node` (0 if already satisfied), or kUnreachedDist
// if unobtainable. Memoizes state in scratch_ and the chosen producer recipe of an
// OR node in came_from_; cost in dist_. Cycle-safe: a node re-entered while SOLVING
// is treated as unobtainable on that branch.
template <class G, std::uint32_t MaxN>
float plan_solve(PlanCtx<G, MaxN>& c, NodeId node) noexcept {
    SearchArena<MaxN>& a = *c.a;
    if (c.sat(node, c.user)) {
        a.scratch_[node] = kPlanSolved; a.came_from_[node] = kInvalidNode; a.dist_[node] = 0.0f;
        return 0.0f;
    }
    const std::uint32_t st = a.scratch_[node];
    if (st == kPlanSolved)      return a.dist_[node];
    if (st == kPlanUnreachable) return kUnreachedDist;
    if (st == kPlanSolving)     return kUnreachedDist;   // cycle on this branch
    a.scratch_[node] = kPlanSolving;

    float result = kUnreachedDist;
    const auto nbrs = c.g->neighbors(node);
    if (c.kind(node, c.user) == NodeKind::OrItem) {
        // OR: obtainable via ANY producer; pick the first (w==nullptr) or cheapest.
        float best = kUnreachedDist; NodeId best_recipe = kInvalidNode;
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) {
            const NodeId R = nbrs[i].to;
            const float rc = plan_solve(c, R);
            if (rc < kUnreachedDist) {
                const float branch = (c.w ? c.w(nbrs.b_ + i, c.user) : 0.0f) + rc;
                if (!c.w) { best = branch; best_recipe = R; break; }
                if (branch < best) { best = branch; best_recipe = R; }
            }
        }
        a.came_from_[node] = best_recipe;
        result = best;
    } else {
        // AND: obtainable iff ALL ingredients are; cost = sum of ingredient costs.
        float sum = 0.0f; bool ok = true;
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) {
            const float ic = plan_solve(c, nbrs[i].to);
            if (ic >= kUnreachedDist) { ok = false; break; }
            sum += ic;
        }
        result = ok ? sum : kUnreachedDist;
    }

    a.scratch_[node] = (result < kUnreachedDist) ? kPlanSolved : kPlanUnreachable;
    a.dist_[node] = result;
    return result;
}

// Post-order emission of the plan from a solved node. Uses visited_ to dedup (each
// item emitted once) and stay cycle-safe. Only ever called on item (OR) nodes; the
// chosen recipe lives in came_from_ and its ingredients are emitted first.
template <class G, std::uint32_t MaxN>
void plan_emit(PlanCtx<G, MaxN>& c, NodeId node) noexcept {
    SearchArena<MaxN>& a = *c.a;
    if (c.sat(node, c.user)) return;     // already have it — no step
    if (a.seen(node)) return;            // already emitted
    a.mark(node);
    const NodeId R = a.came_from_[node]; // chosen producer recipe
    if (R != kInvalidNode) {
        const auto nbrs = c.g->neighbors(R);
        for (std::uint32_t i = 0; i < nbrs.size(); ++i) plan_emit(c, nbrs[i].to);
    }
    if (c.steps) c.steps[c.count] = PlanStep{ node, R };
    ++c.count;
}

} // namespace detail

// Cost-aware AND-OR backward plan: among an item's producer recipes, pick the one
// minimising (producer-edge weight + downstream cost). `steps` capacity must be
// >= g.node_count(); `*n` receives the plan length. Returns false (no plan) for an
// unreachable goal — never a partial plan. No allocation.
template <class G, std::uint32_t MaxN>
bool plan_backward_cost(const G& g, NodeId goal, SatisfiedFn sat, KindFn kind, WeightFn w,
                        void* ctx, SearchArena<MaxN>& a, PlanStep* steps, std::uint32_t* n) noexcept {
    if (n) *n = 0u;
    const std::uint32_t nn = g.node_count();
    if (goal >= nn) return false;
    a.reset(nn);
    for (std::uint32_t i = 0; i < nn; ++i) a.scratch_[i] = detail::kPlanUnknown;  // plan state

    detail::PlanCtx<G, MaxN> c{ &g, sat, kind, w, ctx, &a, steps, 0u };
    if (detail::plan_solve(c, goal) >= kUnreachedDist) return false;   // honest: no plan
    detail::plan_emit(c, goal);                                        // visited_ dedup (cleared by reset)
    if (n) *n = c.count;
    return true;
}

// First-obtainable AND-OR backward plan: OR nodes pick the first satisfiable
// producer (edge insertion order). Equivalent to plan_backward_cost with w == nullptr.
template <class G, std::uint32_t MaxN>
bool plan_backward(const G& g, NodeId goal, SatisfiedFn sat, KindFn kind, void* ctx,
                   SearchArena<MaxN>& a, PlanStep* steps, std::uint32_t* n) noexcept {
    return plan_backward_cost(g, goal, sat, kind, /*w=*/nullptr, ctx, a, steps, n);
}

} // namespace phyriad::search
// Made with my soul - Swately <3
