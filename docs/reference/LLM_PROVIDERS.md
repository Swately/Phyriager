# LLM providers — connecting any model, local or hosted

> **Status:** `shipping` (2026-08-08). **Audience:** the operator + LLM sessions.
> **What this is:** the one place a model is chosen. It replaced a hardcoded table of two.

## The shape of the system (why the config lives here and not in the brain)

The C++ brain speaks exactly one dialect — Ollama's `/api/chat` — and its HTTP helper
(`brain/src/VoyagerPlannerLogic.cpp:321-360`) sets **only** `Content-Type`. It cannot send an
`Authorization` or `x-api-key` header at all. So any model behind a key is unreachable from the
brain by construction, and the seam that reaches it must live outside the process.

That seam is `tools/llm_router.py`: a process that impersonates Ollama on `127.0.0.1:11500`,
accepts the request the brain already sends, and forwards it to whatever provider the table names.
The brain needs no change and no rebuild to change model — it is already pointed at the router:

```
[brain] LLM: model='qwen3:14b' endpoint='http://127.0.0.1:11500/api/chat'
```

There are **two seats** an LLM can occupy, and they share this table:

| Seat | Who runs it | What the model does |
|---|---|---|
| Brain planner | `llm_router.py`, called by the C++ brain | picks the next tool call inside the agent loop |
| **Player** | `tools/operator_loop.py` | observes `/agent.json`, decides, POSTs to `/control` — the seat `docs/VISION.md` calls "any LLM" |

## The file

`state/llm_providers.json` — `state/` is git-ignored wholesale (`.gitignore:11`), so the file never
reaches the repo. It stores the **name of the environment variable** holding a key, never a key.

```json
{
  "default": "local",
  "roles": { "local": "local", "escalate": "gpt", "deep": "gpt" },
  "providers": {
    "local":    { "wire": "ollama", "base": "http://127.0.0.1:11434", "path": "/api/chat",
                  "model": "qwen3:14b" },
    "lmstudio": { "wire": "openai", "base": "http://127.0.0.1:1234",
                  "path": "/v1/chat/completions", "model": "whatever-is-loaded" },
    "gpt":      { "wire": "openai", "base": "https://api.openai.com",
                  "path": "/v1/chat/completions", "model": "<model-id>",
                  "key_env": "OPENAI_API_KEY", "usd_per_mtok": [2.5, 10.0],
                  "max_tokens_field": "max_completion_tokens", "on_error": "fallback:local" },
    "sonnet":   { "wire": "anthropic", "model": "claude-sonnet-5",
                  "key_env": "ANTHROPIC_API_KEY" }
  }
}
```

Fields: `wire` (`ollama` | `anthropic` | `openai`) · `base` (required for `openai`; `anthropic`
defaults to the official host; `ollama` defaults to the router's local upstream) · `path` ·
`model` · `key_env` · `usd_per_mtok` `[in, out]` (omit for a local model — it is free, so it never
trips the cap) · `max_tokens` · `max_tokens_field` (newer hosted models renamed it to
`max_completion_tokens`; local runtimes want `max_tokens`) · `on_error`
(`fallback` default | `fail` | `fallback:<provider>`).

`roles` is the indirection that keeps policy and identity apart: `decide_route()` decides **when**
to escalate; the table decides **who** answers. The role names the policy asks for are `local`,
`escalate` and `deep`.

**No file = the built-in defaults**, which reproduce the previous behaviour exactly (local Ollama +
Anthropic Haiku/Sonnet). A file that is invalid is refused **loudly** on stderr and the previous
table stays in force — it never half-applies. A valid file is re-read when its mtime moves, so
swapping a model needs no restart of anything.

## Swapping a model

Edit one line. To move the player seat from a hosted model to one on your own machine:

```json
"roles": { "local": "local", "escalate": "local", "deep": "local" }
```

Who is answering right now: `curl http://127.0.0.1:11500/providers.json` — it lists every provider,
its wire and model, and whether its key variable is **present** (never the key itself).

## Measuring whether a model can actually play

"Any LLM" means any model that can emit tool calls and do the minimum analysis. HTTP 200 proves
nothing, and a model that writes an elegant paragraph instead of calling a tool cannot play at all.
The probe measures exactly that, and needs no key for a local model:

```
python tools/llm_router.py --selftest-provider local
```

Three synthetic observations in the shape the brain composes (explicit goal · a gap ahead with
blocks in inventory · nothing known), each sent with a real subset of the tool catalog, scored on
three binary facts:

| mark | meaning |
|---|---|
| `emitted` | a tool call came back at all — the hard floor: no call, no play |
| `named` | the tool chosen is in the accepted set for that situation |
| `args_ok` | the arguments parse and carry the schema's required keys |

Score is out of 3N; `CAN DRIVE` requires `emitted` **and** `args_ok` on every case. It measures
fitness to **act**, not intelligence — it does not predict whether the model plays *well*.

## Playing a remote Phyriager from your own machine

The player loop already takes its target as an argument, so the model can run on one machine and
the agent on another:

```
python tools/operator_loop.py --base-url http://192.168.100.63:8877 --token <token> --model local
```

`--model` is resolved against this table first (a provider **or** a role name); only a name absent
from the table is treated as an Anthropic tier id.

## What this does not solve

The brain composes `[system, user]` and no assistant/tool history — multi-turn memory is a declared
TODO in `VoyagerPlannerLogic.cpp`. Tool-call *quality* across providers is unmeasured beyond the
probe above. And with manual mode standing, the brain planner makes no calls at all, so the table is
exercised only through the player seat.

Made with my soul - Swately <3
