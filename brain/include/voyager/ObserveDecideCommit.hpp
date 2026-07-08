// apps/voyager_agent/include/voyager/ObserveDecideCommit.hpp
// FR-PHYRIAGER-7 — the deliberate OBSERVE→DECIDE→COMMIT cycle (brain planner/exploration
// layer). A pure, testable FSM that fixes the "always moving" wandering: the agent STOPS to
// look, DECIDES on a FRESH visual digest tied to its (stationary) position, then COMMITS to
// the chosen target without re-observing/re-planning every tick.
//
// The survival REFLEX (ReflexHolon: lava/drowning/hostile/fall) stays continuous at 20 Hz
// ABOVE this cycle — a hazard interrupts any phase (reflex_overriding) and the cycle restarts
// at OBSERVE on stand-down (a fresh look after danger).
//
// This struct holds ONLY the cycle's state + the pure transition logic (no I/O, no planner
// calls). The brain loop feeds it per-tick facts (OdcTick) and performs the side effects it
// returns (OdcAction): write a STOP command, trigger an INSPECT, request one plan. Keeping
// the logic pure makes every transition unit-testable without Ollama/SHM/Minecraft.
//
// Dogmas: D-2 zero-alloc (POD state, no heap); D-7 noexcept; D-11 deterministic + testable.
#pragma once
#include <cstdint>

namespace phyriad::voyager {

enum class ObsPhase : std::uint8_t { Observe = 0, Decide = 1, Commit = 2 };

// Per-tick facts the brain feeds the cycle.
struct OdcTick {
    bool          have_perception   = false;
    bool          reflex_overriding = false;  // a hazard owns the body this tick
    float         px = 0.0f, pz = 0.0f;       // current player position (blocks)
    std::uint64_t game_tick = 0u;             // MC game tick (20/s)
    bool          inspect_active    = false;  // planner.inspect_active()
    bool          is_planning       = false;  // planner.is_planning()
    std::uint64_t command_seq       = 0u;     // ctx.command.seq (detect "planner emitted")
    bool          boxed_in          = false;  // cortex_heading.boxed_in
    bool          verifier_success  = false;  // bb.verdict == Verdict::Success
    // The command the planner emitted this tick (read only when latching at DECIDE→COMMIT).
    float         emitted_move_x = 0.0f, emitted_move_z = 0.0f;
    bool          emitted_has_move = false;
};

// What the brain must DO this tick (the side effects it performs after step()).
struct OdcAction {
    bool        halt_and_mark   = false;   // write a STOP command + this is the OBSERVE anchor
    bool        trigger_inspect = false;   // call trigger_inspect(deep)
    bool        deep            = false;   // panorama (true) vs quick frontal look (false)
    bool        request_plan    = false;   // call planner.request_plan() (one plan, fresh digest)
    ObsPhase    phase           = ObsPhase::Observe;  // resulting phase (logging)
    const char* note            = "";      // short reason (logging / test assertions)
};

class ObserveDecideCommit {
public:
    // ── Tunables (named, documented — NADA mágico) ────────────────────────────
    static constexpr double        kCommitTimeoutSec    = 6.0;   // max time committed to a target
    static constexpr float         kCommitReachTol      = 1.5f;  // blocks — "arrived"
    static constexpr std::uint32_t kNoProgressToDeep    = 3u;    // no-progress cycles → DEEP observe
    static constexpr float         kZoneProgressBlocks  = 6.0f;  // net move counting as real progress
    static constexpr double        kBoxedCommitAbortSec = 2.0;   // boxed-in this long in COMMIT → abort
    static constexpr double        kTicksPerSec         = 20.0;  // MC game-tick rate

    ObserveDecideCommit() noexcept = default;

    // Advance the cycle one brain tick; returns the side effects the brain must perform.
    // noexcept, zero-alloc.
    [[nodiscard]] OdcAction step(const OdcTick& t) noexcept;

    // Accessors (for logging + tests).
    [[nodiscard]] ObsPhase      phase()       const noexcept { return phase_; }
    [[nodiscard]] std::uint32_t no_progress() const noexcept { return no_progress_commits_; }
    [[nodiscard]] bool          committing_move() const noexcept { return commit_is_move_; }

private:
    ObsPhase      phase_               = ObsPhase::Observe;
    bool          observe_triggered_   = false;  // INSPECT fired for this OBSERVE
    bool          decide_plan_started_ = false;  // the DECIDE plan actually went in flight
    std::uint64_t decide_start_seq_    = 0u;     // command.seq at DECIDE start
    float         commit_x_ = 0.0f, commit_z_ = 0.0f;  // latched move target
    bool          commit_is_move_      = false;
    std::uint64_t commit_start_tick_   = 0u;     // game tick at COMMIT entry (timeout)
    std::uint32_t commit_boxed_ticks_  = 0u;     // consecutive boxed-in ticks in COMMIT
    std::uint32_t no_progress_commits_ = 0u;     // consecutive cycles with no net progress
    float         cycle_start_px_ = 0.0f, cycle_start_pz_ = 0.0f;  // OBSERVE anchor position
    bool          reflex_paused_       = false;  // a hazard interrupted the cycle
};

} // namespace phyriad::voyager
// Made with my soul - Swately <3
