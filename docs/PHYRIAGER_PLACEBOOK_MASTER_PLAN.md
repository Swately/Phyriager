# PHYRIAGER_PLACEBOOK_MASTER_PLAN.md — Foundation C: persistent landmark memory

**Date.** 2026-06-01.
**Status.** PROPOSED — the design + the pinned API; the code is what's truthful when they disagree.
**Companion.** [`PHYRIAGER_PLACEBOOK_IMPLEMENTATION_STRATEGIES.md`](PHYRIAGER_PLACEBOOK_IMPLEMENTATION_STRATEGIES.md)
— the pinned `LandmarkMemory` API, salience math, dedup, persistence, populate/query wiring, tests.
**Parent canon.** [`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md) (honesty contract) ·
[`CANON.md`](../../../CANON.md) (Phyriad dogmas) · pairs with Foundation A
([`PHYRIAGER_WORLDMODEL_MASTER_PLAN.md`](PHYRIAGER_WORLDMODEL_MASTER_PLAN.md), the plan) and
Foundation B (the honest localmap + nav).
**Trigger.** The agent perceives the immediate world (localmap/FOV) and has a *decaying*
short-term cortex (FR-4), but **forgets every place it leaves**: it re-searches for stone,
can't return to an iron vein it saw but couldn't mine, re-crafts tables, has no bed anchor.
A human keeps a durable mental map. Foundation C is that map.

> **Project posture.** `0.1.0-experimental`. TARGETS until a phase gate runs.

---

## §0 — The honesty reframe (same axis as A/B: parity, not handicap)

A human remembers the places they have **seen** — their base, a vein they passed, where they
left their bed — and keeps those memories **across deaths**. Phyriager forgets instantly.
Giving it a **durable memory of coordinates it honestly perceived** restores the human default;
it is not cheating. The boundary is the same as everywhere:

| Honest (= human memory) | Dishonest (= omniscience) |
|---|---|
| A coord the agent **saw** (localmap/FOV fine id), remembered durably | A coord from worldgen / never perceived |
| "I saw iron at Y=14 I couldn't mine yet" → return when tooled | The location of every unseen vein |
| My bed / base / the table I placed (survives death) | The map the server holds |
| Correcting memory when I revisit and it's **gone** | "Remembering" a place into existence |

**One sentence:** *Phyriager remembers exactly the places it has actually seen — no more, no
less — the way a player keeps a mental map across a session and across deaths.*

This is **NOT** the FR-4 `PerceptionCortex` (an egocentric **decaying** grid — honest *forgetting*
of what's no longer in view, for local hazard-routing). Foundation C is the **durable, named,
world-anchored** complement: the cortex is "what's around me now, fading"; the placebook is
"the places I know."

---

## §1 — The criterion (what earns a durable slot)

A coordinate is saved IFF it passes **four gates** — and is prioritised when it is a **deferred desire**:

1. **SEEN** — perceived honestly (localmap known cell / FOV fine id). The non-negotiable gate.
2. **SPARSE** — a rare *named* thing (ore, station, bed, chest, structure), never common terrain.
3. **RETURN-WORTHY** — a future plan will navigate **to** it (harvest/use/sleep/store) or **away**
   from it (hazard). If no plan would reference it, it's noise.
4. **STABLE** — it persists in the world (a placed station, a vein, a bed — not a mob/dropped item).

**The killer sub-case — DEFERRED DESIRE (= "ores it couldn't mine"):** it SAW it, WANTED it, but
couldn't act NOW (tool tier too low, lava between, busy with another goal). Highest value: the plan
**will** come back. Detected **proactively + honestly**: perceive `iron_ore` (fine id) + `block_table`
says tier ≥ stone but the agent holds only wood → record `DeferredOre(iron_ore, need=stone)` **without
even trying** (the tier rule is public knowledge). This closes the loop: explore w/ wooden pickaxe →
see iron → remember → craft stone pickaxe → plan "mine iron" **recalls the vein** → navigate back → mine.

### Taxonomy (kinds, by salience)
| Kind | Honest trigger | Lifetime |
|---|---|---|
| **Bed / spawn** | place / use a bed | **PINNED** (never evict) — respawn + night |
| **Base / home** | a station cluster / designated | **PINNED** — the return hub |
| **DeferredOre** ⭐ | perceive ore above the agent's tool tier | until harvested or re-verified |
| **Station** (table/furnace/anvil) | place / perceive one (ref = which) | until gone |
| **Chest** | place / perceive a chest | until gone |
| **Hazard** (lava/big-drop/fire) | perceive it | durable **negative** landmark (nav avoids) |
| **Water / food** | perceive source / herd / crop | semi-durable (resupply) |
| **Structure / biome** | perceive village / ravine / biome edge | durable (exploration target) |

---

## §2 — Lifecycle (the rest of the criterion)

- **Dedup per vein/station:** one landmark per cluster — on `upsert`, a same-kind same-ref entry within
  `kMergeBlocks` (≈6) is **merged** (refresh recency/hits), never duplicated. A vein = one slot, not eight.
- **Salience eviction (fixed cap, D-4):** full → evict the lowest-salience **non-pinned** entry;
  `salience = weight(kind) × recency(last_seen) × (1 + ·hits)`; anchors (bed/base) are exempt.
- **Correct on revisit (honest maintenance):** at a landmark's coord, if perception shows it's **gone**
  (vein mined out, table broken) → `mark_consumed`. Memory follows reality; it never fabricates.
- **Persist per-world:** serialise to a per-world file; load at brain start, save periodically + on
  shutdown. Survives brain restart, MC restart, and **death** (a human remembers their bed after dying —
  honest, and exactly the point of saving "su cama").

---

## §3 — Substrate check (FR-procedure Q6 — done in analysis)

- **No durable spatial primitive exists.** `stigmergy::{Field,Pheromone}` and the cortex's
  `architecture::PheromoneChannel` are all **decay / eventually-consistent** (emergent coordination,
  marks that evaporate) — the **wrong lifetime** for durable landmarks. FR-4 cortex decays by design.
- → Foundation C is a **new structure**. The **store** (fixed-cap, world-coord-keyed, salience-evicted,
  region-queried, persistable) is a **candidate Phyriad FR** — a `placebook` primitive — **if a 2nd
  consumer appears** (e.g. Holonium chunk agents). Per **D-12, deferred**: built Phyriager-local now,
  designed clean enough to lift. The **semantic kinds + honesty gates + populate-from-perception** stay
  Phyriager-local forever.
- **Query** is a linear scan over the fixed cap (kCap small → µs) — no `search` pillar needed.

---

## §4 — Phases / parallel fronts (the operator runs fresh Opus)

| Front | Deliverable | Consumes | Parallel-safe with |
|---|---|---|---|
| **C1 · STORE** | `LandmarkMemory.{hpp,cpp}` (the engine: upsert/dedup/evict/nearest/save/load) + unit test | — | C2 (the API is pinned in IMPL §1) |
| **C2 · BRAIN** | populate-from-perception (proactive DeferredOre; stations/bed/hazard) + recall in the plan, wired into `phyriager_brain` | C1's pinned API + the live localmap (B) + `block_table`/WorldGraph (A) | C1 |

**Parallel now:** the API is **pinned** in IMPLEMENTATION_STRATEGIES §1 → both fronts code against it
verbatim. C1 implements + tests the engine; C2 writes the brain wiring (compiles against the pinned
header C1 ships; the supervisor reconciles at the seam, as with WORLDMODEL). The recalled coord feeds
the **existing** nav (`has_seen_resource`) so Foundation C pays off **even before B1**; B1 later upgrades
the pathing to it.

---

## §5 — Validation gates + honesty

- C1: dedup (two ore cells 3 apart → 1 landmark); evict (fill kCap, a higher-value insert drops the
  lowest non-pinned; bed never drops); `nearest` filters by kind/ref/tier/dist; `mark_consumed`;
  save/load round-trip is exact.
- C2: synthetic perception with an `iron_ore` cell + wooden pickaxe → `DeferredOre(iron, need=stone)`
  recorded; with a stone pickaxe the plan **recalls it as the nav goal** (not a blind search); placing a
  table records a `Station`; revisiting a mined-out ore → `CONSUMED`. Live: the agent returns to a vein
  it saw earlier once it has the tier.
- Honesty per AGENT_PROTOCOL §7: every write traces to a perceived coord; revisiting corrects; nothing
  is seeded from world state. Numbers measured, not assumed.

---

## §6 — What this is NOT (non-goals)

- Not the FR-4 cortex (that's the *decaying* short-term grid — kept, complementary).
- Not an omniscient resource map (only perceived coords; an unseen vein stays unknown → still SEARCHED).
- Not the navigator (B1 moves the body; C3-query only produces the *target*).
- Not weight-training — the substrate (the agent's own memory) growing to meet its goals (the north star).
