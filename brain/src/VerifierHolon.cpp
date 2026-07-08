// apps/voyager_agent/src/VerifierHolon.cpp
// Verifier holon implementation — FR-PHYRIAGER-1: Outcome-Verification Holon.
// See VerifierHolon.hpp.
//
// Dogma compliance:
//  D-2: zero-alloc (no new/malloc/string growth; all PODs; snprintf into fixed char[])
//  D-4: one active Expectation per agent (VerifierState holds exactly one)
//  D-7: all public API is noexcept
//  D-13: verdict computed against honest ground-truth perception only
#include "voyager/VerifierHolon.hpp"

#include <cmath>
#include <cstdio>

namespace phyriad::voyager {

namespace {
// ~5 s at the 20 Hz brain loop
constexpr std::uint64_t kWatchdogTicks = 100;
// FR-PHYRIAGER-9: a longer window for a deterministic break, so the dropped item has time to
// FALL (gravity) and be WALKED-TO + picked up before we judge "no-drop". ~7.5 s @ 20 Hz.
constexpr std::uint64_t kCollectWindowTicks = 150;
// A drop with chance ≥ this is treated as deterministic (expect it every break).
constexpr float kDeterministicChance = 0.5f;
// Safety cap on probabilistic attempts before surfacing the cost (≈ a few expected cycles).
constexpr std::uint32_t kProbAttemptCap = 64u;
} // namespace

float inventory_count(const shm::RawPerception& p, std::uint16_t cat) noexcept {
    float n = 0.0f;
    const int ic = p.inv_count > shm::RawPerception::kMaxInv
                 ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
    for (int i = 0; i < ic; ++i)
        if (p.inv[i].item_cat == cat) n += static_cast<float>(p.inv[i].count);
    return n;
}

static bool same_expectation(const Expectation& a, const Expectation& b) noexcept {
    return a.kind == b.kind && a.cat == b.cat && a.amount == b.amount
        && a.tx == b.tx && a.tz == b.tz;
}

// Current ground-truth value for an expectation's metric.
static float measure(const shm::RawPerception& p, const Expectation& e) noexcept {
    switch (e.kind) {
        case ExpectKind::InvCategoryDelta:
            return inventory_count(p, e.cat);
        case ExpectKind::CapGained:
            return (p.vitals.caps & static_cast<std::int32_t>(e.cat)) ? 1.0f : 0.0f;
        case ExpectKind::VitalRestored:
            return static_cast<float>(p.food);
        case ExpectKind::Reached: {
            const float dx = e.tx - p.px, dz = e.tz - p.pz;
            return std::sqrt(dx * dx + dz * dz);
        }
        case ExpectKind::BlockCleared:
            return 0.0f;   // deferred sub-mode (see impl doc §1 BlockCleared note)
        default:
            return 0.0f;
    }
}

void verify_tick(const shm::RawPerception& p, AgentBlackboard& bb, VerifierState& st,
                 const OutcomeContext* octx) noexcept {
    if (bb.expectation.kind == ExpectKind::None) {
        st.active  = false;
        bb.verdict = Verdict::Pending;
        return;
    }

    // Baseline when the expectation first arrives or CHANGES (a different action). A repeated
    // identical action does NOT re-baseline here — instead each verdict CONSUMES (below),
    // re-arming against the current value, so the watchdog measures real elapsed time and the
    // next gain/attempt is judged on its own delta (not a stale, already-satisfied baseline).
    if (!st.active || !same_expectation(st.tracking, bb.expectation)) {
        st.tracking    = bb.expectation;
        st.baseline    = measure(p, bb.expectation);
        st.commit_tick = p.game_tick;
        st.active      = true;
        st.attempts    = 0u;
        bb.verdict     = Verdict::Pending;
    }

    const float now = measure(p, bb.expectation);
    bool ok = false;
    switch (bb.expectation.kind) {
        case ExpectKind::InvCategoryDelta:
            ok = (now - st.baseline) >= bb.expectation.amount;
            break;
        case ExpectKind::CapGained:
            // Success when the cap bit is now set (regardless of baseline — once gained, done).
            ok = now > 0.5f;
            break;
        case ExpectKind::VitalRestored:
            ok = (now - st.baseline) >= bb.expectation.amount;
            break;
        case ExpectKind::Reached:
            ok = now <= bb.expectation.amount;
            break;
        case ExpectKind::BlockCleared:
            // Deferred: needs emit_action to record target ray index. Always Pending for now.
            break;
        default:
            break;
    }

    if (ok) {
        bb.verdict = Verdict::Success;
        std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "ok:+%.0f",
                      static_cast<double>(now - st.baseline));
        st.baseline = now; st.commit_tick = p.game_tick; st.attempts = 0u;  // consume → re-arm
        return;
    }

    // ── FR-PHYRIAGER-9: OUTCOME-AWARE no-gain path (break/InvCategoryDelta only) ──────
    // The blind FR-1 watchdog fired prematurely: a broken block's drop must FALL then be
    // WALKED-TO + picked up, and some drops are probabilistic or tool-gated. With the public
    // drop tables we judge the real outcome instead of "did the count change THIS instant".
    if (octx && octx->enabled && bb.expectation.kind == ExpectKind::InvCategoryDelta) {
        const DropExpectation& e = octx->expect;
        const std::uint64_t elapsed = p.game_tick - st.commit_tick;

        // (a) Wrong / missing harvest tool → "no-drop" is EXPECTED, not an aim failure. The
        // gate is NOT in the loot table; we read it from caps via DropKnowledge. Tell the
        // planner to get the tool — distinct from a puntería failure.
        if (e.needs_tool && !e.has_tool) {
            bb.verdict = Verdict::Fail;
            std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "FAIL:needs-tool");
            st.baseline = now; st.commit_tick = p.game_tick; st.attempts = 0u;
            return;
        }

        // (b) The block does not deterministically yield this item category (e.g. expecting
        // WOOD from LEAVES, or a block whose useful drop is rare). EXPECTED-NOTHING is not a
        // real fail — surface it as info so the planner picks a better target, no brute-force.
        const bool target_matches = (e.item_cat == bb.expectation.cat);
        if (!e.expects_item || !target_matches) {
            // If a drop IS physically visible nearby, it may still land in inventory — wait.
            if (octx->item_seen_nearby) {
                bb.verdict = Verdict::Pending;
                std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "wait:collecting");
                return;
            }
            if (elapsed > kCollectWindowTicks) {
                bb.verdict = Verdict::Fail;
                std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "FAIL:no-yield");
                st.baseline = now; st.commit_tick = p.game_tick; st.attempts = 0u;
                return;
            }
            bb.verdict = Verdict::Pending;
            return;
        }

        // (c) PROBABILISTIC deterministic-tool drop (chance < threshold): a dropless attempt
        // is NORMAL — never hard-fail it. Count attempts vs the expected rate so the planner
        // knows the cost (e.g. sapling ~5% ≈ 20 attempts) instead of brute-forcing forever.
        if (e.base_chance < kDeterministicChance) {
            if (octx->item_seen_nearby) {
                bb.verdict = Verdict::Pending;
                std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "wait:collecting");
                return;
            }
            // One break window elapsed with no drop → count it as an attempt (not a fail).
            if (elapsed > kWatchdogTicks) {
                ++st.attempts;
                st.commit_tick = p.game_tick; st.baseline = now;   // re-arm for the next attempt
                const std::uint32_t expect_n = DropKnowledge::expected_attempts(e.base_chance);
                if (st.attempts >= kProbAttemptCap) {
                    // Way past the expected rate → surface a real (soft) fail so the planner
                    // can abandon a hopeless probabilistic grind.
                    bb.verdict = Verdict::Fail;
                    std::snprintf(bb.last_outcome, sizeof(bb.last_outcome),
                                  "FAIL:low-yield %u/%u", st.attempts, expect_n);
                    st.attempts = 0u;
                    return;
                }
                bb.verdict = Verdict::Pending;
                std::snprintf(bb.last_outcome, sizeof(bb.last_outcome),
                              "wait:prob %u/%u", st.attempts, expect_n);
                return;
            }
            bb.verdict = Verdict::Pending;
            return;
        }

        // (d) DETERMINISTIC drop + correct tool, but no inventory gain yet.
        if (octx->item_seen_nearby) {                 // the drop fell — collection in progress
            bb.verdict = Verdict::Pending;
            std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "wait:collecting");
            return;
        }
        if (elapsed > kCollectWindowTicks) {          // window for fall+pickup elapsed, no drop seen
            bb.verdict = Verdict::Fail;               // genuine miss — wrong target / not hitting it
            std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "FAIL:no-drop");
            st.baseline = now; st.commit_tick = p.game_tick; st.attempts = 0u;
            return;
        }
        bb.verdict = Verdict::Pending;                // still within the fall+collect window
        return;
    }

    // ── FR-PHYRIAGER-1 reactive watchdog (unchanged; octx absent or non-break) ──────
    if (p.game_tick - st.commit_tick > kWatchdogTicks) {
        bb.verdict = Verdict::Fail;   // acted long enough with no effect → wrong target/tool
        std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "FAIL:no-change");
        st.baseline = now; st.commit_tick = p.game_tick;   // re-arm so the next attempt gets a fresh window
    } else {
        bb.verdict = Verdict::Pending;
    }
}

} // namespace phyriad::voyager
// Made with my soul - Swately <3
