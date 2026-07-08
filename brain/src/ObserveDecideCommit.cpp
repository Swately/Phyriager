// apps/voyager_agent/src/ObserveDecideCommit.cpp
// FR-PHYRIAGER-7 — OBSERVE→DECIDE→COMMIT pure transition logic. See the header for the
// contract. No I/O, no planner/SHM calls — the brain performs the returned side effects.
#include "voyager/ObserveDecideCommit.hpp"

namespace phyriad::voyager {

OdcAction ObserveDecideCommit::step(const OdcTick& t) noexcept
{
    OdcAction a{};

    if (!t.have_perception) { a.phase = phase_; a.note = "no-perception"; return a; }

    // ── Reflex (survival) wins: a hazard interrupts any phase; resume → fresh OBSERVE. ──
    if (t.reflex_overriding) {
        reflex_paused_ = true;
        a.phase = phase_;
        a.note  = "reflex-paused";
        return a;
    }
    if (reflex_paused_) {                       // danger passed → take a fresh look
        reflex_paused_     = false;
        phase_             = ObsPhase::Observe;
        observe_triggered_ = false;
    }

    switch (phase_) {
    case ObsPhase::Observe: {
        if (!observe_triggered_) {
            // Halt + anchor where we look FROM, then trigger the INSPECT. DEEP = 4-yaw
            // panorama once we have been wandering with no net progress; QUICK otherwise.
            // Do NOT transition this same tick: t.inspect_active was sampled BEFORE the
            // brain fires trigger_inspect(), so it is still false here. Wait for the next
            // tick(s) where it reflects the worker actually running, then finishing.
            a.halt_and_mark   = true;
            a.trigger_inspect = true;
            a.deep            = (no_progress_commits_ >= kNoProgressToDeep);
            cycle_start_px_   = t.px;
            cycle_start_pz_   = t.pz;
            observe_triggered_ = true;
            a.note = a.deep ? "observe-deep" : "observe-quick";
        } else if (!t.inspect_active) {
            // The INSPECT (triggered on a prior tick) has finished → the vision[inspect]:
            // digest is FRESH and tied to THIS (unmoved) position → DECIDE.
            phase_               = ObsPhase::Decide;
            decide_plan_started_ = false;
            decide_start_seq_    = t.command_seq;
            a.request_plan       = true;         // fire exactly ONE plan on the fresh digest
            a.note               = "decide-start";
        } else {
            a.note = "observe-inspecting";
        }
        break;
    }
    case ObsPhase::Decide: {
        // The agent stays stationary (the brain holds the OBSERVE stop) while the async plan
        // is in flight, so the plan necessarily lands on the SAME position+perception that
        // produced it (the plan↔observation binding).
        if (t.is_planning) {
            decide_plan_started_ = true;
            a.note = "decide-planning";
        } else if (decide_plan_started_) {
            if (t.command_seq != decide_start_seq_) {     // planner emitted a command → latch
                commit_x_          = t.emitted_move_x;
                commit_z_          = t.emitted_move_z;
                commit_is_move_    = t.emitted_has_move;
                commit_start_tick_ = t.game_tick;
                commit_boxed_ticks_ = 0u;
                phase_             = ObsPhase::Commit;
                a.note             = "commit-latched";
            } else {                                       // planner said nothing → re-observe
                ++no_progress_commits_;
                phase_             = ObsPhase::Observe;
                observe_triggered_ = false;
                a.note             = "decide-empty";
            }
        } else {
            a.note = "decide-wait-start";
        }
        break;
    }
    case ObsPhase::Commit: {
        // Execute the latched target with the EXISTING locomotion (the brain holds the move
        // command) — NO re-observe, NO re-plan each tick. Exit on reach / timeout / boxed /
        // outcome achieved.
        bool        done = false;
        const char* why  = "commit";
        const std::uint64_t elapsed = t.game_tick - commit_start_tick_;

        if (commit_is_move_) {
            const float dx = commit_x_ - t.px;
            const float dz = commit_z_ - t.pz;
            if (dx * dx + dz * dz < kCommitReachTol * kCommitReachTol) { done = true; why = "reached"; }
        }
        if (!done && static_cast<double>(elapsed) > kCommitTimeoutSec * kTicksPerSec) {
            done = true; why = "timeout";
        }
        if (!done && t.boxed_in) {
            if (static_cast<double>(++commit_boxed_ticks_) > kBoxedCommitAbortSec * kTicksPerSec) {
                done = true; why = "boxed";
            }
        } else {
            commit_boxed_ticks_ = 0u;
        }
        if (!done && t.verifier_success) { done = true; why = "achieved"; }

        if (done) {
            // Progress accounting: net displacement from the OBSERVE anchor. "achieved" always
            // counts as progress (got the resource).
            const float ndx = t.px - cycle_start_px_;
            const float ndz = t.pz - cycle_start_pz_;
            const bool achieved   = (why[0] == 'a');   // "achieved"
            const bool progressed = achieved ||
                (ndx * ndx + ndz * ndz >= kZoneProgressBlocks * kZoneProgressBlocks);
            if (progressed) no_progress_commits_ = 0u;
            else            ++no_progress_commits_;
            phase_             = ObsPhase::Observe;
            observe_triggered_ = false;
            a.note             = why;
        } else {
            a.note = "commit-hold";
        }
        break;
    }
    }

    a.phase = phase_;
    return a;
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
