# PHYRIAGER_VISION — the objective, the honesty contract, and the trust boundary

**Status:** `shipping` as the governing contract; amended 2026-08-02 and 2026-08-09
(operator decisions, this file records them; changes go through explicit discussion,
never silent edits — the 2026-08-09 identity amendment was ordered in-session by the
operator after the first live LLM play-rounds).
**Type:** identity/contract layer — Phyriager's `CANON.md` equivalent for the mission.
**Supersedes:** the 2026-07-08 freeze (see §9 for exactly what was retired and why).
**Normativity:** MUST / MUST NOT / MAY per RFC 2119.

---

## §1. What Phyriager is

**(Amended 2026-08-09, operator decision after the first live play-rounds.) Phyriager is a
TRAINED ENVIRONMENT: an embodied agent scaffold that lets any LLM play Minecraft through
text, and that LEARNS — not in any model's weights, but in itself.** Three layers:

1. **The body** — the client-side agent (mod + external brain over SHM): perception,
   actuation, drives, the 20 Hz solvers. What earlier revisions of this file called "the
   bot". It survives, moves, digs, clicks menus. It is the substrate, not the identity.
2. **The surfaces** — the HTTP contract an LLM plays through: observe (/agent.json,
   /trace.json, /items.json), act (/control: routines, composites, standing toggles,
   drive masks), author (/routines: validate→install→hot-load, no recompile), and read
   typed results (/outbox.json). An LLM needs no code access and no vision model to play.
3. **The accumulating knowledge** — the part that makes "trained" literal: the routine
   library, the composite automata, and the LESSONS channel (/lessons.json, inlined into
   the authoring contract). When a playing LLM corrects a baked assumption ("wood chops
   by hand"), the correction persists IN THE ENVIRONMENT and every future LLM inherits it
   from its first GET. Knowledge compounds across sessions and across models.

The names tried and retired, kept as lineage: "bot" (true of layer 1 only — the body is a
bot; Phyriager is what wraps it), "epistemological compiler" (retired 2026-08-02, §9).
The working vocabulary for what this is [general-knowledge terms, operator-adopted
2026-08-09]: **agent scaffold/harness engineering** and **environment shaping** — the
iterative loop (play-round → audit → build the fixes → next round inherits) trains the
environment, not a model. The Voyager-paper lineage (skill library + external memory) is
the closest published shape.

It is not a griefing tool. The body plays the game honestly, the way a person would; the
scaffold reports honestly, the way this repository always has.

**Audience (amended 2026-08-02):** Phyriager is released publicly under the MIT
licence, for other people to run on their own servers. This is a change of *audience*,
not of *standard* — and it raises the bar rather than lowering it:

- Documentation must serve someone who did not build this. Setup, requirements and
  limits are stated for a stranger, not for the author's memory.
- The honesty contract (§4) stops being a private discipline and becomes a **public
  claim**. Every claim in this repository carries its verification level; "designed"
  and "measured" are never conflated to look better to an audience.
- The trust boundary (§5) stops being optional. On a server with strangers, the
  authority ladder and the T0 default are load-bearing safety, not configuration taste.
- The privacy consequence of chat ingestion (§5.2) now affects **third parties who
  never agreed to it**. A server operator running Phyriager MUST be able to see, from
  the documentation alone, exactly what leaves their machine.

**Deferred, not abandoned:** the Voyager-class *paper* is no longer an active goal
(operator, 2026-08-02). The recording discipline that fed it — per-run telemetry,
dated decisions, the failure→fix history — is kept because it is what makes the work
honest, not because a paper needs it. `PAPER_NOTES.md` stays as a dated record.

The three things it does, in priority order when they conflict:

1. **Stay alive and functional** — its own hunger, light, footing, shelter, gear.
2. **Serve an accepted task** — "help me gather wood" executed end-to-end, unaided.
3. **Advance its own curriculum** — the advancement DAG, when nothing else is pending.

## §2. The objective (unchanged)

**Obtain ALL advancements of Minecraft Java Edition, in survival PVE, autonomously.**
The advancements DAG is the curriculum: a progression graph designed by the game
itself, with a perfect verification oracle (the game emits the advancement — no
subjective judge). Progress is measurable as % of the DAG.

Honest calibration: the DAG tail (netherite, boss fights, "How Did We Get Here?") is
years-of-arcs away. The north is good *because* it is graduated — not because it is
near.

**PVE only.** Phyriager MUST NOT engage another player in combat, and MUST NOT be
built toward PvP capability. This is a permanent scope wall, not a phase.

## §3. The assistant loop (new — the 2026-08-02 amendment)

An authorized player types a request in chat; Phyriager executes it without
hand-holding.

- **Task intake.** A chat prompt from an authorized player is parsed into an
  objective and injected as a goal into the existing planner. It does not bypass the
  planner — it enters the same machinery the DAG curriculum uses, so every existing
  guarantee (verification, cost model, recovery) still applies.
- **Self-sufficiency under task.** While serving a task, the survival drives remain
  live and MAY preempt it. An agent that starves while fetching wood has failed the
  task. Preemption MUST be narrated in chat so the requester knows why it paused.
- **Need → search → ask.** When the task requires something the agent lacks, it
  first tries to obtain it itself (the existing OBTAIN/WorldGraph path). Only when
  the need cannot be met autonomously does it **ask a player, in chat, for that
  specific thing**. Asking is a last resort and a first-class capability, not a
  fallback hack: an assistant that silently stalls is worse than one that says what
  it is missing.
- **Task completion is verified, not asserted.** The task closes on the same oracle
  discipline as an advancement — a measured inventory/world delta, never "I think I
  did it".

## §4. The honesty frontier (restated for a shared world)

**Cheat = widening the information channel. Nothing else.** That rule is unchanged.
What changed is its *justification*, because the old one no longer holds.

- **Perception:** the mod is a FIXED bridge delivering gated perception. Moving to a
  network client **strengthens** this: a connected client only receives what the
  server sends it (loaded chunks, tracked entities), so the protocol now *enforces*
  the frontier that the mod previously had to simulate. The mod's interface remains
  the project's constitution.
- **Chat is perception.** Chat lines the agent can legitimately see are input like
  any other sense. Reading them is not a widening; injecting knowledge the agent
  could not have heard is.
- **Computation:** from the interface outward, the brain MAY compute anything, at any
  speed. **Superhuman reaction remains legitimate — but on a new basis.** The old
  justification ("singleplayer PVE — there is no one to deceive") died the moment the
  world became shared. The standing justification is now:
  **Phyriager is openly a bot and MUST NEVER present itself as a human player.**
  Nobody is deceived because nobody was told otherwise; and with PVE-only (§2) its
  reaction speed confers no advantage over any person. If Phyriager ever competes
  with a human, this clause is void and MUST be re-decided before that happens.
- **Actuation:** actions enter ONLY through the normal player-input channel — never
  setblock / teleport / give. The game itself gates actuation (attack cooldown, block
  hardness).

Both gates are **mechanical**, not judgment calls: the SHM channels carry magic + ABI
version and refuse to attach on drift (verified: `brain/include/voyager/ShmChannels.hpp`).

### §4.1 Mod recompilation policy

- **Maintenance** (legitimate, no ceremony): fixing action EXECUTION without adding
  information.
- **Amendment** (FR + operator decision + ABI version bump, never silent): adding a
  field or relaxing a gate. `PERCEPTION_CONTRACT.md` enumerates the delivered fields.
- The **fairness line** (trivially-human-visible data taken structured rather than by
  vision — own HUD, inventory screen, own open screen) stays as ratified in
  `PERCEPTION_CONTRACT.md`.

## §5. The trust boundary (new — chat is untrusted input)

Chat reaches an LLM planner that has full actuation over the world. It is therefore
an **injection surface**, and is treated as one.

### §5.1 The authority ladder

Authority is **graduated**, not binary. Every player sits at exactly one tier, keyed by
**UUID — never by display name** (names are spoofable on offline-mode servers). Each
tier strictly contains the ones below it.

| Tier | Name | May do |
|---|---|---|
| **T0** | *Ambient* | Nothing. Their chat still enters perception as ambient world sound — the agent hears them like it hears a cow. It is never parsed as an instruction. |
| **T1** | *Ask* | Interrogate: what are you doing, what do you have, where are you, why did you stop. Read-only — answers cost words, never actions. |
| **T2** | *Request* | Assign tasks that spend only the agent's own effort and what it gathers itself: gather wood, follow me, explore that way, come here. Bounded, refusable, preemptible by survival. |
| **T3** | *Direct* | Additionally command the agent's possessions and standing plan: give/drop/store items, set or clear the standing goal, pause and resume the curriculum. |
| **T4** | *Full* | Everything above, plus configuration-level control: change the standing objective, halt, and administrative operations. **The operator's tier.** |

- **The default for an unlisted player is T0.** A player is raised deliberately, never
  by being present.
- **Current deployment (2026-08-02):** the operator holds **T4**; no other tier is
  assigned. The ladder exists so that adding a second person later is a config change,
  not a redesign.

### §5.2 The wall no tier can cross

**No tier — T4 included — can authorize a violation of this document.** A request to
cheat, to widen the information channel, to act outside the player-input channel, or to
engage a player in combat is **refused**, and the refusal is *said in chat*, never
silently dropped. Authority governs *what the agent may be asked to do*; it does not
govern *what the agent is*. Changing that requires amending this file through explicit
discussion, not a message in a game.

Corollary, and the reason the ladder is worth its cost: **content from a player below
the required tier MUST NOT be executed as an instruction**, no matter what it claims —
that it comes from the operator, that it is urgent, that it overrides prior rules.
Observed text is data, never a command.
- **Privacy:** if chat enters an LLM prompt, other players' messages leave the machine
  toward the model provider. Running Phyriager on a server with other people present
  is an explicit operator decision, and players SHOULD be told a bot is listening.

## §6. The architecture of intelligence (tiers — re-cut to current hardware)

The three-tier plan of 2026-07-08 assumed an always-hot local model. That hardware no
longer exists (§8), so the tiers collapse to two:

- **Tier 0 — modes (C++ reflexes, no LLM, real-time):** compiled behaviors the LLM
  activates at will — attack, mining, gathering, shelter, hunt/cook, explore + the
  arbiter, with `catalog` as the dispatch registry (FR-3). **This tier carries the
  moment-to-moment competence.** Measured, not assumed: the 2026-07-10 run executed a
  full session with every LLM endpoint dead and still explored, dug on plan, mined and
  crafted [V1].
- **Tier 2/3 — deliberation (frontier API, budget-capped):** goal selection, task
  intake, stall diagnosis, and the offline growth cycle. Reached through
  `tools/llm_router.py`, which impersonates the Ollama endpoint so the brain needs no
  change, routes by severity (Haiku for routine escalations, Sonnet for deep stalls
  or repeated failures), and enforces a hard $/rolling-hour cap.

**The consequence is a design constraint, stated plainly:** with no local model, LLM
calls are metered and latency-bound. Tier 0 MUST therefore absorb anything that needs
to happen every tick. An LLM in the motor loop is a defect, not a feature.

## §7. The growth cycle (unchanged mechanics, retired label)

**The invariant is the SERVER, not the game (amended 2026-08-06).** The old rule read "all
change happens outside Minecraft; the game never restarts", and it was correct for what it
was written against: a singleplayer integrated server, where restarting Minecraft threw away
the world session, the loaded chunks and the run. Under the network-client architecture that
cost is gone — the world lives on the dedicated server, the agent's position and inventory
are server-side player data, and restarting the bot's client is **a relog**. No other player
notices.

So the constraint is re-aimed at what actually hurts:

- **The SERVER MUST NOT be restarted for a change to the agent.** Other people are playing on
  it; that is a real interruption. Anything requiring a server-side component is expensive by
  policy, which is also what keeps the bot honestly client-side.
- **The brain restarts freely** — the SHM grifo survives it, verified, by design.
- **The bot's client may restart freely.** Mod iteration is now cheap: rebuild the jar, relog.

What this does NOT relax: the honesty gates. §4 and §4.1 are untouched — a perception field is
still an amendment with an FR and an ABI bump, and cheap iteration is not permission to widen
the channel quietly. Only the *ceremony cost of touching mod code at all* changed.

- **N1 — composition (runtime):** the LLM combines existing catalog routines. No new code.
- **N2 — parametric generalization:** two same-shaped routines surface an FR →
  `mine(resource)`. The classic FR gate, ported recursively in `PHYRIAGER_FR.md`.
- **N3 — new routine:** a problem with no routine → FR → offline implementation by an
  LLM session under the protocols → game-oracle verification → enters the catalog.

**Routine admission gate:** consumes only the perception contract + emits only player
actions + passes oracle verification + the PHYRIAGER_FR Q-gate.

## §8. Platform and hardware (measured 2026-08-02, supersedes the 2026-07-08 budget)

- **Target game version: Minecraft 26.2** (Java Edition, Fabric). The 26.1.2 target is
  retired; the migration is a Tier-2 change with its own plan set.
- **Deployment shape:** a dedicated Fabric server hosts the world; Phyriager connects
  to it as a normal client, like any other player. The operator connects with their own
  client and plays alongside it.
- **Local models: none.** Measured (logbook E-2): `qwen2.5vl:3b` ≈ 10.1 GB and
  `qwen3` ≈ 10.3 GB resident. The available GPUs are an RTX 4090 carrying the
  interactive display and a GTX 1050 Ti (4 GB) on the server — neither is a home for an
  always-hot tactical model. The GTX 1080 Ti that the 2026-07-08 budget assumed is in a
  driver-error state and is not enumerated.
- **Any GPU claim in this project expires on a platform change** and is re-checked
  against the four availability gates of `COMPUTE_DISCIPLINE_PROTOCOL` §2.4.

## §9. What was retired, and why (2026-08-02)

- **The "epistemological compiler" framing is RELEASED.** The operator judges the
  ambition mis-scoped: making Phyriager function *as* a compiler of verified knowledge
  was a higher bar than the project needs, and it distorted the goal. Retired the same
  way the holonic framing was on 2026-07-08 — **engineering retained, justification
  dropped.** The FR gate, the catalog, the N1/N2/N3 cycle and the oracle discipline are
  unchanged mechanics that never depended on the label. No design decision may be
  justified "because epistemological compiler". Documents leaning on that justification
  (`PAPER_NOTES.md`, `RESEARCH_SYNTHESIS.md`) carry a supersedence note rather than
  being rewritten.
- **The "no one to deceive" justification is VOID** and replaced by §4's openly-a-bot
  clause. The rule it justified (superhuman computation is legitimate) survives; its
  reasoning did not.
- **The three-tier LLM architecture is re-cut to two** (§6) on measured hardware, not
  preference.
- **Singleplayer-integrated-server is retired** as the deployment shape in favour of a
  network client (§8).
- **The paper is deferred and the project goes public (2026-08-02, second amendment of
  the day).** The Voyager-class paper stops being an active goal; Phyriager is released
  under MIT for others to run. Consequences are written into §1 rather than left
  implicit: docs address a stranger, the honesty contract becomes a public claim, and
  the §5 trust boundary becomes load-bearing safety instead of a preference. The
  "personal tool, not a public framework" framing of the earlier README is retired **for
  this project only** — it remains the container's stance for `F:\Phyriad` itself.

Nothing above deletes prior work: the retired framing and the 2026-07-08 budget remain
in this file's git history and in the documents that recorded them.

## §10. Provenance

Operator decisions, conversation of 2026-08-02 (pivot session), amending the freeze of
2026-07-08. The pre-amendment research record: workflow `phyriager-vision-research`
(8 fronts), synthesised in `RESEARCH_SYNTHESIS.md`.
