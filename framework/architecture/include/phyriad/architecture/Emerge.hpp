// framework/architecture/include/phyriad/architecture/Emerge.hpp
// L5 minimal — Role::emerge() default rule (Fase 1 of MODE_D_ROADMAP).
//
// Designed in [`ARCHITECTURE_IMPLEMENTATION_STRATEGIES.md`](docs/planning/
// ARCHITECTURE_IMPLEMENTATION_STRATEGIES.md) §7. This header ships the
// **minimal-L5** boundary documented there: the substrate provides the
// `Role` enum (HolonContext.hpp) + the `HolonProps` POD + a deterministic
// default rule that maps (task, props) → Role. Consumers that need more
// elaborate logic (`(α, β, δ)` coupling measurement, BlackboardView
// scanning, pheromone-gradient sensitivity) layer their own specialisation
// on top — those richer signals belong in the `context` pillar's
// ContextStabilityOracle per CONTEXT_PILLAR_MASTER_PLAN.md §4.5.
//
// Why ship the simplified rule first:
//   - The richer rule from IMPL_STRATEGIES §7.3 references inputs that
//     are not yet established at L4 (`BlackboardView<Fact>` requires a
//     specific Fact template parameter; `Pher gradient` requires a
//     specific PheromoneChannel attached to the holon). The minimal rule
//     uses ONLY HolonProps (structural) + the Task POD (caller-provided
//     hints), so it is callable from any consumer that already builds a
//     Holarchy.
//   - The minimal rule satisfies the §7 contract: deterministic, no ML,
//     no allocation, noexcept. It is a baseline against which future
//     learned variants must justify themselves with measured improvement.
//   - Per MODE_D_ROADMAP §1, Mode D dispatch decomposition does not yet
//     ship — when it does, the richer rule lands as part of the context
//     pillar's P7 oracle, not as architecture-level work.
//
// Public surface:
//
//   namespace phyriad::architecture {
//       struct HolonProps;
//       [[nodiscard]] Role emerge_default(const Task&,
//                                         const HolonProps&) noexcept;
//   }
//
// Consumer integration:
//   - Holarchy::sweep (arc 9 — 2026-05-28) now dispatches the result of
//     `emerge_default(task, props)` to `tick_once` for every holon it
//     visits. The structural `HolonProps` (depth / child_count /
//     sibling_count / parent_id) come from the Holarchy slot table;
//     consumers see the HMAS taxonomy roles ({Autonomous, Cooperator,
//     Delegator, Leader}) in `ctx.current_role()` and can branch on
//     them inside their tick(ctx).
//   - `Substrate::sweep_infrastructure` (the §7.6 boot-time-registration
//     sweep path) continues to dispatch `Role::Default` — infrastructure
//     holons are standalone, not in a tree, and the §7.6 contract treats
//     them as semantically orthogonal to the holarchy's structural-role
//     assignment.

#pragma once

#include <phyriad/architecture/HolonContext.hpp>  // Role, Task, HolonId

#include <cstdint>

namespace phyriad::architecture {

// ── HolonProps ──────────────────────────────────────────────────────────────
// Structural snapshot of a holon's position in the holarchy. Passed to
// `emerge_default` so the rule can branch on leaf/interior/root + sibling
// count + parent. POD by construction (4 × 4 bytes = 16 bytes); satisfies
// `schema::PodMessage<HolonProps>` if anyone wants to ride it through a
// channel later (it is not required to be a PodMessage today — the L5
// rule is a pure function in the same translation unit cluster, so we
// avoid the PodMessage concept dependency to keep this header light).
struct HolonProps {
    std::uint32_t depth          = 0;                 // 0 = root; +1 per level
    std::uint32_t child_count    = 0;
    std::uint32_t sibling_count  = 0;                 // peers under same parent
    HolonId       parent_id      = kInvalidHolonId;   // 0 for root
};

static_assert(sizeof(HolonProps)   == 16u, "HolonProps layout drift");
static_assert(alignof(HolonProps)  <= 8u,  "HolonProps overaligned");

// ── Task flag bits consumed by emerge_default ───────────────────────────────
// The parent of a holon can hint at role assignment by setting bits in the
// Task POD it dispatches. These flags are advisory — they short-circuit the
// rule to a definite Role without changing the rule's contract.
//
// Bit 0: parent explicitly designates this holon as the Leader of the
//        current task. Sidesteps the structural fall-through.
inline constexpr std::uint32_t kTaskFlagLeaderAssigned = 0x1u;

// Bit 1: parent designates this holon as a Cooperator. Useful when the
//        parent runs Pattern D fork-join (IM_REAL.md §5.4) and wants all
//        peer-children to behave laterally.
inline constexpr std::uint32_t kTaskFlagCooperatorAssigned = 0x2u;

// task.arg0 semantic in emerge_default: "delegation threshold" hint.
// Non-zero arg0 with multiple siblings biases the rule toward Cooperator;
// zero arg0 with multiple children biases toward Delegator. The exact
// numeric value is not consumed in v0 — only whether it is zero or
// non-zero. Future variants may use it as a scalar threshold.

// ── emerge_default ──────────────────────────────────────────────────────────
// Deterministic default Role assignment rule (per IMPL_STRATEGIES §7.3,
// simplified for v0 — no BlackboardView / no pheromone gradient).
//
// Decision precedence:
//   1. Leaf holon (no children): always Autonomous — there is nothing to
//      coordinate.
//   2. Explicit parent hint (`kTaskFlagLeaderAssigned`): Leader.
//   3. Explicit parent hint (`kTaskFlagCooperatorAssigned`): Cooperator.
//   4. Cooperative structural pattern (≥ 2 siblings AND task.arg0 ≠ 0):
//      Cooperator. The hint that the parent dispatched a Pattern D-shaped
//      task is the non-zero arg0; multiple siblings means there are peers
//      to coordinate with.
//   5. Multi-child interior (child_count ≥ 2 AND task.arg0 = 0): Delegator.
//      The default for a node that "has work to spread out" but no parent
//      hint and no coop signal.
//   6. Single-child interior (child_count == 1): Leader. One child to
//      orchestrate; the rule picks Leader over Delegator to avoid the
//      degenerate case where a Delegator's "subset of children" is the
//      one child it has.
//   7. Fall-through: Autonomous (defensive; rule 1 should already match).
//
// Properties:
//   - Deterministic: same (task, props) → same Role.
//   - noexcept; no allocations; no global state.
//   - Returns only the four HMAS roles: {Autonomous, Cooperator,
//     Delegator, Leader}. Never returns the legacy Default / Worker /
//     Observer values.
//
// Future extension (NOT v0):
//   - A templated overload taking BlackboardView<Fact> + Pher gradient
//     when L4 + L2c provide them in a callable form. The current
//     architecture pillar does not expose a `BlackboardView` type yet
//     — it ships when the context pillar's P9 oracle integrates.
[[nodiscard]] inline Role emerge_default(const Task&       task,
                                         const HolonProps& self) noexcept
{
    // 1. Leaf — nothing to coordinate.
    if (self.child_count == 0u) {
        return Role::Autonomous;
    }
    // 2-3. Explicit parent hints take precedence over structural fall-through.
    if (task.flags & kTaskFlagLeaderAssigned) {
        return Role::Leader;
    }
    if (task.flags & kTaskFlagCooperatorAssigned) {
        return Role::Cooperator;
    }
    // 4. Cooperative pattern — peers + non-zero delegation hint.
    if (self.sibling_count >= 2u && task.arg0 != 0u) {
        return Role::Cooperator;
    }
    // 5-6. Multi-child vs single-child interior.
    if (self.child_count >= 2u) {
        return Role::Delegator;
    }
    if (self.child_count == 1u) {
        return Role::Leader;
    }
    // 7. Defensive fall-through (unreachable given 1).
    return Role::Autonomous;
}

} // namespace phyriad::architecture

// Made with my soul - Swately <3
