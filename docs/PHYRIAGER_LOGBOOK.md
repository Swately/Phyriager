# PHYRIAGER_LOGBOOK.md — engineering logbook + documentation protocol

Status: `0.1.0-experimental`. This is **where every Phyriager measurement, failure, change, and
decision is recorded** — and the **protocol** for how to record them. It is the durable, honest,
reproducible memory of the project. Human contributors and LLM sessions (weak or strong) follow the
same protocol.

## Why this exists — the Voyager bar

Phyriager's stated design intent is to replicate (and, falsifiably, surpass) NVIDIA's **Voyager**
result via a Phyriad-native, **HONEST** paradigm (real input only, no cheats). **"Surpass Voyager" is
falsifiable design intent, NEVER an achievement claim.** The only thing that could ever back such a
claim is **reproducible, honestly-framed evidence** — same task, same honesty bar, measured, with the
loss region reported. This logbook is where that evidence lives, and where every failure / change /
fix is recorded so the record is *complete* (a record that hides failures cannot support any claim).

This extends Phyriad's own discipline into Phyriager — it does NOT duplicate it:
- [`SESSION_LOG.md`](../../../SESSION_LOG.md) (repo root) = the cross-session **change ledger** (file
  paths touched per session). This logbook's §C points INTO it.
- [`BENCHMARK_FAIRNESS.md`](../../../docs/planning/BENCHMARK_FAIRNESS.md) = the single source for
  *framework* numbers. Phyriager *agent* measurements live here in §E, same honesty rules.
- [`AGENT_PROTOCOL.md §4`](../../../AGENT_PROTOCOL.md) (mistake catalog) + §7 (honest-reporting bar) +
  §14 (SCR) = the parent discipline this §G/§E inherit.
- The dogmas it serves: **D-11** (measure, don't assume), **D-13** (correctness vs ground truth),
  **D-14** (honest benchmarks — report the loss region), **D-21** (doc discipline), and Phyriager's
  first law (honesty — see [`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md)).

---

## The protocol — four record types, one honesty bar

Every piece of knowledge produced by working on Phyriager lands as one of four records. Each has a
fixed minimal shape so it is auditable. **Record it in the same session it is produced** — knowledge
that lives only in a chat transcript or a `build-*/` throwaway is *lost*.

### §E — EVIDENCE (a measurement)
> `date · what was measured · method (exact tool/command) · raw result · honest interpretation
> (confounds + limits) · how to reproduce`

Numbers are **real runs, never estimates** (D-11/D-14). If something was not measured, write "not
measured" — never a guess. Name the harness that produced it (even a throwaway) so it is reproducible.
Report the loss region / where it breaks, not just the win.

### §G — GAP / FAILURE (something wrong, missing, or limited)
> `what failed/is-missing · root cause · fix (or "OPEN") · lesson`

Every failure, limitation, or gap found — in a review, a test, or the live game. **A green test that
hides a hollow feature is a GAP until validated live.** This is Phyriager's analog of AGENT_PROTOCOL §4.

### §C — CHANGE / FIX (a behavioral change)
> `what changed · why · validation (the ACTUAL gate output) · SESSION_LOG / FR ref`

"Validated" = measured live in the game. "Tested" = unit tests pass. "Built" = compiles. **Never
conflate them** (§7 bar). A feature is not *done* until validated live.

### §D — DECISION (a design choice with trade-offs)
> `the decision · alternatives rejected · why · evidence (link to a §E entry)`

---

## §E — Evidence log

### E-1 (2026-05-31) — VLM resolution ceiling on the 1080 Ti (qwen2.5vl:3b)
- **Method:** `build-voyager/measure_inspect_extensive.py` — 16:9 sweep 384×216→3840×2160, POST to
  `:11435` `/api/chat`, per-call latency + peak VRAM (nvidia-smi GPU1 poll) + stored-PNG b64 size.
- **Raw:**

  | dims | Mpx | latency | peak VRAM | b64 (stored) |
  |---|---|---|---|---|
  | 384×216 | 0.1 | 1.2 s | 10068 MB | 332 K |
  | 768×432 | 0.3 | 1.6 s | 10068 MB | 1.33 M |
  | 1280×720 | 0.9 | 4.5 s | 10068 MB | 3.69 M |
  | 1920×1080 | 2.1 | 15.8 s | 10068 MB | 8.3 M |
  | 2560×1440 | 3.7 | 16.3 s | 10068 MB | 14.7 M |
  | 3840×2160 | 8.3 | 16.8 s | 10068 MB | 33 M |

- **Interpretation (3 limits):** (1) **No hard OOM from resolution** — VRAM is FLAT at 10068 MB even at
  4K; qwen2.5-VL smart-resizes the input internally to a fixed token budget. (2) **Practical limit =
  latency knee at ~720p–1080p** (720p 4.5 s; 1080p 15.8 s; ≥1440p plateaus ~16 s = model saturated, the
  rest is transfer). (3) **Effective limit = the 3b model's perception, NOT pixels** — a detail probe
  (12×7 colored grid) was mis-counted as "10×10/5×5" at *every* resolution; more pixels did not help.
- **Conclusion:** useful ceiling ≈ **1280×720**; past ~1080p is wasted latency. Real lever for more
  detail = a bigger VLM (7b via option C), not resolution. **Buffers:** 768×432 stored-b64 = 1.33 M →
  `s_vlm_b64`=1.40 M / `s_vlm_body`=1.50 M / `s_png_scratch`=1.05 M (sized with margin, verified).
- **Reproduce:** `python build-voyager/measure_inspect_extensive.py` with the VLM up on `:11435`.

### E-2 (2026-05-31) — Compute topology (CORRECTED: disk size ≠ runtime size)
- **Method:** `ollama ps` + `nvidia-smi` after loading each model.
- **Raw:** `qwen2.5vl:3b` resident = **~10.1 GB** (vision tower); `qwen3:latest` = **~10.3 GB**. The
  1080 Ti is 11 GB; the 4090 is 24 GB. MC on the 4090 measured ~11 % util (FPS-cap 60 + Sodium).
- **Interpretation:** both models do NOT co-fit on the 1080 Ti (the earlier "3.2+5.2 GB fits" assumed
  *disk* size — wrong). Real split: **VLM → 1080 Ti `:11435` (fills it); planner 8b → 4090 `:11434`**
  (intermittent, fits in 24 GB with MC). `keep_alive:"30m"` avoids the ~3 s cold reload (measured).
- **Reproduce:** `OLLAMA_HOST=127.0.0.1:11435 ollama ps` + `nvidia-smi`.

### E-3 (2026-05-31) — VLM accuracy is brightness-bound (the night-hallucination)
- **Method:** live brain SCOUT digests vs grifo ground truth, by time of day; `framehi_probe` luma.
- **Raw:** NIGHT frame mean_luma ≈ **37/255** → VLM confabulated "snowy village / player on a bed" in a
  desert. DAY frame luma ≈ **164–170/255** → accurate ("desert, sand dunes, blue sky, water, rocky
  outcrop"), matching the grifo.
- **Interpretation:** the 3b hallucinates *confidently* on dark frames — not "sees poorly" but invents.
  → the **brightness honesty-gate** (luma < 40 → emit "too dark to see", skip the VLM) is the correct,
  honesty-aligned fix (a player without a torch can't see either). The gate keys off the **real frame
  luma**, NOT the grifo `is_day` flag (which was observed to disagree — see G-7).
- **Reproduce:** `framehi_probe.exe` reports luma; compare day vs night.

### E-4 (2026-05-31) — Frame transport needs no new Phyriad primitive
- **Method:** `FrameTap` seqlock-retry counters at 10/100/1000 Hz (slice 5a).
- **Raw:** **0 seqlock retries**. `ipc::ShmRegion` imposes only standard-layout + trivially-copyable +
  alignof≥8 (NOT the 4096-byte PodMessage cap, which is ring-only).
- **Interpretation:** the 192 KB→995 KB frame regions reuse `ipc::ShmRegion` directly → **no Phyriad
  media-channel FR needed** (D-12: check the substrate first).

### E-5 (2026-06-01) — First long live run of the 16:9 brain (pre-OBSERVE-cadence)
- **Method:** `build-voyager/brain_169.log` (17,739 commands) + grep; `nvidia-smi`/`tasklist`.
- **Raw:** **16,909/17,739 commands (95 %)** were `"Stuck — escaping (water_stuck)"` at a fixed position
  (first water-stuck at log line 1595 — early). **INSPECT triggered 413×** (the agent was position-stuck
  → the stuck-counter kept firing); ALL gated by night (luma 29.8 < 40 → "too dark", VLM skipped). The
  brain **crashed (exit 1) at command #17739 with NO error logged**; MC (`javaw.exe` 2.3 GB) still alive
  → brain-side death.
- **Interpretation:** (1) the INSPECT trigger + the brightness honesty-gate are **VALIDATED live** —
  fired correctly and **refused to hallucinate in the dark** (the north-star honesty veto, working). (2)
  the run was dominated by **G-8** (water-stuck). (3) the crash is **G-9** (root cause undetermined).
- **Reproduce:** field run; harness = the live brain + its stderr log.

### E-6 (2026-08-03) — The 26.2 harvest moves 84 % of all indices

- **Method:** re-ran the full extractor set against `minecraft-client.jar` 26.2 (Loom cache;
  `version.json` id=26.2, 1199 blockstates + 9021 `data/minecraft/` entries — the canonical unsplit
  vanilla jar, not Loom's split common/clientonly halves). Then diffed index position per name
  between the 26.1.2 and 26.2 tables. Report: [`reference/DATA_HARVEST_26.2_DIFF.md`](reference/DATA_HARVEST_26.2_DIFF.md).
- **Raw:**

  | table | entries | added | removed | indices shifted |
  |---|---|---|---|---|
  | `block_table` | 1170 → 1198 (+28) | 28 | 0 | **981 of 1170 common (83 %)** |
  | `item_table`  | 1506 → 1537 (+31) | 31 | 0 | **1271 of 1506 common (84 %)** |

  All 28/31 additions are the Sulfur Caves set 26.2 introduced (cinnabar/sulfur variants) — the same
  content `ADVANCEMENTS_DAG.md` already flagged as the 26.1.2→26.2 delta.
- **Interpretation:** this is risk **DR1 measured rather than argued**. Nothing was removed and no
  name changed meaning, so a diff of *names* looks harmless; the damage is entirely positional, and
  positions are what the ABI carries. A brain holding 26.1.2 tables against a 26.2 world would
  misidentify roughly five blocks in six while every layer stayed internally consistent — no crash,
  no warning, confident wrong answers. It also cost a *second* finding the same day: **G-12**, the
  18 compile-time IDs a version gate cannot see.
- **Reproduce:** `python tools/harvest/harvest_jar.py --jar <26.2 client.jar>` plus the
  `tools/extract_*.py` set; then compare `index` arrays per name.
- **Not claimed:** that the new tables are *correct*, only that they were regenerated from the 26.2
  jar and differ as recorded. Correctness is established by the agent running against a 26.2 world,
  which has not happened.

---

## §G — Gap / failure catalog

- **G-1 — Mole vision (square squish).** Capture downscaled the 16:9 framebuffer into a 1:1 square →
  full FOV present but compressed ~1.78×, periphery detail lost. Root cause: square frame dims + (a
  red herring) assumed-default FOV (operator was already at Quake Pro 110). **Fix:** capture 16:9
  (SCOUT 384×216, INSPECT 768×432); validated via `framehi_probe` (C-3). Lesson: *look at how the
  pixels are sampled before blaming FOV.*
- **G-2 — Resolution thrown away.** INSPECT captured 512² then **downsampled to 256²** before the VLM
  (b64 buffer too small) → the feature delivered no extra detail despite passing 11/11 tests. **Fix:**
  enlarge buffers, send native. Lesson: *green tests checking state logic do not prove the feature
  delivers its purpose — verify the payload.*
- **G-3 — Dishonest panorama.** PANORAMA asked the VLM "what is ahead/sides/behind" on **one forward
  frame** → invited the exact confabulation the honesty-gate fights. **Fix:** real 4-yaw rotation
  (capture per heading; per-capture prompt only asks what's visible). Lesson: *a multi-direction
  question on a single view is a hallucination generator.*
- **G-4 — FOV regression.** A fix-session set `AGENT_FOV=100`, **below** the operator's Quake Pro 110 →
  narrower periphery. **Fix:** `AGENT_FOV=110`. Lesson: *don't override an operator setting downward.*
- **G-5 — INSPECT trigger mismatch (OPEN → being fixed).** INSPECT fires on *position-stuck* (~2-4 s),
  but the live failure is *continuous drifting without goal progress* — the agent never stays still, so
  INSPECT rarely fires and the rich analysis is never exercised. Deeper: the agent **moves the whole
  time, so a multi-second analysis is always stale by the time it returns** → every analysis is wasted.
  **Fix (in flight):** an OBSERVE→DECIDE→COMMIT cadence (stop, look, decide on the fresh view, commit a
  bounded move, repeat) + a no-progress→DEEP-panorama escalation. Lesson: *perception cadence must
  match perception latency, or the perception is decorative.*
- **G-6 — dll relink lock.** The native `libphyriager_bridge.dll` cannot relink while MC holds it
  (`javaw.exe`). Operator must stop MC; then relink + redeploy. Lesson: *contract-dim changes are
  compile-time → MC restart is mandatory, not optional.*
- **G-7 — grifo `is_day` ≠ frame brightness (OPEN).** Observed: grifo labelled `NIGHT` while the frame
  was lit (luma 170, VLM saw blue sky). The brightness-gate correctly uses real luma so it's unaffected,
  but the `is_day`/SEE label is misleading. **Root cause:** unconfirmed (flag lag / threshold). OPEN.
- **G-8 — Water-stuck loop (CATASTROPHIC, OPEN — TOP functional blocker).** The agent walked into water
  and the survival reflex's "water_stuck escape" **looped forever** (16,909/17,739 commands = 95 % of a
  run; E-5) at a fixed position, never reaching surface/land. The reflex emits an escape command but does
  not extract the agent — likely needs a swim-up (jump-hold to rise) + a land-ward heading, not just a
  move target. **Independent of the OBSERVE FSM** (the FSM correctly yields to the reflex; the reflex
  escape itself is broken). Makes the agent non-functional in any water-adjacent terrain (oases, beaches,
  oceans). Fix lives in the reflex/water-escape (ReflexHolon / mod). Lesson: *a reflex that names a hazard
  but cannot resolve it is a livelock, not a safety net.*
- **G-9 — Brain crash after a long run (OPEN).** The 16:9 brain exited (code 1) at ~17.7k commands / 413
  INSPECT triggers, **no error in the log**, MC still alive → brain-side. Windows Application-Error log
  returned nothing (inconclusive). Possible: a slow leak / edge case in the long-running VLM/INSPECT path
  under repeated triggering, or an unhandled transient. **NOT caused by the OBSERVE Opus** (its code was
  not built/running at crash time) and almost certainly not the operator opening the inventory. The
  OBSERVE→DECIDE→COMMIT FSM changes the conditions (no continuous drift; INSPECT fires deliberately, not
  413×) → may not recur; watch the next long run. Lesson: *a degenerate field run (95 % livelocked) is
  itself the bug to fix first; the crash is downstream of it.*
- **G-12 — 18 hardcoded item IDs bypass the table layer entirely (2026-08-03, OPEN).** The 26.2
  harvest (E-6) moved 84 % of all indices, and the DR1 mitigation as designed — a startup assert that
  the loaded data version matches the server's — **would not have caught this**, because these IDs are
  `constexpr` values compiled into the binary, not table lookups. A version gate cannot guard a
  constant that never consults the table.
  **Measured, not eyeballed:** 85 `constexpr std::uint16_t` constants across 20 files; 21 confirmed
  as real item/block IDs by checking that the constant's NAME matches the table entry at its value;
  **18 of those 21 are wrong for 26.2** (3 happen to be unchanged). Examples: `TORCH` 1311→1342,
  `OBSIDIAN` 905→916, `DIAMOND` 428→438, `IRON_INGOT` 655→665, `RAW_IRON` 1096→1116. They live in
  `Structures.hpp`, `Mining.hpp` and `Enchanting.hpp`.
  **Why the fix is not mechanical:** they are used inside static table initialisers (e.g.
  `Mining.hpp:141`, `{ MaintainKind::ProcessRaw, mine_item::COAL, … }`), so replacing them with
  runtime name lookups is a design change, not a substitution. The right machinery already exists —
  `ItemTable::id_of(name)`, documented as "a cold linear scan used at graph-build time only, never on
  the brain hot path" — which is exactly the intended shape.
  **Status: OPEN, and `PHYRIAGER_DATA_VERSION` deliberately NOT flipped to 26.2.** Flipping it now
  would pair new tables with stale constants and produce precisely the silent corruption DR1
  describes, in reverse. Naming inconsistency noted in passing: `Structures.hpp`'s `blk_id::`
  namespace actually holds ITEM ids (you place from an item), which is why the audit matched them
  against the item table.
  **Lesson: a mitigation binds to the mechanism it guards.** DR1 was written for data-driven lookups
  and is correct for those; it says nothing about compile-time constants, which are a second path to
  the same corruption. Enumerating the paths a value can reach the code by is part of designing the
  gate, not a detail below it.
- **G-11 — A dead path was hiding a real planner bug (2026-08-02).** `voyager_obtain_test`'s
  Phase-C risk-pick block defaulted its data dir to `G:/phyriad/apps/voyager_agent/data` — the
  PRE-FORK canonical tree, which has not existed for this project since the fork and certainly not
  since the 2026-08-02 disk move. The block is written to skip when data is absent
  (`"[Phase C] data absent — skipping"`), so it **skipped on every run and the test reported green**.
  Repointing the default to the derived data dir made it execute for the first time, and it failed
  immediately. **Root cause of the un-hidden failure (measured, not inferred):** for a fresh agent
  (stone pickaxe, no armour, no water bucket) the planner returns `kind=Mine` — correct — but
  `method=1` (`ObtainMethod::Craft`) where the test requires `4` (`MineBranch`, the safe slow branch
  mine). `kind=Mine` with `method=Craft` is internally incoherent. The equipped case is correct
  (`method=5`, `MineDigDown`), so the risk-pick sets the fast branch properly and fails to set the
  safe one. **Status: OPEN — deliberately not patched here.** Making the assertion pass without
  diagnosing why `method` is `Craft` would re-hide it; the fix is behavioural and needs its own gate.
  **Lesson (the general one, worth more than the bug): a test that skips is not a test that passes.**
  A skip-on-missing-input guard plus a stale absolute path is a green light wired to nothing. Any
  test that can silently skip SHOULD report the skip as loudly as a failure, or the suite's pass
  count is a fiction. This is `G-2`'s lesson again in a new costume — green tests that check state
  logic do not prove the feature ran at all.
- **G-10 — Verifier fires before the drop is collected (RECLASSIFIED 2026-06-01; was MIS-FRAMED as
  "chop-precision").** **Correction (operator ground truth):** Phyriager DOES chop the log, pick up the
  drop, and craft the table over a full horizon. The single `FAIL:no-change — re-acquiring` the
  supervisor saw was the VERIFIER checking the inventory delta **before the broken block's drop had
  fallen (gravity) + been walked-to/collected** — NOT a missed swing. **Supervisor §2/§4 lesson:** do
  NOT generalize a failure mode from one transient verdict in a short observation window; the operator's
  longer-horizon ground truth overrides it. The real opportunity is **FR-9 outcome-aware verification**
  (know the expected drop, wait for it + collect it, don't brute-force), NOT aim. Downgraded from
  "blocker" to "enhancement opportunity".

---

## §C — Change / fix log
*(Phyriager-scoped highlights; the authoritative per-file ledger is `SESSION_LOG.md`.)*

- **C-1 — Backend B (FR-PHYRIAGER-5c).** VLM-describe worker → `vision:` text digest → 8b text planner
  (qwen2.5vl has no Ollama tool support). Validated live: see→describe→reason→act closes. SESSION_LOG
  2026-05-31.
- **C-2 — INSPECT (FR-PHYRIAGER-6).** On-demand hi-res `framehi.v1` (mod captures-on-`inspect@98`; brain
  orchestrates stop+yaw; SINGLE/PANORAMA). Fixes G-2 + G-3 landed. ctest 11/11. SESSION_LOG 2026-05-31.
- **C-3 — Widescreen 16:9 + FOV 110.** frame 384×216 / frame_hi 768×432; mod FOV→110. Validated:
  `framehi_probe @768×432` → real widescreen capture (luma 170, periphery recovered). SESSION_LOG 2026-05-31.
- **C-4 — OBSERVE→DECIDE→COMMIT cadence (FR-PHYRIAGER-7) — VALIDATED LIVE (2026-06-01).** Fixes G-5.
  Brain-only FSM (`ObserveDecideCommit.{hpp,cpp}`); reflex yields correctly (reconciled: `step()` returns
  a no-op on `reflex_overriding`, so it never stomps a survival escape). ctest 12/12. **Live (forest):**
  STOP ("Inspecting surroundings", move=0) → INSPECT digest (fresh, tied to position) → DECIDE (one plan
  on the digest) → COMMIT ("Heading to resource ~17m→6m", distance decreasing) → **reached the tree**
  (`see-wood:F2`) → chop attempt → on no-yield, back to OBSERVE. The "wandering, wasting vision" problem
  (G-5) is solved: the agent now stops, sees the wood, and goes to it. SESSION_LOG 2026-06-01.
- **C-5 — FR-9 outcome-aware verifier — VALIDATED LIVE (2026-06-01).** Drop-table expectation replaces the
  reactive check: `wait:collecting` (drop visible), `wait:prob` (~20 tries for a 5% drop), `needs-tool`,
  `no-drop` (real deterministic miss). The premature `FAIL:no-change` is gone → `FAIL:no-drop` (correct).
  ctest 13/13. Integration verified (octx with block_cat+caps+ITEM-visible-8m).
- **C-6 — FR-10 fine block-sight: mod-side VALIDATED LIVE; brain-side in flight (2026-06-01).**
  `VisRay._pad → block_id` (index into the canonical block table; gated by `kVisDiscernDist=24` honest acuity).
  `perception_probe` live: `oak_log→639`, `oak_leaves→638`, coarse cat + fine id both present. Brain-side
  (aim the chop at the precise LOG ray, not leaves; verifier tool-gate via `tier`) = the in-flight Opus.
  **G-10 refined:** the live chop bottleneck is AIM — the agent hits `ahead:5(leaves)` not the `see-wood:F1`
  oak_log → `FAIL:no-drop`; FR-10-brain fixes it via block_id.
- **C-7 — Game-knowledge data layer (2026-06-01).** All extracted from the 26.1.2 jar, re-runnable per version,
  honest (public game data): `block_drops`, `block_table` (+mine/tier = FR-9's tool-gate source), `recipes`
  (1146, tags resolved → variety: crafting_table accepts any of 12 #planks; birch_log→birch_planks→table).
  Extractors `tools/extract_*.py`. Feed FR-9, FR-10-brain, and the future tech-tree planner.
- **C-8 — The graph-search primitive is a PHYRIAD FR, not Phyriager's (2026-06-01).** Substrate check (Q6):
  Phyriad's `graph` pillar is dataflow wiring; NO graph-search/planning primitive exists (the plugin loader
  hand-rolls a topo-sort = the "reinvent" anti-pattern). Surfaced as the Phyriad `search` pillar
  (`docs/planning/SEARCH_{MASTER_PLAN,IMPLEMENTATION_STRATEGIES}.md` — zero-alloc typed graph + BFS/DFS/topo/
  Dijkstra/A*/AND-OR-plan, caller arenas). **FR-PHYRIAGER-11 (tech-tree) becomes a CONSUMER of `search`** —
  the game-knowledge graph is Phyriager's, the engine is Phyriad's. In flight: `search` P0 (Phyriad core).

---

- **C-9 — Paths derive from the executable; the data version has one home (2026-08-02).** Replaced
  every hardcoded absolute path in the brain with `voyager/ProjectPaths.{hpp,cpp}`: `paths::root()`
  resolves once via `$PHYRIAGER_ROOT` → walking up from the running executable for the `brain/data`
  marker → the CWD as a **declared** fallback (`root_resolved()` reports which). The existing
  environment contract is preserved exactly — `PHYRIAGER_DATA_DIR` / `_STATE_DIR` / `_TELEMETRY_DIR`
  still win; only the *fallback* changed, from a dead drive letter to a derived path.
  **Counts (computed, not estimated):** 36 `G:/Phyriager/...` occurrences across 17 files, plus 8
  further absolute paths the first sweep missed because they used the lowercase pre-fork spelling
  `G:/phyriad/apps/voyager_agent/...`. Also removed two personal defaults that would have shipped in
  a public repository: the author's Prism instance save path and their Minecraft account UUID —
  both are now environment-only, and their absence prints an explicit "save read-back OFF" line
  instead of silently reading someone else's world. Separately, the 29 versioned data-file literals
  now build from a single `PHYRIAGER_DATA_VERSION`, which is the **data** version (`26.1.2`, the
  tables actually on disk), NOT the game version (`26.2`) — conflating the two is risk DR1, and P2
  flips the constant when the extractors re-run.
  **Validation:** `ctest` 81/85 → **84/85**. `voyager_progress_test`, `voyager_placebook_test`,
  `voyager_placebook_c2_test` and `voyager_seenmap_test` all went green. The remaining failure is
  **G-11**, a real planner bug this change un-hid rather than caused. Build green with GCC 16.1.0.

## §D — Decisions

- **D·1 — Resolution per activity.** SCOUT 384×216 (continuous, ~1.2 s) / INSPECT 768×432 (deliberate,
  ~1.6 s) / PANORAMA 768×432 ×4. Rejected: 1080p+ (E-1: 2.8×+ latency, no 3b gain). Ceiling = 768; a
  faster SCOUT (256×144) is a ready lever if faster refresh is wanted. Evidence: E-1.
- **D·2 — Split-GPU topology.** VLM→1080 Ti, planner→4090 (not both on the 1080 Ti). Evidence: E-2.
- **D·3 — Honesty brightness-gate over a brighter model.** Don't push resolution/model to "see" at
  night; admit "too dark" (honesty first law). Evidence: E-3. The real detail lever is the 7b VLM
  (option C), gated on need, not speculation (D-12).
- **D·4 — OBSERVE→DECIDE→COMMIT over continuous drift.** A deliberate look-decide-commit rhythm so the
  analysis is fresh and acted upon. Evidence: G-5.
- **D·9 — Stable ids: the index belongs to us, not to the jar (2026-08-03).** The harvested tables
  numbered entries by ALPHABETICAL POSITION, so 26.2 inserting the Sulfur Caves set moved 84 % of all
  ids (E-6) and every number written anywhere silently changed meaning. The reflex fix was to stop
  writing numbers — resolve everything by name (G-12) — and that machinery was built and kept. But
  converting every site turned out to be ~274 literals across 37 files, because bare numbers inside
  arrays and logic are invisible to any scan and indistinguishable from quantities.
  **The decision: fix the numbering instead of the numbers.** The id is an index into OUR table;
  nothing requires it to be the jar's enumeration order. A durable `name -> id` registry
  (`brain/data/id_registry.v1.json`, seeded from the 26.1.2 baseline every existing literal came
  from) means a known name keeps its id forever and new names are appended after the highest in use.
  A version bump then only ADDS ids. Measured after the change: **0 of 1506 item ids and 0 of 1170
  block ids moved** (from 1271 and 981); `torch` is 1311 in both versions; the 31 new 26.2 items sit
  at the tail. Retired names keep their id reserved permanently — reusing one would silently rename
  an object, which is the exact failure being prevented.
  **Rejected:** renumbering per version and converting all ~274 sites (days of per-site judgement,
  and the next version moves everything again except what was converted); leaving the ids unstable
  and gating on a version assert (DR1's design — correct for table lookups, blind to compile-time
  constants, as G-12 showed).
  **Made structural, not procedural:** `tools/stable_ids.py` is invoked BY the extractors, so a
  harvest is stable by construction rather than by someone remembering a second command.
  **Cost paid in passing:** the first re-stamp wrote the JSON with `sort_keys=True`, which reordered
  `i, mine, tier, drops` and broke the hand-rolled C++ scanner's tier parse. Caught by the suite, not
  by review. Lesson recorded in the file: a data format includes its key order when the reader is a
  scanner.
- **D·5 — Assistant on a server, not a solo agent in a private world (2026-08-02).** Phyriager becomes an
  openly-declared bot that plays on a dedicated server alongside the operator and accepts natural-language
  tasks from authorized players. Rejected: (a) keeping singleplayer-integrated-server — verified dead for
  this goal, because `PhyriagerClient` reads JVM statics on `Voyager` (`active`, `cmdSeq`, `cmdSneak`,
  `holdSlotReq`), so client and server logic cannot be split across machines; (b) a server-side fake player
  (Carpet-style) — it moves actuation out of the real player-input channel and breaks the actuation gate.
  Why the chosen path: a connected client is subject to the same information channel and the same input path
  as a human, so the network protocol *enforces* the honesty frontier the mod previously had to simulate.
  Cost measured before deciding: the perception layer is overwhelmingly common `Level`/`Player` API
  (`getBlockState` ×14, `clip` ×3, `getInventory` ×22, `blockPosition` ×11 …) and ports by type change; the
  real rewrite is concentrated in the craft/menu layer (`RecipeManager` ×9, `quickMoveStack` ×10,
  `closeContainer` ×6, `openMenu` ×2), where the existing multi-tick craft FSM already has the shape a
  network round-trip needs. Evidence: VISION §1, §8.
- **D·6 — The "no one to deceive" justification is void; "openly a bot" replaces it (2026-08-02).** The
  frozen VISION legitimised superhuman reaction with *"this is singleplayer PVE — there is no one to
  deceive"*. That premise dies on a shared world. The permission survives on a new basis: Phyriager never
  presents itself as human, and PVE-only means its reaction speed confers no advantage over a person. The
  clause is explicitly conditional — if Phyriager ever competes with a human it must be re-decided.
  Rejected: imposing human-plausible reaction limits (real option, deferred — it costs capability to solve a
  problem that openness already solves). Evidence: VISION §4.
- **D·7 — Chat is untrusted input, split into two privileges (2026-08-02).** Observe (all players, feeds
  perception) vs Instruct (UUID allowlist only, may become a task). Keyed on UUID because display names are
  spoofable in offline mode. Rationale: chat reaches an LLM planner with full actuation, which makes it an
  injection surface under PLAN_TIER §1.1.3. Rejected: trusting names; trusting any player; treating chat as
  ordinary observation with no privilege split. Evidence: VISION §5.
- **D·8 — Target Minecraft 26.2; the version bump is a data migration, not just a port (2026-08-02).**
  Verified: Fabric API supports 26.2 since `0.153.0+26.2` (2026-06-22), latest `0.156.0+26.2` (2026-07-28);
  toolchain moves to Loom 1.17 / Gradle 9.5.1 / Loader ≥0.19.3 (from 1.16-SNAPSHOT / 9.4.1 / 0.19.2). The
  hidden cost is that `block_id`/`item_id` are indices into per-version extracted tables (19 files pinned
  `_26.1.2`), so re-extraction moves every index. Disposition: `seenmap_Phyriager.v1.bin` and
  `routes_Phyriager.v1.json` are world-specific and moot on a new server world — archive, do not migrate.
  `lessons.jsonl` (18 entries) is prose with no numeric IDs — it carries over intact. Rejected: staying on
  26.1.2 (the client rewrite would have to be done twice). Classified Tier-2 under PLAN_TIER §1.1.3
  (security) and §1.1.4 (migration / format change).

---

## How to use this file
- **Producing a measurement?** Add a §E entry in the same session. Name the harness.
- **Hit a failure/limit/gap?** Add a §G entry. Mark OPEN if unfixed.
- **Changed behaviour?** Add a §C entry + the real gate output + the SESSION_LOG ref.
- **Made a trade-off?** Add a §D entry linking the §E evidence.
- **Tempted to claim a Voyager comparison?** Re-read "the Voyager bar" above. Measured, same task, same
  honesty, loss region reported — or it does not get said.
