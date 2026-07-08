# PHYRIAGER — INSTRUMENTAL ESCALATION: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_INSTRUMENTAL_ESCALATION_MASTER_PLAN.md`. Self-contained. Read the master plan
first. Two parallel pure pieces (WD-A, UB-A) + a supervisor wiring pass. Study the EXISTING code each
piece touches before writing — the contracts below are PINNED; do not change shared signatures.

---

## §0 — Dogma preamble (all pieces)
D-2 zero-alloc (new state lives in caller-/BSS arenas; no heap on the hot path — MEASURE it in a test),
D-4 fixed-cap (every buffer/level is bounded), D-7 noexcept, D-8 standard-layout POD seams, D-12 reuse
(`search::astar`, the localmap, the existing dig-edge model — NO new planner, NO second world-model),
D-13 honesty (perceived-only; never clear/traverse UNKNOWN byte-0 or LAVA). §9 footer as the LAST line
of every in-repo code file. `ctest -L voyager` green; `check_inventory` regenerated for new files.

---

## §1 — WD-A: the Progress Watchdog (NEW module)

**Files:** `include/voyager/ProgressWatchdog.hpp`, `src/ProgressWatchdog.cpp`,
`tests/voyager_watchdog_test.cpp`, + `CMakeLists.txt` (lib source + test, mirror an existing entry like
`SurvivalDrives`), + `INVENTORY.md` (regenerate with `python scripts/generate_inventory.py --refresh`).

**Mental model:** a pure, goal-agnostic stall detector. Each tick it compares the agent's PERCEIVED
progress against its INTENT and accumulates a stall counter that maps to an *escalating* level. It does
NOT decide what to do — it only reports "how stuck, and why". The supervisor turns the level into an
urgency + behaviour.

**Seam (pin exactly):**
```cpp
#pragma once
#include "voyager/ShmChannels.hpp"
#include <cstdint>
#include <type_traits>
namespace phyriad::voyager {

namespace wd {
inline constexpr std::uint8_t  kMaxStuckLevel = 4u;     // escalation cap (D-4)
inline constexpr std::uint32_t kStallStep     = 40u;    // ~2 s of no-progress per level (20 Hz)
inline constexpr float         kMoveEps       = 0.6f;   // <0.6 blocks net over the window = "didn't move"
inline constexpr int           kDepthEps      = 1;      // |Δ depth-to-target| ≤ 1 = "no depth progress"
inline constexpr float         kUrgBase       = 22.0f;  // level 1 urgency (just below SHELTER=40 path)
inline constexpr float         kUrgPerLevel   = 12.0f;  // +12 per level → L1=34 L2=46 L3=58 L4=70(≈FALL)
} // namespace wd

enum class StallReason : std::uint8_t { None, NoMove, NoDepth, NoYield, Oscillating };

struct StuckSignal {
    std::uint8_t  level        = 0u;       // 0 = progressing; 1..kMaxStuckLevel
    StallReason   reason       = StallReason::None;
    float         escalated_urg= 0.0f;     // 0 when level==0; else kUrgBase + level*kUrgPerLevel
};
static_assert(std::is_standard_layout_v<StuckSignal>, "StuckSignal POD (D-8)");

struct WatchdogState {                     // persists across ticks (caller owns one); zero-init = fresh
    bool          have_ref     = false;    // is the window anchor set?
    float         ref_px=0.f, ref_py=0.f, ref_pz=0.f;
    std::int32_t  ref_depth_err= 0;        // |py - target_y| at the window anchor (0 if no target)
    std::uint32_t ref_goal_count=0u;
    std::uint16_t ref_goal_item= 0u;       // window is invalid if the goal item changed
    std::uint32_t window_ticks = 0u;       // ticks since the anchor
    std::uint32_t stall_ticks  = 0u;       // accumulated no-progress ticks
    std::uint8_t  level        = 0u;
};
static_assert(std::is_standard_layout_v<WatchdogState>, "WatchdogState POD (D-8)");

// target_y: the goal's descend/ascend target Y (pass INT32_MIN when the goal has none → depth ignored).
// goal_item/goal_count: the terminal item id + its CURRENT counted inventory (progress = count rose).
// intent_active: true when the agent is TRYING to make goal progress this tick (have_obtain_plan, or a
//   deterministic move/dig was issued) — stall only accrues while the agent intends to progress.
[[nodiscard]] StuckSignal watchdog_update(const shm::RawPerception& p, std::int32_t target_y,
                                          std::uint16_t goal_item, std::uint32_t goal_count,
                                          bool intent_active, WatchdogState& st) noexcept;
void watchdog_reset(WatchdogState& st) noexcept;
} // namespace phyriad::voyager
```

**Algorithm (`watchdog_update`):**
1. If `goal_item != st.ref_goal_item` OR `!st.have_ref` → re-anchor: store ref pos/depth_err/count,
   `window_ticks=stall_ticks=0`, `level=0`, `have_ref=true`. Return `{0,None,0}`.
2. `++window_ticks`. Compute, vs the anchor: `moved = dist(p.px/py/pz, ref) >= kMoveEps`;
   `depth_prog = target_y has-value && |cur_depth_err| + kDepthEps < |ref_depth_err|` (got closer to
   target Y); `yield = goal_count > ref_goal_count` (got some of the goal item).
3. If `!intent_active` → not trying; decay `stall_ticks` toward 0 (e.g. `-=2`), don't escalate.
4. Else if `moved || depth_prog || yield` → **progress**: re-anchor to NOW, `stall_ticks=0`, `level=0`.
   The reason that fired (moved/depth/yield) clears the stall.
5. Else → **no progress under intent**: `++stall_ticks` (or `+= window granularity`). Every `kStallStep`
   stalled ticks raise `level` by 1 (cap `kMaxStuckLevel`). Pick `reason`: NoMove if not moved, else
   NoDepth/NoYield; Oscillating if pos returned near a recent ref repeatedly (optional refinement —
   NoMove is acceptable for v1).
6. `escalated_urg = level==0 ? 0 : kUrgBase + level*kUrgPerLevel` (→ L1=34, L2=46, L3=58, L4=70 with
   kUrgBase=22, kUrgPerLevel=12). Return `{level, reason, urg}`.

**Tests (`voyager_watchdog_test`, ~10 checks):**
- (w1) intent + zero Δ for `kStallStep` ticks → level 1; for `4*kStallStep` → level 4 (capped).
- (w2) movement ≥ kMoveEps mid-stall → level resets to 0, re-anchors.
- (w3) depth progress (target_y, |err| shrinks) → resets even if pos static (descending a shaft counts).
- (w4) goal_count rises → resets (NoYield cleared).
- (w5) `!intent_active` → no escalation (idle ≠ stuck); stall decays.
- (w6) goal_item changes → re-anchor, level 0.
- (w7) `escalated_urg` curve: L1=34, L2=46, L3=58, L4=70 (matches `wd::` constants).
- (w8) zero-alloc across N updates (operator-new == 0). D-8 static_asserts compile.

---

## §2 — UB-A: `local_nav_escape` (LocalNav extension)

**Files:** `src/LocalNav.cpp`, `include/voyager/LocalNav.hpp` (+ the function decl), tests in
`tests/voyager_localnav_test.cpp`. **Touch nothing else.** Study the existing dig-aware A* first: the
`NavGraph`, `dig_edge_cost`/`is_breakable`/`clearable`/`walkable`/`passable`, the `link()` neighbour
builder, the "frontier climbs toward the highest `light[]` when enclosed" logic, `fill_step_from_path`,
and `NavResult`. You are adding ONE new *entry point* that reuses all of it with a different TARGET.

**Design:** `local_nav_escape` runs the SAME dig-aware A* graph build, but instead of routing to an
external (gx,gy,gz) it routes to the best **escape frontier** cell, scored by *perceived openness*:
- Prefer cells with the **highest `light[]`** (toward 15 = toward daylight/sky — the v2 light disclosure
  is the honest "which way is out").
- Tie-break toward cells adjacent to the most AIR/walkable neighbours (open volume), and nearer the
  agent (shorter dig).
- The A* may **walk** (if a perceived open tunnel reaches the frontier — the screenshot case) OR **dig**
  perceived walls toward it (`dig_step`), reusing the existing dig edges. UNKNOWN/LAVA never cleared.

**Seam (pin):**
```cpp
// LocalNav.hpp — additive; signature FROZEN. NavResult/NavArena reused as-is.
[[nodiscard]] NavResult local_nav_escape(const shm::LocalMapPayload& m,
                                         float px, float py, float pz, NavArena& arena) noexcept;
```

**Implementation sketch (`LocalNav.cpp`):**
1. Reuse the existing graph-build (cells → nodes, cardinal + step/drop + **dig** edges). `s_pick_tier`
   gates dig edges exactly as today (`local_nav_set_pick_tier` set by the brain before the call).
2. Score every node by `escape_score = light_weight*light[cell] + open_weight*air_neighbours(cell)`;
   restrict candidates to cells that are perceived walkable/air (a real place to stand) — NOT UNKNOWN.
3. Run `search::astar` with the heuristic toward the **best-scoring reachable frontier** (or run a
   single Dijkstra and pick the min-cost node among the top-scoring frontier set — reuse what Piece A
   already does for the light-frontier; this is the same idea, exposed as `local_nav_escape`).
4. `fill_step_from_path` as today → `NavResult.dig_step`/`step_*` carry the committed first move.
5. **Boxed fallback:** if NO perceived walkable frontier scores above the agent's own cell BUT a
   breakable wall exists toward a higher-`light` / less-enclosed side → return a **single committed dig**
   at that wall (set `has_path=true`, `dig_step=true`, `step_*` = the wall cell). Only when there is
   neither a perceived escape NOR any breakable wall (all UNKNOWN/lava) → `has_path=false` (the
   supervisor then reveal-sweeps). This "commit to dig a perceived wall toward openness" is the whole
   point — it must NOT fall through to "no path" when a breakable wall is right there.

**Tests (extend `voyager_localnav_test`, ~6 checks):**
- (esc-1) agent in a closed pocket with a perceived STONE wall on the high-`light` side + open beyond
  (also perceived) → `has_path`, first step digs the wall (`dig_step=true`) toward the open side.
- (esc-2) an open perceived TUNNEL leads out → A* **walks** it (`dig_step=false`) — no needless digging.
- (esc-3) all neighbours UNKNOWN (byte-0) → `has_path=false` (honest; nothing to commit to → sweep).
- (esc-4) LAVA on the only "open" side → never targeted/cleared; routes the other way or no-path.
- (esc-5) `local_nav_escape` picks the HIGHER-`light` frontier when two escapes exist (toward daylight).
- (esc-6) zero-alloc; T1–T18 + asc-1..asc-5 still pass (no regression to `local_nav`).

---

## §3 — SUPERVISOR (Opus, after WD-A + UB-A land): the escalation + dispatch

In `AgentBlackboard.hpp`: `inline constexpr float URG_UNBLOCK_MIN = 34.0f;` (doc the escalating range
34→70 from `wd::`). In `phyriager_brain.cpp`:
- Persist a `WatchdogState watchdog_state{};` before the loop; call `watchdog_update(...)` ONCE per tick
  AFTER the goal/obtain decided, passing `target_y` (from `obtain_plan.locate_y` / the dig-nav target,
  else `INT32_MIN`), `goal_id`/its counted total, and `intent_active = have_obtain_plan || obtain_drove
  || det_move`. `watchdog_reset` on goal change (already re-anchors internally) and after a successful
  escape (level returns to 0).
- In the homeostat, add `which == 7` (UNBLOCK): when `sig.level > 0 && sig.escalated_urg > best` →
  take the wheel. Dispatch:
  - **Reveal-sweep** for the first stuck level (or first ~kStallStep of being stuck): rotate `yaw` by a
    fixed step each tick (e.g. +45°), `pitch` mild, no move — fill the localmap 360° so the escape A*
    has perceived cells to target. (Mirrors the panorama yaw drive; honest disclosure.)
  - **Committed mine-out** for level ≥ 2: `local_nav_set_pick_tier(best_tier)`; `nr =
    local_nav_escape(localmap, px,py,pz, nav_arena)`; if `nr.has_path` → `follow_step(nr, command)` and,
    on a dig step, aim yaw/pitch at `nr.step_*` (reuse the `run_dig_nav` aim math); else reveal-sweep.
  - `action_value`/`bb.threat_urgency = sig.escalated_urg`; `say` e.g. "Boxed in — mining out toward the
    light". `++seq; command_dirty`.
- **Reconcile:** the watchdog SUBSUMES `arb::URG_STUCK` (retire its use in the locomotion-stuck path, or
  fold it under the watchdog) and coordinates with the cortex `boxed_in` dig-out + the `EXIT` drive
  (which==4) — the UNBLOCK escalation supersedes both when `level≥2`; keep `EXIT` for the mild
  anti-strand case (`level 0/1`). No double-fire: UNBLOCK and EXIT are mutually exclusive in the
  arbiter (UNBLOCK only when `sig.level>0`).
- Gate the other deterministic drivers on the unblock override exactly like the existing survival
  overrides (it sets `survival_overriding` / clears the per-tick action flags first).

## §4 — Acceptance
- **Live:** from today's exact trap (self-dug hole, Y57, `attack=0` loop), the agent **sweeps → mines a
  committed exit toward the brightest perceived side → climbs out → resumes the iron descent**. Visible
  on the dashboard: `URG_UNBLOCK` rising past the goal `action_value`; `ESTANCADO` clearing on real Δpos.
- **Unit:** §1 + §2 green; no regression in `voyager_localnav_test` / the drive suites.
- **Honesty:** every dug cell was perceived solid; no UNKNOWN/lava ever cleared; the watchdog used only
  perceived deltas.
