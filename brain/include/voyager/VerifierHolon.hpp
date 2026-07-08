// apps/voyager_agent/include/voyager/VerifierHolon.hpp
// The Verifier holon — FR-PHYRIAGER-1: Outcome-Verification Holon.
//
// Closes the analysis → work → feedback → analysis loop: each tick it evaluates the
// planner's current Expectation against honest perceived state (inventory / caps /
// vitals) and writes a Verdict + short last_outcome string onto the AgentBlackboard.
//
// Design (mirroring ReflexHolon pattern): noexcept, zero-alloc, per-instance POD state.
// The Planner declares WHAT it expects (kind/cat/amount); the Verifier captures the
// baseline the first tick it sees a NEW expectation — so the delta accumulates against a
// frozen start. A watchdog fires if nothing changes for kWatchdogTicks → Fail.
//
// D-2 zero-alloc, D-4 fixed-capacity (one active Expectation), D-7 noexcept,
// D-13 correctness vs ground-truth, D-16 single source (goal↔expectation table in brain).
#pragma once
#include "voyager/AgentBlackboard.hpp"
#include "voyager/ShmChannels.hpp"
#include "voyager/DropKnowledge.hpp"   // FR-PHYRIAGER-9: DropExpectation

namespace phyriad::voyager {

// Per-instance tracking state for the Verifier holon (lives on the brain stack).
struct VerifierState {
    Expectation   tracking{};        // the expectation whose baseline we captured
    float         baseline = 0.0f;   // ground-truth value captured at commit (count/level)
    std::uint64_t commit_tick = 0;   // game_tick of the current watch window (re-armed per verdict)
    bool          active = false;
    std::uint32_t attempts = 0u;     // FR-PHYRIAGER-9: break-attempts on a probabilistic drop
};

// FR-PHYRIAGER-9: OUTCOME-AWARE context for an InvCategoryDelta (break) expectation. When the
// brain supplies this, the verifier reasons with the PUBLIC drop tables instead of a blind
// watchdog: it distinguishes "still collecting the fallen drop" (Pending), "wrong tool, no
// drop expected" (needs-tool, not an aim fail), "probabilistic — a dropless attempt is normal"
// (don't fail), and a genuine deterministic "no-drop" (real fail). Absent (nullptr) → the
// verifier keeps the FR-PHYRIAGER-1 reactive watchdog behaviour (fully backward compatible).
struct OutcomeContext {
    bool            enabled = false;          // false → FR-1 reactive watchdog (back-compat)
    DropExpectation expect{};                 // from DropKnowledge::expected_drops(block_cat, caps)
    bool            item_seen_nearby = false; // an ent::ITEM is within pickup range (the window)
};

// Honest ground-truth read: total count of inventory items in category `cat`.
// O(inv_count ≤ 16), noexcept, zero-alloc.
[[nodiscard]] float inventory_count(const shm::RawPerception& p, std::uint16_t cat) noexcept;

// Evaluate bb.expectation against the latest perception; write bb.verdict + bb.last_outcome.
// Captures the baseline when the expectation first arrives or CHANGES (a different action).
// On EITHER verdict it CONSUMES — re-baselines to the current value and re-arms the watchdog
// — so a repeated identical action (chop the next tree) measures its OWN delta rather than
// inheriting a satisfied baseline, and a Fail gives the next attempt a fresh window. The
// watchdog therefore tracks real elapsed time, not per-LLM-emission resets. noexcept, zero-alloc.
//
// FR-PHYRIAGER-9: pass a non-null `octx` (enabled) for OUTCOME-AWARE verification of break
// actions (see OutcomeContext). nullptr → unchanged FR-1 behaviour.
void verify_tick(const shm::RawPerception& p, AgentBlackboard& bb, VerifierState& st,
                 const OutcomeContext* octx = nullptr) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
