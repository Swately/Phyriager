# PHYRIAGER — MINING-AS-NAVIGATION: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_MINING_NAV_MASTER_PLAN.md`. Self-contained: an implementing Opus works from
this + the codebase, with NO prior conversation. Read the master plan first (esp. §2 design, §5 seams).
APIs cited are VERIFIED against the current tree.

---

## §0 — Dogma compliance preamble (tick each in your report)
- **D-2 zero-alloc**: the dig-aware graph + A* reuse the existing static `s_graph` / `NavArena` (BSS) —
  no per-tick heap. Measure operator-new == 0 in the test.
- **D-4 fixed-cap**: bounded by `kNavMaxNodes`/`kNavMaxEdges` (already sized 16×). Dig edges are a subset
  of the existing neighbour fan — they must not exceed the edge cap (assert / fail clean).
- **D-7 noexcept**, **D-8 POD** `NavResult`. **D-12** reuse `search::astar` + the localmap (no new planner).
- **D-13 honesty**: dig edges ONLY to perceived breakable solids; **UNKNOWN (byte 0) and LAVA = no edge
  (∞)**; tool *timing* stays the game's `getDestroyProgress` (mod-side).
- **§9 footer** on every changed/new in-repo file; the mod (separate build) keeps NO §9 footer.
- `ctest -L voyager` green + `gradlew build` green.

## §0.1 — Files
- EDIT (brain): `apps/voyager_agent/src/LocalNav.cpp` + `include/voyager/LocalNav.hpp` (Piece A);
  `src/ObtainExecutor.cpp` + `src/phyriager_brain.cpp` (Piece B, supervisor-reconciled).
- EDIT (mod, separate build, no §9): `phyriager_mod/src/client/.../PhyriagerClient.java` +
  `src/main/.../Voyager.java` (Piece C).
- READ: `framework/search/include/phyriad/search/Search.hpp` (astar), `Graph.hpp`; the localmap layout
  in `include/voyager/ShmChannels.hpp` (`localmap::*`, `kWalkable`, `kCatMask`, `block::LAVA`).
- TESTS: extend `tests/voyager_localnav_test.cpp` (Piece A).

---

## §1 — Piece A (Opus #1, brain C++): dig-aware A* in LocalNav
**Objective:** A* paths that WALK where possible and MINE where necessary, over the honest localmap.

**Final API** (`LocalNav.hpp`): add ONE field to `NavResult` (POD; keep the existing layout/order):
```cpp
struct NavResult {
    bool         has_path;
    float        step_x, step_y, step_z;     // next waypoint OR the cell to dig (world centre)
    Obstruction  obstruction;
    std::int32_t block_x, block_y, block_z;  // (existing)
    std::uint8_t block_cat; bool breakable;  // (existing)
    std::int8_t  goal_dy; float goal_dir_x, goal_dir_z, dist_to_goal;   // (existing)
    bool         dig_step;                    // NEW: next cell is SOLID → aim at step_* + MINE in place
};
```
`local_nav(...)` signature UNCHANGED. New cost knobs in the .cpp.

**Strategy (`LocalNav.cpp`):**
- In the neighbour/edge builder, in ADDITION to the existing walkable edges, add a **dig edge** to a
  neighbour cell that is (a) perceived (raw != 0), (b) NOT lava, (c) NOT already walkable, (d) a
  `is_breakable` category, with cost `dig_cost(cat) * tier_factor`. Skip if no adequate pickaxe tier
  (cost ∞ → no edge). Keep UNKNOWN (raw==0) NON-traversable (honesty — already the rule).
  ```cpp
  inline float dig_cost(std::uint8_t cat) noexcept {        // relative; mod owns exact timing
      switch (cat) { case bk::SAND: return 3.f; case bk::STONE: return 6.f;
                     case bk::ORE: return 8.f; case bk::LOG: return 5.f; default: return 7.f; }
  }
  // tier_factor: best held pickaxe → lower factor (digs cheaper). Pass the agent's best tier into
  // local_nav via a small ctx or a file-static set by the caller before the call (zero-alloc).
  ```
  Add the dig edge for the cardinal+down+up neighbours (so the path can mine down/up/forward). The
  agent's body is 1×2: a dig step into cell C is valid only if C and the cell ABOVE/BELOW needed for the
  body are handled — KEEP IT SIMPLE for v1: a dig edge to a neighbour the agent could occupy after
  breaking it (the A* node is a stand cell; breaking C exposes a stand cell). Reuse the existing
  box-aware `walkable`/`passable` helpers; do not reinvent them.
- `astar` is unchanged (it already takes the edge costs). After it returns the path, `fill_step_from_path`
  sets `step_*` to the first hop AS TODAY, and sets `dig_step = (that cell is currently SOLID)` — i.e.,
  the step requires breaking it. (Collinear-merge ONLY walkable runs; never merge across a dig.)
- `follow_step`:
  ```cpp
  void follow_step(const NavResult& nr, RawCommand& out) noexcept {
      if (nr.dig_step) {                       // MINE the next cell in place (no walk into rock)
          out.has_move = 0u; out.walk = 0u; out.attack = 1u;
          aim_to(nr.step_x - ax, nr.step_y - eye, nr.step_z - az, out.yaw, out.pitch); // face the cell
          out.hold_slot = 0x40u;               // ensure best pickaxe (mod equips it)
      } else {                                 // walk/step as today
          out.has_move = 1u; out.walk = 1u; out.move_x = nr.step_x; out.move_z = nr.step_z;
      }
  }
  ```
  (aim_to needs the agent eye pos; pass it in or compute in the brain — pin whichever; keep follow_step
  pure.) NOTE: jump-for-step-up stays the brain/mod's existing rule.

**Tests (`voyager_localnav_test.cpp`):** (a) a wall of perceived STONE between agent + goal → has_path
with dig_step=true aimed at the wall cell (path goes THROUGH by mining); (b) the same wall as UNKNOWN
(byte 0) → no dig path (honesty); (c) a LAVA cell on the only line → not traversed (∞); (d) a walkable
detour exists → A* WALKS (no dig) — cost ordering; (e) zero-alloc across N calls.

## §2 — Piece B (supervisor / careful Opus, brain C++): drive obtain via the dig-nav
**Objective:** the obtain Mine path (and ascend) becomes "pick a target cell → dig-nav → dig/step",
retiring the hardcoded cadences.

**Migration in `ObtainExecutor.cpp` (Mine/Locate) + `phyriager_brain.cpp`:**
- Mine, ore in sight → unchanged (aim+break the seen ore).
- Mine, ore NOT in sight → instead of `mining_decide` DescendTo/BranchMine and the dig-down pitch hack:
  pick a **target cell** = a cell at `wp.locate_y` in the goal direction (clamp into the localmap), call
  `local_nav(lm, agent, target)` → `follow_step` → the dig-or-walk command. The descend staircase
  emerges (dig the down-forward cell → step → repeat).
- Ascend (the old `ReturnUp` + the explore surface-return dig-up + the durability `TOOL_RETREAT`): target
  a **surface cell** (a localmap cell with `can-see-sky`/high light, upward), call `local_nav` → the
  ascend staircase emerges. DELETE the `pitch=-50/-52`, `digUp/digDown` constants — they are gone.
- Keep the survival arbiter ABOVE this; obtain still gates explore/B1-nav when it drives (existing).

**Note (supervisor):** this edits the delicate brain loop + obtain. The supervisor reconciles the
arbiter order. An Opus doing it must make ONLY the target-selection + nav-dispatch swap.

## §3 — Piece C (Opus #2, mod Java): honest tool-physics execution
**Objective:** faithfully execute the brain's micro-step + apply the GAME's efficiency rules; retire the
hardcoded `digUp`/`digDown` cadence.

**Strategy (`PhyriagerClient.java`):**
- REMOVE the `digDown`/`digUp`/`stepTicks`/`digAccum` cadence block. The brain now sends discrete
  dig-steps (has_move=0 + attack + aim) and move-steps (has_move + no attack); execute each faithfully.
- **Mining (has_move==0 && Voyager.cmdAttack):** aim toward `Voyager.lookYaw/lookPitch` (the brain's
  per-cell aim) at MAX_TURN; hold `keyAttack` **only while `p.onGround()`** (never the 5× air penalty);
  `keyForward=false`, `keySprint=false`. (The stand-still branch already applies the look — add the
  onGround gate to the attack.)
- **Combat (Voyager.cmdAttack && crosshair is an ENTITY):** pulse `keyAttack` only when
  `p.getAttackStrengthScale(0f) >= 0.9f` (full hits) — `mc.hitResult.getType()==ENTITY`. Otherwise hold.
- **Stepping (has_move && !cmdAttack):** walk; `keyJump = horizontalCollision || isInWater` (step up/swim);
  sprint on a clear straightaway (as today).
- **Voyager.java** decode: keep `hasLook` for in-place aim; the moving-attack `hasLook` hack can stay or
  go (the brain no longer needs mining-on-the-move). KEEP the 0x40 ensurePickaxeInHand.

**Tests:** the mod has no unit harness — verify by `gradlew build` + the live acceptance (§4). Log a line
when mining is skipped because airborne, and when a combat hit fires at full scale (observability).

## §4 — Acceptance (Q7, honest, live)
- Descend to the iron Y-band as a **real staircase** (dig in place → step → dig), ascend the same way to
  the surface from a deep hole — no 2×1 tunnel, no mid-air stall (mining only on ground = full speed).
- Reaching an ore through stone, branch-mine, and dig-out-when-boxed all work from the ONE dig-nav.
- Combat lands full-strength hits (cooldown-paced), not weak spam.
- Unit: the §1 dig-aware A* tests green; zero-alloc; `gradlew build` green.

## §5 — Estimation / sequencing
Piece A (dig-aware A* + tests) and Piece C (mod execution) are INDEPENDENT (different files/languages) →
build in PARALLEL against the pinned §5 seams of the master plan. Piece B (the obtain/brain wiring) needs
A's `dig_step`/`follow_step` → the supervisor wires + reconciles after A lands. Ship A+C, then B, then the
live pass.
