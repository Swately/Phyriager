# HANDOFF — Foundation C / Front C1: the LandmarkMemory engine

**You are a clean-context Opus.** You build the **persistent landmark-memory engine** for Phyriager —
a fixed-capacity, world-coord-keyed store of places the agent honestly perceived, with dedup-per-vein,
salience eviction, region query, and per-world JSON persistence. Pure brain-side C++ + a unit test.
You own the data structure; the brain wiring (populate/recall) is a **separate** front (C2).

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_PLACEBOOK_MASTER_PLAN.md` — §0 honesty (only perceived coords;
  this is the durable complement to the FR-4 *decaying* cortex), §1 criterion/taxonomy, §2 lifecycle.
- `apps/voyager_agent/docs/PHYRIAGER_PLACEBOOK_IMPLEMENTATION_STRATEGIES.md` — **§1 the PINNED API
  (implement it VERBATIM — it is the shared spine C2 codes against; do not rename/re-shape)**, §2
  salience+dedup, §3 persistence format, §6 tests.
- For the existing house style: `src/ItemTable.{hpp,cpp}` (a small loader + a clean fixed table) and
  `src/RecipeBook.{hpp,cpp}` (PIMPL is fine but not required here). JSON: the repo already uses a JSON
  lib in these (`gson`-free, C++ side) — match how `ItemTable`/`block_table` read/write JSON.

## Deliverables
1. **`include/voyager/LandmarkMemory.hpp`** — exactly the pinned API from IMPL §1 (`LmKind`, `lmflag`,
   the `Landmark` POD, the `LandmarkMemory` class). Add a `static_assert(std::is_trivially_copyable_v<
   Landmark> && sizeof(Landmark) == 28)`.
2. **`src/LandmarkMemory.cpp`** — the implementation:
   - `upsert`: dedup/merge by (kind, ref_id, within `kMergeBlocks`) — refresh `last_seen_tick`, bump
     `hits` (saturate 255), nudge the centroid; else insert; if full, evict the lowest-`salience`
     **non-pinned** entry (skip if the newcomer is itself the weakest).
   - `salience` per IMPL §2 (PINNED → +inf; CONSUMED → ~0; else `W[kind]·recency·(1+0.05·hits)`;
     `recency = 1/(1+dt/kRecencyTicks)`, `kRecencyTicks≈24000`; `ore_value` by ref_id name).
   - `nearest`: linear scan, skip CONSUMED, honour kind + optional ref_id + `need_tier ≤ have_tier` +
     `max_dist`; return the closest index or -1. **Zero alloc** (D-2).
   - `mark_consumed`: nearest same-kind entry to (x,y,z) within a few blocks → set `CONSUMED`.
   - `save`/`load`: JSON per IMPL §3 (`{_world,n,landmarks:[…]}`); `load` tolerant of a missing file
     (→ empty, not an error). Cold path — alloc is fine here.
3. **`tests/voyager_placebook_test.cpp`** — IMPL §6 C1 cases: dedup-per-vein, salience eviction, pin
   survives an eviction storm, `nearest` filters (kind/ref/tier/dist), `mark_consumed`, save→load
   round-trip exact. Register it like the other `voyager_*_test` targets in `apps/voyager_agent/CMakeLists.txt`.

## Constraints
- **Efficiency mandate (CLAUDE.md):** `upsert`/`nearest` are O(kCap) scans with **zero heap alloc**
  (D-2); persistence is the only allocating path. Fixed cap `kCap` (D-4). `noexcept` throughout (D-7).
- The store holds **NO** world/Level handle — only coords the caller already perceived (D-13 honesty:
  X-ray structurally impossible, like `PerceptionCortex`).
- Every in-repo file ends with `// Made with my soul - Swately <3`. **Update `INVENTORY.md`**
  (`python scripts/generate_inventory.py --refresh`) for the 3 new files. `ctest` green before done.

## Done bar
`ctest -L voyager` includes a green `voyager_placebook_test`; the pinned API is implemented verbatim
(C2 will compile against it unchanged); dedup/evict/pin/nearest/persist all proven; zero-alloc hot path
verified, not assumed. Report what you verified vs. only built.
