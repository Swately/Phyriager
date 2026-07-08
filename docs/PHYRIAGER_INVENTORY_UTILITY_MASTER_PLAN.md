# PHYRIAGER — INVENTORY / WORKSPACE ORGANIZATION MASTER PLAN: marginal item-utility

**Consumer-side capability (Phyriager), NOT a Phyriad FR.** The instinct to ORGANISE the workspace:
keep useful tools/items "at hand", and weigh possessions by a **dynamic, marginal** utility so the agent
stops hoarding, keeps a tidy hotbar, and discards the right junk first. Reuses the perception, the
WorldGraph (goal-relevance), and the hold-slot / place execution.

Companion: `PHYRIAGER_INVENTORY_UTILITY_IMPLEMENTATION_STRATEGIES.md`.

---

## §0 — The instinct (operator's insight)
A human doesn't treat all items equally: tools/weapon/food/torches stay **at hand** (the hotbar), and the
rest is weighed by **utility** — keep the future-useful (food, wool→bed, ores), and push the useless or
trivially-re-obtained (seeds, dirt, diorite) to the **bottom of the priority** so they are the FIRST
discarded when space is tight. Crucially the weighting is **DYNAMIC**: an item loses value the MORE you
hold (marginal utility) — copper is mined on sight but, being common, each extra unit is worth less; the
200th dirt is dead weight. This is a common, **measurable** mechanism: a per-item priority that depends on
the held quantity.

## §1 — The core: a marginal item-utility function (measurable)
```
utility(item) = role(item) × goal_relevance(item, goal) × marginal(qty_held, sufficiency(item))
```
- **role(item)** — category weight: tool/weapon/armour/food = high; torch/build-block = medium-high; raw
  material = medium; junk (seeds, leaf-litter) = low. (A small public-knowledge category table.)
- **goal_relevance(item, goal)** — is `item` in the current goal's prerequisite tree? The **WorldGraph
  already knows** (iron-pickaxe goal → raw_iron/coal boosted). Contextual.
- **marginal(qty, sufficiency)** — **the dynamic term**: ≈1 below the sufficiency threshold, decaying
  toward ~0 (dead weight) far above it. `sufficiency(item)` = "enough" per category (food ≈ 2 stacks,
  build-block ≈ 1–2 stacks, common ore ≈ small, junk ≈ tiny; goal-needed items ≈ the goal's count).

## §2 — The need BAND per item: `[min_keep … sufficiency]` (unifies what we have)
- **below min_keep** → ACQUIRE (exactly the existing maintenance `min_count` goals).
- **in band** → KEEP (neutral utility).
- **above sufficiency** → EXCESS → utility decays → discard-candidate + **stop acquiring**.
One band, three consumers — all driven by the same measurable utility, all dynamic with the held quantity.

## §3 — Three consumers of the ranking
1. **Hotbar curation (tools at hand):** the top-K *actionable* utilities (held pickaxe/sword/food/torch/
   the current build-block) belong in the hotbar (slots 0-8). The agent keeps them at hand by design —
   making the reactive `ensurePickaxeInHand` PROACTIVE + general (a worn-out tool slot never strands it).
2. **Discard order (load management):** when carrying capacity is tight, the **lowest-utility items past
   their sufficiency are dropped first** (dirt/diorite/excess-copper) — freeing space WITHOUT a chest.
   This is the load drive surfaced live ("inventory full → couldn't progress").
3. **Obtain self-limiting (the maturity step):** the obtain / mine-in-sight checks the target's utility —
   once SATIATED of a common (copper past sufficiency), it **stops prioritising mining more**. The agent
   goes from compulsive hoarder to **purposeful gatherer**: take what's needed, ignore the surplus.

## §4 — Why this is honest, born-in, measurable
- **Honest:** reads ONLY the perceived inventory; role/sufficiency are public-knowledge data; no omniscience.
- **Born-in:** goal-relevance is the WorldGraph (data); marginal utility is a pure function of the held
  count vs a per-category sufficiency — no hardcoded per-item rules.
- **Measurable + dynamic:** a concrete formula whose output moves with the real held quantity (more copper
  → lower copper utility → discard + stop mining it). Exactly the operator's "measurable priority".

## §5 — Pinned seams (implement against these)
```cpp
// CONSUMER (NEW, brain) — INV-A defines; INV-B consumes:
struct ItemUtility { std::uint16_t item_id; std::uint16_t qty; float utility; bool excess; bool hand_worthy; };
struct InvRanking  { ItemUtility items[shm::RawPerception::kMaxInv]; std::uint8_t n;
                     std::uint16_t hotbar_want[9]; std::uint8_t n_hotbar;   // desired hotbar item_ids (top-K)
                     std::uint16_t discard[8]; std::uint8_t n_discard;       // lowest-utility excess, drop-order
                     bool capacity_tight; };
// goal_item: the current goal (for goal_relevance via the WorldGraph). free_slots from the perception.
InvRanking rank_inventory(const shm::RawPerception& p, const WorldGraph& wg, std::uint16_t goal_item) noexcept;
float      item_sufficiency(std::uint16_t item_id, const ItemTable&) noexcept;   // per-category "enough"

// EXECUTION (mod, BUILD-C primitives): hotbar curation reuses the hold-slot swap (ensureHeldSlot);
// discard = drop the item (server inv.removeItem / Q-drop). Obtain self-limit = the brain gates mine-in
// -sight on utility. The load drive (capacity_tight → drop the lowest) joins the survival homeostat.
```

## §6 — Validation (honest, live) + dogmas
- **Live:** the agent keeps its pickaxe/food/torch in the hotbar; as it mines, copper/stone/dirt past
  sufficiency stop being grabbed (it walks past satiated commons) and, when slots run low, it DROPS the
  lowest-utility junk to make room — never a tool/food/ore-it-still-needs. No chest required to progress.
- **Unit:** utility decays with held quantity (copper×4 > copper×64 marginal); a goal-relevant item is
  boosted; the discard list is lowest-utility-excess first and never a hand-worthy/keep item; zero-alloc.
- **Dogmas:** D-2 zero-alloc (pure ranker), D-4 fixed-cap (kMaxInv), D-7 noexcept, D-8 POD, D-12 reuse
  (perception + WorldGraph + hold-slot), D-13 honesty (perceived inventory + public data only).
