# PHYRIAGER — INSTRUMENTAL ESCALATION (means-end reprioritization): MASTER PLAN

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** A change to the **decision core**: when the
agent is STUCK pursuing a terminal goal, an instrumental "unblock" sub-goal must **dynamically escalate
its priority above the terminal goal** (and soft survival), forcing a *change of approach* instead of a
repeat of the failing one. The first concrete instance is **escaping a self-dug hole by committing to
mine toward perceived openness** — using the fact that Minecraft is a fully manipulable world.

Companion: `PHYRIAGER_INSTRUMENTAL_ESCALATION_IMPLEMENTATION_STRATEGIES.md`.

---

## §0 — The problem (live, observed 2026-06-03)

Pursuing `iron_pickaxe` (descend to ~Y16), the agent trapped itself in a hole it dug. Over **3658 ticks
it mined ZERO times** (`attack=0`), oscillating `"Looking for a way up"` (1129×) / `"Digging back to the
surface"` (2430×), moving ~2 blocks total. The operator's diagnosis (correct): it is **not** a topology
bug — it is the **core decision mechanism / goal weighting**:

1. **The arbiter ladder is FIXED.** A terminal goal sits at a fixed `action_value` (~30). "I am blocked
   and making no progress" is **not** modeled as a high-priority, *escalating* drive. The raw signals
   exist (`arb::URG_STUCK=20`, cortex `boxed_in`, the dig-out reflex) but sit **below** the goal and do
   not escalate → nothing ever elevates "unblock yourself" above the failing goal pursuit.
2. **The world is manipulable; the planner is timid.** The dig-nav only **looks to reveal** when it
   finds no path; it never **commits to mine a perceived wall** toward the nearest openness. The agent
   *sees* breakable walls around it (perceived, not UNKNOWN → digging them is honest) and accessible
   tunnels, but won't reshape the world to free itself.

The agent gets "blindly tied" to the terminal goal and **ignores the micro-goal that, in that moment,
matters MORE than the goal itself**: get out of the hole. Without it, no progress is possible at all.

## §1 — The principle

A terminal goal is a **chain of prerequisites**. The agent must always be working the *lowest unmet
prerequisite*; and when it detects it is **stuck** on the current one, the instrumental "unblock"
sub-goal must **dynamically outrank** the terminal goal (and soft survival), up to just below acute
life-threats. This generalises the **marginal-utility** philosophy already established (priorities are
not static — they move with context; here, with *detected stall*) to the decision core itself.

Escape-the-hole is the **first instance**; the machinery is goal-agnostic so future instrumentals
(e.g. "no wood here → relocate", "no furnace → it's blocking the smelt") plug into the same escalation.

## §2 — Components (3)

1. **Progress Watchdog** (WD-A, NEW pure module `ProgressWatchdog.{hpp,cpp}`) — goal-agnostic stall
   detector. Reads only *perceived* deltas (Δposition, Δdepth-toward-target-Y, Δgoal-count) against the
   agent's *intent* (is it trying to move/dig?) and emits an **escalating** `StuckSignal{level, reason,
   escalated_urg}`. Distinguishes "working slowly" (mining takes time) from "truly stuck" (oscillating,
   no net change) via a windowed counter.

2. **Committed Mine-Out / Escape nav** (UB-A, LocalNav extension `local_nav_escape`) — given the honest
   localmap, target the **nearest perceived-open escape** from the current pocket (toward the highest
   `light[]` / largest open region / a perceived walkable tunnel) and **commit to dig** the perceived
   walls in the way (reusing the dig-aware A*). Differs from `local_nav(goal)`: there is no external
   goal — *escape-the-enclosure IS the goal*; it returns a committed `dig_step` toward openness rather
   than "no path → look to reveal". Honest: never clears UNKNOWN (byte-0) or LAVA.

3. **Instrumental escalation** (SUPERVISOR, brain wiring) — `arb::URG_UNBLOCK` computed from the
   watchdog's level, inserted in the homeostat **above the goal** (and soft survival), capped below
   acute survival. Dispatch: a brief **reveal-sweep** (rotate to fill the localmap 360°) then the
   **committed mine-out** (`local_nav_escape` → `follow_step`). Reconciles + subsumes the legacy
   `URG_STUCK` and coordinates with `boxed_in` / the `EXIT` drive (no double-fire). Resets on progress
   or goal change.

## §3 — Pinned seams (the contracts the pieces agree on)

```cpp
// ── WD-A: ProgressWatchdog.hpp ────────────────────────────────────────────────────────────────
enum class StallReason : std::uint8_t { None, NoMove, NoDepth, NoYield, Oscillating };
struct StuckSignal {                 // POD (D-8)
    std::uint8_t  level;             // 0 = progressing; 1..kMaxStuckLevel escalating
    StallReason   reason;
    float         escalated_urg;     // urgency to feed the arbiter (0 when level==0)
};
struct WatchdogState { /* ring of recent pos/depth/count + stall_ticks + level (D-4 fixed) */ };
// Call ONCE per tick AFTER the goal/obtain decided this tick. intent_active = "the agent is trying to
// make goal progress this tick" (have_obtain_plan || a deterministic move). target_y = the goal's
// descend/ascend target (INT32_MIN if none). goal_item/count = the terminal item + its current count.
[[nodiscard]] StuckSignal watchdog_update(const shm::RawPerception& p, std::int32_t target_y,
                                          std::uint16_t goal_item, std::uint32_t goal_count,
                                          bool intent_active, WatchdogState& st) noexcept;
void watchdog_reset(WatchdogState& st) noexcept;   // on goal change / successful escape

// ── UB-A: LocalNav.hpp (additive) ─────────────────────────────────────────────────────────────
// Escape the current enclosure toward the nearest PERCEIVED openness (highest light[] / largest open
// region). Reuses the dig-aware A* (dig edges to perceived breakable walls; UNKNOWN/LAVA never cleared).
// NavResult.has_path=false ONLY when there is NO perceived escape AND nothing breakable to commit to
// (→ the supervisor reveal-sweeps). Otherwise returns a committed step (walk or dig_step) toward escape.
[[nodiscard]] NavResult local_nav_escape(const shm::LocalMapPayload& m,
                                         float px, float py, float pz, NavArena& arena) noexcept;

// ── SUPERVISOR: AgentBlackboard.hpp ───────────────────────────────────────────────────────────
// URG_UNBLOCK escalates with the watchdog level; capped below acute survival, above goal + soft drives.
// Ladder: CREEPER90 > AIR≤95 > FIRE85 > LOW_HEALTH80 > FALL70 ≈ UNBLOCK(max) > HOSTILE60 > BLIND55 >
//         {VAL_CHOP/MINE} > EXIT45 > SHELTER40 > UNBLOCK(min)≈34 > DARK30 > HUNGER25.
```

## §4 — Honesty + dogmas (non-negotiable)
- **Honesty (D-13):** escape mines ONLY perceived solid (never UNKNOWN byte-0, never LAVA). The watchdog
  reads only perceived deltas — no omniscient "am I stuck" oracle; it infers stall from what the agent
  actually perceived + intended.
- **D-2** zero-alloc (watchdog ring + escape A* on existing BSS arenas), **D-4** fixed-cap (the ring,
  `kMaxStuckLevel`, `kNavMax*`), **D-7** noexcept, **D-8** POD seams, **D-12** reuse (`search::astar` +
  the localmap + the existing dig-edge model — no new planner). §9 footer; `ctest -L voyager` green.

## §5 — Validation
- **Live (the killer case):** the trapped agent **escapes the self-dug hole** by mining toward the
  nearest perceived openness (or sweeping to reveal it first), then **resumes the iron descent** — the
  exact scenario observed today. The dashboard's `arbiter` panel shows `URG_UNBLOCK` overtaking the
  goal `action_value` as the stall escalates, and the `ESTANCADO` indicator clearing once it moves.
- **Unit:** watchdog escalates on a synthetic stall (no Δpos/Δdepth/Δcount under intent) + resets on
  progress; `local_nav_escape` routes to the open frontier and emits a committed dig toward a perceived
  wall when boxed, UNKNOWN/LAVA never cleared; zero-alloc; **no regression** in the nav/drive suites.

## §6 — Decomposition (parallel)
- **WD-A** (Sonnet, clean-context): the `ProgressWatchdog` pure module + tests. Touches only the 3 new
  files + `CMakeLists.txt` (+2 lines) + `INVENTORY.md`.
- **UB-A** (Sonnet, clean-context): `local_nav_escape` in `LocalNav.{hpp,cpp}` + tests. Touches only
  those 2 files.
- **SUPERVISOR (Opus, me):** `arb::URG_UNBLOCK` + the homeostat escalation + dispatch (reveal-sweep →
  committed mine-out) + reconcile with `URG_STUCK`/`boxed_in`/`EXIT` + the watchdog reset wiring, in
  `phyriager_brain.cpp` / `AgentBlackboard.hpp`. Lands after WD-A + UB-A are verified.
