// apps/voyager_agent/include/voyager/ReflexHolon.hpp
// The Reflex holon — the Phyriager fleet's fast, rule-based SURVIVAL reflex.
//
// Runs EVERY brain tick on the latest perception (no LLM, no allocation). It owns the
// fast LIFE-THREAT reactions the slow LLM planner is too slow + too coordinate-blind for.
// It writes its finding (threat) + a locomotion override to the shared AgentBlackboard,
// so the Planner/Navigator holon reads it and is "aware" — the holonic coordination channel.
//
// ── Foundation B1b retire ────────────────────────────────────────────────────────────
// The SPEED-based "stuck" trigger (moved < 0.25 / 30 ticks) + the blind 120° escape spin
// were REMOVED: slow ≠ stuck, and a closed path is a *pathfinding* problem, not a reason to
// spin. The new "stuck" is `NavResult::Unreachable`, diagnosed by B1a and handled by the
// Recovery maneuver toolkit (Recovery.hpp). What stays here is the TOP VETO: survival —
// surface when drowning. (Lava/fire survival overrides belong to this layer too; only the
// drowning override is implemented today, and it is kept byte-for-byte in behaviour.)
#pragma once
#include "voyager/AgentBlackboard.hpp"
#include "voyager/ShmChannels.hpp"

namespace phyriad::voyager {

// Per-instance tracking state for the Reflex holon (lives in the brain process).
// Slimmed to what survival needs after the speed-stuck/blind-spin retire: just the last
// dry-land position (the drowning escape destination).
struct ReflexState {
    float last_dry_x = 0.0f, last_dry_z = 0.0f;
    bool  has_dry    = false;   // a dry-land escape destination is known
};

// Detect LIFE-THREATS on the latest perception and write threat + threat_urgency + any
// locomotion override into the shared blackboard. The arbiter (in the brain) overrides the
// planner only when threat_urgency exceeds the planner's action value — drowning always wins.
//
// `intends_move` / `cortex_boxed_in` are retained for ABI compatibility with the brain's
// call site (and the pre-retire signature). They no longer gate any survival reaction — the
// speed-stuck/dig-out logic that consumed them moved to the Recovery toolkit — so they are
// accepted and ignored here.
void reflex_tick(const shm::RawPerception& p, AgentBlackboard& bb, ReflexState& st,
                 bool intends_move, bool cortex_boxed_in = false) noexcept;

} // namespace phyriad::voyager
// Made with my soul - Swately <3
