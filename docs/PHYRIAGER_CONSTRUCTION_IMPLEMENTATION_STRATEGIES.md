# PHYRIAGER — CONSTRUCTION: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_CONSTRUCTION_MASTER_PLAN.md`. Self-contained: an implementing agent works from
this + the codebase, NO prior conversation. Read the master plan first (esp. §2 design, §5 seams).
**Depends on** the mining-nav (`PHYRIAGER_MINING_NAV_*`): the dig-nav (`local_nav`/`follow_step`/
`NavResult.dig_step`, ALREADY LANDED in LocalNav) drives Clear + scaffold teardown.

---

## §0 — Dogma preamble (tick each in your report)
- **D-2 zero-alloc**: `build_step` is a pure function over the localmap + the schema (fixed arrays); no
  per-tick heap (assert operator-new == 0 in the test). **D-4 fixed-cap** (`kMaxSchemaCells`, footprint
  scan bounded). **D-7 noexcept**, **D-8 POD** (`SchemaCell`/`BuildAct` standard-layout).
- **D-12 reuse**: the localmap, the dig-nav (for Clear/Teardown), the obtain WorldGraph (materials) — no
  new planner, no second world model.
- **D-13 honesty**: place only with HELD blocks + against PERCEIVED faces; verify each placement next
  tick; teardown ONLY the distinct scaffold material; never read/aim into UNKNOWN (byte-0).
- **§9 footer** on every new in-repo file; the mod (separate build) has NO §9 footer. `ctest -L voyager`
  green + `gradlew build` green. INVENTORY updated for new files.

## §0.1 — Files
- NEW (brain): `include/voyager/BuildPlanner.hpp` + `src/BuildPlanner.cpp` + `include/voyager/Structures.hpp`
  (the schema registry) + `tests/voyager_build_test.cpp`. (BUILD-A)
- EDIT (brain): `src/ObtainExecutor.cpp` / `src/phyriager_brain.cpp` — the Build-goal dispatch. (BUILD-B, supervisor)
- EDIT (mod, separate build, no §9): `phyriager_mod/src/client/.../PhyriagerClient.java` (the `place`
  execution) + `src/main/.../Voyager.java` if a hold-block helper is needed. (BUILD-C)
- READ: `include/voyager/LocalNav.hpp` (the dig-nav seam — `local_nav`, `follow_step`, `NavResult.dig_step`,
  `local_nav_set_pick_tier`); `ShmChannels.hpp` (localmap `cell[]`, `kCatMask`, `kWalkable`, `block::*`,
  `RawCommand.use`/`hold_slot`/`yaw`/`pitch`); `WorldGraph.hpp` (obtain prereqs).

---

## §1 — BUILD-A (Opus/Sonnet #1, brain C++): schema + diff build-planner + scaffold synthesis
**Objective:** `build_step(...)` returns the next build micro-action toward a structure, with scaffold
synthesis for non-placeable cells. Pure, testable, zero-alloc.

**Final API** (`BuildPlanner.hpp` + `Structures.hpp`) — implement the §5 seam of the master plan:
`CellRole`, `SchemaCell`, `Structure`, `BuildOp`, `BuildAct`, `build_step(...)`.
```cpp
inline constexpr std::uint8_t kMaxSchemaCells = 64u;   // fixed cap (D-4)
// A small registry (start with these); DATA, not behaviour:
const Structure& structure_pillar_up();      // N cobble straight up (test the basics)
const Structure& structure_shelter_box();    // a 3×3×3 hollow box around the agent
const Structure& structure_nether_portal();  // 10-obsidian frame + 2×3 air + flint&steel activation
```

**Strategy (`BuildPlanner.cpp`):**
1. **Diff** (over the perceived localmap, anchored): for each `SchemaCell`, read the world cell at
   `anchor + (dx,dy,dz)`:
   - `Permanent(X)` & world != X → candidate **Place X** (or **Clear** if a wrong solid is there first).
   - `Air` & world solid → candidate **Clear** (emit `dig_step` for the dig-nav).
   - match → skip.
2. **Order** the candidates: Clear obstructions first; then Place **bottom-up** (lowest dy), and among
   those, **reachable + placeable** first (closest to the agent within reach).
3. **Feasibility**: a Place cell C is *placeable now* iff (a) C is perceived air, (b) ≥1 neighbour of C is
   a perceived SOLID face (support), (c) the agent can stand within reach + LoS of that face. Compute the
   aim (yaw/pitch toward the support-face centre).
4. **Scaffold synthesis** (when C is NOT placeable): pick a neighbour cell S (prefer below, else a side)
   that is itself placeable + currently air + NOT a schema Permanent/Air cell; emit **Place(scaffold_mat,
   S)** first. `scaffold_mat` = a held block NOT in the schema's block set (cobblestone/dirt). Record S as
   a scaffold (in a small fixed-cap set on a `BuildState`, OR — simpler + honest — recognise scaffolds at
   teardown purely by material+footprint, no memory needed).
5. **Teardown**: once every Permanent cell matches, scan the footprint for cells whose block == the
   scaffold material AND not a schema Permanent cell → emit **Clear** (dig-nav) for each. (Identity by
   material → never clears a structural block.)
6. **Activate / Done**: when Permanent done + scaffolds gone → if `activate_item` set, emit **Activate**
   (aim at the activation face + use the item) → then **Done**.
7. If the next Place's material is NOT held → return `BuildOp::None` (the brain's obtain acquires it).

**Tests (`voyager_build_test.cpp`):** (a) pillar_up on flat ground → Place(cobble) straight up, bottom
first; (b) portal frame: empty site + held obsidian+cobble → the sequence places the bottom row, then
columns, then synthesises a **cobblestone** scaffold for an unreachable top cell, then the top obsidian,
then Activate, then Clear(cobble) teardown, then Done; (c) a Permanent cell already correct → skipped;
(d) the diff is empty + scaffolds present → teardown clears ONLY the scaffold material; (e) zero-alloc.

## §2 — BUILD-C (Opus/Sonnet #2, mod Java): the `place` primitive execution
**Objective:** faithfully place a block where the brain aims, honestly + grounded/in-reach.

**Strategy (`PhyriagerClient.java`):** add a branch for **PLACING** (brain sets `cmdUse` + a block in
`holdSlotReq` + `lookYaw/lookPitch` at the support face, with `has_move=0`):
- Smoothly aim to `Voyager.lookYaw/lookPitch` (MAX_TURN), ensure the held slot is the block (mirror of
  `ensurePickaxeInHand` — a generic `ensureHeldSlot`), then pulse `keyUse` ONCE per placement (de-dupe
  so it doesn't spam-stack), only while `p.onGround()` and the crosshair (`mc.hitResult`) is a BLOCK face
  within reach. Log a line on a placement (observability).
- Keep mining/combat/stepping branches from Piece C unchanged. No new RawCommand field — `use` +
  `hold_slot` + `yaw/pitch` already exist; the server `applyCommand` already decodes `use`.
**Voyager.java:** if needed, a `ensureHeldSlot(p, itemId)` helper (generalises ensurePickaxeInHand) so the
brain can request "hold this block" by item id via the existing hold_slot path. Keep ensurePickaxeInHand.

**Verify:** `gradlew build` + the live acceptance (§4 master plan). No unit harness for the mod.

## §3 — BUILD-B (supervisor, brain C++): wire Build as a goal + dispatch
**Objective:** the agent pursues "build S" — obtain the materials, then run `build_step` to place them.
- Add a **Build goal** (a maintenance/obtain goal: structure id + its material tally as prereqs via the
  WorldGraph). When selected + materials held → run `build_step` each tick; map `BuildAct`:
  Place → `use=1` + `hold_slot=block` + aim; Clear → the dig-nav (`local_nav` to the cell, `follow_step`);
  Nav → walk to a reach cell; Activate → `use` the activate item; Done → goal satisfied.
- Sits below the survival arbiter, above explore (like obtain). Reuses the mining-nav dispatch (Piece B).
- This is the supervisor reconcile (touches the delicate brain loop + obtain). After BUILD-A + the
  mining-nav Piece B land.

## §4 — Acceptance (Q7, honest, live)
Build pillar / shelter / bridge (self-verifying), then a Nether portal end-to-end: obtain materials →
place frame with cobblestone scaffolds → light → tear down ONLY the cobblestone → step through. A foiled
placement is re-placed (the diff catches it). Unit: §1 tests green; zero-alloc; `gradlew build` green.

## §5 — Sequencing / parallelism
BUILD-A (brain planner+schema+tests) and BUILD-C (mod place) are INDEPENDENT (different files/languages)
→ build in PARALLEL against the master plan §5 seams (BUILD-A defines the structs; BUILD-C only needs the
PLACE protocol = use+hold_slot+aim). BUILD-B (the goal + dispatch) is the supervisor reconcile after
BUILD-A + the mining-nav Piece B. The dig-nav (mining-nav Piece A) is ALREADY landed — Clear/Teardown
use it as-is.
