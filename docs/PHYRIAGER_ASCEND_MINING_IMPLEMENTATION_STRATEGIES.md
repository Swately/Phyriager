# PHYRIAGER — ASCEND-MINING: IMPLEMENTATION STRATEGIES

The HOW for `PHYRIAGER_ASCEND_MINING_MASTER_PLAN.md`. Self-contained. Read the master plan + study the
EXISTING dig-aware A* in `src/LocalNav.cpp` (Piece A: the dig-edge model, `dig_edge_cost`, `walkable`/
`passable`/`is_breakable`, the box-aware step-up/safe-drop neighbour builder). This adds ONE edge type.

---

## §0 — Dogma preamble
D-2 zero-alloc (the new edges go in the existing static `s_graph`; no heap), D-4 fixed-cap (subset of the
existing neighbour fan; respect `kNavMaxEdges`), D-7 noexcept, D-8 (`NavResult` unchanged — `dig_step`
already carries it), D-12 reuse (`search::astar` + the localmap + Piece A's helpers — no new planner),
D-13 honesty (UNKNOWN byte-0 + LAVA are NEVER cleared or traversed). §9 footer; `ctest -L voyager` green.

## §1 — The dig-step-up edge (only change: `src/LocalNav.cpp`)
In the neighbour/edge builder, for each cardinal direction from a stand cell at local (lx,ly,lz), add a
**dig-step-up** edge to the stand cell one UP + one forward (lx+dx, ly+1, lz+dz) when:
```cpp
// Honest, perceived-only. The agent rises by mining the forward body+head column then jumping onto it.
const bool floor_ok = walkable(m, lx+dx, ly+1, lz+dz) || is_breakable(cell_cat(m, lx+dx, ly, lz));
// the cells the BODY occupies at the new position must be air OR breakable (we mine them), never lava/unknown:
auto clearable = [&](int x,int y,int z){ const std::uint8_t r = cell_raw(m,x,y,z);
    if (r == 0u) return false;                       // UNKNOWN → not traversable (honesty)
    const std::uint8_t c = r & lm::kCatMask;
    if (c == bk::LAVA) return false;                 // never
    return (r & lm::kWalkable) != 0u || cell_cat(m,x,y,z)==bk::AIR || is_breakable(c); };
if (clearable(lx+dx, ly+1, lz+dz) /*feet*/ && clearable(lx+dx, ly+2, lz+dz) /*head*/ && head_clear_above) {
    // cost = dig the (up to 2) solid column cells + a jump-up; mirror kCostStepUp + dig_edge_cost.
    float cost = kCostStepUp;
    if (is_breakable(cell_cat(m,lx+dx,ly+1,lz+dz))) { const float d = dig_edge_cost(cell_cat(m,lx+dx,ly+1,lz+dz)); if (d==0.f) return; cost += d; }
    if (is_breakable(cell_cat(m,lx+dx,ly+2,lz+dz))) { const float d = dig_edge_cost(cell_cat(m,lx+dx,ly+2,lz+dz)); if (d==0.f) return; cost += d; }
    link(from, m, lx+dx, ly+1, lz+dz, cost);         // existing link() helper; lands on a perceived stand cell
}
```
Notes: `dig_edge_cost==0` means no pickaxe tier → skip (no edge), as Piece A. `fill_step_from_path`
already sets `dig_step` when the next path cell is solid → `follow_step` emits the dig; the brain aims
yaw/pitch UP at it (run_dig_nav already computes the aim from `step_*`) and the mod jumps on the step.
Keep walking/step-up/drop edges preferred (their costs are < dig) so a ramp still wins over mining.

## §2 — Tests (extend `tests/voyager_localnav_test.cpp`)
- (asc-1) agent enclosed with a perceived STONE column above-forward + a goal ABOVE → `has_path`, the
  first step is a dig-step-up (dig_step=true, step_y above the agent).
- (asc-2) the column above is UNKNOWN (byte-0) → NO upward path (honesty).
- (asc-3) LAVA in the up column → not cleared (∞).
- (asc-4) a walkable ramp up exists → A* WALKS it (no dig) — cost ordering.
- (asc-5) zero-alloc; the existing descend/walk tests still pass (no regression).

## §3 — Acceptance
Live: from a deep mine the agent climbs an upward staircase to the surface (mine the forward column →
jump → repeat), lit by the light drive. Unit: §2 green; no regression in the existing nav/dig tests.
