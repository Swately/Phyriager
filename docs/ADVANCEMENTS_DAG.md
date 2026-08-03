# ADVANCEMENTS_DAG — the mission curriculum (Java Edition 26.2)

**Status:** research deliverable (front 3 of `phyriager-vision-research`),
supervisor spot-checked. **Total: 126 advancements** [CONFIRMADO — double WebFetch
of minecraft.wiki + internal sum 16+23+9+47+31]. Tabs: Minecraft 16 · Nether 23 ·
The End 9 · Adventure 47 · Husbandry 31.

> **✔ VERSION CORRECTION RESOLVED (2026-08-02).** The mission target moved to
> **26.2** (`VISION.md` §8), which is the version this wiki-sourced table already
> describes — so the mismatch below is closed in the table's favour, and the
> Sulfur-Caves / Adventuring-Time delta is no longer a divergence risk but simply
> the target's content. **The single source of truth is unchanged (D-16): the JAR
> HARVEST of the running version (`advancements_full_<ver>.json`). That harvest
> MUST be re-run against the 26.2 jar** — the current `data/advancements_26.1.2.json`
> is stale and MUST NOT be used to plan the curriculum. This document remains the
> human-readable reference/classification; where they disagree, the harvest wins.
>
> *Historical record (P1 recon, 2026-07-08, first-hand): the running instance was
> **26.1.2** (mmc-pack.json + level.dat DataVersion 4790, verified) — NOT the 26.2
> this table describes. Kept as the dated record of why the warning existed.*

**Why this doc exists:** the advancements DAG is Phyriager's curriculum — the
game-designed progression ladder with a perfect oracle (the game emits each
advancement). Every advancement below is classified by the CAPABILITY CLASSES it
requires; the routine catalog's TODO list derives bottom-up from this table
(see RESEARCH_SYNTHESIS.md §1).

**Honest caveats:**
- The `parent` field is a display/tree relation, NOT a code lock — every trigger
  fires independently. Chokepoints are practical gameplay dependencies.
- 2026-era content (Sulfur Cube, Dried Ghast, Spear, Heart Transplanter…) is past
  the researcher model's knowledge cutoff: confirmed as wiki text only, mechanics
  NOT verified in-game against the running 26.x instance yet.
- The literal member lists (54 biomes, ~41 hostile mobs, ~40 foods, 11 cats,
  9 wolves, ~26 breedables) were NOT harvested yet — the brain needs them as
  programmatic checklists; pending follow-up.
- Speedrun's active "All Advancements" category (glitchless runs ~51 min–15 h)
  is the existence proof that the full set is solo-survival completable; NO
  advancement is confirmed impossible without cheats.

The full classified table follows (researcher output, verbatim).

---
## Version and totals

- **Game version this list corresponds to:** Java Edition **26.2** (current stable as of 2026-07-08 per live search of minecraft.net/minecraft.wiki). Lineage: 26.1 "Tiny Takeover" (released 2026-03-24) → 26.1.1 hotfix (2026-04-01) → 26.1.2 hotfix (2026-04-09) → 26.2. Note Mojang has moved to year.release version numbering by this point (no more "1.21.x"); this is outside my pre-2026 training knowledge, so it is asserted from live search/fetch, not memory. [minecraft.wiki/w/Advancement, minecraft.net articles for 26.1/26.1.2/26.2]
- **Total advancements: 126** — Minecraft 16, Nether 23, The End 9, Adventure 47, Husbandry 31. Source states this verbatim; I independently recounted every row name in each tab and matched exactly (16/23/9/47/31). [https://minecraft.wiki/w/Advancement]
- Two version-history notes surfaced during extraction: **1.21.6** (dev 25w15a) introduced "Stay Hydrated!" and "Heart Transplanter"; **1.21.11**-line (dev 25w45a) introduced "Mob Kabob"; **26.2** folded the new Sulfur Caves biome into the "Adventuring Time" biome checklist. These are recent/2025-2026 additions outside my training-cutoff knowledge — flagged low-confidence on exact mechanics, high-confidence on the wiki's textual description.

## Capability-class legend (used in the table's last column)

`NAV-S`=NAV-surface · `NAV-U`=NAV-underground · `NAV-N`=NAV-nether · `NAV-E`=NAV-end · `MINE` · `CRAFT` · `SMELT` · `CMB-M`=COMBAT-melee · `CMB-R`=COMBAT-ranged · `CMB-B(x)`=COMBAT-boss(x) · `BREW` · `ENCH`=ENCHANT · `TRADE` · `BREED` · `FARM` · `FISH` · `RIDE` · `EXP-B`=EXPLORE-biomes · `EXP-S`=EXPLORE-structures · `RS`=REDSTONE · `TIM`=TIMING-precise.

Capability tags are my own inference from each advancement's trigger text (not stated by the wiki as such) — assigned to reflect what a Phyriager-style capability router would need, not a wiki claim.

## MINECRAFT TAB (16) — root: "Minecraft" (have crafting table)

| # | Advancement | Parent | Trigger requirement (verbatim/paraphrased from wiki) | Capability classes |
|---|---|---|---|---|
|1|Minecraft|—|Have a crafting table in inventory|CRAFT|
|2|Stone Age|Minecraft|Mine one of Cobblestone/Blackstone/Cobbled Deepslate|MINE, NAV-S|
|3|Getting an Upgrade|Stone Age|Have a stone pickaxe in inventory|CRAFT, MINE|
|4|Acquire Hardware|Getting an Upgrade|Have an iron ingot in inventory|SMELT, MINE|
|5|Suit Up|Acquire Hardware|Have any iron armor piece in inventory|CRAFT, SMELT|
|6|Hot Stuff|Acquire Hardware|Fill a bucket with lava|CRAFT, NAV-U/NAV-S|
|7|Isn't It Iron Pick|Acquire Hardware|Have an iron pickaxe in inventory|CRAFT|
|8|Not Today, Thank You|Suit Up|Block a projectile with a shield|CRAFT, CMB-R, TIM|
|9|Ice Bucket Challenge|Hot Stuff|Have an obsidian block in inventory|MINE, NAV-U|
|10|Diamonds!|Isn't It Iron Pick|Have a diamond in inventory|MINE, NAV-U|
|11|We Need to Go Deeper|Ice Bucket Challenge|Enter the Nether dimension|CRAFT, NAV-N|
|12|Cover Me with Diamonds|Diamonds!|Have a full set of diamond armor in inventory|MINE, CRAFT|
|13|Enchanter|Diamonds!|Enchant an item at an Enchanting Table|ENCH, CRAFT|
|14|Zombie Doctor|We Need to Go Deeper|Cure a Weakened Zombie Villager with a golden apple|BREW, TRADE|
|15|Eye Spy|We Need to Go Deeper|Enter a Stronghold (via Eye of Ender)|NAV-U, EXP-S, CRAFT|
|16|The End?|Eye Spy|Enter the End dimension|NAV-E, EXP-S|

## NETHER TAB (23) — root: "Nether" (enter Nether)

| # | Advancement | Parent | Trigger requirement | Capability classes |
|---|---|---|---|---|
|1|Nether|—|Enter the Nether dimension|NAV-N|
|2|Return to Sender|Nether|Kill a Ghast by deflecting its fireball|CMB-R, TIM, NAV-N|
|3|Those Were the Days|Nether|Enter a Bastion Remnant|NAV-N, EXP-S|
|4|Hidden in the Depths|Nether|Have Ancient Debris in inventory|MINE, NAV-N|
|5|Subspace Bubble|Nether|Travel 7000+ blocks in the Overworld via Nether shortcut|NAV-N, NAV-S|
|6|A Terrible Fortress|Nether|Enter a Nether Fortress|NAV-N, EXP-S|
|7|Who is Cutting Onions?|Nether|Have a Crying Obsidian block in inventory|MINE, TRADE|
|8|Oh Shiny|Nether|Distract an aggravated Piglin with a gold-related item|CRAFT, NAV-N|
|9|This Boat Has Legs|Nether|Ride a Strider steered by Warped Fungus on a Stick|RIDE, CRAFT, NAV-N|
|10|Uneasy Alliance|Return to Sender|Get kill credit on a Ghast while in the Overworld (lure it through a portal, then kill it)|CMB-M/CMB-R, NAV-N, NAV-S, TIM|
|11|War Pigs|Those Were the Days|Open a never-before-opened Bastion Remnant chest|NAV-N, EXP-S, CMB-M|
|12|Cover Me in Debris|Hidden in the Depths|Have a full set of Netherite armor|MINE, SMELT, CRAFT|
|13|Spooky Scary Skeleton|A Terrible Fortress|Have a Wither Skeleton skull in inventory|CMB-M, NAV-N, EXP-S|
|14|Into Fire|A Terrible Fortress|Have a Blaze Rod in inventory|CMB-M/CMB-R, NAV-N, EXP-S|
|15|Not Quite "Nine" Lives|Who is Cutting Onions?|Charge a Respawn Anchor to maximum|CRAFT, MINE, NAV-N|
|16|Feels Like Home|This Boat Has Legs|Ride a Strider 50+ blocks over lava in the Overworld|RIDE, NAV-S, CRAFT|
|17|Hot Tourist Destinations|This Boat Has Legs|Visit all 5 Nether biomes|EXP-B, NAV-N|
|18|Withering Heights|Spooky Scary Skeleton|Be within a ~100.9×100.9×103.5 cuboid when the Wither spawns|CMB-B(Wither), CRAFT, MINE|
|19|Local Brewery|Into Fire|Brew a Potion (pick up item from brewing stand's potion slot)|BREW, CRAFT|
|20|Bring Home the Beacon|Withering Heights|Be near a Beacon when it becomes powered|CRAFT, MINE, CMB-B(Wither)|
|21|A Furious Cocktail|Local Brewery|Have all 17 specified status effects simultaneously (see numbers section)|BREW, TIM, FARM|
|22|Beaconator|Bring Home the Beacon|Power a Beacon with a full 4-tier pyramid|MINE, CRAFT|
|23|How Did We Get Here?|A Furious Cocktail|Have all 34 specified status effects simultaneously (hidden advancement)|BREW, TIM, CMB-B(various), FARM|

## THE END TAB (9) — root: "The End" (enter End)

| # | Advancement | Parent | Trigger requirement | Capability classes |
|---|---|---|---|---|
|1|The End|—|Enter the End dimension|NAV-E|
|2|Free the End|The End|Kill the Ender Dragon|CMB-B(Ender Dragon), NAV-E|
|3|The Next Generation|Free the End|Have the Dragon Egg in inventory|NAV-E|
|4|Remote Getaway|Free the End|Enter an End Gateway|NAV-E, EXP-S|
|5|The End... Again...|Free the End|Be within a 192-block radius when the Ender Dragon is re-summoned via End Crystals|NAV-E, CRAFT, CMB-B(Ender Dragon)|
|6|You Need a Mint|Free the End|Have a Bottle o' Dragon's Breath in inventory|NAV-E, CMB-B(Ender Dragon), CRAFT|
|7|The City at the End of the Game|Remote Getaway|Enter an End City|NAV-E, EXP-S|
|8|Sky's the Limit|The City at the End of the Game|Have a pair of Elytra in inventory|NAV-E, EXP-S, CMB-M|
|9|Great View From Up Here|The City at the End of the Game|Move 50+ blocks vertically while under Levitation from a Shulker attack (and survive)|NAV-E, CMB-R, TIM|

## ADVENTURE TAB (47) — root: "Adventure" (kill or be killed by a mob)

| # | Advancement | Parent | Trigger requirement | Capability classes |
|---|---|---|---|---|
|1|Adventure|—|Kill any mob, or be killed by any living entity|CMB-M/CMB-R, NAV-S|
|2|Heart Transplanter|Adventure|Place a Creaking Heart correctly aligned between two Pale Oak Logs|CRAFT, EXP-B (Pale Garden)|
|3|Voluntary Exile|Adventure|Kill a raid-captain-type mob wearing an Ominous Banner (hidden)|CMB-M/CMB-R, NAV-S, EXP-S|
|4|Country Lode, Take Me Home|Adventure|Use a Compass on a Lodestone|CRAFT, NAV-S|
|5|Is It a Bird?|Adventure|Look at a Parrot through a Spyglass|CRAFT, EXP-B (jungle)|
|6|Monster Hunter|Adventure|Kill one of ~41 specified hostile monster types|CMB-M/CMB-R|
|7|The Power of Books|Adventure|Read a Chiseled Bookshelf's signal with a Comparator|RS, CRAFT|
|8|What a Deal!|Adventure|Successfully trade with a Villager|TRADE|
|9|Crafting a New Look|Adventure|Craft a trimmed armor piece at a Smithing Table|CRAFT|
|10|Sticky Situation|Adventure|Break a fall by landing on a Honey Block's vertical side|NAV-S, TIM|
|11|Ol' Betsy|Adventure|Shoot a Crossbow|CRAFT, CMB-R|
|12|Surge Protector|Adventure|Be within 30 blocks of a lightning strike that doesn't start a fire, protecting a Villager|CRAFT, NAV-S|
|13|Caves & Cliffs|Adventure|Free-fall from Y≥319 to Y≤-59 (>379 blocks) and survive|NAV-S, TIM|
|14|Respecting the Remnants|Adventure|Brush a Suspicious Sand/Gravel block to obtain a Pottery Sherd|CRAFT, EXP-S, MINE|
|15|Sneak 100|Adventure|Sneak within 8 blocks of a Sculk Sensor or 16 of a Warden without detection|NAV-U, CMB-B(Warden, evasion), TIM|
|16|Sweet Dreams|Adventure|Sleep in a bed to change respawn point|CRAFT, NAV-S|
|17|Hero of the Village|Voluntary Exile|Land ≥1 raid-mob kill and win the raid defending a village|CMB-M/CMB-R, NAV-S|
|18|Is It a Balloon?|Is It a Bird?|Look at a Ghast through a Spyglass|CRAFT, NAV-N|
|19|A Throwaway Joke|Monster Hunter|Hit a mob with a thrown Trident|CMB-R, CRAFT|
|20|It Spreads|Monster Hunter|Kill an XP-dropping mob near a Sculk Catalyst|CMB-M/CMB-R, NAV-U|
|21|Take Aim|Monster Hunter|Shoot a mob with an arrow/tipped arrow/spectral arrow|CMB-R, CRAFT|
|22|Monsters Hunted|Monster Hunter|Kill each of the ~41 specified hostile monster types|CMB-M/CMB-R, EXP-B, NAV-N/NAV-E|
|23|Postmortal|Monster Hunter|Survive fatal damage via a Totem of Undying|CRAFT (or TRADE for totem source), CMB survival|
|24|Mob Kabob|Monster Hunter|Hit five mobs (armor stands/mannequins count) in one Spear charge attack|CMB-M, CRAFT (Spear — new weapon type, low-confidence mechanics)|
|25|Hired Help|What a Deal!|Summon an Iron Golem to help defend a village|CRAFT|
|26|Star Trader|What a Deal!|Trade with a Villager/Wandering Trader while above Y318|TRADE, NAV-S|
|27|Smithing with Style|Crafting a New Look|Apply all 8 Smithing Templates (Spire, Snout, Rib, Ward, Silence, Vex, Tide, Wayfinder) at least once each|CRAFT, EXP-S, MINE|
|28|Two Birds, One Arrow|Ol' Betsy|Kill 2 Phantoms with one Piercing crossbow bolt|CMB-R, TIM|
|29|Who's the Pillager Now?|Ol' Betsy|Kill a Pillager with a crossbow shot|CMB-R|
|30|Arbalistic|Ol' Betsy|Kill 5 unique mobs with one crossbow shot (hidden; armor stands/mannequins count)|CMB-R, TIM|
|31|Careful Restoration|Respecting the Remnants|Craft a Decorated Pot from 4 Pottery Sherds|CRAFT, EXP-S|
|32|Adventuring Time|Sweet Dreams|Visit all 54 Overworld biomes|EXP-B, NAV-S, NAV-U|
|33|Sound of Music|Sweet Dreams|Play a Music Disc on a Jukebox inside a Meadow biome|CRAFT, EXP-B|
|34|Light as a Rabbit|Sweet Dreams|Walk on Powder Snow while wearing Leather Boots without sinking|CRAFT, EXP-B (mountains)|
|35|Is It a Plane?|Is It a Balloon?|Look at the Ender Dragon through a Spyglass|CRAFT, NAV-E|
|36|Very Very Frightening|A Throwaway Joke|Strike a Villager with lightning via a Channeling Trident|CMB-R, ENCH, CRAFT, TIM|
|37|Sniper Duel|Take Aim|Kill a Skeleton from ≥50 blocks horizontal distance via projectile|CMB-R, TIM|
|38|Bullseye|Take Aim|Hit a Target block's bullseye from ≥30 blocks horizontal distance|CMB-R, RS, TIM|
|39|Isn't It Scute?|Adventure|Obtain Armadillo Scutes using a Brush|CRAFT, EXP-B (savanna)|
|40|Minecraft: Trial(s) Edition|Adventure|Step foot in a Trial Chamber|NAV-U, EXP-S|
|41|Crafters Crafting Crafters|Adventure|Be near a Crafter block when it crafts another Crafter|RS, CRAFT|
|42|Lighten Up|Minecraft: Trial(s) Edition|Use an axe on a lit, partially-oxidized Copper Bulb|CRAFT, RS|
|43|Who Needs Rockets?|Minecraft: Trial(s) Edition|Use a Wind Charge to launch yourself 8+ blocks upward|CRAFT, TIM|
|44|Under Lock and Key|Minecraft: Trial(s) Edition|Unlock a Vault with a Trial Key|NAV-U, EXP-S|
|45|Revaulting|Under Lock and Key|Unlock an Ominous Vault with an Ominous Trial Key|NAV-U, EXP-S, CMB-M/CMB-R|
|46|Blowback|Minecraft: Trial(s) Edition|Kill a Breeze by deflecting its own Wind Charge back at it|CMB-R, TIM|
|47|Over-Overkill|Minecraft: Trial(s) Edition|Deal ≥50 hearts (100 HP) damage in a single Mace smash attack|CMB-M, CRAFT, NAV-S (fall height), TIM|

## HUSBANDRY TAB (31) — root: "Husbandry" (consume anything consumable except cake)

| # | Advancement | Parent | Trigger requirement | Capability classes |
|---|---|---|---|---|
|1|Husbandry|—|Consume anything consumable (except cake)|FARM|
|2|Stay Hydrated!|Husbandry|Place a Dried Ghast block into water|CRAFT (low-confidence, new mechanic)|
|3|Bee Our Guest|Husbandry|Use a Campfire + Glass Bottle to collect Honey from a Beehive without angering the bees|CRAFT, FARM, NAV-S|
|4|The Parrots and the Bats|Husbandry|Breed any of ~27 animal types|BREED|
|5|You've Got a Friend in Me|Husbandry|Have an Allay deliver items back to you (hidden)|CRAFT, EXP-S (Allay source), NAV-U|
|6|Whatever Floats Your Goat!|Husbandry|Get in a Boat while a Goat is also in it|RIDE, CRAFT|
|7|Best Friends Forever|Husbandry|Tame one of 11 tameable animal types|BREED|
|8|Glow and Behold!|Husbandry|Use a Glow Ink Sac on a Sign|CRAFT, MINE (glow squid/deep dark)|
|9|Fishy Business|Husbandry|Reel in a Fishing Rod with a fish attached|FISH|
|10|Total Beelocation|Husbandry|Break a Bee Nest/Beehive containing 3 bees using Silk Touch|MINE, ENCH, CRAFT|
|11|Bukkit Bukkit|Husbandry|Catch a Tadpole with a water bucket|CRAFT, NAV-S (swamp/frog biomes)|
|12|Uh Oh|Husbandry|Have a Sulfur Cube absorb a TNT block|CRAFT, EXP-B (Sulfur Caves — low-confidence, new 26.2 mechanic)|
|13|Smells Interesting|Husbandry|Obtain a Sniffer Egg (hidden)|EXP-B, NAV-U (ocean floor, dolphin-fed)|
|14|A Seedy Place|Husbandry|Plant one of 7 crop-seed types|FARM, CRAFT|
|15|Wax On|Bee Our Guest|Apply Honeycomb to a waxable Copper block|CRAFT, MINE|
|16|Two by Two|The Parrots and the Bats|Breed each of ~26 animal types|BREED, EXP-B|
|17|Birthday Song|You've Got a Friend in Me|Have an Allay drop a Cake at a Note Block (hidden)|CRAFT, RS|
|18|A Complete Catalogue|Best Friends Forever|Tame all 11 Cat variants|BREED, EXP-S (villages)|
|19|Tactical Fishing|Fishy Business|Catch a fish using a water bucket (no rod)|CRAFT|
|20|When the Squad Hops into Town|Bukkit Bukkit|Get each Frog variant on a Lead|CRAFT, NAV-S, EXP-B|
|21|Little Sniffs|Smells Interesting|Feed a Snifflet Torchflower Seeds (hidden)|BREED, FARM|
|22|A Balanced Diet|A Seedy Place|Eat each of ~40 specified food types|FARM, CMB (for meat), FISH|
|23|Serious Dedication|A Seedy Place|Have a Netherite Hoe in inventory|MINE, SMELT, CRAFT, NAV-N|
|24|Wax Off|Wax On|Scrape wax off a Copper block with an axe|CRAFT|
|25|The Cutest Predator|Tactical Fishing|Catch an Axolotl with a water bucket|NAV-U (lush caves), CRAFT|
|26|With Our Powers Combined!|When the Squad Hops into Town|Have all 3 Froglight types in inventory simultaneously|BREED (frogs eating magma cubes), NAV-N|
|27|Planting the Past|Little Sniffs|Plant a Torchflower Seed or Pitcher Pod|FARM|
|28|The Healing Power of Friendship!|The Cutest Predator|Receive a Regeneration assist from an Axolotl in combat|CMB-M, NAV-U (underwater fight)|
|29|Good as New|Best Friends Forever|Repair a damaged Wolf Armor to full durability using Armadillo Scutes|CRAFT, BREED|
|30|The Whole Pack|Best Friends Forever|Tame one of each of 9 Wolf variants|BREED, EXP-B|
|31|Shear Brilliance|Best Friends Forever|Remove Wolf Armor from a Wolf using Shears|CRAFT, BREED|

## The ~10 hardest advancements (community consensus + trigger-complexity analysis)

1. **How Did We Get Here?** (Nether, hidden) — 34 simultaneous status effects, several of which are mutually awkward to co-hold (e.g. Bad Omen *and* Hero of the Village at once requires stacking a second Bad Omen application after already winning a raid; Darkness needs a Warden or Sculk Shrieker nearby; Infested/Oozing/Weaving/Wind Charged are newer combat-sourced effects). Needs a purpose-built "ritual" rig (beacon + conduit + multiple splash potions + specific mobs nearby) executed within one overlapping time window. Near-universal #1 pick. [minecraft.wiki/w/How_Did_We_Get_Here%3F]
2. **Cover Me in Debris** (Nether) — full Netherite armor requires mining Ancient Debris (found only in a narrow Nether Y-band, blast-resistant, must be strip-mined or looted from Bastions), smelting to scrap, combining to ingots, then upgrading a full Diamond set at a Smithing Table. Pure grind/resource-rarity difficulty, called "very hard" in multiple guides. [search: astroworldmc guide]
3. **Adventuring Time** (Adventure) — visit all 54 Overworld biomes; several are rare/small-footprint (e.g. Sulfur Caves as of 26.2, Mushroom Fields, specific mountain/cave sub-biomes), turning it into a long exploration/seed-luck grind.
4. **Arbalistic** (Adventure, hidden) — kill 5 *unique* mobs with a single crossbow bolt; needs an engineered mob line-up (grinder/farm) since one Piercing IV bolt must pass through 5 different mob types.
5. **Two Birds, One Arrow** (Adventure) — kill 2 Phantoms with one Piercing arrow; requires either sleep-deprivation Phantom farming or luck to get two Phantoms in a line.
6. **Monsters Hunted** (Adventure) — kill every one of ~41 hostile mob types, several dimension- or structure-locked (Elder Guardian, Warden, Piglin Brute, Hoglin/Zoglin, Ravager, Wither, Ender Dragon), forcing a full 3-dimension combat tour.
7. **A Complete Catalogue** / **The Whole Pack** (Husbandry) — tame all 11 Cat variants / all 9 Wolf variants; both are biome-and-village-locked spawns, requiring wide, sometimes seed-dependent exploration.
8. **Sniper Duel** / **Bullseye** (Adventure) — precision long-range kills (≥50 blocks horizontal on a moving Skeleton; ≥30 blocks on a Target-block bullseye); typically solved with either elite aim or a redstone dispenser rig.
9. **Great View From Up Here** (The End) — deliberately take a Shulker's Levitation hit and ride it 50 blocks up, then land alive; risky because End Cities often sit over void, so fall-recovery (water bucket/slow-fall) must be pre-staged.
10. **Over-Overkill** (Adventure) — 100 damage in one Mace smash requires a very high fall (Density/Breach-enchanted Mace + Wind Charge/Heavy Core assist) landed precisely on a mob — a TIMING-precise, build-dependent trick.

Honorable mentions: **Withering Heights → Bring Home the Beacon → Beaconator** chain (kill the Wither, then build+power a full beacon pyramid — heavy resource + boss-fight combo), **Hot Tourist Destinations** (visit all 5 Nether biomes, moderate).

## DAG chokepoints (advancements gating the most descendants)

Caveat: the "parent" field is a **tree/display relationship** in Minecraft's advancement system (each advancement's own trigger fires independently) — treat this as "typical/practical gameplay dependency," not a code-enforced lock, since I could not directly confirm the enforcement mechanic in a fetched primary source (flagged in gaps).

By raw direct-children count in the extracted parent column:
- **Adventure** (tab root) — 18 direct children, and by extension gates all 46 other Adventure-tab advancements. Trivial to obtain itself (kill or be killed by any mob) so it's a structural, not difficulty, chokepoint.
- **Husbandry** (tab root) — 13 direct children, gates 30 further Husbandry advancements. Also nearly free (eat anything but cake).
- **Nether** (tab root) — 8 direct children, gates 22 further Nether advancements. Reached via "We Need to Go Deeper" from the Minecraft tab, so it's the real hinge between "Minecraft tab progression" and "everything Nether-related."
- **Monster Hunter** (Adventure) — 6 direct children (A Throwaway Joke, It Spreads, Take Aim, Monsters Hunted, Postmortal, Mob Kabob), 9 total descendants once Very Very Frightening/Sniper Duel/Bullseye are counted — the real hub for all ranged/melee-kill-flavor advancements.
- **Minecraft: Trial(s) Edition** (Adventure) — 5 direct children + Revaulting (6 descendants) — the single gate into all Trial Chamber content.
- **Free the End** (The End) — 4 direct children, gates the entire post-dragon End tab (6 of the remaining 7 End advancements) — meaningful because it requires beating the game's canonical final boss, unlike the tab-root chokepoints above which are nearly free.
- **Acquire Hardware / Isn't It Iron Pick** (Minecraft tab) — not the largest by raw child-count (3 direct children under Acquire Hardware), but structurally the single most important **resource-dependency** chokepoint in the whole 126-advancement graph: an iron pickaxe is the practical prerequisite for mining diamond, which gates Diamonds!/Cover Me with Diamonds/Enchanter, and obsidian access gates We Need to Go Deeper → the entire Nether tab (23) → Zombie Doctor/Eye Spy → The End? → the entire End tab (9). This is a *gameplay* chokepoint, distinct from the literal parent-DAG shape.

## Impossible / near-impossible in pure survival singleplayer without exploits

**None are confirmed impossible.** Mojang designs advancements to be solo-survival-completable, and speedrun.com runs a live, actively-attempted **"All Advancements"** leaderboard for Minecraft: Java Edition under no-cheats rules, with completed runs ranging from ~51 minutes (optimized/set-seed) to ~15 hours — direct evidence the full set (as of whatever version each run targets) is achievable alone. [https://www.speedrun.com/mc]

Advancements worth flagging as **near-impossible in practice / extreme outliers**, though not literally blocked:
- **How Did We Get Here?** — not blocked by game rules, but requires an elaborately staged, precisely-timed setup (potions + beacon + conduit + specific mob proximity) that most players never attempt; hardest by a wide margin.
- **Adventuring Time** — theoretically always achievable given an infinite world (every biome exists somewhere), but in a small/bounded world or an unlucky seed region it can require enormous exploration; not "impossible," just unbounded in time cost.
- **A Complete Catalogue / The Whole Pack** — some Cat/Wolf variants are geographically rare (specific villages / specific biomes), making completion a long seed-dependent search rather than a skill check.

## Sources

- https://minecraft.wiki/w/Advancement (main tables, totals, hidden-flag summary, version-history notes)
- https://minecraft.wiki/index.php?title=Advancement&action=raw (raw wikitext extraction — most detailed trigger text pulled from here)
- https://minecraft.wiki/w/How_Did_We_Get_Here%3F (34-effect list)
- https://minecraft.wiki/w/A_Furious_Cocktail (17-effect list)
- https://minecraft.wiki/w/Adventuring_Time (54-biome count)
- https://www.speedrun.com/mc (All Advancements category, solo-completion proof)
- https://www.minecraft.net/en-us/article/minecraft-java-edition-26-2, https://www.minecraft.net/en-us/article/minecraft-java-edition-26-1-2, https://minecraft.wiki/w/Java_Edition_26.1 (version confirmation)
- https://beebom.com/minecraft-advancements-list/, https://www.4netplayers.com/en/blog/minecraft/minecraft-hardest-achievements-guide/, https://guide.astroworldmc.com/advancement-cover-me-in-debris-full-netherite (secondary corroboration on "hardest" framing — not primary, used only for consensus-flavor, not for numbers)

