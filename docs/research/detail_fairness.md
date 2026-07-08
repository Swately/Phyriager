## FRONT 4 research: perception fairness line for Phyriager

### 1. What information is genuinely on-screen for a vanilla player

**HUD (always rendered during normal survival gameplay), from the Minecraft Wiki's Heads-up display page:**

| Element | Visible detail | Gate |
|---|---|---|
| Health bar | Hearts, integer-granularity (0-20, half-heart increments) | Always |
| Hunger bar | Drumsticks, 0-20 | Always |
| Armor bar | Icon count above health when armor worn | Always (conditional on wearing armor) |
| XP bar + level | Bar fill fraction + integer level number | Always |
| Hotbar | 9 slots: item id, stack count, durability bar | Always |
| Held item | First-person render + name-flash on switch | Always |
| Off-hand slot | Item render | Always (conditional on offhand item) |
| Oxygen bubbles | Shown when air supply < 300 (i.e. underwater) | Conditional (submerged) |
| Effect icons | Top-right, icon + remaining-time text | Conditional (active effect) |
| Mount health/jump bar | When riding a horse-type mount | Conditional (mounted) |
| Boss bar (Wither/Dragon) | Top-center bar | Conditional — hard proximity/dimension gate, see §4 |
| Crosshair | Center-screen target reticle | Always |

Source: https://minecraft.wiki/w/Heads-up_display

**F3 debug screen** (toggle, no mod, any vanilla client) exposes, per https://minecraft.wiki/w/Debug_screen: exact XYZ (feet position), block coords, chunk coords + region file, facing direction (cardinal+axis), yaw/pitch, dimension id, section-relative coords, biome id, light levels (total/sky/block at feet), local difficulty, day count, heightmap values, FPS/TPS/memory/GPU perf stats, chunk/entity/particle render stats, noise-router terrain-gen params, and — critically — a **single-raycast target readout**: "Targeted Block: C B S" (coords/id/state, capped at 16 blocks away), "Targeted Fluid" (same format), "Targeted Entity: E" (identifier only, no health/position-beyond-the-obvious). There is no field enumerating all nearby entities or their positions — F3 itself enforces a raycast gate, not an omniscience gate.

**F3 legitimacy in competitive play:** speedrun.com's Minecraft: Java Edition forums treat F3 as allowed within the main RSG (Random Seed Glitchless) leaderboard category; not using it is rare and not a separate formal category. Source: https://www.speedrun.com/mc/forums/wkak0, https://www.speedrun.com/mc/forums/0fbbd.

**Vanilla subtitles (closed captions, accessibility feature):** covers mob sounds, block break/place, item/armor sounds, weather/ambience, event notices (raids), UI feedback. Off-screen sources get a coarse '<'/'>' left-right indicator (no exact bearing/distance). Text fades with distance and, since Minecraft 1.20.3, disappears entirely once the player is too far from the source. No line-of-sight requirement is documented (sound propagates through walls per vanilla audio model), but range and fade ARE proximity-gated. Source: https://minecraft.wiki/w/Subtitles.

### 2. Competition/paper precedent

**MineRL (NeurIPS 2020/2021 Diamond competition):** the only unobfuscated observation is the raw POV frame (64x64 in early setups); everything else is embedded into an obfuscated latent space, and "additional information may not be extracted from the simulator in any way" beyond the Gym `step()` interface — bypassing the obfuscation is an explicit rule violation. Underlying (pre-obfuscation) observations given are human-analogous: POV + inventory + item-collection events + player attributes (health/level/achievements) + current GUI contents, plus a research-convenience "distance to objective" field and a compass vector in the Navigate task that have no real human affordance. Sources: https://www.aicrowd.com/challenges/neurips-2021-minerl-diamond-competition/challenge_rules, https://ar5iv.labs.arxiv.org/html/2101.11071.

**MineRL BASALT:** same no-simulator-extraction rule, justified explicitly because a perfect simulator to peek into "does not have any analog in real world applications." The whole competition exists to avoid reward-hacking from hand-crafted/privileged reward signals (cites the classic CoastRunners boat-loop example). Source: https://ar5iv.labs.arxiv.org/html/2107.01969 (medium confidence — recommend re-check against raw PDF).

**VPT (OpenAI):** strictest human-equivalence reading — model receives ONLY rendered pixels (128x128, HUD baked into the image, i.e. hotbar/health/hand overlays are NOT stripped) plus native keyboard+mouse at 20Hz. Structured game-state (inventory contents, GUI-open flag, etc.) is explicitly logged for evaluation only, never fed to the model. Stated rationale: (1) minimize domain shift from the pretraining video corpus, which was recorded from real human screens, (2) let contractors play unmodified, (3) avoid hand-engineering a bespoke action interface. 250M-parameter model, 70,000 hours of pretraining video, 230,000+ RL fine-tuning hours. Source: https://ar5iv.labs.arxiv.org/html/2206.11795.

**MineDojo:** the most directly analogous precedent for a *structured* (non-pixel) perception contract. Its non-privileged baseline observation space already IS a TIER-A-shaped list: RGB+HUD, 3x3x3 adjacent-block voxels, full equipment/inventory, health/food/oxygen/armor/XP/sleep, exact position+orientation, biome/temperature/rainfall/light, nearby-tool detection, damage-source direction/type. Its explicitly "privileged, restricted in favor of fairness" tier is long-range voxels (e.g. 10x10x10) and lidar (ray-traced entity/block detection unconstrained by occlusion) — i.e., exactly the X-ray/ESP-equivalents our TIER-C should forbid. Sources: https://docs.minedojo.org/sections/core_api/obs_space.html, https://docs.minedojo.org/sections/customization/privileged_obs.html.

### 3. Trivially-visible vs. truly-hidden — worked examples

- Own inventory contents: TIER-A (always human-visible on demand, self-referential).
- Own exact coordinates/facing/light/biome: TIER-A (F3, zero mods, community-accepted).
- Entity type/position of something directly looked-at, lit, unoccluded: TIER-B (matches F3's own single-raycast design).
- Mob health (non-boss), numeric: effectively TIER-C by absence — no vanilla UI, F3 included, ever shows it.
- Boss bar health (Wither/Dragon): TIER-B, NOT unconditional TIER-A — it is proximity/dimension-gated (Wither: within 24 chunks + 3.5 blocks of its loaded chunk; Dragon: within 192 blocks of (0,192,0) in the End — medium confidence, recommend direct wiki re-check).
- Ore/blocks behind unbroken stone: TIER-C — this is literally X-ray, universally treated by the Minecraft community as cheating, actively banned/detected server-side (mining-pattern analysis, Orebfuscator).
- Hidden mechanics never rendered at all (hunger saturation/exhaustion float, raw XP-point total): TIER-C, easy to accidentally leak into TIER-A if implementers assume "it's in the same game-state struct as hunger, so it must be visible too."

### 4. Baritone/Mineflayer community classification

Baritone (client-side pathfinding bot, integrated into the Impact utility client) and Mineflayer (bot-building library) both operate through the normal client input/protocol channel: Baritone paths only through already-loaded/known chunks and does not reveal unloaded terrain or provide ESP (README-derived, medium confidence pending first-hand re-check: https://raw.githubusercontent.com/cabaletta/baritone/master/README.md). The Minecraft community's "is this cheating" debate about such bots (Hypixel Forums: https://hypixel.net/threads/is-baritone-cheating.2171968/, https://hypixel.net/threads/is-baritone-allowed-to-build-on-your-skyblock-island.3474824/page-4) is specifically about **multiplayer fairness toward other humans** sharing a server/economy ("similar to macros or autoclickers... not everyone has a computer do the work for them"); PvE/testing use and singleplayer use are broadly treated as fine ("most servers are fine with bots as long as they're not griefing or stealing from other players"). This debate is structurally inapplicable to Phyriager, which runs singleplayer — there is no other player to be unfair to, so the applicable honesty bar is the MineRL/VPT/MineDojo academic human-equivalence norm (no privileged-state peeking), not a multiplayer server ToS.

