# HANDOFF — SURVIVAL · COMBAT (hostile mobs + creepers, seen or heard)

**You are a clean-context Opus.** You implement Phyriager's **threat-response** layer so it can
play on HARD: detect hostile mobs it SEES or HEARS, and decide fight / flee / back-off honestly.
You deliver ONE self-contained, unit-tested module — a pure decision function. The supervisor
wires it into the brain's arbiter.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_SURVIVAL_MASTER_PLAN.md` — **§0 honesty (seen/heard ONLY,
  no mob radar), §1 substrate, §3 the PINNED seam, §4 urgencies, §5 constraints.**
- `include/voyager/ShmChannels.hpp` — `RawPerception.entities[kMaxEnt=16]`
  (`Ent{ dx,dy,dz; cat; flags }`, `cat` = `ent::HOSTILE`(2) / `ent::CREEPER`(3) /
  `ent::PASSIVE`(1)…; `flags` bit0 = approaching; `entity_count` filled = SEEN only) and
  `RawPerception.sounds[kMaxSnd=8]` (`Snd{ dx,dz; text[24] }` — heard subtitles + bearing).
  `caps::SWORD`, `inv[0..8]` hotbar (find the sword's slot via fine `item_id`).
- `include/voyager/AgentBlackboard.hpp` — `Threat::{Hostile,Creeper}`, `arb::VAL_FIGHT` (=45).

## Deliverable — `include/voyager/Combat.hpp` + `src/Combat.cpp`
Implement exactly the seam pinned in master-plan §3:
```cpp
struct CombatState {                 // hysteresis: commit to a target a few ticks, don't flip
    float    locked_dx = 0.f, locked_dz = 0.f;  // current engaged threat (relative), 0 = none
    std::uint8_t commit_ticks = 0;
};
CombatDecision combat_decide(const shm::RawPerception& p, CombatState& st) noexcept;
```
Behaviours:
1. **Honest threat list** — scan `entities[0..entity_count)` for `cat==HOSTILE`/`CREEPER` with
   range `√(dx²+dy²+dz²)` and the approaching flag. ALSO scan `sounds[]` for hostile subtitles
   (substring "Creeper"/"Zombie"/"Skeleton"/"Spider"/"hisses"/"groans") → a HEARD threat with a
   bearing (covers the blind spot behind). **Never invent a threat you cannot see or hear.**
2. **Pick the most dangerous:** a creeper inside danger range first, else the nearest approaching
   hostile, else the nearest hostile. Keep it via `CombatState` for a few ticks (anti-thrash).
3. **Creeper** — within `kCreeperDanger` (≈5 blocks): `Backoff` — `tx/tz` directly AWAY from it,
   `face_yaw` toward it (track it), `want_attack=false`, `urgency = URG_CREEPER`. **Never melee a
   creeper point-blank** (it explodes). Farther than danger range: may `Flee` or ignore if not
   approaching.
4. **Hostile (zombie/skeleton/spider)** — `Fight` when ALL: a sword in the hotbar
   (`weapon_slot` set), `health > kFightHealth` (≈8), and `seen_hostiles <= kMaxFightable` (≈2).
   Fight = `face_yaw` toward the mob, `weapon_slot` = sword, `tx/tz` toward it to close,
   `want_attack=true` only when in melee range (≈3 blocks) AND facing. `urgency = URG_HOSTILE`.
   Otherwise (no sword / low health / outnumbered) → `Flee`: `tx/tz` away from the threat
   cluster's mean bearing (toward open; the brain's nav + light-frontier route it to safety),
   `face_yaw` away, `urgency = URG_HOSTILE`.
5. No perceived threat → `None`, urgency 0.

## Constraints
- **Honesty (master-plan §0, operator-vetoed):** ONLY `entities[]` (seen) + `sounds[]` (heard).
  No omniscient mob list, no through-wall tracking, no pre-spawn knowledge.
- **Efficiency:** `noexcept`, **zero heap** (D-2 — assert operator-new == 0), fixed loops over
  `kMaxEnt`/`kMaxSnd` (D-4), POD structs (D-8). No per-tick allocation, no `std::sort` heap.
- **Do NOT** edit `AgentBlackboard.hpp`, `phyriager_brain.cpp`, `ReflexHolon.*`, `arb::`, or the
  Vitals module (propose `URG_*` values in your report). New files only.
- §9 footer on both files; add them to `INVENTORY.md`; register `voyager_combat_test` under the
  `voyager` CMake label.

## Validation gates (build + unit test — you cannot run MC)
`ctest -L voyager -R voyager_combat` green, with fixtures: (a) creeper at 3 blocks → `Backoff`,
`want_attack==false`, `URG_CREEPER`; (b) one zombie at 2 blocks + sword + `health=20` → `Fight`,
`want_attack==true`, `weapon_slot` set; (c) one zombie, NO sword → `Flee`; (d) three zombies +
sword → `Flee` (outnumbered); (e) nothing seen but a "Creeper hisses" sound behind → `Backoff`
facing the bearing; (f) only a passive cow seen → `None`; (g) anti-thrash: a single zombie does
not flip Fight↔Flee on alternate ticks. Assert zero-alloc. Report verified-built (the supervisor
does the live pass).
