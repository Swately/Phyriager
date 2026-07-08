# PHYRIAGER — SURVIVAL MASTER PLAN (play on HARD and stay alive)

**The escalation.** Phyriager has played on PEACEFUL the whole time — no hunger drain, no
hostile mobs, no death pressure. The next rung toward the autonomy north star is **playing on
HARD and surviving**: manage hunger and health, react to hostile mobs (zombie / skeleton /
spider / creeper), and make it through the night. This plan decomposes that into honest,
parallel-safe pieces.

---

## §0 — The honesty axis (survival edition)

Same parity line as the rest of Phyriager (`PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` §0): the agent
reacts ONLY to what it **honestly perceives**, exactly as a human player would:

- **Your own state is fully known** — health, hunger, air, on-fire, fall, armour, held tool,
  time, light, weather are all on a player's HUD / felt directly. No gate (`RawVitals`).
- **Mobs are known only when SEEN or HEARD.** A hostile is actionable when it is in the FOV +
  line-of-sight + lit (`RawPerception.entities[]`) OR when its sound reaches the player
  (`RawPerception.sounds[]`, e.g. "Creeper hisses" with a bearing — covers the blind spot
  behind). **There is NO omniscient mob radar.** An unseen, unheard mob is *unknown* — the agent
  does not dodge what it cannot perceive. This is the line that keeps survival honest.
- **Acting is via the same real inputs** a player uses (attack / use / hold-slot / move).

> Violating this (tracking mobs through walls, knowing spawns before they're seen) is the same
> dishonesty as X-ray. Operator-vetoed. Do not cross it.

---

## §1 — The substrate is ALREADY here (verified 2026-06-02, do not re-add)

The architecture anticipated survival. **No SHM-contract change is needed** (this is the big
difference vs the smelt seam). Build on these existing surfaces:

**Perceived (read-only, `include/voyager/ShmChannels.hpp`):**
- `RawPerception.health` [0..20], `.food` [0..20], `.on_ground`, `.in_water`, `.biome`.
- `RawPerception.vitals` (`RawVitals`): `air` (0..300, drowning), `armor`, `on_fire` (0/1),
  `fall_distance`, `vx/vy/vz`, `time_of_day`, `is_day`, `light_level` (0..15), `can_see_sky`,
  `weather` (0 clear / 1 rain / 2 thunder), `held_cat`, `held_durability`, `hotbar_slot`,
  `caps` (bitmask: `caps::SWORD`, `caps::FOOD`, `caps::BED`, `caps::FURNACE`, …).
- `RawPerception.entities[kMaxEnt=16]`, each `Ent{ dx,dy,dz; cat; flags; }`. `cat` is
  `ent::PASSIVE`(1, food animals) / `ent::HOSTILE`(2, zombie/skeleton/spider) /
  `ent::CREEPER`(3) / `ent::PLAYER`(4) / `ent::ITEM`(5) / `ent::WATER`(6). `flags` bit0 =
  approaching (moving toward me). `entity_count` = how many are filled (SEEN only).
- `RawPerception.sounds[kMaxSnd=8]`, each `Snd{ dx,dz; text[24]; }` — subtitle + world-XZ
  bearing. e.g. "Creeper hisses", "Zombie groans", footsteps behind.

**Actuated (write, `RawCommand`):** `attack` (mine / FIGHT), `use` (place / interact / EAT a
held food / sleep in a bed), `hold_slot` (`0x80|slot` to force-hold the sword / food / blocks
before acting), `walk` / `jump` / `has_move`+`move_x`/`move_z` (flee or close distance), `yaw` /
`pitch` (face the threat).

**Decision scaffolding (`include/voyager/AgentBlackboard.hpp`):**
- `enum class Threat { None, WaterStuck, Lava, Creeper, Hostile, LowHealth, Stuck, Drowning }`
  — **Creeper / Hostile / LowHealth / Lava are NAMED but only `Drowning` is implemented today**
  (`src/ReflexHolon.cpp`). Survival fills in the rest.
- `namespace arb` — the weighted arbiter (threat urgency vs action value). `VAL_FIGHT = 45`
  already exists. The reflex overrides the planner only when `threat_urgency > action_value`
  ("endure a safe nuisance to finish something worthwhile; always drop everything to avoid
  death"). Survival adds new `URG_*` constants here (see §4).

---

## §2 — Decomposition (parallel-safe)

| Piece | Owner | Touches SHM contract? | Live-testable now? |
|---|---|---|---|
| **A. Vitals** (hunger/eat, low-health flee, fire/lava) | Opus 1 — `SURVIVAL_VITALS_HANDOFF` | No | Yes (v1) |
| **B. Combat** (hostile/creeper detect → fight/flee/spacing) | Opus 2 — `SURVIVAL_COMBAT_HANDOFF` | No | Yes (v1) |
| **C. Integration + milestones** (wire A/B into the arbiter; add a SWORD goal; night-shelter cadence) | Supervisor | No | Yes (v1) |
| **D. Smelt-for-armour/tools** (iron → ingots → armour) | Opus — `SMELT_HANDOFF` | **YES (RawCommand grows)** | Only after coordinated relaunch |

**Run order:** A + B (+ the live explore/mine drive) in parallel on the live v1 setup; D
(smelt, the one ABI break) LAST as a single coordinated relaunch. This keeps the agent
continuously live-testable instead of breaking the contract mid-stream.

---

## §3 — The pinned module seams (the CONTRACT both Opus build against)

To stay collision-free, **each Opus delivers a self-contained, unit-tested module that is a PURE
decision function** — it reads the perception (+ its own small state) and returns a decision
struct. **It does NOT edit `AgentBlackboard.hpp`, `phyriager_brain.cpp`, `ReflexHolon.*`, or any
sibling module** — the supervisor maps each decision onto the blackboard / command / arbiter and
wires the call site. New files only. This is non-negotiable (it is what makes A and B parallel).

```cpp
// ── Opus 1 delivers: include/voyager/SurvivalVitals.hpp + src/SurvivalVitals.cpp ──
namespace phyriad::voyager {
enum class VitalsAct : std::uint8_t { None, Eat, FleeTo, SeekFood };
struct VitalsDecision {
    VitalsAct act      = VitalsAct::None;
    float     urgency  = 0.0f;     // arb::URG_* scale; 0 = no vitals concern this tick
    float     tx = 0.f, tz = 0.f;  // FleeTo target (world XZ), when act == FleeTo
    std::uint8_t food_slot = 0xFF; // hotbar slot of the food to eat, when act == Eat (0xFF = none)
    Threat    threat   = Threat::None;  // for narration/telemetry (LowHealth / Lava / None)
};
// Pure, noexcept, zero-alloc. `st` holds any hysteresis (don't thrash eat on/off).
VitalsDecision survival_vitals_decide(const shm::RawPerception& p, VitalsState& st) noexcept;
}

// ── Opus 2 delivers: include/voyager/Combat.hpp + src/Combat.cpp ──
namespace phyriad::voyager {
enum class CombatAct : std::uint8_t { None, Fight, Flee, Backoff };
struct CombatDecision {
    CombatAct act     = CombatAct::None;
    float     urgency = 0.0f;       // arb::URG_* scale
    float     face_yaw = 0.0f;      // yaw to turn toward (Fight) or away from (Flee/Backoff) the threat
    float     tx = 0.f, tz = 0.f;   // move target: toward the mob (Fight, close gap) or to safety (Flee)
    std::uint8_t weapon_slot = 0xFF;// hotbar slot of the best weapon to hold (0xFF = none → barehand/flee)
    bool      want_attack = false;  // hold attack this tick (in range + facing)
    Threat    threat  = Threat::None;  // Hostile / Creeper / None
};
// Honest: reads ONLY entities[] (seen) + sounds[] (heard). Never the full mob list.
CombatDecision combat_decide(const shm::RawPerception& p, CombatState& st) noexcept;
}
```

The supervisor adds the `URG_*` constants to `arb::`, a `ReactionKind`/execution path in the
brain that turns the winning (highest-urgency) decision into a `RawCommand` (Eat = hold_slot food
+ use; Fight = hold_slot weapon + face + attack + close; Flee/FleeTo/Backoff = move to target +
face away), and orders it against the existing reflex (drowning) + planner via the urgency
ladder.

---

## §4 — Arbitration (new urgencies, tuned in ONE place: `arb::`)

The supervisor will add (Opus may PROPOSE values in their report, not edit the file):

```
URG_HUNGER      ~25   // eat between tasks; below VAL_MINE so it won't interrupt active mining unless...
URG_HUNGER_CRIT ~75   // food≈0 (starving, health will drain on HARD) — eat NOW
URG_HOSTILE     ~60   // a hostile in range — fight or flee beats most goals
URG_CREEPER     ~90   // creeper close — back off NOW (near drowning-crit; it one-shots)
URG_LOW_HEALTH  ~80   // health critical — disengage to safety
URG_FIRE        ~85   // on fire / standing in lava — escape NOW
```
Ordering intuition (HARD): `Creeper ≳ Fire ≳ LowHealth > Hostile > {VAL_CHOP..VAL_MINE} >
Hunger > Explore`. The agent finishes a safe chop, but drops everything for a creeper.

---

## §5 — Constraints (every piece)

- **Honesty (operator-vetoed):** §0. Seen/heard only. No mob X-ray, no pre-spawn knowledge.
- **Efficiency (CLAUDE.md mandate):** the decide() functions are `noexcept`, **zero heap**
  (D-2 — measure operator-new == 0 in the test), fixed-cap loops over `kMaxEnt`/`kMaxSnd`
  (D-4), POD decision structs (D-8). No per-tick allocation.
- **§9 footer** (`// Made with my soul - Swately <3`) on every new in-repo code file; update
  `INVENTORY.md` for added files; `ctest -L voyager` green incl. the new module test.
- **Difficulty:** the operator sets the world to HARD; the agent does not change game rules.

## §6 — Validation (live, honest)
The agent on HARD: eats before starving (food never pins at 0 with food in inventory); flees /
fights a hostile it SEES or HEARS (not one it can't); backs off a creeper instead of hugging it;
survives a night (shelter / bed / fight). Report verified-LIVE vs only-built.
