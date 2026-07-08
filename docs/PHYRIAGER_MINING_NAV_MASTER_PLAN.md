# PHYRIAGER — MINING-AS-NAVIGATION MASTER PLAN: topology-driven dig + honest tool-physics

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** It reuses the framework `search::astar`
(verified, in use by LocalNav) + the honest localmap; it does not add or modify a pillar. (If a second
Phyriad holon later needs dig-aware pathing, THAT is when it lifts into a `search` FR.)

Companion: `PHYRIAGER_MINING_NAV_IMPLEMENTATION_STRATEGIES.md` (the how, with prototypes + tests).

---

## §0 — Honesty axis (inherited, operator-vetoed)
- The dig-planner traverses ONLY perceived cells (the LoS-culled localmap). An **UNKNOWN cell (byte 0)
  is NEVER traversable** — the agent reveals the world as it digs; no X-ray pathing through unseen rock.
- **LAVA is impassable (∞)**; never plan a dig into a perceived lava cell. Hazards (drops) keep their cost.
- Tool *timing* is the GAME's truth (`getDestroyProgress`), read mod-side — never a hand-faked table.

## §1 — The problem (verified live)
The descend/ascend are **hardcoded open-loop cadences** (fixed pitch −50/+52, fixed step counts,
"if I look up, jump"). They are situational and brittle: they tunnel 2×1 instead of stepping, and they
**stall on real MC tool-physics nobody modelled**:
- **Airborne-mining 5× penalty:** MC does `speed /= 5` when `!onGround()`. `getDestroyProgress` already
  bakes this in, so mining mid-jump barely progresses → the ascend never breaks the block → stuck.
- **Attack cooldown:** spamming `attack` every tick lands weak (sub-full) sword hits (`getAttackStrengthScale`).
- Tool tier + **Efficiency/Haste enchants** ARE already exact in `getDestroyProgress` — good — but the
  decision layer doesn't use the *topology* to choose WHICH block to break, so it can't adapt.

The deeper issue (operator's insight): we patch each situation. The right model is **each mining act
re-analyses the freshly-updated local topology and decides on it** — so up / down / sideways / dig-out
all fall out of ONE mechanism.

## §2 — The design (mining = navigation)
**A. Dig-aware A\* (the brain).** Extend LocalNav so the nav graph adds a **"dig" edge** to each
perceived-SOLID, breakable neighbour cell (cost ≈ block hardness ÷ the agent's best pickaxe tier), while
**lava + UNKNOWN stay impassable**. Then `search::astar` to a target cell yields a path that **walks
where it can and mines where it must**. Re-planned every brain tick over the *updated* localmap (blocks
the agent broke now read as air) — exactly "re-analyse the new topology each action".

**B. Dig-or-step, never both (kills the 2×1 tunnel AND the airborne mine).** `follow_step` classifies
the next path cell:
- next cell SOLID → **DIG step**: aim at that cell (yaw+pitch from its real offset), `attack=1`,
  `has_move=0` (do NOT walk into unbroken rock).
- next cell AIR/walkable → **MOVE step**: walk/step (+ jump if it is a step-up), `attack=0`.
Because the brain re-plans each tick over the localmap, "dig the block → (it becomes air) → step into it
→ dig the next" emerges automatically. Mining is always in-place + grounded; stepping never mines.

**C. Honest tool-physics execution (the mod).** The mod stops running hardcoded cadences and faithfully
executes the brain's micro-step + applies the GAME's efficiency rules:
- **Mine only while `onGround()`** (never eat the 5× air penalty) and aim exactly where the brain points.
- **Combat at the cooldown:** when the crosshair is an ENTITY, pulse `attack` only at
  `getAttackStrengthScale ≥ ~0.9` (full hits); block mining keeps the continuous hold.
- The pickaxe-in-hand (0x40) + grounded gate make every dig run at the tool's true full speed.

The hardcoded `digUp`/`digDown`/`ReturnUp` pitch recipes are **retired** — they become emergent.

## §3 — Why this is general, born-in, and honest
- **General:** descend (target a Y-band cell), ascend / surface-return (target a lit/sky cell above),
  reach an ore, branch-mine, dig-out-when-stuck — all are just `astar(target)` over the dig-aware graph.
  One mechanism replaces a family of special cases.
- **Born-in:** the recursion IS `search::astar` over the data-built localmap; cost is from the perceived
  block category + the held tool. No per-situation pitch/step constants.
- **Honest:** only perceived cells are traversable; unknown is a wall; lava is ∞; the *timing* is the
  game's real `getDestroyProgress` (tier + enchants + ground + water), not our estimate.
- **Self-correcting:** the per-tick re-plan over the live localmap means a misjudged break or a cave-in
  is just the next tick's input — no open-loop assumption to get stuck on.

## §4 — The dig-cost model (brain estimate; the mod owns exact timing)
A* needs a *relative* cost to prefer walk > soft-dig > hard-dig (exactness is the mod's job):
| Edge | cost (relative) | note |
|---|---|---|
| walk / step / drop | 1 – 3 (as today) | always preferred when a walkable route exists |
| dig DIRT/SAND/GRAVEL | ~3 | soft |
| dig STONE | ~6 | the common case |
| dig ORE / DEEPSLATE | ~8–10 | harder |
| dig, no adequate pickaxe tier | ∞ (skip) | can't harvest → don't path through it |
| LAVA / UNKNOWN(byte 0) | ∞ | honesty + safety |
The tier factor scales the dig costs by the agent's best pickaxe (a diamond pickaxe makes digging cheaper
→ A* digs more readily; bare-hand → digging stone is ∞-ish). This is a *preference* heuristic, admissible
enough for A*; the real per-block time is `getDestroyProgress` at execution.

## §5 — Pinned seams (verified — implement against these)
```cpp
// FRAMEWORK (reused, unchanged): search::astar over a search::Graph — LocalNav already builds + runs it.
// CONSUMER (LocalNav.hpp) — EXTEND, do not reshape the cross-module contract:
struct NavResult {                 // (existing) + one field:
    bool has_path; float step_x, step_y, step_z; Obstruction obstruction; /* … existing … */
    bool dig_step;                 // NEW: true → the next cell is SOLID; aim at (step_*) + mine in place
};                                 //       false → walk/step to (step_*) as today
NavResult local_nav(const LocalMapPayload& m, float ax,ay,az, float gx,gy,gz, NavArena& a) noexcept; // + dig edges
void      follow_step(const NavResult& nr, RawCommand& out) noexcept;   // dig_step → has_move=0,attack=1,aim; else walk

// CONSUMER (mod, Voyager/PhyriagerClient) — execution rules (no new RawCommand fields needed):
//   mining (has_move==0 && attack):   aim brain yaw/pitch; keyAttack only while p.onGround().
//   combat (crosshair == ENTITY):     pulse keyAttack at getAttackStrengthScale ≥ 0.9.
//   stepping (has_move && !attack):    walk + jump if the step is up.
```
The command protocol is UNCHANGED (yaw/pitch/attack/has_move/hold_slot already exist) — the brain just
sets dig-vs-step correctly and the mod executes with the physics gates.

## §6 — Validation (honest, live) + dogmas
- **Live:** the agent descends to the iron Y-band as a real **staircase** (dig in place → step down →
  dig), and **ascends** the same way (dig up → step up) — no 2×1 tunnel, no mid-air stalling; it reaches
  the surface from a deep hole. Branch-mine + dig-out emerge from the same planner. Combat lands full hits.
- **Unit:** dig-aware A* finds a path THROUGH a wall of perceived stone (dig edges) but NOT through
  unknown/lava (∞); follow_step emits dig vs walk correctly; zero-alloc per tick (D-2); the cost ordering
  prefers walking. Mod: a small test/asserts that mining is gated on onGround + combat on the cooldown.
- **Dogmas:** D-2 zero-alloc (A* on the existing NavArena), D-4 fixed-cap (kNavMaxNodes/Edges), D-7
  noexcept, D-8 POD NavResult, D-12 (reuses `search::astar` + the localmap — no hand-rolled planner),
  D-13 honesty (perceived-only, lava/unknown ∞, real tool timing).
