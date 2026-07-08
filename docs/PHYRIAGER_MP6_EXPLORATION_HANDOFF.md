# HANDOFF — MP-6: Exploration & structures (late / progression, not sustenance)

**You are a clean-context Opus.** You give Phyriager *directed* long-range exploration toward biomes
and structures (villages, mineshafts, temples) for loot + progression — the bridge toward the big
arcs (Nether, End) later. One self-contained pure decision module per MP-0. **Lowest priority on the
roadmap** (it serves progression, not day-to-day survival) — ship after MP-0..MP-4 make the agent
self-sustaining. Scope this conservatively; flag what needs new substrate.

## Read first
- `PHYRIAGER_LOOPS_MASTER_PLAN.md` — §1a goals, §2 pattern, §0 honesty, §3 (you are wave-2 / late).
- `ExploreDrive.hpp` (the local idle explorer — MP-6 is the *directed, long-range, structure-seeking*
  layer ABOVE it; reuse it for the actual locomotion). `LandmarkMemory` (remember structures found).
  `ShmChannels.hpp` — `biome`, `vision[]`, `entities[]` (villagers = a structure signal).
- The advancement tree (`extract_advancements`) — "Adventure"/"Nether"/"The End" branches are the
  natural goal hooks.

## Deliverable — `include/voyager/Expedition.hpp` + `src/Expedition.cpp` + test
```cpp
enum class ExpeditionAct : std::uint8_t { None, SeekBiome, ApproachStructure, LootStructure, MarkAndReturn };
struct ExpeditionDecision {
    ExpeditionAct act = ExpeditionAct::None;
    float         urgency = 0.0f;          // LOW (below all sustenance loops)
    float         tx=0, tz=0;              // a directed waypoint (feeds ExploreDrive / the nav)
};
struct ExpeditionState { /* current expedition target + a visited-set */ };
ExpeditionDecision expedition_decide(const shm::RawPerception& p, ExpeditionState& st) noexcept;
// EXPORT: static const MaintenanceGoal kExpeditionGoals[] (optional, low priority)
```
Behaviour: only when the agent is otherwise self-sustaining (food/gear/base satisfied — the arbiter
already gates this by urgency) → pick a directed exploration target: **SeekBiome** a wanted biome
(by `biome` perception + a rotating long-range heading); **ApproachStructure** a perceived
structure signal (a villager seen → a village; an opening/ruin in the localmap); **LootStructure**
(reuse Base/chest interaction to take loot); **MarkAndReturn** (pin it in the placebook, return to
base). Else `None`. **Nether/End are explicitly OUT OF SCOPE here** — note them as a future MP
(portals, dimensions, combat tiers are a large separate effort).

## Constraints
- **Honesty (§0):** travel + perceive only what's seen; loot only opened containers; no map reveal.
- §2: NEW files only; reuse ExploreDrive/LandmarkMemory; don't edit brain/contract/siblings. Keep
  urgency BELOW every sustenance loop. Propose the biome/structure targets in your report. Zero-alloc
  test, noexcept, §9, INVENTORY, `ctest -L voyager` green.

## Validation gates
`ctest -L voyager -R voyager_expedition` green: (a) sustenance satisfied + a far wanted biome →
`SeekBiome` waypoint; (b) a villager seen → `ApproachStructure`; (c) sustenance UNMET → `None`
(yields to the real loops); (d) already-visited target → not re-picked; zero-alloc. Report
verified-built + the Nether/End scope note.
