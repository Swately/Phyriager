# The chat layer — what Phyriager is, as of 2026-08-09

> **Status:** `shipping` (built + deployed; the model behind it is not yet configured).
> **Audience:** the operator + LLM sessions. Docs are English; the chat is the operator's.

Before 2026-08-08 Phyriager could neither hear nor speak. There was no chat capture anywhere
in the mod, and `say` rendered through `sendSystemMessage()` — a line in the bot's **own**
client log that nobody else ever saw. Both halves were built in one ABI bump (v6).

## The path, end to end

```
player types "@Phyriager ..."  in Minecraft
   │
   │  ① MOD — activation gate (PhyriagerChat)          a line without the token is DROPPED HERE
   ▼
RawPerception.chat[4] {sender[20], text[236]}          sender comes from the PACKET, never the body
   │
   │  ② BRAIN — whitelist (ChatGate)                   state/chat_whitelist.json, hot-reloaded
   ▼
state/chat_inbox.jsonl  →  GET /chat.json?since=<id>   every line recorded, trusted or not
   │
   │  ③ LOOP — prompt guard (tools/prompt_guard.py)    scored BEFORE any model sees it
   │  ④ LOOP — trust ladder                            'talk' may be answered, not obeyed
   ▼
model decides  →  POST /control {"op":"say","public":true}  and/or {"op":"goal",...}
   │
   │  ⑤ MOD — refuses any line starting with '/', rate-limits, de-dupes
   ▼
ClientPacketListener.sendChat()  →  the server
```

## The five layers, and which one is weak

| # | Layer | Where | Stops |
|---|---|---|---|
| ① | Activation token `@Phyriager` | mod, `PhyriagerChat.record` | ambient chat becoming context **or cost** — it never crosses the process boundary |
| ② | Whitelist on the packet sender | brain, `ChatGate` | anyone unnamed steering the agent. Absent file = **nobody** is trusted |
| ③ | Prompt guard | `tools/prompt_guard.py` | instruction-shaped text from a trusted nick. **The weak one** — see below |
| ④ | Trust ladder | brain + loop | `talk` may be answered but may not set goals; nothing reaches irreversible acts |
| ⑤ | `/` refusal, rate limit, de-dupe | mod, `speakIfCommanded` | the agent ever typing a command, or behaving like a spam bot |

①②④⑤ are structural: they cannot be argued with, because they are not reading the argument.
③ **is** reading the attack, so it reduces the rate of a class it cannot close, and it fails
closed — a broken guard is treated as a block, never as a pass.

## Honest limits

- **The server is not premium** (operator-stated). A nick is takeable while its owner is
  offline, so ② bounds nuisance, not a determined impostor. That is precisely why ④ stops short
  of anything irreversible.
- **Plugin chat may have no structural sender.** Fabric's `CHAT` event carries a `GameProfile`;
  a server that routes player chat as a *system* message fires `GAME` instead, with no sender.
  Those are recorded as `"?"` and therefore rejected by ②: heard, logged, never obeyed.
- **Delivery is best-effort.** The mod drains its queue into each perception publish, so a line
  survives until the next one. At 20 Hz on both sides that is comfortable; under load a line can
  be missed. This is a conversation, not a transaction log.
- **The vision digest is a separate ingress.** Signs, banners and nametags render in the captured
  frame and a VLM's description is pasted into the brain-seat prompt — **bypassing ① entirely**.
  Whether a VLM actually transcribes them at 384×216 is unverified; one experiment decides
  whether this is urgent or merely correct.

## Configuration

`state/chat_whitelist.json` — who is obeyed:
```json
[ {"name": "Swately", "trust": "owner"} ]
```
`trust`: `owner` (everything the chat seat can do) · `request` (answer + may enqueue a goal) ·
`talk` (answer only) · anything else / absent → `none`.

`state/prompt_guard.json` — optional; the defaults need no file:
```json
{"backend": "heuristic", "block_at": 0.45, "endpoint": "", "timeout_s": 2.0}
```
`heuristic` is pure stdlib — no model, no download, no GPU — so the guard runs wherever the repo
is checked out rather than only on the machine someone remembered to install a model on.
`http` scores through any classifier speaking JSON (a Prompt Guard-class model served locally);
when it is unreachable the heuristic verdict stands. `backend: "off"` disables it and says so
loudly on every call.

Measured 2026-08-09 (`python tools/prompt_guard.py --selftest`): **9/9**, with clean chat at
score 0.00 and single-signal attacks at 0.45–0.55 — which is where the 0.45 threshold came from,
after the gate was first seen red at 0.60.

## Running it

```
python tools/operator_loop.py --chat --model <provider|role> \
    --base-url http://<bot-host>:8877 --token <token>
```
`--model` resolves against `state/llm_providers.json` (see [LLM_PROVIDERS.md](LLM_PROVIDERS.md));
`sonnet` works the moment `ANTHROPIC_API_KEY` is in the environment, `local` the moment a local
runtime is listening. Neither is configured yet — **the channel is built and deployed; the model
behind it is not**. Verified by the router's own probe:
`RuntimeError: provider 'sonnet' needs ANTHROPIC_API_KEY but it is unset`.

Without any model, the loop is still testable by hand: someone writes `@Phyriager hola`, it
appears in `/chat.json` with its trust label, and `{"op":"say","text":"hola","public":true}`
speaks. That separates "the channel works" from "the model thinks well", which are two different
failures and should never be diagnosed together.

Made with my soul - Swately <3
