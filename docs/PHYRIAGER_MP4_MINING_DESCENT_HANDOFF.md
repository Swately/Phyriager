# HANDOFF — MP-4: Mining & resource descent (deliberate, not wandering)

**You are a clean-context Opus.** You turn mining into a directed loop: descend to the right depth
for a wanted ore (using the `resource_depth` knowledge we already extract), branch-mine safely, and
feed the mine→smelt→stock pipeline that MP-2 (gear) and MP-5 (enchant) consume. One self-contained
pure decision module per MP-0; the supervisor wires it onto the existing mine/nav primitives.

## Read first
- `PHYRIAGER_LOOPS_MASTER_PLAN.md` — §1a goals (keep an ore/ingot stock), §1c (reuses `Mine` + nav),
  §2 pattern, §0 honesty.
- `apps/voyager_agent/data/resource_depth_*.json` + the `extract_resource_depth.py` output (ore →
  optimal Y band; e.g. diamond peak ≈ y-59, iron broad). `LocalNav`/`Recovery` (descent maneuvers:
  StaircaseDown already exists), the localmap (`light[]`, lava cat) for safety, `LandmarkMemory`
  (remembered veins).
- `Shelter.cpp` (style). `ShmChannels.hpp` — `px/py/pz`, `vitals.light_level`, the localmap.

## Deliverable — `include/voyager/Mining.hpp` + `src/Mining.cpp` + test
```cpp
enum class MineAct : std::uint8_t { None, DescendTo, BranchMine, ReturnUp };
struct MineDecision {
    MineAct      act = MineAct::None;
    float        urgency = 0.0f;
    float        target_y = 0;            // DescendTo: the ore's optimal Y band (from resource_depth)
    float        dir_x=0, dir_z=0;        // BranchMine heading (a straight, safe tunnel)
};
struct MineState { std::uint16_t target_ore=0; /* current dig campaign + safety hysteresis */ };
MineDecision mining_decide(const shm::RawPerception& p, const shm::LocalMapPayload* lm,
                           MineState& st) noexcept;
// EXPORT: static const MaintenanceGoal kMineGoals[] = { {ProcessRaw, <iron/coal/diamond>, N, 0, prio} };
```
Behaviour: pick the wanted ore from the unmet stock goal → **DescendTo** its `resource_depth` Y band
if above it (staircase down; never into lava per the localmap); at depth, **BranchMine** a straight
tunnel (1×2, torch cadence is MP-3's), mining ore the FOV/localmap reveals; **ReturnUp** when
inventory full / tool low / goal met (hands back to MP-3 offload + the smelt loop). Safety first:
never tunnel into a perceived lava/hazard cell; respect the honest localmap (UNKNOWN = don't blind-dig
toward danger).

## Constraints
- **Honesty (§0):** dig only through perceived/known-safe cells; no X-ray ore-finding (you go to the
  statistically-right DEPTH like a player, then mine what you actually SEE). No teleport.
- §2: NEW files only; don't edit brain/contract/siblings. Propose the stock N + urgencies in your
  report. Zero-alloc test, noexcept, §9, INVENTORY, `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_mining` green: (a) goal=diamond, agent at y10 → `DescendTo` y≈-59;
(b) at depth → `BranchMine` a safe heading; (c) a lava cell ahead in lm → does NOT mine into it
(re-routes); (d) inventory full → `ReturnUp`; (e) stock satisfied → `None`; zero-alloc. Report
verified-built (the supervisor wires it to the live mine/nav + does the live pass).
