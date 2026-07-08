# PHYRIAGER — CONSTRUCTION MASTER PLAN: diff-driven building with scaffolds

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** It is the MIRROR of mining-as-navigation:
construction PLACES blocks by diffing the perceived localmap against a target structure, reusing the
localmap + the dig-aware nav (`PHYRIAGER_MINING_NAV_*`) + the obtain graph. No pillar is added/modified.

Companion: `PHYRIAGER_CONSTRUCTION_IMPLEMENTATION_STRATEGIES.md`. **Depends on** the mining-nav landing
(the dig-nav drives CLEAR + scaffold teardown; the `place` primitive is symmetric to `dig`).

---

## §0 — Honesty axis (inherited, operator-vetoed)
- Build ONLY with materials the agent actually HOLDS (perceived inventory); place ONLY against a
  perceived solid face; **verify every placement against the UPDATED localmap** (gravity / water / lava
  can foil it). Never assume an unseen result.
- Teardown removes ONLY the distinct **scaffold material** within the footprint — never a structural block.
- Site/anchor chosen from perceived cells; no placing into unknown (byte-0) space.

## §1 — The problem / the opportunity
Mining = navigation that REMOVES (diff localmap vs a clear target). Construction = the same engine that
ADDS: diff the localmap against a **target structure** and place/break to converge. With the fast local
topology analysis we already have, the agent can **build, verify its own build, and adapt** — and compose
real structures (a shelter, a bridge, a Nether portal), not "stamp a mold". The non-trivial part
(operator's insight): building needs **temporary scaffold blocks**, of a **DIFFERENT material** than the
structure, so they can be torn down unambiguously without ever removing a structural block by accident.

## §2 — The design (5 layers)
**A. Declarative structure SCHEMA (data, not code).** A structure = a fixed-cap set of cells:
```
SchemaCell { int8 dx,dy,dz; uint16 block_id; CellRole role }   // role: Permanent | Air | (Scaffold synth)
Structure  { SchemaCell cells[N]; uint8 n; activation step; footprint }
```
A small registry (nether_portal, shelter_box, pillar_up, bridge_span, …) the planner CONSUMES — like the
recipe / WorldGraph data. The planner is general; the structures are data.

**B. Diff-driven build-planner (brain).** `build_step(localmap, structure, anchor, perception) → BuildAct`:
- Diff each schema cell vs the perceived localmap → Permanent-missing → PLACE; Air-but-solid → CLEAR;
  match → skip.
- Order: clear obstructions first; place Permanent **bottom-up**, **reachable + placeable first**.
- Re-run every tick over the UPDATED localmap → verify + adapt (self-correcting). Done when the diff is
  empty → ACTIVATE (if any) → TEARDOWN scaffolds → final VERIFY.

**C. Placement feasibility + SCAFFOLD synthesis (the operator's layer).** MC requires placing against an
existing solid FACE (+ reach + LoS). A Permanent cell with no perceived adjacent solid face is **not
placeable** → the planner **synthesizes a temporary support**: a Scaffold cell adjacent to it, made of a
**designated scaffold material DISTINCT from every structural block in the schema** (picked from a cheap
held block — cobble/dirt — that is not used by the structure). Place the scaffold → the target becomes
placeable → place it. Scaffolds are tracked and, in **TEARDOWN**, removed by IDENTITY (their distinct
material, within the footprint, not a schema Permanent cell) via the dig-nav — so a stray obsidian is
NEVER mistaken for scaffold. This is what makes complex builds (overhangs, floating spans) feasible.

**D. The `place` primitive (mod) — symmetric to `dig`.** The brain emits "place block (held slot) against
face F of cell C": aim yaw/pitch at the support face + `use` once + the block in hand, while grounded /
in reach. The mod executes; the brain re-diffs to confirm. No new RawCommand field (use + hold_slot +
yaw/pitch already exist).

**E. Materials + obtain integration.** "Build structure S" is a GOAL; its prerequisites = the structure's
block tally + scaffold blocks + the activation item (e.g., 10 obsidian + flint&steel). The WorldGraph /
obtain acquires them first (fractal — obsidian may be mined OR cast with a lava+water mini-build, which is
itself a structure). `place` joins the obtain primitive set (Gather/Mine/Smelt/Craft/Hunt/**Place**).

## §3 — Phases (implicit in the diff; one engine)
PREP (scaffolds for the early reaches) → BUILD (Permanent bottom-up, synth scaffolds as needed) →
ACTIVATE (the structure's finishing step) → TEARDOWN (remove scaffold-material cells) → VERIFY (diff over
Permanent = 0, no scaffold material remains). The planner just always does "the next needed thing" — the
phases emerge.

## §4 — Worked example: a Nether portal (grounds every layer)
- **Schema:** a vertical 4×5 obsidian frame (10 Permanent obsidian; corners optional) + a 2×3 Air
  interior + an `activation` (flint&steel on the inner-bottom).
- **Prereqs (obtain):** 10 obsidian + flint&steel. Obsidian = mine (diamond pickaxe) OR a **cast
  mini-build** (place lava, pour water) — needs a bucket (obtain). Fractal.
- **Build:** anchor a flat reachable site → place the bottom row (on the ground) → the side columns →
  the top row needs a support to place against → **synth a cobblestone scaffold** beside each top cell →
  place the top obsidian → ACTIVATE (use flint&steel) → **TEARDOWN the cobblestone** (distinct material,
  never touches obsidian) → VERIFY the frame + the lit portal.

## §5 — Pinned seams (implement against these)
```cpp
// CONSUMER (NEW, brain) — BUILD-A defines; BUILD-B consumes:
enum class CellRole : std::uint8_t { Permanent = 0, Air = 1, Scaffold = 2 };
struct SchemaCell { std::int8_t dx,dy,dz; std::uint16_t block_id; CellRole role; };
struct Structure  { SchemaCell cells[kMaxSchemaCells]; std::uint8_t n;
                    std::uint16_t activate_item; std::int8_t act_dx,act_dy,act_dz; };
enum class BuildOp : std::uint8_t { None, Nav, Place, Clear, Activate, Done };
struct BuildAct { BuildOp op; std::int32_t cell_x,cell_y,cell_z; std::uint16_t block_id;
                  float yaw, pitch; bool dig_step; /* Clear→dig-nav */ char say[64]; };
BuildAct build_step(const shm::LocalMapPayload& m, const Structure& s,
                    int ax,int ay,int az,            // anchor (world)
                    const shm::RawPerception& p) noexcept;   // pure, zero-alloc, noexcept

// REUSED: the dig-nav (PHYRIAGER_MINING_NAV — Piece A): local_nav / follow_step / NavResult.dig_step
//   drives Clear + scaffold Teardown. The obtain WorldGraph supplies the prereq materials.
// PLACE protocol (mod, no new RawCommand field): use=1 + hold_slot=block + yaw/pitch at the support face.
```

## §6 — Validation (honest, live) + dogmas
- **Live:** the agent builds a **pillar** + a **shelter box** + a **bridge** (simple, self-verifying),
  then a **Nether portal** end-to-end: obtain → place frame (with cobble scaffolds) → light → tear down
  the scaffolds → step through. The diff verifies; a foiled placement (gravel fell) is re-placed.
- **Unit:** build_step on a portal schema yields the right Place/Clear/Scaffold/Activate sequence; a
  non-placeable cell synthesizes a distinct-material scaffold; teardown targets only scaffold cells;
  zero-alloc (D-2).
- **Dogmas:** D-2 zero-alloc (planner pure over the localmap), D-4 fixed-cap (kMaxSchemaCells), D-7
  noexcept, D-8 POD seams, D-12 reuse (localmap + dig-nav + obtain — no new planner), D-13 honesty
  (held materials, perceived faces, verify, distinct-scaffold teardown).
