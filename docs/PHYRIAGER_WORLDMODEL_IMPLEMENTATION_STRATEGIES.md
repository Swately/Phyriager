# PHYRIAGER_WORLDMODEL_IMPLEMENTATION_STRATEGIES.md

**Companion to** [`PHYRIAGER_WORLDMODEL_MASTER_PLAN.md`](PHYRIAGER_WORLDMODEL_MASTER_PLAN.md).
Schemas, contracts, extractor specs + code sketches. Self-contained (Q8).

## §0 — Dogma preamble (tick in review)

D-2 zero-alloc on every hot path (graph + nav built cold; `plan_backward`/`astar`
on caller `search::SearchArena`); D-4 fixed-cap (graph `MaxN/MaxE`, the 3-D region
fixed POD); D-7 noexcept; D-8 POD across the grifo; honesty (§0 of the plan — LoS
cull, lit, public-data-only); reflex survival is the top veto throughout.

---

# FOUNDATION A — the unified game-knowledge graph

## §A.1 — Node / edge schema (one graph, all edges)

The graph is a `search::Graph<PNode, PEdge, MaxN, MaxE>`. The pillar does NOT fix
the Node POD → kind/identity live in `PNode` (a caller projection; `KindFn`/
`SatisfiedFn` are captureless, as FR-11 already does).

```cpp
enum class PKind : std::uint8_t { Item, Block, Mob, Advancement, AndStep /*recipe/smelt/mine*/ };
struct PNode { PKind kind; std::uint16_t id; };            // id = index into item/block/adv table
enum class PEdgeKind : std::uint8_t { Craft, Smelt, Mine, MobDrop, Gather, AdvReq, Produces, Needs };
struct PEdge {
    PEdgeKind kind;
    std::uint16_t count;        // how many of the target this step needs/yields
    std::uint16_t prereq_id;    // implicit prereq node (furnace/table/tool/biome); 0 = none
    std::uint8_t  prereq_kind;  // tool-tier / structure / fuel / location enum
};
```

An `AndStep` node (a recipe / smelt / mine action) has incoming `Needs` edges (its
ingredients/fuel, with counts) and one outgoing `Produces` edge (its result); the
implicit prereq (furnace/table/tool-tier/location) rides on the step node's
`prereq_*`. An Item node is an `Or` over its producing `AndStep`s. This is exactly
the AND-OR shape FR-11 built for crafting — generalised: a smelt step's `Needs`
includes a **fuel** member-group + a **furnace** prereq; a mine step's prereq is a
**tool tier** + a **location** strategy.

## §A.2 — Extractors (new; re-runnable; honest)

Mirror `tools/extract_*.py` (jar → JSON). Each ships a sample-validation print.

- `extract_advancements.py` → `data/advancements_<ver>.json`: from
  `data/minecraft/advancement/*.json` — `{name: {parent, criteria:[items/triggers],
  requires:[child advs]}}`. The goal layer (1617).
- `extract_entity_drops.py` → `data/entity_drops_<ver>.json`: from
  `data/minecraft/loot_table/entities/*.json` — reuse the block-drop parser
  (`extract_block_drops.py`'s condition logic) on entity tables (mob → item, prob,
  count). (108 mobs.)
- `extract_resource_depth.py` → `data/resource_depth_<ver>.json`: from
  `data/minecraft/worldgen/configured_feature/*ore*.json` + the matching
  `placed_feature` (height provider) → `{ore: {y_min, y_max, biomes?}}` (the
  honest depth/biome *distribution* → "dig to y<X", NOT a vein location).
- **Fuels** — NOT a clean jar tag. **CHOSEN (operator): a one-shot mod dump of
  `FuelValues` to `data/fuels_<ver>.json` at startup** — the game's own COMPLETE
  table, version-exact, zero hand-editing (most honest, same class as the recipe
  table). (A curated wiki list was the fallback; dropped — the dump is exact.)

## §A.3 — Graph builder + deep demand resolver (brain; consumes `search`)

Generalise FR-11's `RecipeBook`/`RecipePlanner`:

```cpp
// build once (cold): nodes for every item/block/mob/adv touched; AndStep per recipe/
// smelt/mine/mobdrop; resolve item tags to Or-groups (FR-11 already does #planks).
build_world_graph(graph, item_table, recipes, block_table /*mine/tier*/, entity_drops,
                  fuels, resource_depth, advancements);

// plan: goal (item OR advancement) → search::plan_backward (reachability + the LLM
// digest chain) + a COUNT-aware recursive resolver over every edge (the bug-2 fix,
// generalised). The resolver, for an AndStep, recurses into the SHORT slot first and
// adds the implicit prereq as a sub-goal:
//   smelt(iron_ingot): needs raw_iron(have?) + FUEL(have a fuel item? else obtain coal/charcoal)
//                       + FURNACE(have? else CRAFT furnace) → recurse each deficit.
//   mine(iron_ore):    needs TOOL(pickaxe tier≥stone — hold it; else craft it)
//                       + LOCATION(not in sight → strategy: dig to y<64 / find cave).
```

Output = the next primitive action: `Gather(block)`, `Mine(block, with tool)`,
`Smelt(input, fuel)`, `Craft(item)`, `Hunt(mob)`, or a `Locate(strategy)` (dig
down / go-to-biome) handed to Foundation B's nav. Never emits a step whose counted
prereqs aren't met (the honest fix). An unreachable goal → NoPlan (honest).

---

# FOUNDATION B — honest 3-D perception + nav + A\*

## §B.1 — The 3-D visible-surface contract (new grifo region)

A new `phyriager.localmap.v1` region (POD over `ipc::ShmRegion`, like `frame.v1`).
A fixed local grid centred on the agent (e.g. R=12 → 25×25×25 cells; tune for
size). Each cell: a `uint8` block-category (or a `uint16` block_id for fine) +
flags. **Only cells the agent can SEE are filled** (line-of-sight from the eye —
no X-ray); unseen/occluded cells = `UNKNOWN`; dark cells respect the luma rule.

```cpp
namespace localmap { constexpr int kRMax=24, kSide=2*kRMax+1; constexpr std::size_t kCells=kSide*kSide*kSide; /*≈115KB*/ }
struct alignas(8) LocalMapHeader { std::uint32_t magic,version; std::atomic<uint32_t> seq,agent_pid; }; // MINIMAL
// ALL per-snapshot metadata is in the PAYLOAD with the cells: try_read_consistent copies only the
// payload, so origin/active_r must travel WITH the cells or they tear (map shifts by the move delta).
struct alignas(8) LocalMapPayload {
    std::int32_t origin_x, origin_y, origin_z;  // world coord of local cell (0,0,0) = agent − kRMax
    float eye_yaw, eye_pitch; std::uint32_t active_r; std::uint64_t game_tick;
    std::uint8_t cell[localmap::kCells];        // 0=UNKNOWN(occluded/unseen/dark/out-of-R); else block::cat | (WALKABLE 0x80)
};
```
**DYNAMIC range + rate (operator decision — adaptive spatial attention, §5.9 for
space).** The region is fixed-capacity for **R_max** (e.g. R=24 → 49³ ≈ 115 KB,
nothing for SHM — D-4). The brain sets the *active* range + refresh rate via a
command field (`RawCommand.map_range`, a `uint8` radius; rate is the brain just
re-requesting less often), driven by the active routine/reflex (top-down attention):
- **combat / reflex** → small R (~6) + refresh every tick → fast reaction.
- **exploration / long pathfind** → large R (~20-24) + refresh every N ticks
  (a slightly stale wide map is fine while moving slowly).
- **normal** → R~12.
The mod culls/fills only within the active R, at the active rate — so the LoS-cull
cost (a visibility test per cell, the honest engine + the cost driver) stays bounded
in BOTH regimes. A\* handles even R_max in µs; the cull is what dynamic range/rate
protects. (Fine block_id per cell is a later option — widen the cell, measure — D-11.)

## §B.2 — Mod fill (F:/phyriager): LoS-culled, ranged, lit (the honesty engine)

Each tick (or every N), for cells within R of the player, cast an honest
visibility test from the eye (the same `lvl.clip` ray the FOV fan uses) — a cell is
written ONLY if a ray from the eye reaches it unobstructed AND its light ≥ the luma
threshold. Occluded / behind-wall / dark / out-of-range cells stay `UNKNOWN`. This
is the line where honesty is enforced — the mod must NOT just dump the chunk grid
(that is X-ray). Set the `WALKABLE` bit from the block + the block above (head room)
+ below (a floor) — the mod knows the collision shapes.

## §B.3 — Nav graph + `search::astar` (brain; consumes `search`)

```cpp
// build a search::Graph<NavNode,NavEdge,kCells,kCells*6> from the LocalMap each plan:
//   node per WALKABLE cell; edge to a walkable neighbour (4-dir + step-up/down):
//     flat=1, step-up(+1, head room)=2, jump-gap=4, drop(2-3)=3, drop(>3)=∞(damage), lava/fire=∞.
// astar(graph, agent_cell, target_cell, WeightFn=edge.cost, HeurFn=octile, arena, path…)
//   → a hazard-aware path; emit the FIRST step as the move command (look + walk + jump-if-edge).
// "stuck" = astar returns no path → OBSERVE wider / dig toward target / re-plan. NEVER spin.
```
The reflex stays the top veto: even a planned step is dropped if a hazard appears
(drowning/lava/low-HP) — survival > plan, as today. The deliberate-stop gate (don't
count OBSERVE/INSPECT/chop as "stuck") is enforced by the FSM, not a counter.

## §B.4 — `hold_slot` (the MINE prereq → a primitive action)

Add `RawCommand.hold_slot` (a `std::uint8_t` in the existing `_pad_c[2]`) — and
`map_range` (a `std::uint8_t`, the §B.1 dynamic active radius) takes the OTHER byte
of `_pad_c[2]`; both fit, sizeof stays 104. The planner, before a Mine/attack action, sets `hold_slot` to the
hotbar index of the right tool (from `block_table.mine/tier` + the inventory
`item_id` — the agent already knows it holds a pickaxe). The mod selects that
hotbar slot. Ends bare-handed mining (0 % → 100 % drop).

---

## §C — Threading · tests · estimation

- **Threading:** the world graph + the LocalMap are read-only during a plan/search
  → per-search `SearchArena`, no locks (D-3, as `search` already guarantees).
- **Tests:** A — graph builds; iron_armor decomposes to the full chain (furnace +
  fuel + pickaxe-tier + cobble); fuel/depth/tool prereqs injected; NoPlan honest.
  B — LocalMap probe matches the visible scene + occluded/dark = UNKNOWN (honesty
  proof); A\* routes around lava/off a cliff; stuck re-plans; `hold_slot` selects
  the pickaxe before mining stone → drop obtained.
- **Estimation (parallel where noted):** A0 extractors ≈ 1 session (or split). A1+A2
  ≈ 1–2 (brain, after FR-11 — it generalises that code). B0 contract+mod ≈ 1
  (F:/phyriager, parallel with A0). B1 nav+A\* ≈ 1 (brain, after B0 deploy). B2 ≈
  small. Coordinated MC relaunch when the contract (localmap region + hold_slot)
  lands.

Both docs readable cold by an implementer with no prior context.
