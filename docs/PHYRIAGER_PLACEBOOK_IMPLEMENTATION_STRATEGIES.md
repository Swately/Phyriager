# PHYRIAGER_PLACEBOOK_IMPLEMENTATION_STRATEGIES.md

**Companion to** [`PHYRIAGER_PLACEBOOK_MASTER_PLAN.md`](PHYRIAGER_PLACEBOOK_MASTER_PLAN.md).
The pinned API, salience/dedup math, persistence format, populate/query wiring, tests. Self-contained.

## §0 — Dogma preamble
D-2 zero-alloc on the hot path (query/upsert are scans over a fixed array; persistence is the cold
path); D-4 fixed-cap (`kCap`); D-7 noexcept; D-8 POD (`Landmark` is trivially-copyable); honesty
(every write is a perceived coord — §0 of the plan); D-13 the store holds NO world handle, only coords
the brain already perceived (X-ray structurally impossible, like the cortex).

---

## §1 — PINNED API (both fronts use this VERBATIM — `include/voyager/LandmarkMemory.hpp`)

> C1 ships this header + its `.cpp`. C2 `#include`s it and codes against these exact signatures.
> Do NOT rename/re-shape — this is the shared spine (prevents the parallel-API-drift failure).

```cpp
#pragma once
#include <cstdint>
namespace phyriad::voyager {

enum class LmKind : std::uint8_t {
    None = 0, Bed, Base, DeferredOre, Station, Chest, Hazard, Water, Structure
};
namespace lmflag { inline constexpr std::uint8_t PINNED = 1u, CONSUMED = 2u, STALE = 4u; }

// Tool tier (mirrors block_table): 0 hand · 1 wood/stone-tier · 2 iron · 3 diamond.
struct Landmark {                    // POD, trivially-copyable, standard-layout (== 28 bytes)
    std::int32_t  x, y, z;           // world block coord (cluster centroid)
    LmKind        kind;
    std::uint8_t  need_tier;         // DeferredOre: tier required to harvest (else 0)
    std::uint16_t ref_id;            // block_table/item index (iron_ore, crafting_table, …); 0 = generic
    std::uint32_t first_seen_tick;
    std::uint32_t last_seen_tick;    // recency (salience + staleness)
    std::uint8_t  flags;             // lmflag::*
    std::uint8_t  hits;              // re-perceive count (confidence; saturates at 255)
    std::uint16_t _pad;
};

class LandmarkMemory {
public:
    static constexpr int kCap         = 256;   // fixed capacity (D-4)
    static constexpr int kMergeBlocks = 6;     // same kind+ref within this radius → merge (one per vein)

    // ── populate (honest: caller passes ONLY perceived coords) ──
    // Insert or merge-update. Dedup by (kind, ref_id, within kMergeBlocks of an existing centroid):
    // a merge refreshes last_seen_tick + bumps hits + nudges the centroid. If full and the new entry
    // outranks the weakest non-pinned, evict that one. Returns true if stored/merged.
    bool upsert(const Landmark& lm, std::uint32_t now_tick) noexcept;
    // Revisit found it gone → set CONSUMED (kept a while so the planner stops recalling it).
    void mark_consumed(std::int32_t x, std::int32_t y, std::int32_t z, LmKind kind) noexcept;

    // ── query (recall) ── linear scan (kCap small → µs; D-2 no alloc)
    // Nearest non-CONSUMED landmark of `kind` within max_dist of (fx,fy,fz); optional ref_id filter and
    // "need_tier ≤ have_tier" gate (for DeferredOre recall once tooled up). -1 if none.
    int  nearest(LmKind kind, float fx, float fy, float fz, float max_dist,
                 std::uint16_t ref_id = 0u, std::uint8_t have_tier = 255u) const noexcept;
    const Landmark& at(int i) const noexcept;
    int  size() const noexcept;

    // ── persistence (per-world, JSON; cold path) ──
    bool save(const char* path) const noexcept;
    bool load(const char* path) noexcept;       // replaces contents; tolerant of a missing file

private:
    float salience(const Landmark&, std::uint32_t now_tick) const noexcept;  // PINNED → +inf
    Landmark items_[kCap];
    int      n_ = 0;
};
} // namespace phyriad::voyager
```

## §2 — Salience + dedup (C1)

```text
salience(lm, now) = (lm.flags & PINNED) ? +INF
                  : (lm.flags & CONSUMED) ? ~0            // evict first, but kept ~kConsumedTtl ticks
                  : W[lm.kind] * recency(now - lm.last_seen_tick) * (1.0 + 0.05*lm.hits)
recency(dt)       = 1.0 / (1.0 + dt / kRecencyTicks)      // kRecencyTicks ≈ 24000 (one MC day); deterministic
W (base weights):  Bed/Base → pinned ; DeferredOre → 6 + ore_value(ref) ; Station 5 ; Chest 5 ;
                   Hazard 4 ; Structure 3 ; Water 2 ; generic 1.
ore_value(ref): diamond 4 / iron 3 / gold 2 / redstone 2 / coal 1 (lookup by ref_id name; default 1)
```
Use the perception `game_tick` as `now` (deterministic, no wall-clock — Date/random are unavailable).
Dedup/merge on `upsert`: scan for a same-`kind` same-`ref_id` entry with `|Δ| ≤ kMergeBlocks` (Chebyshev
or squared-distance); if found, refresh `last_seen_tick`, `hits = min(255, hits+1)`, average the centroid.

## §3 — Persistence format (C1)

`landmarks.json`: `{ "_world": "<key>", "n": <count>, "landmarks": [ {x,y,z,kind,need_tier,ref_id,
first_seen_tick,last_seen_tick,flags,hits}, … ] }`. `save` writes atomically (temp + rename if easy);
`load` is tolerant (missing file → empty, not an error). **v1 = a single file** in the data dir
(`G:/phyriad/apps/voyager_agent/data/landmarks.json`). **Multi-world keying** (a world seed/id so
different saves don't mix) needs the mod to report a world id in perception → a noted follow-up, not v1.

## §4 — Populate from honest perception (C2 — wired into `phyriager_brain`)

Each tick, from `ctx.perception` + the live `localmap.v1` (origin + cells) + `block_table`:
- **DeferredOre (proactive, the killer feature):** scan localmap known cells (`cat == block::ORE`) and
  the FOV fan's fine `block_id`s. For each ore block, `block_table.block_props(id)` → its mine tier; if
  `tier > agent_best_pickaxe_tier` → `upsert(DeferredOre, ref=id, need_tier=tier, coord=world cell)`.
  World cell = `localmap origin + (lx,ly,lz)`. The agent's best pickaxe tier comes from the inventory
  (the hold_slot pickaxe scan already finds pickaxes; map wooden→1, stone→1, iron→2, diamond→3).
- **Station / Chest / Bed:** fine `block_id ∈ {crafting_table, furnace, anvil, chest, *_bed}` perceived
  → `upsert(Station/Chest/Bed, ref=id, coord)`. Bed → also set `lmflag::PINNED`. Also upsert when the
  agent **places** one (it knows its own action + the target cell).
- **Hazard:** localmap `cat == block::LAVA` cells → `upsert(Hazard, coord)`. (Big-drop optional later.)
- **Correct on revisit:** if `|agent − landmark| < ~3` and the localmap cell at the landmark no longer
  matches the expected block/cat → `mark_consumed`.
Dedup is handled by `upsert` (one slot per vein/station). Save every ~kSaveEveryTicks + on shutdown.

## §5 — Recall in the plan (C2)

In the decision, **before** a blind Locate/explore leg, query the memory and, if it hits, set the nav
goal to the landmark (feed the EXISTING `ctx.seen_resource_x/z` + `has_seen_resource`, so it works pre-B1):
- WorldGraph wants `Mine(ore)` and the agent now has the tier →
  `nearest(DeferredOre, agent, range, ref=ore, have_tier)` → recall the vein.
- Wants a crafting table → `nearest(Station, …, ref=crafting_table)` → go to it (don't re-craft).
- Night / low HP → `nearest(Bed, …)` → head to the bed.
Honest: only recalls coords the agent saw; B1 later replaces the `seen_resource` heading with an A\* path.

## §6 — Tests

- **C1 (`voyager_placebook_test`):** dedup (two `iron_ore` upserts 3 blocks apart → `size()==1`,
  `hits==2`); evict (fill kCap with low-value, one high-value `DeferredOre` insert → it's in, a weakest
  non-pinned is out); **pin** (a Bed survives a full-cap eviction storm); `nearest` honours kind/ref/
  tier/dist filters; `mark_consumed` makes `nearest` skip it; `save`→`load` round-trips byte-for-byte.
- **C2 (in `voyager_worldmodel`/brain test or a new one):** synthetic perception with an `iron_ore`
  cell + a wooden pickaxe → a `DeferredOre(iron, need_tier=2)` is recorded; re-run with a stone pickaxe →
  the recall returns the vein as the nav goal; a placed `crafting_table` records a `Station`; revisiting a
  now-`air` ore coord → `CONSUMED`. Zero-alloc on the per-tick populate+query path (measured, D-2).

## §7 — Estimation
C1 ≈ 1 session (pure data structure + JSON + tests). C2 ≈ 1 session (brain wiring; after C1's header
lands, or against the pinned §1). Parallel: C1 ⟂ C2 once §1 is the agreed spine. Supervisor reconciles
the seam + the §9/INVENTORY/ctest gates, as with WORLDMODEL.

Both docs readable cold by an implementer with no prior context.
