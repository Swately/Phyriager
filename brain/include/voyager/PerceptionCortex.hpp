// apps/voyager_agent/include/voyager/PerceptionCortex.hpp
// Perception cortex — Vista layer 2 (FR-PHYRIAGER-4): egocentric decaying spatial memory,
// affordance classification, and cost-field navigation for the Phyriager brain.
//
// Turns the honest FOV fan into a decaying egocentric spatial model so the agent routes
// AROUND hazards/obstacles toward the goal instead of digging through them blindly.
// The dig-out reflex is demoted to a last-resort fallback (active only while boxed_in).
//
// Honesty gate (D-13): the cortex ingests ONLY `shm::RawPerception` — no Level/world
// handle exists in this type, so X-ray is structurally impossible. Deposits come
// exclusively from perceived fan cells + visible entities; decay is the honest forgetting
// of cells not re-perceived.
//
// Reuse (D-12): the decaying 2D grid + gradient primitive is
// `architecture::PheromoneChannel<float,64>` — consumed, NOT reinvented.
// Affordance categories mirror `block::*` from ShmChannels.hpp (D-16 single source).
#pragma once
#include "voyager/ShmChannels.hpp"
#include <phyriad/architecture/PheromoneChannel.hpp>

#include <cstddef>
#include <cstdint>

namespace phyriad::voyager {

// Result the planner / emit_action consume each tick. POD (zero-init = hold).
struct CortexHeading {
    float dir_x    = 0.0f;   // unit heading to move (0,0 = hold / no goal)
    float dir_z    = 0.0f;
    float cost     = 0.0f;   // cost of the chosen direction (lower = better)
    bool  boxed_in = false;  // no low-cost direction exists → dig-out may arm
};

// Egocentric decaying spatial memory + local cost-field navigator.
// Brain-local (non-movable, non-copyable — D-10 address-stable mind).
class PerceptionCortex {
public:
    PerceptionCortex() noexcept = default;

    // Non-movable, non-copyable — contains PheromoneChannel which is also non-movable.
    PerceptionCortex(const PerceptionCortex&)            = delete;
    PerceptionCortex& operator=(const PerceptionCortex&) = delete;
    PerceptionCortex(PerceptionCortex&&)                  = delete;
    PerceptionCortex& operator=(PerceptionCortex&&)       = delete;

    // ── Hot-path API (zero-alloc, noexcept) ─────────────────────────────────────

    // 1. Classify the fan + visible entities into grid deposits (perceived cells ONLY).
    //    Captures the agent origin (ox_, oz_) for this sweep. Call once per perception sweep.
    void ingest(const shm::RawPerception& p) noexcept;

    // 2. Honest forgetting — decay both fields one step. Call once per perception sweep.
    void decay() noexcept;

    // 3. Choose the best heading toward (goal_dx, goal_dz) routing around peril.
    //    Returns a zero-heading when (goal_dx, goal_dz) == (0, 0).
    [[nodiscard]] CortexHeading best_heading(float goal_dx, float goal_dz) const noexcept;

    // 4. One-line operator/LLM digest, e.g. "peril:ENone boxed:0". Writes into out[0..n).
    void digest(char* out, std::size_t n) const noexcept;

    // ── Test / debug accessors (no world handle — honesty gate is structural) ────
    // Direct grid deposit for unit tests (production code ONLY calls ingest).
    void  deposit_peril(std::uint32_t gx, std::uint32_t gz, float amount) noexcept;
    [[nodiscard]] float peril_at(std::uint32_t gx, std::uint32_t gz) const noexcept;
    [[nodiscard]] float seen_at (std::uint32_t gx, std::uint32_t gz) const noexcept;

private:
    // Two 64×64 float pheromone grids (16 KiB each), pre-allocated, no heap.
    architecture::PheromoneChannel<float, 64> peril_{};   // hazard repulsor; decays
    architecture::PheromoneChannel<float, 64> seen_{};    // recency marker;   decays
    // Agent's world block origin captured at ingest, for world→grid mapping.
    std::int32_t ox_ = 0, oz_ = 0;
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
