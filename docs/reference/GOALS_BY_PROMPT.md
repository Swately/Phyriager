# Goals by prompt

> **Status:** `shipping` (2026-08-08). **Audience:** the operator + LLM sessions.
> **What changed:** the advancement frontier stopped being the agent's default source of purpose.
> It is now one selectable mode. Purpose comes from a queue of requests that carry who asked and
> in what words.

## Why

The agent was tied to the achievement tree: whenever no operator goal stood, the goal cascade in
`brain/src/phyriager_brain.cpp` fell through to `world_graph.next_goal(perception, adv_done, …)`
(`goal_why = "frontier"`), cost-picking the cheapest reachable advancement. That is a fine demo of
a tech-tree drive and a poor fit for an agent someone talks to.

## The three modes

`{"op":"goalmode","mode":"prompt|advancement|off"}` — persisted in `state/standing_toggles.json`,
so it survives a brain restart. A toggle that resets on redeploy would silently hand purpose back
to the frontier.

| mode | where purpose comes from when the queue is empty |
|---|---|
| **`prompt`** (default) | nothing autonomous *except self-sustenance* — bootstrap tools and maintenance still select, because an agent that cannot keep a pickaxe cannot honour a request either |
| `advancement` | the legacy full cascade: frontier + never-Done backstop. Kept as the demo |
| `off` | the queue and nothing else; an empty queue means no objective |

## The queue

`{"op":"goal","item":"<name>","count":N,"intent":"<the words>","who":"<name>","source":"operator|player"}`

Depth 4, FIFO, **no eviction**: a full queue refuses the new request rather than dropping the
oldest — an agent that accepts a request and then forgets it is worse than one that says it is
busy, and the caller can relay the refusal. `"replace":true` restores the old
one-standing-goal-overwritten-in-place behaviour for scripts that want it.

Each entry carries:

| field | why it exists |
|---|---|
| `item`, `count` | what the planner actually pursues (resolved against the item table) |
| `id` | the handle the completion record comes back under |
| `intent` | the request in the words it was asked — for narration and audit, never parsed |
| `source`, `who` | **provenance.** `source` defaults to `operator`; only an explicit `"source":"player"` marks it as coming from someone else. Defaulting the other way would silently grant a stranger operator trust |
| `created` | the game tick at intake |

The head outranks every autonomous source. It does **not** outrank survival — the drives preempt at
the arbitration layer exactly as before.

**Retirement is automatic:** when the held count reaches `count`, the head is popped, a typed
completion record lands in the outbox (`"routine":"prompt_goal"`), and the next request is promoted
in the same tick. Without that the queue would stall on a finished goal and the agent would look
done while three requests waited.

`{"op":"clear"}` empties the queue.

## Reading it back

`/agent.json` → `activity.goal.why` names the selecting branch:

| `why` | meaning |
|---|---|
| `prompt` | the head of the queue, asked through the operator channel |
| `prompt-player` | the head of the queue, asked by a named player |
| `prompt-done` | the queue just emptied |
| `bootstrap` / `maintenance` | self-sustenance selected (still live in `prompt` mode) |
| `frontier` / `backstop` | the advancement drive — only reachable in `advancement` mode |
| `goals-off` | mode is `off` |
| `manual` / `paused` | the goal is zeroed regardless of the queue (see below) |

## The catch worth knowing

**In `manual` mode a prompt goal is accepted but not pursued.** Manual zeroes the goal after the
cascade, by design (routines only, drives stood down). The queue still records the request, so the
sequence is: enqueue while manual → `{"op":"auto"}` when you want it acted on.

## What this does NOT do

The goal ABI is still **item + count**. "sígueme", "quédate aquí", "ayúdame a construir esto" do not
fit and must go through routines/composites or a new op. And nothing here translates natural
language into an item id — that is the chat layer's job; this document is the contract it writes to.

Verified live 2026-08-08 (outbox acks, quoted): `{"op":"goalmode","mode":"prompt"}` →
`"mode":"prompt"`; then `oak_log` → `"goal_id":1,"queued":1,"source":"operator","who":"Swately"`;
then `cobblestone` → `"goal_id":2,"queued":2` — enqueued behind the first, not overwriting it.

Made with my soul - Swately <3
