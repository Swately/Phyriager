# Phyriager FR — implementation / prototyping

Status: `0.1.0-experimental`. The **how** for the FRs registered in
[`PHYRIAGER_FR.md`](PHYRIAGER_FR.md). Readable cold: an implementer with no prior
context builds from this doc + the codebase. Paths are repo-root-relative
(`G:/phyriad/`).

---

## §0 — Dogma compliance preamble (tick each in the implementation)

Phyriager obeys Phyriad's [`DOGMA_SPECIFICATIONS.md`](../../../docs/canon/DOGMA_SPECIFICATIONS.md).
The subset every Phyriager holon FR must honor:

- [ ] **D-2 zero-alloc hot path** — the brain tick (perceive→verify→plan→command)
  calls no `new`/`malloc`/container growth. `Expectation`/`Verdict`/`VerifierState`
  are fixed PODs; no `std::string`.
- [ ] **D-4 fixed-capacity** — one active `Expectation` per agent (no growable
  set); any future history is a `std::array<…,kMax>` + counter.
- [ ] **D-5 HAL** — no raw atomics added (the holons share one brain thread; the
  cross-process seam already routes through `hal` in `phyriager_brain.cpp`).
- [ ] **D-7 `noexcept`** — `verify_tick`, `inventory_count` are `noexcept`.
- [ ] **D-8 POD-friendly** — `Expectation` is standard-layout + trivially-copyable
  (it stays in-process for now, but is kept SHM-ready in case it later crosses the
  grifo).
- [ ] **D-13 correctness before speed** — the verdict is computed against honest
  ground-truth perception (inventory / caps / vitals), never against "I acted".
- [ ] **D-16 single source** — the goal↔expectation mapping lives in **one** table
  (next to `goal_for_progress` in `phyriager_brain.cpp`).
- [ ] **Efficiency mandate (CLAUDE.md)** — O(inv_count) per tick, inv_count ≤ 16.

---

## §1 — FR-PHYRIAGER-1: Outcome-Verification Holon

### Objective

Close `analysis → work → feedback → analysis`: verify the **outcome** of each
committed action against honest perceived state, generically across all goals, so
the goal ladder advances only on **verified** success and a fruitless action is
detected (watchdog) and re-planned.

### Final API (current → proposed)

**NEW types in `apps/voyager_agent/include/voyager/AgentBlackboard.hpp`:**

```cpp
// What outcome a committed action expects to observe in HONEST perception. POD.
enum class ExpectKind : std::uint8_t {
    None = 0,
    InvCategoryDelta,  // inventory count of `cat` rises by >= amount (got a resource)
    CapGained,         // a vitals.caps bit (`cat` = the bit) appears (crafted/placed/obtained)
    BlockCleared,      // the block at the targeted ray turns AIR (mined/broke through)
    Reached,           // player within `amount` blocks of (tx,tz)
    VitalRestored,     // food rises by >= amount (ate)
};
enum class Verdict : std::uint8_t { Pending = 0, Success = 1, Fail = 2 };

struct Expectation {                 // declared by the planner with each action
    ExpectKind    kind  = ExpectKind::None;
    std::uint16_t cat   = 0;         // item category (InvCategoryDelta) or caps bit (CapGained)
    float         amount = 0.0f;     // threshold: delta count / radius / vital points
    float         tx = 0.0f, tz = 0.0f;  // target (BlockCleared / Reached)
};
```

**MODIFIED `AgentBlackboard` (same file)** — append:

```cpp
    Expectation expectation{};        // Planner writes (what the current action expects)
    Verdict     verdict = Verdict::Pending;  // Verifier writes
    char        last_outcome[48] = "";       // LLM/operator-facing, e.g. "chop->+1 logs" / "chop->FAIL"
```

**NEW `apps/voyager_agent/include/voyager/VerifierHolon.hpp`:**

```cpp
#pragma once
#include "voyager/AgentBlackboard.hpp"
#include "voyager/ShmChannels.hpp"

namespace phyriad::voyager {

struct VerifierState {
    Expectation   tracking{};         // the expectation whose baseline we captured
    float         baseline = 0.0f;    // ground-truth value captured at commit (count/level)
    std::uint64_t commit_tick = 0;    // perception.game_tick when we began watching
    bool          active = false;
};

// honest ground-truth read: total count of inventory items in category `cat`.
[[nodiscard]] float inventory_count(const shm::RawPerception& p, std::uint16_t cat) noexcept;

// Evaluate bb.expectation against the latest perception; write bb.verdict + bb.last_outcome.
// Captures the baseline when a NEW expectation arrives, then watches until satisfied or the
// watchdog elapses. noexcept, zero-alloc.
void verify_tick(const shm::RawPerception& p, AgentBlackboard& bb, VerifierState& st) noexcept;

} // namespace phyriad::voyager
```

**MODIFIED `ShmBrainCtx` (`apps/voyager_agent/include/voyager/ShmDataTap.hpp`)** —
append (mirrors the existing `action_value` "emit_action declares, brain reads"
pattern; keeps `ctx.bb` `const`):

```cpp
    Expectation want{};   // emit_action declares the expectation for the action it just emitted
```

### Pillar placement (Q2)

All in `apps/voyager_agent/` (Phyriager's holon substrate). New `VerifierHolon.cpp`
added to the brain target only (the in-JVM/mock agent paths are unaffected). No
Phyriad pillar header changes. Dependency stays Phyriager → Phyriad.

### Strategy (with dogma-compliant prototypes)

**1. The Verifier grounds the baseline, not the planner.** The planner declares
*what* it expects (kind/cat/amount/target); the Verifier captures the baseline the
first tick it sees a new expectation — so the delta accumulates against a frozen
start, not a moving one.

```cpp
// VerifierHolon.cpp
#include "voyager/VerifierHolon.hpp"
#include <cmath>
#include <cstdio>
namespace phyriad::voyager {

namespace { constexpr std::uint64_t kWatchdogTicks = 100; }  // ~5 s at the 20 Hz brain loop

float inventory_count(const shm::RawPerception& p, std::uint16_t cat) noexcept {
    float n = 0.0f;
    const int ic = p.inv_count > shm::RawPerception::kMaxInv
                 ? shm::RawPerception::kMaxInv : static_cast<int>(p.inv_count);
    for (int i = 0; i < ic; ++i)
        if (p.inv[i].item_cat == cat) n += static_cast<float>(p.inv[i].count);
    return n;
}

static bool same_expectation(const Expectation& a, const Expectation& b) noexcept {
    return a.kind == b.kind && a.cat == b.cat && a.amount == b.amount
        && a.tx == b.tx && a.tz == b.tz;
}

// current ground-truth value for an expectation's metric
static float measure(const shm::RawPerception& p, const Expectation& e) noexcept {
    switch (e.kind) {
        case ExpectKind::InvCategoryDelta: return inventory_count(p, e.cat);
        case ExpectKind::CapGained:        return (p.vitals.caps & static_cast<int>(e.cat)) ? 1.0f : 0.0f;
        case ExpectKind::VitalRestored:    return static_cast<float>(p.food);
        case ExpectKind::Reached: {
            const float dx = e.tx - p.px, dz = e.tz - p.pz; return std::sqrt(dx*dx + dz*dz);
        }
        case ExpectKind::BlockCleared:     return 0.0f;   // evaluated specially below
        default:                           return 0.0f;
    }
}

void verify_tick(const shm::RawPerception& p, AgentBlackboard& bb, VerifierState& st) noexcept {
    if (bb.expectation.kind == ExpectKind::None) { st.active = false; bb.verdict = Verdict::Pending; return; }

    // New expectation → capture the baseline + start the watchdog.
    if (!st.active || !same_expectation(st.tracking, bb.expectation)) {
        st.tracking    = bb.expectation;
        st.baseline    = measure(p, bb.expectation);
        st.commit_tick = p.game_tick;
        st.active      = true;
        bb.verdict     = Verdict::Pending;
    }

    const float now = measure(p, bb.expectation);
    bool ok = false;
    switch (bb.expectation.kind) {
        case ExpectKind::InvCategoryDelta: ok = (now - st.baseline) >= bb.expectation.amount; break;
        case ExpectKind::CapGained:        ok = (now > 0.5f && st.baseline < 0.5f) || now > 0.5f; break;
        case ExpectKind::VitalRestored:    ok = (now - st.baseline) >= bb.expectation.amount; break;
        case ExpectKind::Reached:          ok = now <= bb.expectation.amount; break;
        case ExpectKind::BlockCleared:     /* set by emit_action's sight check; see migration */ break;
        default: break;
    }

    if (ok) {
        bb.verdict = Verdict::Success;
        std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "ok:+%.0f", now - st.baseline);
    } else if (p.game_tick - st.commit_tick > kWatchdogTicks) {
        bb.verdict = Verdict::Fail;     // acted long enough with no effect → wrong target/tool
        std::snprintf(bb.last_outcome, sizeof(bb.last_outcome), "FAIL:no-change");
    } else {
        bb.verdict = Verdict::Pending;
    }
}
} // namespace phyriad::voyager
```

**2. The planner declares the expectation per action** (`emit_action`,
`ShmDataTap.cpp`) — e.g. the chop branch:

```cpp
chopping = true;
c->action_value = arb::VAL_CHOP;
c->want = { ExpectKind::InvCategoryDelta, /*cat=*/kItemLog, /*amount=*/1.0f, 0.0f, 0.0f };
```

For goal-level rungs, reuse the existing caps machinery (Q6): `CapGained(caps::LOGS)`
for GET WOOD, `CapGained(caps::PLANKS)` for MAKE PLANKS, etc. — see the single-source
table next to `goal_for_progress`.

**3. The brain wires it** (`phyriager_brain.cpp`, after `planner.tick()`):

```cpp
bb.expectation = ctx.want;                 // planner declared it via the seam
verify_tick(ctx.perception, bb, vrf);      // VerifierState vrf; declared beside ReflexState
if (bb.verdict == Verdict::Fail) {
    ctx.has_seen_wood = false;             // re-acquire: the action wasn't working
    ctx.has_explore   = false;
}
```

**4. Surface the verdict to the LLM** (`build_observation_from_raw`): append
` last:<bb.last_outcome>` so the planner reasons over outcomes. (Pass `bb` in, or
read it via the existing `ctx.bb` in the drain path that already appends `goal:`.)

> Out of scope (ordinary consumer code, not this FR): walking onto a dropped log
> `ent==ITEM` to collect it so the inventory actually rises. That is a navigation
> tweak in `emit_action`; the FR only provides the *verification*.

### Performance & memory

O(inv_count ≤ 16) per tick; all PODs on the brain stack/ctx; zero allocation.
Verdict + baseline are scalars. No new threads.

### Threading / concurrency

Single brain thread (same as `reflex_tick`); no shared-memory atomics added. The
blackboard is brain-local. TSan: unchanged from today.

### Required tests (Q7) — `apps/voyager_agent/tests/voyager_brain_test.cpp`

1. **Watchdog FAIL:** `bb.expectation = InvCategoryDelta(cat=log, amount=1)`,
   perception has 0 logs; `verify_tick` once → `Pending`; advance
   `perception.game_tick` past `kWatchdogTicks` → `Verdict::Fail`.
2. **Verified SUCCESS:** same expectation, then set `inv` to hold 2 logs →
   `verify_tick` → `Verdict::Success`, `last_outcome` starts `"ok:"`.
3. **Creeper nuance:** a ground item present (`entities[i].cat = ITEM`) but
   inventory unchanged → **not** `Success` (still `Pending`/`Fail`).
4. **Generality:** `CapGained(caps::LOGS)` flips `Pending`→`Success` when
   `vitals.caps |= LOGS`.

Acceptance measurement: with the verifier wired, the goal ladder advances **only**
after a `Success`, and a chop that yields nothing for `kWatchdogTicks` produces a
`Fail` that clears `seen_wood` (re-acquire) — both asserted in the test.

### Migration (all call-sites)

- `AgentBlackboard.hpp` — add the 3 types + 3 fields (above).
- `ShmDataTap.hpp` — add `Expectation want` to `ShmBrainCtx`.
- `ShmDataTap.cpp` — `emit_action` sets `c->want` in each branch (chop / goto /
  break / etc.); `build_observation_from_raw` appends ` last:<last_outcome>`.
- `phyriager_brain.cpp` — declare `VerifierState vrf;`; after `planner.tick()`
  copy `bb.expectation = ctx.want;` + `verify_tick(...)` + the Fail re-plan; add the
  `goal↔expectation` table beside `goal_for_progress` (single source, D-16).
- `CMakeLists.txt` — add `src/VerifierHolon.cpp` to the `phyriager_brain` target.
- `INVENTORY.md` — add `VerifierHolon.{hpp,cpp}` rows (CI `check-inventory` gate).

### Estimation

~1 focused session: ~150 LOC (holon + types) + ~30 LOC wiring + 4 tests. No
Phyriad pillar changes; no grifo contract change (in-process only).

### `BlockCleared` note (deferred sub-mode)

`BlockCleared` (verify the *targeted block* turned `AIR` via the vision ray) is
specified but may land in a follow-up: it needs `emit_action` to record the target
ray index so `verify_tick` can read `perception.vision[idx].cat`. Inventory/caps
verification already closes the wood loop; ship that first.

---

## §2 — As-built corrections (integration review)

The prototypes above are the original spec; the shipped code differs in three places the
reviewing holon corrected (and that future FRs should heed):

1. **Item categories are a shared contract — define them in `ShmChannels.hpp`.** There was
   no item-category constant; the prototype's `kItemLog` was a magic `3` carried over from
   test data. The **live** Java `itemCategory(ItemStack)` maps **wood-family → 1**,
   stone → 2, **tools → 3**, other → 9. The shipped code adds `namespace item { WOOD=1,
   STONE=2, TOOL=3, OTHER=9 }` to `ShmChannels.hpp` (single source, D-16; mirrors the Java
   mapping the same way `namespace block` does) and keys the chop on `shm::item::WOOD`.
   *Lesson for future FRs:* any brain↔mod category MUST be declared in `ShmChannels.hpp`,
   never as a literal in the consumer.

2. **Each verdict CONSUMES (re-baseline + re-arm) — not a commit generation.** `verify_tick`
   re-captures the baseline + resets the watchdog `commit_tick` on *every* `Success`/`Fail`.
   So a repeated identical action measures its own delta (no stale-baseline false success),
   and a failed attempt gets a fresh window. A first attempt used a per-`emit_action` commit
   generation (`want_gen`) to trigger re-baseline, but **live testing rejected it**: the LLM
   re-emits the same action every ~1–2 s, resetting the watchdog faster than its 5 s window,
   so `Fail` never fired. The consume model makes the watchdog measure real elapsed time.
   `verify_tick`'s signature stays `(perception, bb, st)` — no generation parameter
   (regression test Q7-5 covers the repeat-success case).

3. **`build_observation_from_raw` has no blackboard access.** It is a pure
   `RawPerception → string` function. The ` last:<last_outcome>` append therefore lives in
   `shm_drain_chat` (which holds `ctx.bb`), right after the `goal:`/`threat:` append — the
   LLM sees it identically in the ENV event.

---

## §3 — FR-PHYRIAGER-2: Craft action (recipe-execution facility)

### Objective

Give the agent ONE recipe-parameterized craft action so the ladder can progress past MAKE
PLANKS. The brain decides *what* to craft (cognition); the Java mod executes the recipe as a
facility (consume real ingredients → produce the real result); FR-PHYRIAGER-1 verifies it.

### Final API (current → proposed)

**`ShmChannels.hpp` — new recipe ids (single source, mirrored by the Java mod):**
```cpp
namespace recipe {                 // RawCommand.craft values
inline constexpr std::uint16_t NONE           = 0u;
inline constexpr std::uint16_t PLANKS         = 1u;   // 1 log    -> 4 planks         (2x2)
inline constexpr std::uint16_t STICKS         = 2u;   // 2 planks  -> 4 sticks        (2x2)
inline constexpr std::uint16_t CRAFTING_TABLE = 3u;   // 4 planks  -> 1 crafting_table (2x2)
inline constexpr std::uint16_t WOODEN_PICKAXE = 4u;   // 3 planks + 2 sticks  (3x3, needs table)
inline constexpr std::uint16_t STONE_PICKAXE  = 5u;   // 3 cobble + 2 sticks  (3x3, needs table)
inline constexpr std::uint16_t FURNACE        = 6u;   // 8 cobble             (3x3, needs table)
} // namespace recipe
```

**`RawCommand` — append the craft field (grifo CONTRACT CHANGE → restart + dll rebuild):**
```cpp
    char          say[64];           // (existing) offset 32..95
    std::uint16_t craft;             // recipe::* to execute this command; 0 = none. offset 96
    std::uint8_t  _pad_c[6];         // -> sizeof(RawCommand) 96 -> 104, alignas(8) preserved
```
Magic/version are unchanged; both sides recompile against the new layout (clean break, `0.x`).

### Strategy

**1. Brain owns recipe selection (like chop owns the target).** The LLM is unreliable with
specifics; `emit_action(kActionCraft)` picks the next-needed recipe from the honest caps and
declares the matching expectation. Replace the `kActionCraft → return false` arm:
```cpp
case kActionCraft: {
    const std::int32_t caps = c->perception.vitals.caps;
    namespace cp = shm::caps; namespace rc = shm::recipe;
    std::uint16_t r = rc::NONE; std::uint16_t want_bit = 0u; const char* what = "";
    if      (!(caps & cp::PLANKS))         { r = rc::PLANKS;         want_bit = cp::PLANKS;         what = "planks"; }
    else if (!(caps & cp::CRAFTING_TABLE)) { r = rc::CRAFTING_TABLE; want_bit = cp::CRAFTING_TABLE; what = "a crafting table"; }
    else if (!(caps & cp::PICKAXE))        { r = rc::WOODEN_PICKAXE; want_bit = cp::PICKAXE;        what = "a wooden pickaxe"; }
    else                                   { r = rc::STONE_PICKAXE;  want_bit = cp::PICKAXE;        what = "a stone pickaxe"; }
    c->command.craft   = r;
    c->command.has_move = 0u; c->command.attack = 0u; c->command.use = 0u;
    c->action_value    = arb::VAL_MINE;   // a deliberate progress act (endures a safe nuisance)
    c->want            = { ExpectKind::CapGained, want_bit, 1.0f, 0.0f, 0.0f };
    std::snprintf(c->command.say, sizeof(c->command.say), "Crafting %s", what);
    break;   // falls through to ++seq / dirty (do NOT early-return — craft must emit a command)
}
```
Also clear `c->command.craft = 0u` in EVERY other branch (so a stale craft id is not re-applied).

**2. Java mod executes the recipe (facility).** In `Voyager.applyCommand(ServerPlayer p)`,
read `craft` at offset 96 and run it once per command (gate on the command `seq`, like the
say de-dupe), via a recipe table:
```java
final int craftId = cmdBuf.getShort(96) & 0xFFFF;
if (craftId != 0 && seq != lastCraftSeq) { lastCraftSeq = seq; tryCraft(p, craftId); }
```
`tryCraft` checks the player inventory holds the ingredients (and, for 3×3 recipes, that a
crafting table is reachable/held — v1: require the `CRAFTING_TABLE` cap, i.e. the player
*has* a table item), then consumes them and inserts the result (`Inventory.removeItem` /
`add`). Item lookups: `Items.OAK_PLANKS`, `Items.STICK`, `Items.CRAFTING_TABLE`,
`Items.WOODEN_PICKAXE`, `Items.COBBLESTONE`, `Items.STONE_PICKAXE`, `Items.FURNACE`; logs via
`ItemTags.LOGS`/`ItemTags.PLANKS` so any wood species works. NO conjuring — if the
ingredients are absent, `tryCraft` is a no-op (the Verifier's watchdog then reports `Fail`).

**3. The Verifier (FR-PHYRIAGER-1) confirms.** The craft expectation is `CapGained(PLANKS|…)`;
once the mod's `computeCaps` flips the bit, the verifier reports `Success` and the ladder
(`goal_for_progress`) advances on the next tick. No new verifier code.

### Tests (Q7) — `voyager_brain_test.cpp` (brain-side; Java facility is validated live)

1. With `caps == 0`, `emit_action(craft)` sets `command.craft == recipe::PLANKS`,
   `want == CapGained(caps::PLANKS)`, and emits a command (`command_dirty`, seq bumped).
2. With `caps == LOGS|PLANKS`, `emit_action(craft)` selects `recipe::CRAFTING_TABLE`.
3. Every non-craft branch leaves `command.craft == 0` (no stale recipe).

### Migration / call-sites

- `ShmChannels.hpp` — add `namespace recipe`; add `craft` + `_pad_c` to `RawCommand`.
- `ShmDataTap.cpp` — replace the `kActionCraft` arm (above); set `command.craft = 0` in the
  other emit branches (a single reset near the top of `emit_action` is cleanest).
- `voyager_brain_test.cpp` — the 3 tests above; any `RawCommand` size assertion → 104.
- **Java (`F:/phyriager`):** `Voyager.java` (`cmdBuf` already ≥104? it is 96 → grow to 104;
  `applyCommand` reads `craft` + `tryCraft` + the recipe table + `lastCraftSeq`).
  `VoyagerBridge`/`phyriager_grifo.cpp` need NO change (pollCommand memcpy's `sizeof(RawCommand)`).
- **Contract change ⇒ coordinated restart:** rebuild the brain, **rebuild the native dll**
  (`F:/phyriager/native/build`), **relaunch runClient** (new `cmdBuf` size + craft facility).
  The brain alone is NOT enough. Build brain + `gradlew compileJava compileClientJava` green
  first; the dll rebuild + live test happen when the operator stops MC.

### Estimation

~1 session: ~40 LOC brain + ~70 LOC Java facility + 3 tests. One grifo field; one restart.

---

## §4 — FR-PHYRIAGER-4: Perception cortex (Vista layer 2 — honest local navigation)

### §4.0 — Dogma checklist (tick each)
- [ ] **D-2 zero-alloc** — the cortex tick deposits / reads / decays a pre-sized
  `PheromoneChannel`; no heap on the hot path.
- [ ] **D-4 fixed-capacity** — 64×64 grid (PheromoneChannel default) + a fixed
  candidate-direction set; no growth.
- [ ] **D-7 `noexcept`** — every cortex hot-path API is `noexcept`.
- [ ] **D-10 stigmergic** — navigation IS gradient-following over a pheromone field —
  the canonical use of the primitive, not a bolt-on pathfinder.
- [ ] **D-12 no speculative generality / check the substrate** — REUSE
  `architecture::PheromoneChannel`; invent no new grid/decay/gradient.
- [ ] **D-13 honesty** — deposit ONLY from perceived cells; decay = forgetting; the
  cortex has NO handle to the world (structurally cannot X-ray).
- [ ] **D-16 single source** — the affordance↔block-category mapping mirrors
  `block::*` in `ShmChannels.hpp` (no new literals).

### Objective

Add the perception layer (Vista layer 2): turn the honest fan into a decaying
egocentric spatial model and route AROUND hazards/obstacles toward the goal,
demoting the reflex dig-out to a last-resort fallback. Resolves the live thrashing.

### Reuse (Q6 / D-12) — the substrate already exists

The decaying-2D-grid + gradient core is **`architecture::PheromoneChannel<T,GridSide>`**
(`framework/architecture/include/phyriad/architecture/PheromoneChannel.hpp`,
in-process, header-only, depends only on `hal`). javap-of-C++ confirmed surface:

```cpp
PheromoneChannel(float decay_lambda = kDefaultDecayLambda) noexcept;     // 0.95 default
void  deposit(uint32_t x, uint32_t y, T amount) noexcept;                // fetch_add, coords wrap mod GridSide
T     read_cell(uint32_t x, uint32_t y) const noexcept;
T     read_gradient(uint32_t x, uint32_t y, uint32_t radius) const noexcept; // Σ v/(1+d²)
void  decay_tick() noexcept;                                              // × lambda
void  set_decay_lambda(float) noexcept;
```

The cortex adds **NO new grid type**. *Build path [implementer verifies]:* the brain
target either links `phyriad_architecture` (enable `PHYRIAD_BUILD_ARCHITECTURE`) or,
preferably, includes the standalone header directly — it needs only `hal`, so the rest
of the architecture pillar's SHM machinery is not required.

### Data model — NEW `apps/voyager_agent/include/voyager/PerceptionCortex.hpp`

```cpp
#pragma once
#include "voyager/ShmChannels.hpp"
#include <phyriad/architecture/PheromoneChannel.hpp>

namespace phyriad::voyager {

struct CortexHeading {              // POD result the planner / emit_action consume
    float dir_x = 0.0f, dir_z = 0.0f;   // unit heading to move (0,0 = hold)
    float cost  = 0.0f;                 // cost of the chosen direction
    bool  boxed_in = false;             // no low-cost direction → dig-out may arm
};

class PerceptionCortex {            // brain-local; non-movable (D-10 stable mind)
public:
    PerceptionCortex() noexcept = default;
    // 1. classify the fan + visible entities into deposits (perceived cells ONLY).
    void ingest(const shm::RawPerception& p) noexcept;
    // 2. forgetting: decay both fields one step (call once per perception sweep).
    void decay() noexcept;
    // 3. choose a heading toward (goal_dx, goal_dz) routing around peril.
    [[nodiscard]] CortexHeading best_heading(float goal_dx, float goal_dz) const noexcept;
    // one-line operator/LLM digest, e.g. "nav:NE peril:W boxed:0"
    void digest(char* out, std::size_t n) const noexcept;
private:
    architecture::PheromoneChannel<float, 64> peril_{};   // hazards (repulsor), decays
    architecture::PheromoneChannel<float, 64> seen_{};    // recency marker, decays
    // agent world origin captured at ingest, for world→grid mapping
    std::int32_t ox_ = 0, oz_ = 0;
};

} // namespace phyriad::voyager
```

### Strategy

1. **Ingest (each perception sweep).** Capture the agent origin `(ox_,oz_)`. For each
   fan ray with a hit, reconstruct the hit world cell `(bx,bz)` (eye + dir·dist) →
   grid `(bx & 63, bz & 63)`. Classify by the `block::` category (mirror, D-16):
   `LAVA` → `peril.deposit(hi)`; `WATER` → `peril.deposit(med)`; a downward ray with
   large drop → `peril.deposit(med)`; everything perceived → `seen.deposit(1)`.
   Visible hostile entities → `peril.deposit(hi)` at their cell. **The cortex reads
   ONLY `RawPerception` — it has no `Level`/world handle.**
2. **Decay (each sweep).** `peril_.decay_tick(); seen_.decay_tick();` — the honest
   forgetting of cells not re-perceived.
3. **Navigate.** For the 8 compass directions, `cost(dir) = −progress_toward_goal(dir)`
   `+ W_PERIL·peril_.read_gradient(cell_ahead(dir), 2)` `+ (seen_.read_cell(cell_ahead) < ε`
   `? W_UNKNOWN : 0)`. Pick min → heading. `boxed_in = (min_cost > kBlockedThreshold)`.
4. **Wire.** `emit_action`'s move target uses `best_heading` instead of straight-line;
   the reflex dig-out arms only while `boxed_in` persists K ticks; the planner sees the
   `digest()` line in the ENV event.

### Honesty gate (D-13) — the line that keeps it honest

- Input is ONLY `RawPerception`. The cortex holds NO world/level handle → X-ray is
  **structurally impossible**, not merely avoided.
- Decay is the forgetting model; the "memory" is bounded and fades — honest.
- **Caveat (surfaced, not hidden):** coordinate wrap (mod 64) aliases every 64 blocks.
  Acceptable for LOCAL nav, and decay clears stale wrapped cells fast. Egocentric
  re-centering (shift the grid as the agent moves) is the documented refinement if
  aliasing bites in play.

### Tests (Q7) — `apps/voyager_agent/tests/voyager_brain_test.cpp`

1. **Route-around:** build a peril wall between agent and goal → `best_heading`
   routes around it (its `dir` is not straight at the goal through the wall).
2. **Forgetting:** deposit a hazard, run N `decay()` with no re-ingest → that cell's
   peril falls below ε.
3. **Visible-only (structural):** `ingest` takes `RawPerception&` only; the type has
   no world handle — asserted at compile time / by inspection.
4. **Boxed-in:** surround the agent cell with peril → `best_heading().boxed_in` true.
5. **Open terrain:** no peril, goal to the NE → heading reduces distance-to-goal.

### Migration / call-sites

- NEW `PerceptionCortex.{hpp,cpp}`; `CMakeLists.txt` adds the `.cpp` to the brain +
  the architecture include/link.
- `ShmDataTap.cpp` — `emit_action` move consumes `best_heading`; build the digest.
- `phyriager_brain.cpp` — declare a `PerceptionCortex`; `ingest()`+`decay()` each sweep
  before `planner.tick()`; thread the heading through `ctx`.
- `ReflexHolon` — dig-out gated on cortex `boxed_in`.
- `INVENTORY.md` — add `PerceptionCortex.{hpp,cpp}` rows (CI gate).
- **No grifo contract change** (brain-internal). Restart = **brain-only**.

### Estimation

~1 session: ~120 LOC cortex + ~30 LOC wiring + 5 tests. Reuses `PheromoneChannel`
(zero new primitive). Brain-only; no dll / no contract change.

### §4 as-built note (integration review, post clean-context build)

Reviewed by the planner holon after the clean-context build — both green: brain `ctest
-L voyager` 8/8 (the 5 FR4 checks run inside `voyager_brain_test::main`), mod compiles,
`check_inventory` 936 OK. Contracts verified: `CAP_TABLE`↔`caps::CRAFTING_TABLE` mirror,
the cortex holds **no** world handle (X-ray structurally impossible), `PheromoneChannel`
reused (no new primitive). Two integration facts the unit tests do not cover:

1. **Dig-out demotion is fully wired (the core fix).** `ReflexHolon.cpp` gates the dig
   on `cortex_boxed_in` in BOTH stuck paths — when not boxed-in it re-routes instead of
   tunneling. The "digs through obstacles" behavior is resolved.
2. **The cortex heading is wired into the EXPLORE branch only.** `emit_action`'s
   gather/goto-resource approach (`ShmDataTap.cpp`, the `has_seen_resource` branch) still
   sets the move target to the raw resource position (straight-line), not the peril-aware
   `cortex_heading` (which the brain DOES compute toward the resource). So goto-resource
   nav is *reactive* (bump → reflex re-route) rather than *proactive*. **Decision (D-11
   measure-don't-assume):** go live, MEASURE the residual stuck/dig rate, and wire
   `ctx.cortex_heading.dir_*` into the gather approach branch (a ~5-line mirror of the
   explore branch) ONLY if the data shows it is needed.

---

## §5 — FR-PHYRIAGER-5: Vista-2 (real-pixel vision)

The full implementation surface, in dependency order. Vista-2 adds the slow **visual "what"**
stream beside FR-4's fast geometric "where" stream. Maximum-performance path, grounded in
Phyriad's existing transport artifacts.

### §5.0 — Dogma checklist (tick each)
- [ ] **D-1 max performance** — GPU-side downsample (`glBlitFramebuffer`) + async PBO readback
  (no pipeline stall) + ONE memcpy into an SHM-backed `DirectByteBuffer`. The frame moves with
  the fewest copies the APIs allow.
- [ ] **D-2 zero-alloc** — the capture path and the brain FrameTap use pre-allocated PBOs / a
  pre-sized SHM region / a fixed brain-side frame buffer. No per-frame heap.
- [ ] **D-8 POD boundary** — `FrameHeader` + `FramePayload` are standard-layout + trivially
  copyable; the header carries magic + version + a schema hash of `(w,h,channels)`.
- [ ] **D-11 measure, don't assume** — slice 5a is INSTRUMENTED; the seqlock cost decides the
  Phyriad media-channel FR; the §13 probe decides the model + its GPU.
- [ ] **D-12 reuse the substrate** — transport is `ipc::ShmRegion` (already handles large
  payloads); the fast stream is the FR-4 cortex; inference is Ollama. Invent only the capture
  hook + the frame POD + the analysis seam.
- [ ] **D-13 honesty** — capture the player's ACTUAL rendered world view; no ground-truth
  labels; inference from pixels.

### §5.1 — Capture (mod side: `F:/phyriager`, client GL)

1. **Render hook (render thread).** Capture AFTER the world framebuffer is rendered, BEFORE
   the HUD — Fabric `WorldRenderEvents.AFTER_TRANSLUCENT`/`.END`, or a client mixin on
   `GameRenderer.renderLevel`/`Minecraft.runTick` post-world. Source = `Minecraft
   .getMainRenderTarget()` (the world `RenderTarget`/FBO). All GL calls stay on the render thread.
2. **GPU downsample.** `glBlitFramebuffer(mainTarget.fbo → smallFbo, …, GL_LINEAR)` into a
   pre-created small FBO (start at **256×256**, tune later). Cheap, GPU-side. Manage + restore
   GL state (bound FBO, viewport).
3. **Async readback (double-buffered PBO).** Two PBOs: bind `pbo[i]`, `glReadPixels(smallFbo →
   pbo[i])` (async DMA, returns immediately); then `glMapBufferRange(pbo[i^1])` to read the
   PREVIOUS frame's pixels (already landed) — one frame of latency, zero render stall.
4. **One-copy to SHM.** The brain's native dll maps `frame.v1` and hands Java a
   `DirectByteBuffer` wrapping the payload region; the mapped-PBO pixels are `memcpy`'d (or
   `ByteBuffer.put`) straight into it → **the only CPU copy** (PBO→SHM). Then commit the seqlock
   (native `commitFrame`).
5. **Format / flip.** RGB (3 B/px) for colour recognition. GL is bottom-up → either flip during
   the blit (negative viewport) or record the orientation in the header and let analysis flip.
6. **Throttle.** Publish every Nth render frame → ~**5–10 Hz** (the vision model's rate; the
   20 Hz motor loop is the fan/cortex, untouched). A frame counter gates it.

> **As-built (slice 5b, reviewed 2026-05-30):** MC 26.1.2 REMOVED legacy GL framebuffer access
> (`RenderTarget.frameBufferId` is gone; the engine moved to `GpuDevice`/`GpuTexture`/
> `CommandEncoder`), and Fabric renamed `WorldRenderEvents` → `LevelRenderEvents` — both
> javap-confirmed by the implementer. So the FBO/PBO path above is NOT available on 26.1.2. 5b
> shipped a pragmatic fallback: `Screenshot.takeScreenshot(RenderTarget, Consumer<NativeImage>)` →
> CPU downscale to 256×256 RGB → the SHM payload. It WORKS (cross-side contract verified) but is
> full-res readback + per-frame `NativeImage` alloc + CPU downscale — **NOT the D-1/D-2 max-perf
> path**. **5b-perf (follow-up):** the proper 26.1.2 max-perf route is `GpuDevice.createCommandEncoder()`
> (API confirmed available) — a GPU-side downsample pass + async readback. **D-11 gate:** measure the
> Screenshot FPS hit live first; upgrade if heavy (likely on the MC-saturated 4090). Pixel format
> assumed ARGB (verify in 5c with a known-colour frame).

### §5.2 — Transport (the grifo)

**`ShmChannels.hpp` — new contract:**
```cpp
namespace frame {
inline constexpr std::uint32_t kW = 256, kH = 256, kC = 3;     // tune; bake into the schema hash
inline constexpr std::size_t   kBytes = std::size_t(kW)*kH*kC; // 196608 B — well within ShmRegion
}
struct alignas(8) FrameHeader {           // ShmHeaderConcept: magic, version, seq, agent_pid …
    std::uint32_t magic, version;
    std::uint64_t seq;                    // seqlock
    std::int32_t  agent_pid;
    std::uint32_t w, h, channels;         // runtime dims (must match the baked schema hash)
    std::uint64_t game_tick, stamp_ns;
    std::uint8_t  flip_v;                 // 1 = bottom-up (GL native)
    std::uint8_t  _pad[7];
};
struct alignas(8) FramePayload { std::uint8_t px[frame::kBytes]; };  // trivially-copyable POD
```
- **Region:** `ipc::ShmRegion<FrameHeader, FramePayload>` named `phyriager.frame.v1`. Latest-value
  seqlock — `begin_write`/`try_read_consistent` — the existing `perception.v1` pattern with a
  bigger payload (verified: ShmRegion imposes NO `PodMessage` 4096 cap — only standard-layout +
  trivially-copyable + alignof≥8).
- **Native (`phyriager_grifo.cpp`):** `create_frame_region`, `frame_payload_ptr` (→ Java
  `DirectByteBuffer`), `commit_frame(seq,w,h,tick)`. Brain side: `open_frame_region`.
- **Java (`VoyagerBridge`):** JNI `createFrameRegion()`, `frameBuffer()` (the DirectByteBuffer),
  `commitFrame(seq,w,h)`.
- **Brain `FrameTap` (NEW `include/voyager/FrameTap.{hpp,cpp}`):** `open()`, `try_latest(FramePayload*
  out, FrameHeader* hdr)` → the freshest consistent frame for the analysis layer.
- **Schema-hash gate (D-8/D-12):** the header's `(w,h,channels)` validated against a baked hash on
  attach; a format mismatch hard-fails (honest, no silent tearing).
- **Instrumentation (D-11 — gates the Phyriad FR):** counters — frames published/read, **seqlock
  read-retries**, write-memcpy ns, read-memcpy ns, mod-tick→brain-read end-to-end latency.

### §5.3 — Analysis seam (brain)

A backend-swappable seam so the model is a decision, not a rewrite:
```cpp
// include/voyager/FrameAnalysis.hpp — captureless fn-pointer seam (dogma 9 style)
struct FrameAnalysis {
    void* ctx;
    bool (*analyze)(void* ctx, const FramePayload&, const FrameHeader&, SceneOut* out) noexcept;
};
```
Three candidate backends (the model decision — DEFERRED, gated by §5.4):
- **(A) Planner-that-sees (VLM):** the brain base64-encodes the frame into the `/api/chat` call to
  a vision-language model (`VoyagerOllamaClient` gains an `images[]` field); the VLM sees + reasons
  + tool-calls. One model. Mirrors how a human plays.
- **(B) Separate VLM → scene digest:** a vision satellite reads `frame.v1` → a structured digest
  ("tree trunk center-left ~3, water lower-right") woven into the text planner's observation.
- **(C) Pixel-grid → cortex:** downsample the frame to per-cell features (dominant colour/edge/luma)
  feeding the FR-4 `PheromoneChannel` affordance grid — cheap, real-time, but heuristic (weak at
  log-vs-dirt). The honest-but-dumb fast option.
The seam lets us ship (A) and bench (B)/(C) without touching the pipeline.

> **As-built / live finding (2026-05-31): backend (A) is NOT viable with `qwen2.5vl:7b`.** The probe
> matrix on the live model (1080 Ti) is decisive: image-only chat = OK (it describes a real Minecraft
> frame accurately at 256² — "dense forest, water centre, blue sky"); **tools-only = HTTP 400; tools+image
> = HTTP 400.** Ollama's qwen2.5-vl has **no tool-calling support at all** — so a single VLM cannot both
> see AND tool-call. (The brain's `HTTP call failed ×42` was this 400, not the large body / not a timeout —
> `kDefaultTimeoutSeconds=300`.) **→ PIVOT to backend (B):** a VLM-describe step (vision, NO tools) produces
> a text scene-digest that is injected into the TEXT planner's observation; the text planner (`qwen3:8b`,
> reliable tool-calls, validated 33/33) reasons over {honest geometric perception + the VLM digest + goal}
> and tool-calls. (B) also sidesteps the large-body HTTP path — the text planner's request stays small text,
> not a 280 KB image. The 5c encode + FrameTap are REUSED; the wiring changes (a separate VLM call →
> digest-into-observation, not images-into-the-planner-request). Backend (A) is re-enabled only if a
> vision+tools model lands in Ollama.

### §5.4 — Compute placement (§13 — the cross-cutting gate)

Measured 2026-05-30: **the 4090 is MC-saturated** (`qwen3:14b` timed out at 120 s); the 8b text
planner runs healthily on the **free 1080 Ti**. So a VLM needs a home — MEASURED, not assumed, with
the exact probe used for the text models:
- **(a)** a VLM (e.g. `qwen2.5-vl:7b`) **on the 1080 Ti** — does it fit 11 GB *alongside or instead
  of* the planner, at acceptable latency?
- **(b)** **FPS-cap Minecraft** (vsync/60) to free 4090 headroom → VLM on the 4090.
Plus: the capture's GL blit+readback runs on the 4090 (where MC renders) — instrument its FPS impact
(the async PBO should make it negligible; verify). This §13 measurement gates slice 5c.

### §5.5 — The candidate Phyriad FR (measurement-gated graduation)

`ipc::ShmRegion` covers the transport. The OPEN question slice 5a measures: does the seqlock's
**large-payload double-memcpy + retry** bottleneck at the res/rate we land on? At 256²×3 @ 10 Hz it
is ~2 MB/s with a ~20 µs read window per 100 ms — trivial. If we push to high-res/high-rate and the
instrumentation shows retries thrashing or the double-copy dominating, THEN a Phyriad FR is justified
**with numbers**:

> **Candidate Phyriad FR (NOT yet filed):** a **bulk/media latest-value SHM channel** — double/
> triple-buffered (pointer-flip): the writer fills back-buffer B while readers read a stable
> front-buffer A, then flips. **Zero reader-copy, zero seqlock retry** on large payloads. Phyriad-Q1:
> any consumer moving large latest-value data cross-process (frames now; the audit's deferred
> "large-fact transport"; future tensors/embeddings). Home: `framework/ipc/` beside `ShmRegion`.
> **Surfaced to the operator only when 5a's data shows ShmRegion is insufficient.**

### §5.6 — Slices (each green + reviewed)

- **5a — Transport plumbing (+ instrumentation).** `frame.v1` ShmRegion + native/JNI + brain FrameTap,
  fed by a SYNTHETIC frame (a test pattern from the mod) so the model/GL is out of scope. Validate:
  frames arrive in the brain (dump to `.ppm`, eyeball); the seqlock counters → **decide the Phyriad
  media-channel FR**.
- **5b — In-engine capture.** The GL hook + FBO downsample + PBO readback → real frames into
  `frame.v1`. Validate: the dumped frames are the actual game view (correct, downsampled, oriented);
  GL readback FPS impact instrumented.
- **5c — Analysis backend.** First the §5.4 VLM-latency probe (pick the GPU + backend A/B/C); then
  wire the chosen backend into the `FrameAnalysis` seam. Validate: the analysis correctly perceives
  the scene (the VLM names what's on screen / the cortex grid lights the right cells).
- **5d — Integration + root-fix validation.** Wire sight into decisions (planner sees / cortex from
  pixels). Validate the ROOT bugs: chop-precision (aim at the seen log → logs rise → VERIFIER Success)
  and water-avoidance both measurably improve vs the FR-4-only baseline.

### §5.7 — Migration / contract change

- `ShmChannels.hpp` — add `namespace frame` + `FrameHeader`/`FramePayload`.
- `F:/phyriager`: `phyriager_grifo.cpp` (+frame region + DirectByteBuffer), `VoyagerBridge.java`
  (+JNI), a client capture class/mixin (`FrameCapture`), `Voyager.java`/`PhyriagerClient.java` wiring.
- Brain: NEW `FrameTap.{hpp,cpp}` + `FrameAnalysis.hpp`; `ShmDataTap`/`phyriager_brain.cpp` wire the
  seam; `VoyagerOllamaClient` gains `images[]` for backend (A); `CMakeLists.txt`; `INVENTORY.md`.
- **Contract change ⇒ coordinated restart:** rebuild the native dll + relaunch runClient + rebuild the
  brain. Batch the whole `frame.v1` addition into one restart.

### §5.8 — Estimation

Multi-slice, ~3–4 focused sessions: 5a ~1 (transport+instrument), 5b ~1 (GL capture), 5c ~1 (probe +
backend), 5d ~0.5 (wire + validate). Reuses ShmRegion + the FR-4 cortex + Ollama; the genuinely new
code is the GL capture path + the frame POD + the analysis seam.

### §5.9 — Adaptive perception modes (task-driven acuity) — the FR-5 ↔ FR-3 bridge

There is no single "right" resolution/rate — the TASK picks it (operator insight 2026-05-31), exactly
like human vision (fast low-acuity peripheral scan for "where" vs slow high-acuity foveal fixation for
"what"). Two modes, each measured per the VLM (§5.4, D-11):
- **SCOUT** (explore / navigate): continuous motion tracking is the FAST geometric stream (fan/cortex,
  20 Hz, NO model); the VLM does only OCCASIONAL LOW-res semantic gist ("forest @ F"). Cheap.
- **INSPECT** (craft, read inventory, rare detailed steps): the VLM does HIGH-res, low-rate, on-demand
  reads — optionally a CROP of just the inventory/crafting region (sharper per pixel). Latency fine
  (rare + static scene; the operator's economic key: pay for high-res only when rare + justified).

**The active routine sets the mode (top-down attention) — the FR-5 ↔ FR-3 bridge.** Choosing WHAT to do
(the routine the brain selects from the `catalog`, principle 8) chooses HOW to see. A need-driven
coupling: the LLM's real-time task drives the substrate's perception — the autonomy north-star pattern
(substrate auto-expansion from real-time need) in miniature.

Implementation (D-11: measure, start simple):
- **(a) v1 — brain-side adapt:** the mod captures one decent resolution; the BRAIN downscales/crops the
  frame per the mode (mode from the goal/gather state at first; from the active routine once FR-3 lands)
  before `encode_frame_b64_png`. Simple; fixed capture cost.
- **(b) max-perf — mod-commanded capture:** the brain emits a vision-mode on the command channel; the mod
  adapts its capture (low-res cheap in SCOUT, high-res only in INSPECT, crop). No continuous high-res cost.
  A control-channel field — adopt if (a)'s fixed-capture cost bites FPS.

Honesty: task-adaptive acuity is MORE human-like, not less honest (a human's acuity is task-driven too).
**Slice 5e is built on the live-validated 5c VLM base** — do NOT refine an unvalidated base; start with (a),
mode from the goal, with the real res×latency-per-mode numbers from the §5.4 probe.

---

## §6 — FR-PHYRIAGER-3: Routine library (brain agency via the `catalog`)

The agency facet of `PHYRIAGER_CANON.md` composition principle 8: **no behavior runs un-analyzed
or un-announced.** Today's competent behaviors are scattered, hardcoded, and AUTONOMOUS — they
pre-empt or override the LLM (the brain does not choose them). This FR consolidates them into
named **Routines** the BRAIN selects from Phyriad's `catalog` at will, each narrating what it does.

### §6.0 — Dogma checklist
- [ ] **D-12 reuse the substrate** — routines register in the existing `catalog` (`ToolRegistry` +
  `ToolDescriptor` + captureless `DispatchFn`) the agent already uses; NO new dispatch machinery,
  NO Phyriad modification.
- [ ] **D-2 / D-4 / D-7** — each Routine is a fixed-capacity `noexcept` FSM, zero-alloc per tick.
- [ ] **D-13 + principle 8** — agency (the brain selects) + transparency (every routine narrates).

### §6.1 — The mechanism (verified against the live `catalog` API)

`catalog::ToolDescriptor` (376 B POD) holds `name[64]`, `capability_tag`, `side_effects`,
`dispatch_fn` (`bool(*)(void* ctx, const char* args_json, char* out, size_t cap) noexcept`),
`docstring[256]`. The brain already registers its 8 action tools via `register_voyager_action_tools`.
**Routines register the same way:**
- A routine is a `ToolDescriptor` under the EXISTING `CapabilityTag::GAME_ACTION` (a routine *is* a
  game-command-issuing capability, just composite). **No Phyriad change** — the fixed `CapabilityTag`
  enum cannot gain `GAME_ROUTINE` from a consumer (Phyriager→Phyriad never modifies); reusing
  `GAME_ACTION` is correct (D-12). *(An extensible/consumer-defined `CapabilityTag` is a noted FUTURE
  Phyriad DX candidate — surfaced only if ≥2 consumers need custom roles. Not now.)*
- The LLM sees routines in its tool list (`chop_tree`, `dig_out`, `craft_at_table`, `explore`,
  `collect_drops`, …) and **selects by name** — a tool-call. This IS "the brain uses routines at
  will" (principle 8a).
- The routine's `dispatch_fn` does NOT execute per-step — it **sets the active routine + params** on
  the `AgentBlackboard` (low-frequency selection). A `RoutineSelector` (sibling of `reflex_tick`/
  `verify_tick`) runs the active routine's FSM each brain tick, emitting the next command (no LLM per
  step — the motor reliability the hardcoded heuristics provided, but now brain-chosen).

### §6.2 — The `Routine` abstraction (NEW `include/voyager/Routine.hpp`)

```cpp
enum class RoutineId : std::uint8_t { None=0, ChopTree, MineResource, CollectDrops,
                                      CraftAtTable, Explore, DigOut, Eat, Flee, Shelter };
struct RoutineState {            // POD, on the blackboard — one active routine at a time (D-4)
    RoutineId id = RoutineId::None;
    std::uint8_t phase = 0;      // FSM phase
    float tx=0, tz=0;            // parameters (target)
    std::uint16_t param = 0;     // recipe / block-cat / etc.
};
// Run the active routine one tick → next command. noexcept, zero-alloc. Narrates (principle 8b).
void routine_tick(const shm::RawPerception&, AgentBlackboard&, RoutineState&, ShmBrainCtx*) noexcept;
```
Each routine is a tiny FSM (`enter → tick* → done`) built on **motor primitives** (`jump_block`,
`pillar_up`, `bridge`, `step_up_down`, `swim_up`) — the reusable foundation.

### §6.3 — Consolidation map (the scattered hardcoded behaviors → routines)

| Today (hardcoded, autonomous in `emit_action`/reflex) | → Routine (brain-selected, narrated) |
|---|---|
| gather pre-empt: walk-to-resource + chop (`ShmDataTap` 274) | `chop_tree` / `mine_resource` |
| drop-collect (`ShmDataTap` 222) | `collect_drops` |
| explore leg (cortex/fan waypoint, 305) | `explore` |
| craft recipe-pick (`kActionCraft`, 392) | `craft_at_table` (the honest place→approach→craft) |
| reflex dig-out (`ReflexHolon`) | `dig_out` — **demoted**: a routine the brain may invoke, OR the reflex's involuntary last resort (the ONE exception to agency, and it announces) |
| — (new) | `eat` / `flee` / `shelter` |

The Reflex stays the only involuntary layer (survival); everything else becomes brain-selectable.

### §6.4 — Transparency (principle 8b) — slice 1, in flight

Every routine sets `RawCommand.say` to WHAT it does + WHY. The currently-silent infrastructure
(goal-ladder transitions, cortex routing decisions, verifier verdicts) starts announcing. **This is
the first shippable slice** (it needs no Vista-2) and is being implemented in parallel as the
"narration pass" (brain-side). The routine narrations layer on top of it.

### §6.5 — Pattern miner (emergent muscle memory, §13-b — later slice)

A fixed-size action-history ring records a compact motif/tick; an n-gram detector finds recurring
sub-sequences; a recurring un-named sequence becomes an **unnamed candidate routine** (motif + count)
in a fixed candidate table (D-4); at checkpoints, candidates over threshold are surfaced for naming +
promotion to a first-class (catalog-registered) routine — muscle memory forming from repetition.

### §6.6 — Slices + the Vista-2 dependency

- **6a — Narration pass (NOW):** principle 8b transparency (the parallel brain-side Sonnet).
- **6b — Routine layer + selector + catalog registration:** consolidate the working behaviors into
  `Routine` FSMs, register them in the `catalog`, wire the `RoutineSelector`. The brain selects; the
  routine runs fluidly.
- **6c — Motor primitives** (`jump_block`/`pillar_up`/`bridge`).
- **6d — Pattern miner.**
> **Vista-2 dependency:** the routine *machinery* (6b/6c) is vision-independent and authorable now.
> But the SELECTION QUALITY (the brain choosing the right routine at the right moment) matures once
> the brain can SEE (FR-5) — a blind planner picks routines as poorly as it picks motor actions today.
> So 6b lands its best after Vista-2; the machinery can be built in parallel.

### §6.7 — The Phyriad-FR question (answered)

**No Phyriad FR.** Routines reuse the `catalog` (`GAME_ACTION`); the dispatch substrate already
exists. The fixed `CapabilityTag` enum is the only friction — reused, not modified. An
extensible-`CapabilityTag` Phyriad DX FR is a measured-future candidate (≥2 consumers needing custom
roles), surfaced to the operator only then.

### §6.8 — Estimation

6a ~0.5 (narration). 6b ~1.5 (Routine + selector + catalog reg + consolidate 4-5 behaviors).
6c ~1 (primitives). 6d ~1 (miner). Reuses the catalog + the blackboard + the reflex pattern.
