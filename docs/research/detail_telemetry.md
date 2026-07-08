## (a) LOCAL — current telemetry inventory (file:line)

### The one structured telemetry writer: `phyriager_mind.json`

- **Writer**: `G:/Phyriager/brain/src/phyriager_brain.cpp`, block at **lines 1407-1478**.
- **Cadence**: gated by `if (ctx.have_perception && loop_n % 10 == 0)` (line 1410) inside a loop that sleeps `50ms` per iteration (line 1481) → main loop runs ~20 Hz, telemetry dump fires every 10th tick → **~2 Hz**, matching the mindview README's own claim ("~2 Hz").
- **Mode**: `std::fopen(path, "wb")` (line 1422) — **overwrite, not append**. Each write clobbers the previous snapshot; there is no history file, no rotation, no timestamped copies. This is the single largest structural gap versus every reviewed prior-art system.
- **Output path bug/inconsistency**: the path is hardcoded to `"G:/phyriad/apps/voyager_agent/tools/mindview/phyriager_mind.json"` (line 1422) — i.e. it targets the **phyriad** monorepo's copy of the tool, not `G:/Phyriager/tools/mindview/` where the standalone fork's own copy of the dashboard lives (confirmed via `git log` — commit `3e6c2ec "vendor Phyriad artifacts into standalone fork"` copied the tool over but the writer path wasn't repointed). Both on-disk JSON files are byte-identical and last modified `2026-06-03 22:29:04`, consistent with neither having been freshly written recently.

### Fields currently exported (from the fprintf template, lines 1431-1475, cross-checked against a live sample `phyriager_mind.json`)

| Field | Type/shape | Source |
|---|---|---|
| `tick` | `ctx.perception.game_tick` (u64) | perception |
| `say` | `ctx.command.say` string | last command's chat/status string |
| `goal.{name,source,digest}` | maintenance-goal-selector output | `select_maintenance_goal()` |
| `plan` | int (`plan_kind`) | planner state enum |
| `arbiter.{driver,survival,threat,urgency,action_value}` | driver = "survival"/"explore"/"plan" | blackboard `bb.threat`, `ctx.action_value` |
| `vitals.{is_day,health,food,can_see_sky,light,on_fire,weather,xp}` | `is_day` is tri-state (0/1/DESCONOCIDO handled client-side) | `ctx.perception.vitals` |
| `perception.{entities,hostiles,passives}` | counts, capped at `kMaxEnt` | scanned each dump from `ctx.perception.entities[]` |
| `command.{has_move,walk,attack,use,craft,smelt,pos}` | current tick's issued command | `ctx.command` |
| `obtain.{primitive,method,target_item,target_y,current_y}` | current live obtain-plan only, no history | `obtain_plan` (Phase A) |
| `maintenance[]` | full standing-goal table: kind/name/need/have/sat/active/prio | `all_goals[]`, `RecipePlanner::count_item()` |
| `inv[]` | held inventory name+count | `ctx.perception.inv[]` |

**Not exported** (computed but discarded, or simply nonexistent):
- `StuckSignal{level, StallReason, escalated_urg}` from `ProgressWatchdog.hpp` — computed every tick at line 1098, used for behavior at 1133-1179, **never appears in the JSON writer block** (verified: grepped lines 1422-1478 for "stuck"/"watchdog" → zero matches).
- Any death event, death cause, or respawn record — no such field, no such hook anywhere in mod or brain (see below).
- Any LLM prompt/response text or which-tier-decided marker.
- Any history/timestamp series (only the raw `tick` counter of the current snapshot).
- Any per-advancement grant event (advancements are only referenced as a static goal-source catalog, not as live progress).

### Unstructured/ephemeral logging

`phyriager_brain.cpp` has **42** `std::fprintf(stderr,...)`/`std::printf`/`std::puts` call sites (grepped) tagged like `[brain] SURVIVAL override`, `[brain] SHELTER override`, `[brain] REFLEX`, `[brain] DIGNAV-DIAG`, `[brain] VERIFIER Fail`, `[brain] ESCAPE-DIAG`, `[brain] ODC phase`, etc. — informative for a human watching the console live, but not persisted, not structured (no consistent timestamp/tick/JSON schema across them), and not queryable after the fact. `VoyagerPlannerLogic.cpp` follows the same pattern for the LLM/VLM layer: `[VoyagerPlannerLogic] resp head: %.200s` (line 1034), `[INSPECT] single digest: %.160s` (line 1287), `[INSPECT] panorama digest: %.200s` (line 1364), `[VLM-worker] vision digest: %.120s` (line 1495) — all **truncated** and console-only; no `fopen`/`ofstream` exists anywhere in that file.

### Persistence that exists but isn't "telemetry" per se

- `LandmarkMemory.cpp` (lines 168, 198) persists/reloads a place-book — durable world-memory, not a decision/event log.
- `ItemTable.cpp`, `BlockTable.cpp`, `WorldGraph.cpp`, `DropKnowledge.cpp`, `RecipeBook.cpp` — all one-shot `fopen(path,"rb")` loaders of static data tables (recipes, blocks, items, advancements catalog), not runtime telemetry.

### Mod side (Java) — zero death/advancement instrumentation

`grep` for `advancement|death|Death|onDeath|respawn` across `G:/Phyriager/mod/src` returned **no files** (the only hits were in the C++ brain, referencing the static advancements JSON as a goal-source catalog, e.g. `WorldGraph.hpp` line 6-8, 78, 90-92). `Voyager.java` reads `p.getHealth()`/`p.getFoodData().getFoodLevel()` (line 585) purely for the perception snapshot — there is no Fabric death-event listener, no advancement-granted callback, nothing that would let the brain know *why* or *when exactly* it died, beyond inferring health hitting 0 in the next perception tick (and even that isn't distinguished from a respawn in the current schema).

### The mindview dashboard itself

`G:/Phyriager/tools/mindview/phyriager_mind.html` polls the JSON file once per second (`setInterval(poll,1000)`, line 239) and computes its own "ESTANCADO" (stuck) indicator client-side from raw `Δposition` alone: `const stuck=dist<1.0&&c.has_move;` (line ~175) — a much cruder signal than the server's actual `StallReason` (NoMove/NoDepth/NoYield/Oscillating), which it has no access to because that field was never exported. No history/chart rendering exists in the HTML (single `fetch` + DOM update per poll, no `<canvas>`/chart library beyond the vis-network dependency graph).

---

## (b) WEB — what long-horizon / Minecraft agent projects instrument

### Voyager (MineDojo) — the closest, most directly comparable prior art

Fetched directly from `github.com/MineDojo/Voyager` (raw source):

- **`voyager/utils/record_utils.py` → `EventRecorder`**: on every `.record(events, task)` call it writes the **entire raw event list** (inventory, `status.position/health/food/biome/timeOfDay/entities/equipment`, `voxels`, `blockRecords`) to a **uniquely named file per attempt**, `ckpt/events/<task-name>_<YYYYMMDD_HHMMSS>.json` — via `dump_json(events, f_join(self.ckpt_dir, "events", task))`. Because the filename is unique per attempt, **nothing is ever overwritten**: this is a complete, replayable trajectory archive by construction. `resume()` re-scans all files sorted by embedded timestamp to rebuild `item_history`, `item_vs_time` (item unlocked → elapsed-tick map) and `item_vs_iter` (item unlocked → iteration/attempt index) — i.e., **time-to-milestone tracking is literally derived by replaying the persisted event log**, not computed live.
- **`voyager/agents/curriculum.py` → `CurriculumAgent`**: persists `completed_tasks.json` and `failed_tasks.json` under `ckpt/curriculum/` (loaded/dumped via `U.load_json`/presumably `U.dump_json`), plus a `qa_cache.json` + vectordb of curriculum QA. `self.progress = len(self.completed_tasks)` is the literal curriculum-progress metric. This is a direct **per-task append-only success/failure ledger** — the pattern Phyriager's `maintenance[]` array lacks (it's a live snapshot of *current* need/have/active/prio, with no historical success/failure counter per goal).
- **`voyager/agents/skill.py` → `SkillManager`**: on every verified-successful task, `add_new_skill()` writes the skill's code to `skill/code/<name>.js`, a generated natural-language description to `skill/description/<name>.txt`, updates `skill/skills.json`, and re-embeds it into a Chroma vectordb for later retrieval-by-similarity. Note: **this file does not show a per-skill numeric attempt/failure counter** — persistence happens only on success; failed attempts feed back into the `action_agent`'s iterative-retry loop (up to `action_agent_task_max_retries`, default 4, per `voyager.py`) but aren't separately ledgered per-skill in the code read this session.
- Overall Voyager reported (per its paper/site, not re-verified numerically this session): 3.3× more unique items unlocked, 2.3× longer distances traveled, tech-tree milestones up to 15.3× faster than prior SOTA — cited here only as scale calibration, not a number to reuse.

### JARVIS-1 (CraftJarvis)

Memory-augmented multimodal planner; reported ~12.5% completion on the long-horizon "diamond pickaxe" task (~5× prior records) and near-perfect completion on 200+ simpler Minecraft-Universe-Benchmark tasks (source: arXiv:2311.05997 abstract/summary, **V2** — not independently re-fetched). Its self-improvement loop leans on the multimodal memory (pretrained knowledge + accumulated in-game experience) rather than a described low-level telemetry schema; no file-level logging detail was retrieved this session.

### Odyssey (zju-vipa)

Open-world skill framework (40 primitive + 183 compositional skills) with its own capability benchmark split into long-term planning (combat), dynamic-immediate planning (farming), and autonomous exploration tasks. WebFetch of the repo README found **no explicit discussion of per-skill success logging, task-completion logs, or replay mechanisms** — the benchmark structure exists but its telemetry internals weren't documented at the level fetched. Treat as a benchmark-design reference, not a telemetry-design reference.

### Ghost in the Minecraft (GITM) / Mr.Steve (PEM)

GITM is described as using text-based knowledge + memory for planning (from search summaries only). Mr.Steve introduces "Place Event Memory" (PEM) — episodic memory capturing *what/where/when* per event, explicitly built for long-horizon recall/navigation — conceptually the closest published idea to "a persistent event log the agent itself queries," though it's framed as an in-loop memory mechanism for the agent's own planning rather than an external debugging/observability tool. Not fetched at code level this session — flagged in gaps if deeper detail is wanted.

### General LLM-agent observability practice (industry, 2026)

- **OpenTelemetry GenAI Semantic Conventions**: standardizes agent decision trails as a **span tree** — a top-level `invoke_agent` span with child `chat` spans (one per LLM call, carrying `gen_ai.request.model`, `gen_ai.usage.input_tokens/output_tokens`, `gen_ai.response.finish_reasons`) and `execute_tool` spans (one per tool/action invocation). Adopted natively or via instrumentation by LangChain/CrewAI/AutoGen and supported by Datadog/Honeycomb/New Relic (source: opentelemetry.io/docs/specs/semconv/gen-ai/gen-ai-spans/, and vendor blogs — **V2**, surfaced via search summaries). This maps cleanly onto Phyriager's own tiering (C++ reflex ← local-LLM planner ← future frontier-API tier): each planner invocation could be one span-like structured record carrying a `tier` attribute.
- General agent-observability writeups (Galileo, TrueFoundry, Vadim's blog) converge on four pillars: **traces, tool calls, decision steps, failures** — with the caveat (echoed in a knowledge-based-debugging paper, arXiv:2606.14805) that exhaustive counterfactual replay is expensive at scale, motivating structured/queryable traces over raw log dumps.

### Minecraft's own ground-truth persistence (independent of any agent framework)

Fetched directly from `minecraft.wiki`:
- `world/stats/<uuid>.json` — root `{"stats": {...}, "DataVersion": N}`; categories `minecraft:custom`, `minecraft:mined`, `minecraft:broken`, `minecraft:crafted`, `minecraft:used`, `minecraft:picked_up`, `minecraft:dropped`, `minecraft:killed`, `minecraft:killed_by`. Death-relevant keys explicitly quoted from the fetch: `minecraft:deaths`, `minecraft:damage_taken`, `minecraft:damage_dealt`, `minecraft:damage_absorbed`, `minecraft:damage_blocked_by_shield`, `minecraft:time_since_death`; distance-by-mode: `minecraft:walk_one_cm`, `minecraft:swim_one_cm`, `minecraft:climb_one_cm`, `minecraft:fall_one_cm`, `minecraft:fly_one_cm`, `minecraft:sprint_one_cm`. **`minecraft:killed_by` gives per-mob death attribution for free** — a ready-made partial death-cause taxonomy (mob-caused deaths only; environmental deaths like lava/fall/starvation would need the death chat message or a Fabric damage-source hook to attribute precisely).
- `world/advancements/<uuid>.json` — confirmed to exist per-player, storing advancement completion, since snapshot 17w13a (source: `minecraft.wiki/w/Java_Edition_level_format`). The **exact per-criterion field schema (timestamp format, `done` boolean) was not independently verified this session** — two fetch attempts on the relevant wiki sub-sections did not return usable schema detail; flagged as a gap rather than asserted as fact.

### Minecraft-bot pathfinding stuck/failure taxonomy (mineflayer ecosystem)

`mineflayer-pathfinder` (the JS library most non-Phyriad Minecraft LLM-agent bridges, e.g. Mindcraft, build on) is documented to emit `path_update`/`path_reset` events with reasons including `noPath` and `stuck`, though a known open issue (`PrismarineJS/mineflayer-pathfinder#222`) reports this detection doesn't always fire reliably when blocked by an unbreakable obstacle. Useful as an external cross-check: Phyriager's own `StallReason{None,NoMove,NoDepth,NoYield,Oscillating}` enum does not currently have an explicit "no path exists" reason distinct from "not moving," which is the same blind spot flagged in that mineflayer issue.

---

## (c) Gap list, ranked by value for debugging the three named failure modes

(*dies at night* / *nav loops against water-cliffs* / *mining descent stalls*)

1. **Export the already-computed `StuckSignal`/`StallReason` into telemetry.** Zero new computation, a few more `fprintf` fields at `phyriager_brain.cpp:1422-1476`. Directly instruments nav-loop and descent-stall debugging with the *real* reason instead of the dashboard's crude Δposition heuristic.
2. **Turn the snapshot into a persistent append-only log (Voyager-style per-episode dump or a JSONL tail).** Without history, none of the three failure modes can be diagnosed after the fact — only live-watching catches them. This is the force-multiplier gap: every other field becomes far more useful once it has a timeline.
3. **Death-cause hook (mod-side Fabric event + optional `killed_by`/stats-file cross-check).** Currently zero infrastructure exists; directly targets "dies at night." Moderate effort, high value — and vanilla's own `world/stats/<uuid>.json` gives a free partial answer for mob-caused deaths right now with no mod change at all.
4. **Structured (not stderr-truncated) LLM/VLM decision-audit trail with tier attribution.** Needed to understand *why* a doomed path or dig was chosen, which is upstream of all three failure modes; currently ~120-200-char truncated console-only strings in `VoyagerPlannerLogic.cpp`.
5. **Per-routine / per-maintenance-goal attempt-success aggregation** (obtain method × target × outcome), mirroring Voyager's `completed_tasks.json`/`failed_tasks.json`. Most directly useful for chronic descent-stall patterns (e.g., "branch-mine keeps failing below Y=-40") rather than a single incident.
6. **Read vanilla's own `world/advancements/<uuid>.json`** as ground truth for advancement completion instead of building custom tracking — cheap, but lower urgency for the three named bugs specifically; more of a curriculum-completeness (all-advancements goal) instrument.
7. **Time-to-milestone / session-summary telemetry** (item_vs_time-style pacing, and a richer shutdown summary than the current "wrote N commands" line at `phyriager_brain.cpp:1484-1489`). Nice-to-have for overall curriculum health, least acutely tied to the three named live-failure debugging asks.

