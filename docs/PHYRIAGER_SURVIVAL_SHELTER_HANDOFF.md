# HANDOFF — SURVIVAL · SHELTER (survive the night: wall up / dig in)

**You are a clean-context Opus.** You give Phyriager the **defensive** survival behaviour: when
night falls (HARD = hostiles spawn) and it has no bed, decide to **build a quick shelter** — dig
into a wall and seal it, or box itself in with blocks — instead of fighting everything in the dark.
You deliver ONE self-contained, unit-tested PURE decision module (the SAME shape as `SurvivalVitals`
/ `Combat`). The supervisor wires the multi-tick block-placing execution + the arbiter ordering.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_SURVIVAL_MASTER_PLAN.md` — §0 honesty, §1 substrate, §3 the
  module-seam pattern, §4 urgencies, §5 constraints.
- The TWO landed sibling modules to copy in style EXACTLY: `include/voyager/SurvivalVitals.hpp` +
  `src/SurvivalVitals.cpp`, `include/voyager/Combat.hpp` + `src/Combat.cpp` (pure `*_decide`, POD
  decision, local `*_urg`/threshold namespaces, zero-alloc test with the operator-new counter).
- `include/voyager/ShmChannels.hpp` — `RawVitals` (`is_day`, `time_of_day`, `light_level`,
  `can_see_sky`, `weather`), `caps::BED`, the inventory (`inv[0..8]` hotbar, find a placeable block
  by fine `item_id`: cobblestone/dirt/etc.), and `LocalMapPayload` (`cell[]` `cat = byte & 0x7F`,
  `kWalkable = 0x80`; origin/active_r) — to tell an adjacent WALL (dig-in) from OPEN (wall-up).
- `include/voyager/AgentBlackboard.hpp` — `Threat`, `arb::` (you PROPOSE `URG_SHELTER`, you do NOT
  edit arb::).

## Deliverable — `include/voyager/Shelter.hpp` + `src/Shelter.cpp`
```cpp
enum class ShelterAct : std::uint8_t { None, DigIn, WallUp };
struct ShelterDecision {
    ShelterAct   act        = ShelterAct::None;
    float        urgency    = 0.0f;   // shelter_urg::* (arb::URG_* scale)
    float        dir_x = 0.f, dir_z = 0.f;  // facing to dig into (DigIn) / build a wall toward (WallUp)
    std::uint8_t block_slot = 0xFF;   // hotbar slot of a placeable block (0xFF = none → cannot shelter)
};
struct ShelterState {                 // hysteresis: commit to sheltering until day (no half-builds)
    bool                 sheltering = false;
    const std::uint16_t* block_ids  = nullptr;  // placeable block-id set (supervisor populates; test seeds)
    std::uint16_t        n_block    = 0;
};
ShelterDecision shelter_decide(const shm::RawPerception& p,
                               const shm::LocalMapPayload* lm, ShelterState& st) noexcept;
```
Behaviour:
1. **Trigger** — it is night (`vitals.is_day == 0`, or `weather == 2` thunder which also spawns
   mobs) AND the agent is exposed (`can_see_sky != 0` OR `light_level` low) AND it does NOT already
   have/own a usable bed (`(caps & caps::BED) == 0` — bed handling stays in the existing placebook
   recall; do not duplicate it) AND a placeable block is in the hotbar (`block_slot` set). Else
   `None`. Urgency = `URG_SHELTER` (≈40 — above hunger/explore, BELOW combat: if a mob is actually
   on it, Combat/Creeper outrank and the supervisor lets them win).
2. **How** — read `lm` around the agent: if a solid, non-hazard wall is adjacent (a `cell` with a
   solid `cat`, not lava), `DigIn` toward it (`dir_x/dir_z` = that bearing; the supervisor digs 1–2
   in and seals behind). Else `WallUp` (`dir_x/dir_z` = current facing; the supervisor rings the
   agent with blocks). If `lm == nullptr`, default to `WallUp`.
3. **Hysteresis** — once `sheltering`, keep returning a shelter act until day breaks (`is_day != 0`),
   so the build completes instead of the agent wandering off mid-wall.

## Constraints
- **Honesty (master-plan §0):** read only `p` + `lm` (own HUD + perceived cells). No world scan.
- **Efficiency:** `noexcept`, **zero heap** (D-2 — assert operator-new == 0 in the test), fixed-cap
  loops over the hotbar / a bounded local cell neighbourhood (D-4), POD struct (D-8).
- **Do NOT** edit `AgentBlackboard.hpp`, `phyriager_brain.cpp`, `ReflexHolon.*`, `arb::`, or the
  sibling modules. New files only. Propose `shelter_urg::SHELTER` (≈40) in the header.
- §9 footer on both files; add them to `INVENTORY.md`; register `voyager_shelter_test` under the
  `voyager` CMake label.

## Validation gates (build + unit test — you cannot run MC)
`ctest -L voyager -R voyager_shelter` green, with fixtures: (a) day, exposed → `None`; (b) night,
exposed, no bed, cobblestone in hotbar, a solid wall adjacent in `lm` → `DigIn` toward it,
`block_slot` set, `URG_SHELTER`; (c) night, open field (no adjacent wall), blocks in hotbar →
`WallUp`; (d) night but `caps::BED` set → `None` (bed recall owns it); (e) night, no placeable
block → `None` (cannot shelter); (f) hysteresis: stays `sheltering` across ticks until `is_day`
flips. Assert zero-alloc. Report verified-built (the supervisor wires execution + does the live pass).
