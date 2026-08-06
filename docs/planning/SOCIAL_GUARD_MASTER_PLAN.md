# SOCIAL_GUARD_MASTER_PLAN — the chat-facing operator with a guard layer

**Plan tier:** **Tier 2** (PLAN_TIER §1.1.3 — chat is untrusted input reaching an LLM with
actuation; the guard layer is the mitigation, and mitigations bearing on a security surface get
a risk register). **Status:** `designed`, nothing built. **Governing contract:** `../VISION.md`
§5 (trust boundary) + `../../role/PHYRIAGER_ROLE.md`. **Date:** 2026-08-06.

---

## §1 — What this adds

Phyriager wanders autonomously when idle (explore drive + advancement curriculum — already works).
This plan makes it **social AND safe against chat**: it reads server chat, greets people, answers
when addressed, accepts tasks from authorized players — and resists insults, jailbreaks, and prompt
injection the way Meta's WhatsApp bot did, via a **dedicated guard model in front of the operator**.

Operator's framing, adopted verbatim: cheap, local-capable eventually, but for now use Claude models
(or agents this session spawns) so hallucination and budget don't corrupt the implementation-and-
affinity phase. Local models (Llama Guard / Prompt Guard class) are the eventual target, not now.

## §2 — The three layers (defense in depth, verified pattern)

Each catches what the previous misses; no single point of failure.

1. **GUARD** — a cheap classifier on EVERY inbound chat line, before it reaches the operator's
   context. Classifies: benign / abuse / injection-attempt / task-request. Real, standard pattern
   (Meta Llama Guard + Prompt Guard; the WhatsApp-bot resistance is this). The router ALREADY has
   the cheap tier for it: **Haiku = guard.**
2. **OPERATOR** — the capable model, wakes only on guard-passed lines that warrant action. Decides
   and acts under `PHYRIAGER_ROLE.md`: openly a bot, PVE-only, refuses out loud. **Sonnet/Opus =
   operator.** (The router already has Sonnet as the deep tier.)
3. **CAPABILITY BOUND** — even a fooled operator cannot authorize a cheat: the actuation channel
   (OperatorInbox ops: goal/clear/pause/resume/say) has no give/tp/setblock to invoke (SR6). Chat
   cannot widen it.

## §3 — Observe vs Instruct (from VISION §5.1, this is the wiring)

- **Observe** (all players): chat enters as ambient perception. The social layer may greet anyone.
  The guard still filters what reaches the operator's context (abuse is dropped, not forwarded raw).
- **Instruct** (UUID allowlist only): a guard-passed, allowlisted line MAY become an OperatorInbox
  `goal`. T0 default for the unlisted — heard, never obeyed. Keyed on UUID, never display name.

## §4 — What already exists (do NOT rebuild)

- **OperatorInbox** (shipped, verified live 97afc50): the operator's HANDS. The social loop writes
  `say` for greetings and `goal` for accepted tasks. This is the output side, done.
- **The view bridge `/status.json`** (running on OMEN :8877): the operator's EYES.
- **llm_router.py**: two-tier (Haiku/Sonnet) with a $/hour cap and Ollama-impersonation — the guard
  and operator both route through it. Add prompt-caching before any paid run (the system prompt is
  the repeated prefix; still uncached — see logbook/SERVERBOT S9).
- **role/PHYRIAGER_ROLE.md**: the operator's constitution.

## §5 — What must be built

- **CHAT CAPTURE in the mod** (client-side): a chat-receive hook → new perception carrier with
  {sender UUID, display name, message, tick}. UUID mandatory (SR2). This is the missing INPUT hand.
  Likely an ABI bump (chat is variable-length/bursty — use a stream ring like ChatRingEvent, NOT a
  fixed RawPerception field; note ChatRingEvent is currently OCCUPIED by the synthetic ENV
  observation — disambiguate first, see SERVERBOT S6a).
- **The guard prompt + call**: classify each inbound line; the router's Haiku tier.
- **The operator loop**: poll status + guard-passed chat → decide → write OperatorInbox. Runs on
  the OMEN (operator wants it client-side; today it's a Claude API call via the router).
- **The social/idle behavior**: greet on approach; the autonomy (wander) is already the idle default.

## §6 — Honest caveats (must survive into the build)

- No filter is perfect — there is published work on evading these guardrails. This REDUCES risk
  substantially; it does not eliminate it. Meta's bot "resisting" = held against attacks TRIED.
- Cost: up to 2 LLM calls per chat interaction (guard + operator). Haiku-as-guard keeps it cheap.
- Privacy (SR4): third-party chat entering a prompt leaves toward the model provider. A social bot
  on a peopled server means strangers' messages go to the API — operator decision, tell the players.

## §7 — Risk register (to be written before P-implement)

Inherits VISION §5 + SERVERBOT SR1-SR6. New rows the guard introduces: guard false-negative (attack
passes), guard false-positive (benign dropped → bot seems rude/mute), guard-as-injection-target
(the classifier prompt is itself attackable), cost blow-out under chat flood. All open at design.

## §8 — Sequencing

The menu primitive (respawn/craft/chest — the OTHER open thread) is independent of this and closer
to "make the body whole". Reasonable to do that FIRST (a bot that dies and can't respawn is a poor
social presence), then this. But they don't block each other. Operator's call.
