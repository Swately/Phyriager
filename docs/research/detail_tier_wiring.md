
# FRONT 6 — Multi-tier LLM decision architectures for real-time agents

Research conducted 2026-07-08. All URLs fetched or searched live; pricing/latency pages were fetched directly from official sources (platform.claude.com, developers.openai.com) rather than taken from aggregator summaries alone, except where explicitly flagged.

## (a) Event-driven escalation patterns — cheap/fast tier acts continuously, expensive tier invoked on stall/anomaly/checkpoint

**LLM Cascades / FrugalGPT** — [arXiv:2305.05176](https://arxiv.org/abs/2305.05176)
Three techniques: Prompt Adaptation (concise/optimized prompts), LLM Approximation (caching + fine-tuned cheap models), LLM Cascade (sequentially query cheap→expensive models, stop when a scoring function says the cheap answer is good enough). Result: matches GPT-4 accuracy at up to 98% lower cost, or beats GPT-4 by 4% accuracy at equal cost. This is the founding "cascade" pattern cited by nearly everything downstream (e.g. "Cost-Saving LLM Cascades with Early Abstention", [arXiv:2502.09054](https://arxiv.org/pdf/2502.09054); "Efficient Contextual LLM Cascades through Budget-Constrained Policy Learning", NeurIPS 2024).

**RouteLLM** — [arXiv:2406.18665](https://arxiv.org/pdf/2406.18665), ICLR 2024
Trains a binary classifier on human preference data to route a query to a strong or weak model BEFORE generation (unlike reward modeling, which scores after generation). >2x cost savings on popular benchmarks. Distinction worth keeping in mind for Phyriager: routing (choose model up front) vs cascading (try cheap, escalate on failure) are different mechanisms; Phyriager's stated architecture ("local LLM planner selects/parameterizes C++ reflex modes; frontier tier invoked occasionally") is closer to a cascade/escalation model than a router, since the tiers are qualitatively different (real-time reflex vs. deliberative planning), not interchangeable general-purpose models.

**Reflexion** — [arXiv:2303.11366](https://arxiv.org/abs/2303.11366), NeurIPS 2023
Not a cost-tiering paper but the standard "reflection tier" reference: after an episode, the agent verbally reflects on the outcome and stores that reflection in an episodic memory buffer, referenced on the next trial, with no gradient updates. Directly applicable to a "graceful degradation when frontier budget is exhausted" mode — the local tactical tier can do a cheap Reflexion-style self-critique pass instead of escalating.

**AgileThinker / RealtimeGym** — [arXiv:2511.04898](https://arxiv.org/abs/2511.04898) ("Real-Time Reasoning Agents in Evolving Environments"; authors Yule Wen, Yixin Ye, Yanzhe Zhang, Diyi Yang, Hao Zhu)
This is the single most directly relevant paper found for FRONT 6. It benchmarks agents in time-pressured, evolving environments (Freeway, Snake, Overcooked-style tasks) and finds that neither a purely reactive agent (bounded/fast reasoning) nor a purely deliberative agent (long-form reasoning) dominates — reactive agents degrade under complexity, planning agents miss deadlines under time pressure. Its answer, AgileThinker, runs BOTH concurrently: a Planning thread continuously reasons over frozen game-state snapshots, and a Reactive thread activates only in the final `T_ℛ` time units of each environment step, and can read PARTIAL reasoning traces from the still-running planning thread via a "time-sharing protocol." There is explicitly no escalation trigger — it is always-on concurrency, not conditional escalation. It measures time via token count as a hardware-agnostic proxy, with a fitted linear relation `T = 0.0473·N + 334.55` seconds (R²=0.9986) between tokens generated and wall-clock time. Across all tested difficulty/time-pressure settings, AgileThinker beats both single-paradigm baselines, and the margin *grows* as time pressure and cognitive load increase (see numbers table above). Optimal reactive-thread token budgets varied by game (~5k tokens for Freeway, ~2k for Snake/Overcooked), underscoring that the fast/slow split point is domain-tunable, not universal.

**Real-time agent anomaly/stall detectors** (adjacent but relevant as escalation triggers):
- Trajectory Guard, [arXiv:2601.00516](https://arxiv.org/pdf/2601.00516): Siamese Recurrent Autoencoder detecting "wrong plan for task" or "malformed plan structure" at 32ms inference, 17-27x faster than an LLM-judge baseline — a candidate lightweight local gate for deciding when to escalate to a frontier tier, cheaper than asking an LLM to judge itself.
- LLM game-testing-agent stuck-detection, [arXiv:2509.22170](https://arxiv.org/pdf/2509.22170): progress detector — if state hasn't changed in *k* steps or a fixed time interval, trigger a reflective-reasoning handler.
- General agentic-AI failure-detection survey material (LumiMAS, [arXiv:2508.12412](https://arxiv.org/pdf/2508.12412); budget-aware agents literature) confirms "cumulative-cost / iteration-cap" and "state-unchanged-for-k-steps" are the two dominant practical trigger idioms in production agent frameworks (e.g. LiteLLM's `max_iterations`/`max_budget_per_session`).

## (b) Asynchronous planning — slow planner deliberates while fast layer executes the standing plan

**Classic robotics: the Three-Layer Architecture (3T)** — [Wikipedia](https://en.wikipedia.org/wiki/Three-layer_architecture), developed by R. James Firby at CMU/NASA Ames in the 1990s.
Reactive controller (ms-scale sensor-action loop) → Sequencer/Executive (hierarchical state machine translating planner output into reactive-skill invocations) → Deliberator (slow planning/reasoning over a world model). The sequencer is the load-bearing decoupling layer: it lets the deliberator run at its own pace without blocking the reactive loop. This is the direct architectural ancestor of "reflex / tactical / strategic."

**RAE + UPOM** — [arXiv:2010.01909](https://arxiv.org/abs/2010.01909) ("Deliberative Acting, Online Planning and Learning with Hierarchical Operational Models"), extended in [arXiv:2507.11345](https://arxiv.org/html/2507.11345) ("Acting and Planning with Hierarchical Operational Models on a Mobile Robot: A Study with RAE+UPOM")
RAE (Reactive Acting Engine, in the tradition of the PRS procedural-reasoning-system) executes in real time and, at decision points, consults a planner for guidance. UPOM is a UCT-like Monte Carlo planner whose rollouts are SIMULATIONS OF THE ACTOR'S OWN OPERATIONAL MODELS — i.e., planning and acting share one model, eliminating the classic descriptive-model/operational-model mismatch, and the planner runs asynchronously as background rollouts rather than blocking the actor. This is a strong structural precedent for "the frontier tier's plan should be expressed in terms the tactical/reflex tier already understands," not a separate abstraction the tactical tier has to translate.

**SayCan** — [arXiv:2204.01691](https://arxiv.org/abs/2204.01691)
LLM proposes candidate next steps in language; each candidate is scored by a learned affordance/value function (probability the skill succeeds from the current state); the product of LLM-plausibility × affordance-feasibility picks the next atomic skill. Directly analogous to "local tactical tier scores/parameterizes which C++ reflex mode to run."

**Inner Monologue** — [arXiv:2207.05608](https://arxiv.org/pdf/2207.05608)
Closes the loop by continually injecting environment/execution feedback into the LLM's planning prompt, improving long-horizon closed-loop reasoning — relevant to how the strategic tier's next call should be seeded with what happened since its last call (the "state digest," see (e)).

**Hierarchical Language Agent (HLA)** — [arXiv:2312.15224](https://arxiv.org/abs/2312.15224), AAMAS 2024, built for real-time human-AI coordination games
Nearly a direct blueprint for the requested 3-tier system: "Slow Mind" (proficient LLM, low frequency, reasons over full history, generates human-facing chat) → "Fast Mind" (lightweight LLM, medium frequency, emits macro-actions) → "Executor" (pre-defined reactive scripts, high frequency, converts macro-actions to atomic actions). Human studies show HLA gives faster responses and more consistent communication than single-tier baselines (exact deltas not extracted from the abstract-level fetch).

**Minecraft-specific precedents**:
- Voyager ([arXiv:2305.16291](https://arxiv.org/abs/2305.16291)): automatic curriculum (next-goal proposal) is called only after each task succeeds or fails — a milestone-triggered invocation pattern rather than continuous polling; skill library stores/retrieves JS functions by embedding similarity; iterative prompting loop runs up to 4 refinement rounds using environment feedback + execution errors + a second GPT-4 self-verifier call.
- Ghost in the Minecraft/GITM ([arXiv:2305.17144](https://arxiv.org/abs/2305.17144)): LLM Decomposer (goal→sub-goals, using external game-knowledge text) → LLM Planner (sub-goal→structured actions, adjusts on feedback) → LLM Interface (structured actions→keyboard/mouse ops); first agent to obtain all 262 Overworld tech-tree items.
- Mindcraft-CE / Andy-4.2 ([GitHub](https://github.com/mindcraft-ce/mindcraft-ce), [HuggingFace](https://huggingface.co/Mindcraft-CE/Andy-4.2)): an actively maintained open-source local-LLM Minecraft agent framework — Andy-4.2 is Qwen3.5-based with Gated Deltanet attention, runs on a single RTX 3090 at 256k context/8-bit, described as the first local model to earn a full diamond-armor set with zero human intervention. Uses modular XML prompt templates (`conversing.xml`, `coding.xml`, `bot_responder.xml`) and JSON bot-profiles, with a RAGManager/LanceDB vector store for memory retrieval. (Description-level only — I did not open the actual template files; see gaps.)

## (c) Cost-control patterns for a frontier strategic tier under a tight budget

**Prompt caching (official pricing, fetched live 2026-07-08):**
- Anthropic: cache write 5-min = 1.25x base input price; cache write 1-hour = 2x base input; cache READ (hit) = 0.1x base input. Up to 4 breakpoints per request; 1-hour caching needs NO beta header; minimum cacheable length 1,024 tokens for Sonnet/Opus 4.8-class models. Best practice (from the official guide): put the breakpoint at the end of the STATIC content block, leave the small per-call dynamic block uncached — putting the breakpoint on changing content (e.g., a timestamp) breaks the cache entirely, since the system does a 20-block-lookback hash match on the prefix. [Source](https://platform.claude.com/docs/en/build-with-claude/prompt-caching)
- OpenAI: caching is automatic (no opt-in) for prompts ≥1024 tokens; cached-input price is ~1/10th of standard input across the GPT-5 family (e.g. GPT-5.5 $0.50 cached vs $5.00 standard; GPT-5.4 $0.25 vs $2.50); retention up to 24h. [Source](https://developers.openai.com/api/docs/pricing)

**Batch/deferred processing:**
- Anthropic Message Batches API: flat 50% off both input and output tokens, results within 24h (often much faster in practice per third-party reports), and the discount STACKS with prompt caching — the official docs confirm stacking explicitly. [Source](https://platform.claude.com/docs/en/about-claude/pricing)
- OpenAI Batch API: same 50% off pattern, up to 50,000 requests / 200MB per batch file, ≤24h turnaround. [Source](https://developers.openai.com/api/docs/guides/batch)
- Batch is a poor fit for stall/milestone escalations that need a same-session answer, but a good fit for deferrable strategic work (e.g., an overnight/idle-time "review today's session, propose curriculum for tomorrow" Reflexion-style pass).

**Per-hour/session budget caps:**
- LiteLLM's `max_iterations` / `max_budget_per_session` pattern: budget stored in a virtual key's metadata, agent execution halts when cumulative cost crosses the cap. [Source](https://docs.litellm.ai/docs/a2a_iteration_budgets)
- General production guidance converges on: pre-estimate token cost before firing a call, enforce a hard daily/hourly spend cap independent of any single agent's internal accounting (bounds worst-case loss even if something inside the loop misbehaves). [Sources](https://www.truefoundry.com/blog/rate-limiting-ai-agents-preventing-llm-api-exhaustion), [Sources](https://arxiv.org/pdf/2606.04056) ("Token Budgets: An Empirical Catalog of 63 LLM-Agent Budget-Overrun Incidents").

**Invoke-on-milestone-only:** Voyager's automatic curriculum is the cleanest existing example — the expensive model is called exactly once per task boundary (success or failure), never on a fixed clock. This generalizes directly to "call the frontier tier when an advancement is earned/attempted, not every N seconds."

**Model-tier selection as a cost lever:** Given Anthropic's published price ladder (Haiku 4.5 $1/$5 → Sonnet 5 $2-3/$10-15 → Opus 4.8 $5/$25 → Fable 5 $10/$50), and OpenAI's (nano $0.20/$1.25 → mini $0.75/$4.50 → GPT-5.4 $2.50/$15 → GPT-5.5 $5/$30 → Pro $30/$180), routing routine strategic calls to a mid-tier model and reserving the top tier for rare hard calls is itself a major cost lever, independent of caching/batching — and matches the operator's own pre-existing budget convention noted in project memory (Sonnet default, Opus for hard cases, top-tier only for short supervision).

## (d) Frontier API latencies (2026) for a ~2-8k prompt / ~500-2k completion planning call

All numbers below are drawn from Artificial Analysis provider-benchmark pages (secondary aggregator of real measured API performance, cross-checked against official docs where possible) — see caveats in gaps.

| Regime | TTFT (time to first token) | Generation speed | Rough total for 500-2k output tokens |
|---|---|---|---|
| Claude, non-reasoning (Sonnet-4.5-class) | ~1.0-1.4s (best providers) to ~2s (general) | ~0.0125-0.015s/tok → ~65-80 tok/s | ~7-40s |
| Claude Opus 4.8, standard | not isolated cleanly from reasoning numbers | ~60-69 tok/s across providers | ~8-35s (inferred) |
| Claude, "adaptive reasoning, max effort" | ~32-142s TTFT depending on provider | n/a (dominated by TTFT) | 40s to several minutes |
| GPT-5.4, non/low-reasoning | sub-second to ~1s (OpenAI) | ~146.5 tok/s (OpenAI), 117.7 (Azure), 40.7 (Amazon) | ~5-20s |
| GPT-5.5, high reasoning | ~27.9s | ~62 tok/s | ~35-60s |
| GPT-5.4-mini (marketing claim, low confidence) | n/a | n/a | "4-6s typical" vs "8-12s" for full GPT-5.4 |
| Reasoning-effort scaling (secondary, task-specific) | n/a | n/a | low ~10.5s / medium ~28.8s / high ~65.6s mean total latency |

Sources: [Claude 4.5 Sonnet providers](https://artificialanalysis.ai/models/claude-4-5-sonnet/providers), [Claude Sonnet 4.6 providers](https://artificialanalysis.ai/models/claude-sonnet-4-6-adaptive/providers), [Claude Opus 4.8 providers](https://artificialanalysis.ai/models/claude-opus-4-8/providers), [GPT-5.4 providers](https://artificialanalysis.ai/models/gpt-5-4/providers), [GPT-5.5 (high) providers](https://artificialanalysis.ai/models/gpt-5-5-high/providers), GPT-5.4 mini/nano launch coverage ([OpenAI](https://openai.com/index/introducing-gpt-5-4-mini-and-nano/), [Microsoft Community Hub](https://techcommunity.microsoft.com/blog/azure-ai-foundry-blog/introducing-openai%E2%80%99s-gpt-5-4-mini-and-gpt-5-4-nano-for-low-latency-ai/4500569)).

**Practical read for Phyriager:** a non-reasoning or low-effort strategic call is entirely tolerable to run asynchronously alongside a few tactical cycles (~5-20s); a heavy reasoning call is tolerable ONLY if the async-handoff pattern in (b) is used, since 30s-few-minute latencies would be unacceptable if anything blocked on them. This is a strong argument for defaulting Tier 2 to non/low reasoning effort and reserving high/max effort for genuinely rare, non-urgent strategic decisions (e.g., "what's my long-term advancement route") rather than time-sensitive ones (e.g., "should I flee this fight").

## (e) Context/state summary formats for a stateless strategic tier

**Structured digest vs raw logs — the literature consistently favors structured, compact state:**
- "The Effect of State Representation on LLM Agent Behavior in Dynamic Routing Games" ([arXiv:2506.15624](https://arxiv.org/pdf/2506.15624)): proposes a 3-axis framework for state representation (action informativeness, reward informativeness, prompting style/compression); finds summarized/tabular prompting (vs full-chat history) reduces context usage and enforces a more structured, meta-learning-style prompt.
- LLM-State ([arXiv:2311.17406](https://arxiv.org/pdf/2311.17406)): task-specific, expandable dictionary/key-value representation — many object entries with attributes, plus one retrospective-summary entry reasoning about history. This is a strong template match for a Minecraft state digest: {advancements: {...}, inventory: {...}, position/biome/time: {...}, threats(perception-gated): [...], recent_events: [...]}.
- ContextWeaver ([arXiv:2604.23069](https://arxiv.org/html/2604.23069v1)): maintains a dependency graph of logical/causal relationships between context items and produces compact dependency-path summaries under token constraints — relevant if the digest ever needs to explain *why* a threat/goal matters, not just list it.
- Long-horizon summarization-based context compaction for multi-turn RL ([arXiv referenced via search, SUPO](https://miaolu3.github.io/ArXiv_SUPO.pdf)): periodically compress tool-use/action history into concise LLM-generated summaries as part of the policy itself.

**Game-agent precedents for the actual digest content:** Voyager's prompt combines current inventory/state + top-5 retrieved relevant skills + execution feedback/errors; GITM's structured-action interface is inherently a compact symbolic representation, not raw sensor/log data; Inner Monologue explicitly argues that injecting terse environment/execution feedback (not full logs) into the prompt is what drives closed-loop improvement.

**Caching interacts directly with digest design (see (c)):** because Anthropic's official guidance is "cache the static prefix, leave the small dynamic suffix uncached," the state digest should be architected as a small, append/replace-friendly JSON block placed AFTER a large, mostly-static system block (advancement tree, crafting knowledge, playbook/rules) — this makes every strategic call cheap (only the small dynamic digest is billed at full price; the large static context is billed at 0.1x after the first call in the cache window) while keeping the prompt inside the requested 2-8k-token budget.

## Recommended 3-tier wiring for Phyriager (synthesis)

```
Tier 0  REFLEX      C++, no LLM, continuous (ms-scale)
        ~= HLA "Executor" / 3T "reactive controller"
        dodging, pathing corrections, immediate hazard reaction

Tier 1  TACTICAL     local LLM (Ollama, 1080 Ti), medium cadence /
        on-macro-action-completion
        ~= HLA "Fast Mind" / 3T "sequencer" / SayCan's affordance-gated
           skill selection
        selects & parameterizes which C++ reflex mode runs; carries the
        "standing plan" handed down by Tier 2 between strategic calls

Tier 2  STRATEGIC    frontier API, invoked ONLY on trigger, ASYNC
        ~= HLA "Slow Mind" / 3T "deliberator" / RAE's planner consult /
           Voyager's automatic curriculum
        Triggers: milestone (advancement/goal complete-or-failed),
                  stall/anomaly (no progress in k cycles / T minutes,
                  cheap local Trajectory-Guard-style gate before
                  spending an LLM call to confirm), low-confidence /
                  novel-state flag from Tier 1, backstop staleness timer
                  — all subordinate to a hard per-hour/day budget cap
        Handoff: fire-and-continue (RAE+UPOM / AgileThinker style) —
                  Tier 1 keeps running the last standing plan while the
                  call is in flight (5-90s typical); response merges in
                  as a priority patch to the goal stack, not a blocking
                  replace; concurrent in-flight calls are coalesced/
                  debounced, never duplicated
        Prompt:   large STATIC system block (advancement tree, tech
                  knowledge, playbook) behind a 1h cache breakpoint +
                  small DYNAMIC state digest (LLM-State-style JSON: 
                  advancements, inventory, position/biome/time, 
                  perception-gated threats, recent milestones) appended
                  uncached — keeps cost near cache-hit rates every call
        Model:    default mid-tier (Sonnet-5/GPT-5.4 class, non/low
                  reasoning effort) for routine milestone calls;
                  escalate within Tier 2 itself to the top tier
                  (Opus/Fable/GPT-5.5-class, higher reasoning effort)
                  only for a small number of hard decisions; defer
                  genuinely non-urgent strategic work (curriculum
                  planning, post-session review) to the Batch API
```

