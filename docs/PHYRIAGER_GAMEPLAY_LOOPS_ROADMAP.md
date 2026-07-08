# PHYRIAGER — Minecraft gameplay-loop analysis + master-plan roadmap

**Purpose.** The north star is an agent that **sustains itself indefinitely** on HARD with the
human out of the loop — not one that completes a one-shot tech tree. That means every capability
must be a **re-triggering loop** (keep food, keep gear, keep armour, keep a base), not a goal that
finishes once. This doc maps ALL of Minecraft's playable loops, audits honestly what Phyriager
covers today, and proposes the master plans (a prioritised roadmap) to close the gaps.

---

## §1 — The full map of Minecraft's playable loops

| # | Loop | Core mechanics |
|---|---|---|
| A | **Vital sustenance** | eat, health-regen (needs full hunger), air/drowning, fire/lava, night defence |
| B | **Food economy** | hunt passive mobs → raw meat; **cook** (furnace/smoker); **agriculture** (hoe→till→plant→grow→harvest→replant: wheat→bread, carrot/potato/beetroot); **husbandry** (breed→grow→kill: sustainable meat + leather/wool/feathers); fishing; foraging (berries/apples/mushrooms) |
| C | **Equipment economy** | tools (wood→stone→iron→diamond→netherite); **durability → repair/replace before break**; weapons (sword/axe/bow+arrows/shield); **armour** (leather→iron→diamond; wear, replace) |
| D | **Mining & geology** | surface gather, tool-gated mine, **descent to ore layers** (branch/staircase to y≈-59 for diamond), cave safety (light/lava/mob), ore identity (coal/iron/copper/gold/redstone/lapis/diamond/emerald) |
| E | **Processing & infrastructure** | crafting table, furnace (smelt/cook), **chests/barrels** (storage), anvil/grindstone/smithing, **enchanting table + bookshelves**, brewing stand, smoker/blast-furnace |
| F | **Base & territory** | establish a HOME (infra cluster: table+furnace+chests+bed), **lighting** (torches → no spawns), walls/defence, return-to-base, storage org |
| G | **Progression & power** | **XP** (mine/smelt/kill/breed) → **enchant** (efficiency/fortune/protection/sharpness/unbreaking/**mending**) + **anvil repair**; brewing/potions |
| H | **Exploration & structures** | biomes, villages (trade), mineshafts/temples/strongholds (loot), Nether (blaze/wart/debris), End (dragon/elytra) |
| I | **Trading economy** | villager emerald trades (parallel route to gear/food/enchants) |
| J | **Inventory management** | finite slots → **offload to chests**, item priority (keep tools/food, drop junk), hotbar discipline |
| K | **Automation/redstone** | crop/mob farms, contraptions (far / optional) |

---

## §2 — Honest current coverage (2026-06-02)

| Status | Loops |
|---|---|
| ✅ Have | A vital sustenance (Vitals/Combat/Shelter — **integrated, pending live-tune**); D partial (gather/mine + localmap + landmark veins + `resource_depth` knowledge); E partial (table/furnace/**smelt+cook seam landed**); F partial (night→bed recall) |
| 🟡 Partial / modelled-not-executable | B hunting (MOB_DROP modelled in WorldGraph **but no executable primitive** — can't kill-for-food); G XP (`vitals.xp_level` perceived, unused) |
| ❌ Gap (nothing) | **B agriculture, husbandry, cooking-as-a-loop, fishing**; **C durability/repair, armour, tiers above stone, bow**; **E chests, anvil, enchanting, brewing**; **F base concept, lighting**; **G enchanting/anvil/potions**; **H structures/Nether/End**; **I trading**; **J inventory offload** |

**The executable repertoire today** = `Gather / Mine / Smelt / Craft` (+ the reactive survival
arbiter eat/fight/flee/shelter). Everything in §1 B–K beyond that is unbuilt.

**Assets we already have for the roadmap:** the WorldGraph is a *graph* (extensible to any goal);
the data extractors (`recipes`, `block/item tables`, `block/entity drops`, `resource_depth`,
`advancements`) — the **advancement tree is Minecraft's own loop checklist** and can seed goals
(Husbandry, Balanced Diet, Stone Age, Acquire Hardware, Enchanter…).

---

## §3 — Cross-cutting substrate strategy (efficiency + honesty)

1. **One generalised `INTERACT` verb covers most new actions, NO new contract field.** Till / plant
   / harvest / breed-feed / open-chest / use-anvil / use-enchant-table are all *look at a target +
   hold the right item + `use`* — exactly how a player does it. The existing `use` + `hold_slot` +
   precise `yaw/pitch` aiming (over the localmap + block_id + entities) already expresses them. So
   most loops are **brain logic + target perception, not ABI breaks**.
2. **Batch the unavoidable perception additions into ONE bump, not one-per-loop.** Honest gaps the
   agent genuinely needs to *perceive*: full-gear **durability[]** (not just held), **crop maturity**
   (growth age), **animal state** (baby/breedable), opened-**chest contents**, furnace progress.
   These are additive `RawPerception`/`RawVitals` fields — collect them into a single coordinated
   contract bump (one relaunch) instead of breaking the ABI per master plan.
3. **Honesty (operator-vetoed) holds everywhere:** act through real inputs at real targets; perceive
   only HUD + seen/heard + opened containers. No teleport-craft, no through-wall chest reading, no
   conjured items. Every loop below inherits this.

---

## §4 — Proposed master plans (the roadmap)

### MP-0 — Maintenance-Goal Architecture  ·  **FOUNDATION, build first**
The spine that turns every loop into a re-triggering need. A **standing maintenance-goal table** on
top of the WorldGraph: each goal = {predicate over perception, target, priority} that re-fires when
it lapses. Seeds: keep a working pickaxe/sword (missing **or durability low**), keep food-stock ≥ N,
keep armour, process raw stock. Replaces the fixed `goal_milestones[]` scan; the WorldGraph/Recipe-
Planner stay the "how", this is the "what to keep". *Substrate:* brain-only (uses existing
perception incl. `held_durability`; full-durability awareness arrives with the §3.2 bump). *Enables
all others.*

### MP-1 — Food Economy  ·  **#1 sustenance loop**
Indefinite play is impossible without renewable food. Three acquisition routes feeding one
food-stock maintenance goal (MP-0): **(a) Hunt** — a `KillForDrop` executable primitive (the
modelled MOB_DROP made real: approach a seen `ent::PASSIVE`, kill, collect) → **cook** (reuse the
smelt/cook seam). **(b) Agriculture** — till/plant/grow/harvest/replant (needs hoe + crop maturity
perception §3.2). **(c) Husbandry** — breed (feed two adults) → sustainable meat **+ leather (→ MP-2
armour)**. *Substrate:* INTERACT verb (§3.1) + crop-maturity/animal-state perception (§3.2).

### MP-2 — Equipment Economy  ·  **#2 sustenance loop (your repair/armour example)**
Gear wears out; a sustaining agent must replace/repair it. **Durability-aware maintenance** (MP-0
predicate on durability → re-craft a replacement before it breaks), **armour** (leather from MP-1 →
iron from smelt → wear → replace), **tier-up** (iron→diamond as MP-4 supplies), and basic **repair**
(craft-new now; anvil/grindstone in MP-5). *Substrate:* §3.2 durability[]; actions are Craft (have)
+ equip (INTERACT/auto). *Closes the "broken armour → craft new" loop you named.*

### MP-3 — Base, Storage & Inventory  ·  **enabler for sustained ops (your chests example)**
A 16-slot inventory can't sustain indefinite play. **Chests** (place, deposit excess, withdraw on
demand) → unbounded storage; a **home base** concept (extend the placebook to a base site = the
infra cluster table+furnace+chests+bed); **lighting** (place torches → suppress spawns); a
**return-to-base** loop (offload, restock, sleep). Also inventory policy (keep tools/food, dump
junk). *Substrate:* place-block + INTERACT-open-chest (§3.1) + chest-contents perception (§3.2);
placebook extension (have the base for it).

### MP-4 — Mining & Resource Descent  ·  **feeds MP-2/MP-5**
Make mining a *deliberate* loop, not wandering: **descend to ore layers** (staircase/branch-mine to
the depth `resource_depth` already knows — diamond ≈ y-59), cave safety (light/lava/mob via existing
nav+recovery+Combat), and the **mine → smelt → stock** pipeline (ties to MP-0). *Substrate:* mostly
brain logic over existing mine/nav/localmap + the depth data.

### MP-5 — XP, Enchanting & Repair  ·  **power loop + closes the durability loop (your enchanting example)**
The mid-game accelerator. **XP** (already perceived) from mining/smelting/kills → **enchanting
table** (+ lapis + bookshelves) → enchanted gear; **anvil** (repair + combine + the crucial
**Mending** enchant, which makes gear self-repair from XP → *permanently closes MP-2's durability
loop*); grindstone; later brewing/potions. *Substrate:* INTERACT at table/anvil (§3.1) + the
enchant/XP cost data (a new extractor, like recipes/fuels).

### MP-6 — Exploration & Structures  ·  **late / optional for sustenance**
Biome-directed exploration, structure loot (villages→trade, mineshafts/temples), then the big arcs
(Nether → End). High value for *progression*, low for *sustenance* — schedule after MP-0..3 make the
agent self-sustaining. *Substrate:* exploration (have) + structure recognition (new perception) +
dimension handling (large).

---

## §5 — Recommended sequence

```
MP-0 (spine) ─┬─> MP-1 Food ─────┐
              ├─> MP-3 Base/Chests┤ (parallelisable — different files/modules, the survival pattern)
              └─> MP-2 Equipment ─┘   then MP-4 Mining ─> MP-5 XP/Enchant ─> MP-6 Exploration
```
- **MP-0 first** — it is the framework MP-1/2/3 all register goals in; pin it as a master plan, then
  fan the loops out to parallel Opus (the pinned-spine pattern worked cleanly for survival).
- **MP-1 + MP-3 + MP-2** next, in parallel (food / storage / gear — the three legs of "don't run
  out"). Batch their perception needs (§3.2) into ONE contract bump + relaunch.
- **MP-4 → MP-5 → MP-6** after the agent is self-sustaining.

Each MP, when scheduled, gets its own full master-plan doc + per-Opus handoffs (pinned seams,
honesty gates, validation) in the style of `PHYRIAGER_SURVIVAL_MASTER_PLAN.md`.
