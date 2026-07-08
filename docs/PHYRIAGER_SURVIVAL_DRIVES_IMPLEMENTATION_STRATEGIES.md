# PHYRIAGER — SURVIVAL DRIVES: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_SURVIVAL_DRIVES_MASTER_PLAN.md`. Self-contained: an implementing agent works from
this + the codebase, NO prior conversation. Read the master plan first (esp. §2 model, §5 seams). The
drives follow the EXISTING survival-module pattern — study `Shelter.hpp`/`shelter_decide` first; the new
drives mirror it exactly (a pure `*_decide → *Decision{act, urgency, payload}`).

---

## §0 — Dogma preamble (tick each in your report)
- **D-2 zero-alloc** (pure modules over PODs — assert operator-new == 0). **D-4 fixed-cap**. **D-7 noexcept**.
  **D-8 POD** decisions. **D-12 reuse** (perception/localmap/arb::/the place primitive — no new arbiter,
  no second world model). **D-13 honesty** (read ONLY perceived state: vitals.light_level, localmap
  light[]/cells, air, gear, entities — never omniscient).
- **§9 footer** on every new in-repo file; `ctest -L voyager` green; INVENTORY + CMake updated for new files.

## §0.1 — Files
- NEW (DRIVE-LIGHT, brain): `include/voyager/VisionLight.hpp` + `src/VisionLight.cpp` +
  `tests/voyager_vision_test.cpp` (note: a `voyager_vision_test` already exists for the FOV — name this
  `voyager_visionlight_test`). Plus a torch-stock entry for the maintenance registry.
- NEW (DRIVE-CORE, brain): `include/voyager/SurvivalDrives.hpp` + `src/SurvivalDrives.cpp` +
  `tests/voyager_drives_test.cpp` — the Air / Footing / Exit / Rest drive modules.
- EDIT (supervisor): `src/phyriager_brain.cpp` — the homeostat: scan the drives + dispatch the acts
  (place-torch reuses BUILD-C's place; surface/back-off = move; sleep = use bed). After both Sonnets.
- READ: `include/voyager/Shelter.hpp` + `src/Shelter.cpp` (the module PATTERN to mirror), `AgentBlackboard.hpp`
  (`arb::URG_*` / `VAL_*` — add the new urgencies), `ShmChannels.hpp` (`vitals.light_level`, `vitals.air`
  if present / oxygen, localmap `light[]`, `block::*`), the place protocol (use + hold_slot + yaw/pitch).

---

## §1 — DRIVE-LIGHT (Sonnet #1, brain): the Vision/Light instinct (keystone, unblocks now)
**Objective:** in the dark, the agent places a torch — restoring perception (so the dig-nav works),
stopping spawns, and marking the way back.

**Final API** (`VisionLight.hpp`) — mirror `ShelterDecision`/`shelter_decide`:
```cpp
enum class LightAct : std::uint8_t { None, PlaceTorch, SeekLight };
struct LightDecision {
    float        urgency = 0.f;      // arb:: scale (0 = satisfied)
    LightAct     act     = LightAct::None;
    std::int32_t cx = 0, cy = 0, cz = 0;   // PlaceTorch: target cell (world)
    float        yaw = 0.f, pitch = 0.f;   // aim at the support face
    std::uint8_t torch_slot = 0u;          // (0x80|slot) of a held torch, or 0
    char         say[48] = {};
};
struct LightState { std::uint8_t commit = 0u; std::int32_t last_torch_x=0, last_torch_z=0; };  // anti-thrash / spacing
LightDecision vision_light_decide(const shm::RawPerception& p, const shm::LocalMapPayload* lm,
                                  LightState& st) noexcept;
```

**Strategy (`VisionLight.cpp`):**
- **Sensor:** `lv = p.vitals.light_level` (0..15). Deficit = how far below a "work-safe" floor (~8). If
  `lv >= 8` → urgency 0 (satisfied). Honest: read the perceived light only.
- **Urgency:** `lv <= ~4` AND the agent is below ground / actively trying to mine-move (blind-blocking) →
  HIGH (`arb::URG_BLIND ≈ 55`, above `VAL_MINE` so it lights BEFORE working). `lv` 5..7 (dim, anti-spawn)
  → LOW (`arb::URG_DARK ≈ 30`). Above ground in daylight → 0.
- **Act:** if a torch is held (find its hotbar slot) → `PlaceTorch` at the agent's feet or the wall
  ahead (aim at a perceived support face; reuse the same support-face logic as a Place). Space torches
  (don't stack — use `last_torch_*` / a min spacing). If NO torch held → `act=None`, urgency stays
  (so the maintenance torch-stock goal / obtain crafts torches; the agent already gathers coal+sticks).
- Anti-thrash: a short `commit` so it doesn't flip place/none every tick at the threshold.

**Torch-stock maintenance goal:** add `{ Light, torch, min_count=8, prio≈20 }` to the registry (the
agent crafts torches from coal+sticks — already obtainable) so it keeps a stock to place.

**Tests (`voyager_visionlight_test.cpp`):** (a) light_level 2 + torch held + underground → PlaceTorch,
high urgency; (b) light_level 12 → None, urgency 0; (c) light 3 + NO torch held → act None but urgency>0
(defer to obtain); (d) torch spacing (won't place adjacent to the last); (e) zero-alloc.

## §2 — DRIVE-CORE (Sonnet #2, brain): Air / Footing / Exit / Rest drive modules
**Objective:** the other base instincts, each a module mirroring `shelter_decide`. One file, four `*_decide`.

**`SurvivalDrives.hpp`** — four POD decisions + four pure functions:
- **Air** `air_decide(p) → {urgency, surface dir}`: read the perceived oxygen/air (if exposed in
  ShmChannels; else `vitals` underwater flag + a timer). GRADED urgency rising as air falls (→ 95 near
  empty) → act = move UP / to the nearest air. Upgrades the reflex@0 to a graded drive.
- **Footing/Fall** `footing_decide(p, lm) → {urgency, veto/backoff}`: a deadly drop / void perceived in
  the move direction (localmap: no floor for >3 below the next cell) → urgency `≈70` to NOT step there /
  back off. Honest (perceived cells only).
- **Exit/Anti-trap** `exit_decide(p, lm, st) → {urgency, keep-exit}`: deep (py well below surface) AND
  no perceived walkable route back up within the localmap → urgency `≈45` to maintain an exit (signal
  the brain to dig-nav/torch the path up). The anti-strand instinct.
- **Rest/Sleep** `rest_decide(p, bedKnown) → {urgency, sleep}`: night + a bed is reachable/known →
  urgency `≈35` to sleep (sets respawn = death insurance). (Bed-known comes from the place-book.)

Each: pure, noexcept, zero-alloc, POD decision. Tests in `voyager_drives_test.cpp` (sensor→urgency
monotonic + honest; zero-alloc). Add `arb::URG_AIR/FALL/EXIT/SLEEP` to AgentBlackboard.hpp.

## §3 — Supervisor: the homeostat arbiter integration (after both)
In `phyriager_brain.cpp`, extend the survival arbiter (where Vitals/Combat/Shelter are scanned) to ALSO
scan Light/Air/Footing/Exit/Rest, pick the **max unmet urgency** (the homeostat), and dispatch its act:
- PlaceTorch → `use=1` + `hold_slot=torch_slot` + aim (BUILD-C's place executes one torch per seq).
- Air/back-off → `has_move` to the safe dir. Footing → veto the risky move (don't step). Exit → run the
  dig-nav up (Piece B's run_dig_nav). Sleep → `use` a bed.
Keep the ordering: acute life-threats (Combat/Vitals/Air) above the work action value; Light "blind"
above mining; dim-light/exit/sleep below acute but above idle. Survival still preempts obtain/explore.

## §4 — Acceptance (Q7, honest, live)
Underground dark → the agent PLACES A TORCH (light rises) → the dig-nav perceives + descends/ascends as
a real staircase along a lit, retraceable trail; it surfaces for air before drowning; it won't walk off
a ledge; it sleeps at night with a bed. Unit: §1/§2 tests green; zero-alloc.

## §5 — Parallelism
DRIVE-LIGHT (§1) and DRIVE-CORE (§2) are INDEPENDENT brain modules (different files) → build in PARALLEL
against the §5 master-plan seams + the existing `shelter_decide` pattern. The homeostat integration (§3)
is the supervisor reconcile after both (it also dispatches PlaceTorch via BUILD-C's place + Exit via the
mining-nav dig-nav). The `place` execution (BUILD-C) is already landed.
