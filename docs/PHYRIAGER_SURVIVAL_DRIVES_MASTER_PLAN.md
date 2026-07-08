# PHYRIAGER — SURVIVAL DRIVES MASTER PLAN: a homeostatic instinct system

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** It generalises the existing survival arbiter
(`arb::` urgency over Vitals/Combat/Shelter) into a **homeostatic DRIVE system**: every basic survival
need is a sensor→urgency→act module, and the arbiter is the homeostat that runs the most urgent unmet
drive. It reuses the perception, the localmap, the `arb::` scale, and the `place` primitive (BUILD-C).

Companion: `PHYRIAGER_SURVIVAL_DRIVES_IMPLEMENTATION_STRATEGIES.md`.

---

## §0 — The reframe (operator's insight)
The agent froze underground not because of a nav bug but because it **lacks the INSTINCT to see**. It
can craft torches and gathered the materials, but has no DRIVE to use light for vision — the way hunger
drives eating. Survival is a set of **instincts at the same level**: hunger, health, threat, shelter —
and, missing, **light, air, footing, an exit, rest**. Each must be a first-class need, not a special case.

## §1 — Why LIGHT is the keystone (a perceptual meta-need)
Hunger/health threaten survival directly. **Light enables PERCEPTION, the prerequisite for every honest
decision** — blind, the agent cannot act (the dig-aware A* refuses to dig unperceived cells; in the dark
it perceives almost nothing). Light also **prevents mob spawns** (darkness = future threats) and **marks
the way back** (anti-trap). So one instinct — "it's dark, place a torch" — restores perception, removes
spawns, and leaves an exit trail. It is arguably the most fundamental drive because it gates the rest.

## §2 — The design: a homeostatic DRIVE model
Each drive follows the EXISTING survival-module pattern (`*_decide → {act, urgency, payload}`, like
`shelter_decide`): a SENSOR reads PERCEIVED state → a homeostatic deficit → an URGENCY on the `arb::`
scale → an ACT. The **arbiter is the homeostat**: each tick it evaluates ALL drives and the highest
unmet urgency (above the current action's value) takes the wheel. Drives compete + compose like an
organism (creeper 90 > "I'm blind" 55 > mining 50 > food-stock 25). Adding an instinct = adding a module;
no rewrite — the `arb::` scale + the arbiter loop already exist.

```
sense(perception, localmap) → deficit (0..1) → urgency (arb::) ─┐
                                                                ├─► arbiter picks max unmet → act
(one such module per need; all scanned every tick)  ───────────┘
```

## §3 — The instinct taxonomy
| Drive | Sensor (PERCEIVED) | Act | Status |
|---|---|---|---|
| Vitals (hunger/health/fire) | food/hp/on_fire | eat / flee / recover | ✅ exists |
| Combat (threat) | hostile seen/heard | fight / flee | ✅ exists |
| Shelter (night) | night + exposed + no bed | wall up / dig in | ✅ exists |
| Tool readiness | durability / spare count | re-craft / equip | ✅ (maintenance) |
| **Light / Vision** | perceived light_level low (esp. deep/working) + torches held | **place a torch** (at feet/ahead) | ❌ NEW — keystone |
| **Air / Oxygen** | air bubbles dropping (graded, not just reflex@0) | surface | ⚠️ reflex only → graded drive |
| **Footing / Fall** | deadly drop / void perceived ahead-below | don't step / bridge / back off | ⚠️ partial in nav → a drive |
| **Exit / Anti-trap** | deep + no perceived return route | torch/keep the path; maintain the stairway | ❌ NEW (the strand we hit) |
| **Rest / Spawn** | night + a bed reachable | sleep (sets respawn = death insurance) | ❌ NEW |
| Home / territory | no safe base | establish / return to base | ⚠️ place-book partial (future) |

## §4 — The LIGHT drive concretely (the immediate unblock + first `place` use)
`vision_light_decide(perception, localmap, state) → LightDecision{urgency, act, cell, yaw, pitch, slot}`:
- **Sensor:** the agent's perceived `vitals.light_level` (0..15) and/or the localmap `light[]` around it.
  Deficit grows as light falls below ~8 (mobs spawn ≤7; perception/navigation degrade in the dark).
- **Urgency:** scaled — when the agent is BLOCKED by darkness (deep, trying to mine/move) it is HIGH
  (above `VAL_MINE` so it lights before working); when merely dim-but-safe it is LOW (anti-spawn).
- **Act:** PLACE a torch (it holds/crafts them) at its feet or the wall ahead — the `place` protocol
  (use + hold the torch slot + aim at a support face). If out of torches → defer to the maintenance
  torch-stock goal (craft more) / the obtain.
- **Effect:** light restored → the dig-aware A* perceives + digs → the agent works; mobs don't spawn on
  the lit cells; the lit trail is the way back. One instinct, three survivals.

## §5 — Pinned seams (implement against these)
```cpp
// Each drive is a module like the existing shelter_decide (CONSUMER, brain):
enum class LightAct  : std::uint8_t { None, PlaceTorch, SeekLight };
struct LightDecision { float urgency; LightAct act; std::int32_t cx,cy,cz; float yaw,pitch;
                       std::uint8_t torch_slot; char say[48]; };
LightDecision vision_light_decide(const shm::RawPerception& p, const shm::LocalMapPayload* lm,
                                  LightState& st) noexcept;          // pure, zero-alloc, noexcept

// arb:: scale — NEW urgencies (tunable; see strategies §): URG_BLIND≈55 (> VAL_MINE 50 → light first),
//   URG_DARK≈30 (anti-spawn, < work), URG_AIR graded 0..95, URG_FALL≈70, URG_EXIT≈45, URG_SLEEP≈35.
// The arbiter (homeostat) scans Vitals/Combat/Shelter/Light/Air/Footing/Exit/Rest and runs max-unmet.
// The ACT dispatch reuses existing command fields: PlaceTorch = use + hold_slot(torch) + aim (BUILD-C
//   place execution); Surface/back-off = move; Sleep = use a bed; no new RawCommand field.
```

## §6 — Validation (honest, live) + dogmas
- **Live:** underground in the dark, the agent **places a torch** (light rises) → then descends/mines as
  a real staircase (perception restored) → leaves a lit trail → ascends it back out; it doesn't drown
  (graded air), doesn't walk off a ledge (footing), sleeps at night if it has a bed.
- **Unit:** each drive's sensor→urgency is monotonic + honest (perceived-only); the light drive fires a
  PlaceTorch when dark + torches held, defers when out of torches; the arbiter picks the max unmet
  urgency; zero-alloc (D-2).
- **Dogmas:** D-2 zero-alloc (pure modules), D-4 fixed-cap, D-7 noexcept, D-8 POD decisions, D-12 reuse
  (perception/localmap/arb::/place — no new arbiter), D-13 honesty (perceived state only).
