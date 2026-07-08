# Phyriager — Mind View (live logic dashboard)

A light supervisor's window into the brain's logic: the maintenance-goal selector,
the **obtain strategy** (the *how* — strategy / chosen method / descent / safety /
risk / alternatives), the survival/explore arbiter, the honest perception (incl. the
tri-state `is_day`), a **movement (stuck) indicator**, and the current goal — rendered
live as panels + the real dependency DAG (a node depends on its ingredients).

## Run
1. Start MC + Phyriager (the brain writes `phyriager_mind.json` here ~2 Hz).
2. Serve **apps/voyager_agent** as the root (the page fetches `/data/recipes_*.json`):
   `cd apps/voyager_agent && python -m http.server 8777`
3. Open: http://localhost:8777/tools/mindview/phyriager_mind.html

## How it works (honest + minimal)
- The brain dumps a small JSON snapshot of what it ALREADY decided this tick (no
  extra computation, no Phyriad C++ artifacts) — `phyriager_mind.json` (git-ignored,
  runtime output).
- All rendering is client-side (one HTML file + vis-network from a CDN for the graph).
- `is_day` shows DÍA / NOCHE / **DESCONOCIDO** — the last when the agent can't honestly
  perceive the time (underground, no clock). Use it to verify the honesty contract.
- **Obtain strategy panel**: shows the planner verdict + an honest safety proxy (from
  perceived vitals) now; once the obtain executor is wired (Phase A) the brain emits an
  `obtain` object (`primitive`, `method`, `target_item`, `target_y`/`current_y`,
  `safety`, `risk`, `alts[]`) and the panel + the DAG's "◀ obteniendo AHORA" frontier
  light up with the real strategy + risk-weighted alternatives (branch-mine vs dig-down).
  It never invents numbers the brain didn't report (parts pending a phase say so).
- **Movement indicator** (command panel): tracks real Δpos; flags **ESTANCADO** when the
  agent wants to move (`has_move=1`) but the position barely changes — a direct probe for
  the locomotion blocker.
