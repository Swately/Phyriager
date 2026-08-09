#!/usr/bin/env python3
"""
llm_router.py — Phyriager LLM tier router (Ollama-impersonating proxy).

Operator decision (2026-07-08): local models handle narrow concrete actions;
REAL decisions escalate to Anthropic API models. The brain (VoyagerPlannerLogic)
must NOT change — it speaks Ollama's /api/chat protocol to
PHYRIAGER_OLLAMA_ENDPOINT. This process impersonates that endpoint on
127.0.0.1:11500 and routes each request:

  brain ──POST /api/chat──▶ llm_router :11500 ─┬─▶ real Ollama (ROUTER_LOCAL)   [LOCAL path]
                                               └─▶ Anthropic Messages API v1    [ANTHROPIC path]

Wire contract mirrored byte-faithfully (found first-hand in the brain source):

  REQUEST  the brain composes  (brain/src/VoyagerPlannerLogic.cpp:496-514):
    {"model":"<tag>","messages":[{"role":"system","content":...},
     {"role":"user","content":...}],"tools":[{"type":"function",
     "function":{"name":...,"description":...,"parameters":{...}}}],
     "stream":false,"think":false}
    (tools field is OMITTED when the tool set is empty; tool schema shape from
     brain/src/tools/ToolCatalog.cpp:25-33)

  RESPONSE the brain parses  (normalise_ollama_response:406-468 +
     parse_tool_calls:709-796):  real Ollama /api/chat non-streaming shape
    {"message":{"role":"assistant","content":"...","tool_calls":[
       {"function":{"name":"...","arguments":{...}}}]}}
    The brain accepts tool_call `arguments` as a NATIVE JSON OBJECT
    (VoyagerPlannerLogic.cpp:767-791) — not an escaped string. This proxy emits
    the object form on both paths.

LOCAL path is a byte-faithful passthrough: the raw request bytes are forwarded
to the real Ollama and the raw response bytes + status + content-type are
returned unchanged. The routing decision only *reads* the parsed request; it
never rewrites the local wire bytes.

ANTHROPIC path translates the Ollama request into an Anthropic Messages API v1
request (tools JSON-schema translated into Anthropic `tools`, the system message
lifted to the top-level `system` field), then translates the `tool_use` response
back into Ollama's `message.tool_calls[{function:{name, arguments:<object>}}]`.

Stdlib only. Never crashes the brain: any internal error falls back to LOCAL and
the brain always receives a well-formed Ollama response.

Env:
  ROUTER_LOCAL            base URL of the real Ollama  (default http://localhost:11435)
  ANTHROPIC_API_KEY       API key; if ABSENT -> logged loudly once, route ALL local
  ROUTER_BUDGET_USD_HOUR  hard cap $/rolling-hour on Anthropic spend (default 0.50)
  ROUTER_LOG              JSONL telemetry (default G:/Phyriager/telemetry/router_log.jsonl)
  ROUTER_BIND            host:port to listen on (default 127.0.0.1:11500)
  ANTHROPIC_BASE_URL      Anthropic API base (default https://api.anthropic.com; tests override)
"""

from __future__ import annotations

import phyriager_paths
import http.client
import http.server
import json
import os
import socket
import sys
import threading
import time
from collections import deque
from datetime import date, datetime, timezone
from urllib.parse import urlsplit

# ─────────────────────────────────────────────────────────────────────────────
# Routing policy — named constants (the whole point of the router lives here)
# ─────────────────────────────────────────────────────────────────────────────

# A request escalates to Anthropic when the observation digest looks like a REAL
# decision rather than a routine single-step tool selection. Any one trigger fires.

# (1) Stall / stuck markers. `vision[inspect]:` is injected ONLY after the brain's
#     stuck-position arbiter crossed threshold and ran an INSPECT cycle
#     (VoyagerPlannerLogic.cpp:976) — the strongest honest stall signal available
#     in the digest. Plain "stuck"/"stall" cover free-text ENV/chat lines.
STALL_MARKERS = ("vision[inspect]:", "stuck", "stall", "no progress", "cannot reach")

# (2) Prior-failed-attempt markers. The dispatch/telemetry vocabulary that shows a
#     previous action did not achieve its effect (surfaced into ENV/chat or lessons).
FAILED_ATTEMPT_MARKERS = (
    "fn-returned-false", "failed", "could not", "couldn't", "unreachable",
    "retry", "gave up", "blocked", "timed out", "timeout",
)

# (3) "lessons:" digest block (compose_lessons_block, Lessons.hpp:172) that carries a
#     failure/avoid lesson = a measured contradiction with the naive next step.
LESSONS_MARKER = "lessons:"
LESSONS_CONTRADICTION_MARKERS = ("avoid", "do not", "don't", "failed", "instead", "never")

# (4) Oversized digest = complex context the local model tends to mishandle.
MSG_LEN_ESCALATE_THRESHOLD = 6000  # chars of the composed user/observation content

# (5) Explicit operator/agent escalation request.
ESCALATE_MARKER = "escalate"

# Anthropic tier selection. Routine escalations -> Haiku; deep stalls / repeated
# failures -> Sonnet. Model IDs are the exact strings the operator specified and
# are valid per the Anthropic model catalog (Haiku 4.5 dated snapshot; Sonnet 5 alias).
MODEL_HAIKU = "claude-haiku-4-5-20251001"
MODEL_SONNET = "claude-sonnet-5"

# Sonnet-tier gates: a stall of level>=3, or >=2 distinct repeated-failure markers.
SONNET_STALL_LEVEL = 3
SONNET_REPEATED_FAILURES = 2

# Anthropic request shaping. Tool selection is short; a small cap keeps it cheap and
# under HTTP timeouts. Thinking is disabled on the Sonnet path (accepted on Sonnet 5)
# so the router stays fast; Haiku 4.5 has no thinking/effort surface — omit it.
ANTHROPIC_MAX_TOKENS = 1024
ANTHROPIC_VERSION = "2023-06-01"

# ─────────────────────────────────────────────────────────────────────────────
# Pricing constants — named + dated (source: Anthropic pricing table, cached
# 2026-06-24, per the claude-api skill). Used ONLY for budget accounting.
# ─────────────────────────────────────────────────────────────────────────────
PRICE_TABLE_AS_OF = "2026-06-24"
# Haiku 4.5: $1.00 / $5.00 per 1M input/output tokens.
PRICE_HAIKU_IN_PER_MTOK = 1.00
PRICE_HAIKU_OUT_PER_MTOK = 5.00
# Sonnet 5: standard $3.00 / $15.00; introductory $2.00 / $10.00 through 2026-08-31.
PRICE_SONNET_IN_STD_PER_MTOK = 3.00
PRICE_SONNET_OUT_STD_PER_MTOK = 15.00
PRICE_SONNET_IN_INTRO_PER_MTOK = 2.00
PRICE_SONNET_OUT_INTRO_PER_MTOK = 10.00
SONNET_INTRO_UNTIL = date(2026, 8, 31)

# Timeouts for the Anthropic call.
ANTHROPIC_CONNECT_TIMEOUT_S = 10
ANTHROPIC_TOTAL_TIMEOUT_S = 60
LOCAL_TIMEOUT_S = 300  # matches the brain's kDefaultTimeoutSeconds


# ─────────────────────────────────────────────────────────────────────────────
# Pure helpers — routing + translation (unit-tested directly)
# ─────────────────────────────────────────────────────────────────────────────

def _observation_text(req: dict) -> str:
    """Concatenate the non-system message content — the observation digest the
    routing policy inspects. Lower-cased for marker matching."""
    parts = []
    for m in req.get("messages", []) or []:
        if not isinstance(m, dict):
            continue
        if m.get("role") == "system":
            continue
        c = m.get("content", "")
        if isinstance(c, str):
            parts.append(c)
        elif isinstance(c, list):  # defensive: content-block form
            for blk in c:
                if isinstance(blk, dict) and isinstance(blk.get("text"), str):
                    parts.append(blk["text"])
    return "\n".join(parts)


def _count_markers(text_lc: str, markers) -> int:
    return sum(text_lc.count(m) for m in markers)


def stall_level(text_lc: str) -> int:
    """Heuristic stall severity from the digest. Prefers an explicit 'level N'
    token; otherwise counts distinct escalation signals present."""
    # Explicit "level N" / "stall level N".
    idx = text_lc.find("level")
    if idx != -1:
        tail = text_lc[idx + len("level"):idx + len("level") + 6]
        digits = "".join(ch for ch in tail if ch.isdigit())
        if digits:
            try:
                return int(digits[:2])
            except ValueError:
                pass
    signals = 0
    if any(m in text_lc for m in STALL_MARKERS):
        signals += 1
    if "vision[inspect]:" in text_lc:
        signals += 1  # inspect is a *confirmed* stuck escalation, weight it extra
    fails = _count_markers(text_lc, FAILED_ATTEMPT_MARKERS)
    signals += min(fails, 3)
    return signals


def decide_route(req: dict, *, has_api_key: bool, over_budget: bool):
    """Return (target, tier, reason).

      target : "local" | "anthropic"
      tier   : None | MODEL_HAIKU | MODEL_SONNET
      reason : short machine string for the JSONL log
    """
    if not has_api_key:
        return ("local", None, "no-api-key")
    if over_budget:
        return ("local", None, "budget-cap")

    text = _observation_text(req)
    text_lc = text.lower()

    triggers = []
    if ESCALATE_MARKER in text_lc:
        triggers.append("escalate-marker")
    if any(m in text_lc for m in STALL_MARKERS):
        triggers.append("stall-marker")
    failed_ct = _count_markers(text_lc, FAILED_ATTEMPT_MARKERS)
    if failed_ct > 0:
        triggers.append("failed-attempt")
    if LESSONS_MARKER in text_lc and any(
        m in text_lc for m in LESSONS_CONTRADICTION_MARKERS
    ):
        triggers.append("lessons-contradiction")
    if len(text) > MSG_LEN_ESCALATE_THRESHOLD:
        triggers.append("msg-too-long")

    if not triggers:
        return ("local", None, "single-step-concrete")

    # Escalate. Pick tier by severity.
    level = stall_level(text_lc)
    if level >= SONNET_STALL_LEVEL or failed_ct >= SONNET_REPEATED_FAILURES:
        tier = MODEL_SONNET
    else:
        tier = MODEL_HAIKU
    return ("anthropic", tier, "+".join(triggers))


def ollama_to_anthropic(req: dict, model: str) -> dict:
    """Translate an Ollama /api/chat request into an Anthropic Messages API v1
    request. System messages are lifted to the top-level `system` field; Ollama
    `tools` [{type:function,function:{name,description,parameters}}] become
    Anthropic `tools` [{name,description,input_schema}]."""
    system_parts = []
    messages = []
    for m in req.get("messages", []) or []:
        if not isinstance(m, dict):
            continue
        role = m.get("role")
        content = m.get("content", "")
        if role == "system":
            if isinstance(content, str) and content:
                system_parts.append(content)
            continue
        # user / assistant text turns pass through as plain-string content.
        if role in ("user", "assistant"):
            messages.append({"role": role, "content": content if isinstance(content, str) else ""})

    # Anthropic requires a non-empty messages array starting with a user turn.
    if not messages:
        messages = [{"role": "user", "content": _observation_text(req) or "(no observation)"}]

    out = {
        "model": model,
        "max_tokens": ANTHROPIC_MAX_TOKENS,
        "messages": messages,
    }
    if system_parts:
        out["system"] = "\n\n".join(system_parts)

    tools = []
    for t in req.get("tools", []) or []:
        if not isinstance(t, dict):
            continue
        fn = t.get("function") if t.get("type") == "function" else t
        if not isinstance(fn, dict) or "name" not in fn:
            continue
        schema = fn.get("parameters") or {"type": "object", "properties": {}}
        atool = {"name": fn["name"], "input_schema": schema}
        if fn.get("description"):
            atool["description"] = fn["description"]
        tools.append(atool)
    if tools:
        out["tools"] = tools

    # Keep the router fast: no adaptive-thinking spend on the Sonnet path.
    # (Sonnet 5 accepts {"type":"disabled"}; Haiku 4.5 has no thinking surface.)
    if model == MODEL_SONNET:
        out["thinking"] = {"type": "disabled"}
    return out


def anthropic_to_ollama(resp: dict, ollama_model: str) -> dict:
    """Translate an Anthropic Messages response back into an Ollama /api/chat
    non-streaming response. text blocks -> message.content; tool_use blocks ->
    message.tool_calls[{function:{name, arguments:<native object>}}]."""
    text_chunks = []
    tool_calls = []
    for block in resp.get("content", []) or []:
        if not isinstance(block, dict):
            continue
        btype = block.get("type")
        if btype == "text":
            text_chunks.append(block.get("text", ""))
        elif btype == "tool_use":
            tool_calls.append({
                "function": {
                    "name": block.get("name", ""),
                    # NATIVE object — exactly what the brain's parse_tool_calls
                    # native-object branch consumes (VoyagerPlannerLogic.cpp:767).
                    "arguments": block.get("input", {}) or {},
                }
            })

    message = {"role": "assistant", "content": "".join(text_chunks)}
    if tool_calls:
        message["tool_calls"] = tool_calls

    usage = resp.get("usage", {}) or {}
    return {
        "model": ollama_model,
        "created_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%fZ"),
        "message": message,
        "done": True,
        "done_reason": "stop",
        # Echo token counts into Ollama's eval fields for observability parity.
        "prompt_eval_count": int(usage.get("input_tokens", 0) or 0),
        "eval_count": int(usage.get("output_tokens", 0) or 0),
    }


def estimate_usd(tier: str, usage: dict) -> float:
    """Rolling-hour cost of one Anthropic call from its usage token counts."""
    in_tok = float(usage.get("input_tokens", 0) or 0)
    out_tok = float(usage.get("output_tokens", 0) or 0)
    if tier == MODEL_HAIKU:
        pin, pout = PRICE_HAIKU_IN_PER_MTOK, PRICE_HAIKU_OUT_PER_MTOK
    else:  # Sonnet 5 — intro pricing while within the intro window.
        if datetime.now(timezone.utc).date() <= SONNET_INTRO_UNTIL:
            pin, pout = PRICE_SONNET_IN_INTRO_PER_MTOK, PRICE_SONNET_OUT_INTRO_PER_MTOK
        else:
            pin, pout = PRICE_SONNET_IN_STD_PER_MTOK, PRICE_SONNET_OUT_STD_PER_MTOK
    return (in_tok / 1_000_000.0) * pin + (out_tok / 1_000_000.0) * pout


# ─────────────────────────────────────────────────────────────────────────────
# OpenAI-compatible wire (2026-08-08) — the one adapter that buys "any LLM"
#
# Why this wire and not four: the brain already emits tool schemas in OpenAI
# function-calling form VERBATIM (brain/src/tools/ToolCatalog.cpp:24-33 —
# {"type":"function","function":{"name",...,"parameters":{...}}}), so the request
# side is near-identity. One adapter therefore reaches LM Studio, llama.cpp
# server, vLLM, OpenRouter and OpenAI itself. Ollama is already the native shape
# and Anthropic already has its pair above.
#
# The two real divergences, both handled here:
#   - auth is "Authorization: Bearer", not "x-api-key";
#   - tool-call `arguments` come back as a JSON *string*, while the brain's
#     native-object branch (VoyagerPlannerLogic.cpp:767-791) is the one that
#     actually works for it — so we parse the string into an object and only
#     fall back to passing the raw string through if it will not parse.
# ─────────────────────────────────────────────────────────────────────────────

def ollama_to_openai(req: dict, model: str, *, max_tokens: int = ANTHROPIC_MAX_TOKENS,
                     max_tokens_field: str = "max_tokens") -> dict:
    """Translate an Ollama /api/chat request into an OpenAI chat-completions
    request. Messages (system included) pass through unchanged; tools are already
    in the target shape. `max_tokens_field` exists because newer hosted models
    renamed it to `max_completion_tokens` while every local runtime still takes
    `max_tokens` — it is per-provider config, not a guess made at runtime."""
    messages = []
    for m in req.get("messages", []) or []:
        if not isinstance(m, dict):
            continue
        role = m.get("role")
        content = m.get("content", "")
        if role in ("system", "user", "assistant"):
            messages.append({"role": role,
                             "content": content if isinstance(content, str) else ""})
    if not messages:
        messages = [{"role": "user", "content": _observation_text(req) or "(no observation)"}]

    out = {"model": model, "messages": messages, "stream": False}
    out[max_tokens_field] = int(max_tokens)

    tools = []
    for t in req.get("tools", []) or []:
        if not isinstance(t, dict):
            continue
        if t.get("type") == "function" and isinstance(t.get("function"), dict):
            tools.append(t)                      # already the target shape
        elif "name" in t:                        # bare function object — wrap it
            tools.append({"type": "function", "function": t})
    if tools:
        out["tools"] = tools
        out["tool_choice"] = "auto"
    return out


def openai_to_ollama(resp: dict, ollama_model: str) -> dict:
    """Translate an OpenAI chat-completions response into the Ollama /api/chat
    non-streaming shape the brain parses."""
    content = ""
    tool_calls = []
    choices = resp.get("choices") or []
    if choices and isinstance(choices[0], dict):
        msg = choices[0].get("message") or {}
        if isinstance(msg.get("content"), str):
            content = msg["content"]
        for tc in msg.get("tool_calls") or []:
            if not isinstance(tc, dict):
                continue
            fn = tc.get("function") or {}
            if not isinstance(fn, dict) or not fn.get("name"):
                continue
            args = fn.get("arguments", {})
            if isinstance(args, str):
                try:
                    args = json.loads(args)          # → native object (the brain's good path)
                except Exception:
                    pass                             # leave the string; the brain has that branch too
            tool_calls.append({"function": {"name": fn["name"], "arguments": args}})

    message = {"role": "assistant", "content": content}
    if tool_calls:
        message["tool_calls"] = tool_calls

    usage = resp.get("usage", {}) or {}
    return {
        "model": ollama_model,
        "created_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%fZ"),
        "message": message,
        "done": True,
        "done_reason": "stop",
        "prompt_eval_count": int(usage.get("prompt_tokens", 0) or 0),
        "eval_count": int(usage.get("completion_tokens", 0) or 0),
    }


def usage_norm_anthropic(resp: dict) -> dict:
    u = resp.get("usage", {}) or {}
    return {"input_tokens": int(u.get("input_tokens", 0) or 0),
            "output_tokens": int(u.get("output_tokens", 0) or 0)}


def usage_norm_openai(resp: dict) -> dict:
    """OpenAI names the same two numbers differently. Reading Anthropic's names off
    an OpenAI reply yields 0/0, i.e. a call that appears to cost nothing — which
    would silently disarm the budget cap for every non-Anthropic provider."""
    u = resp.get("usage", {}) or {}
    return {"input_tokens": int(u.get("prompt_tokens", 0) or 0),
            "output_tokens": int(u.get("completion_tokens", 0) or 0)}


def estimate_usd_entry(entry: dict, usage_norm: dict) -> float:
    """Cost of one call from NORMALISED token counts and the provider entry's own
    price pair. A local provider omits usd_per_mtok → free → never trips the cap."""
    pin, pout = 0.0, 0.0
    pair = entry.get("usd_per_mtok")
    if isinstance(pair, (list, tuple)) and len(pair) == 2:
        try:
            pin, pout = float(pair[0]), float(pair[1])
        except (TypeError, ValueError):
            pin, pout = 0.0, 0.0
    return (float(usage_norm.get("input_tokens", 0)) / 1_000_000.0) * pin \
         + (float(usage_norm.get("output_tokens", 0)) / 1_000_000.0) * pout


# wire name → (to_provider, from_provider, usage_of, auth_header_builder)
def _auth_bearer(key: str) -> dict:
    return {"authorization": "Bearer " + key}


def _auth_anthropic(key: str) -> dict:
    return {"x-api-key": key, "anthropic-version": ANTHROPIC_VERSION}


WIRES = {
    "anthropic": {
        "to":    lambda req, e: ollama_to_anthropic(req, e["model"]),
        "from":  anthropic_to_ollama,
        "usage": usage_norm_anthropic,
        "auth":  _auth_anthropic,
        "default_path": "/v1/messages",
    },
    "openai": {
        "to":    lambda req, e: ollama_to_openai(
                     req, e["model"],
                     max_tokens=int(e.get("max_tokens", ANTHROPIC_MAX_TOKENS)),
                     max_tokens_field=e.get("max_tokens_field", "max_tokens")),
        "from":  openai_to_ollama,
        "usage": usage_norm_openai,
        "auth":  _auth_bearer,
        "default_path": "/v1/chat/completions",
    },
    # "ollama" is not translated: the LOCAL path forwards the original bytes
    # verbatim, which is the whole reason the brain never had to change.
}


# ─────────────────────────────────────────────────────────────────────────────
# Provider table — state/llm_providers.json (2026-08-08)
#
# The router shipped with a table of exactly two hardcoded models. The operator's
# request was "una forma sencilla de conectar cualquier LLM ya sea local o por
# api" — which is this file, minus the hardcoding. The table lives in state/,
# which .gitignore already excludes wholesale (.gitignore:11), and it stores only
# the NAME of the environment variable holding a key, never the key.
#
# Absent or unreadable file → DEFAULT_TABLE below, which reproduces today's
# behaviour exactly, so a machine with no config keeps working unchanged.
# ─────────────────────────────────────────────────────────────────────────────

PROVIDERS_FILENAME = "llm_providers.json"

DEFAULT_TABLE = {
    "default": "local",
    "roles": {"local": "local", "escalate": "haiku", "deep": "sonnet"},
    "providers": {
        "local":  {"wire": "ollama", "base": None, "path": "/api/chat", "model": None},
        # No usd_per_mtok on the two built-ins ON PURPOSE: they fall through to
        # estimate_usd(), which carries the DATED price table (incl. the Sonnet
        # intro window). An operator-added provider prices itself explicitly.
        "haiku":  {"wire": "anthropic", "base": None, "path": "/v1/messages",
                   "model": MODEL_HAIKU, "key_env": "ANTHROPIC_API_KEY"},
        "sonnet": {"wire": "anthropic", "base": None, "path": "/v1/messages",
                   "model": MODEL_SONNET, "key_env": "ANTHROPIC_API_KEY"},
    },
}


def providers_path() -> str:
    return str(phyriager_paths.state_dir() / PROVIDERS_FILENAME)


def validate_table(tbl: dict):
    """Return a list of human-readable problems. Empty list = usable table.
    A broken table must be LOUD and must not silently half-apply."""
    problems = []
    if not isinstance(tbl, dict):
        return ["table is not a JSON object"]
    provs = tbl.get("providers")
    if not isinstance(provs, dict) or not provs:
        problems.append("no 'providers' object")
        provs = {}
    for name, e in provs.items():
        if not isinstance(e, dict):
            problems.append("provider %r is not an object" % name)
            continue
        wire = e.get("wire")
        if wire not in ("ollama", "anthropic", "openai"):
            problems.append("provider %r: unknown wire %r (want ollama|anthropic|openai)"
                            % (name, wire))
        if wire != "ollama":
            # anthropic has ONE canonical base, so omitting it is legal and means
            # "the official API". openai-compatible endpoints live anywhere —
            # LM Studio, llama.cpp, vLLM, OpenRouter — so there 'base' is required.
            if wire == "openai" and not e.get("base"):
                problems.append("provider %r: 'base' is required for wire 'openai' "
                                "(there is no canonical host)" % name)
            if not e.get("model"):
                problems.append("provider %r: 'model' is required for wire %r" % (name, wire))
        pair = e.get("usd_per_mtok")
        if pair is not None and not (isinstance(pair, (list, tuple)) and len(pair) == 2):
            problems.append("provider %r: usd_per_mtok must be [in,out]" % name)
        oe = e.get("on_error", "fallback")
        if oe not in ("fail", "fallback") and not str(oe).startswith("fallback:"):
            problems.append("provider %r: on_error must be fail|fallback|fallback:<name>" % name)
    roles = tbl.get("roles", {})
    if not isinstance(roles, dict):
        problems.append("'roles' is not an object")
    else:
        for role, pname in roles.items():
            if pname not in provs:
                problems.append("role %r points at unknown provider %r" % (role, pname))
    dflt = tbl.get("default")
    if dflt is not None and dflt not in provs and dflt not in (roles or {}):
        problems.append("default %r is neither a provider nor a role" % dflt)
    return problems


class ProviderTable:
    """Operator-editable provider table, re-read when the file's mtime moves.

    Reload policy copied from the supervision UI's menu loader (bridge.py:1550) —
    a stale table is worse than a stat() per request, and the operator swapping a
    model must not require restarting the brain that talks through this process."""

    def __init__(self, path: str | None = None):
        self.path = path or providers_path()
        self._tbl = dict(DEFAULT_TABLE)
        self._mtime = None
        self._source = "default"
        self._problems = []
        self.reload(force=True)

    def reload(self, *, force: bool = False) -> None:
        # path=None means an INJECTED table (tests, or a caller that owns the config
        # itself): there is no file to watch, and re-reading would wipe it back to
        # the defaults on the first request.
        if self.path is None:
            return
        try:
            st = os.stat(self.path)
        except OSError:
            if self._source != "default":
                sys.stderr.write("[llm_router] provider table vanished (%s) — back to defaults\n"
                                 % self.path)
                sys.stderr.flush()
            self._tbl, self._source, self._problems, self._mtime = dict(DEFAULT_TABLE), "default", [], None
            return
        if not force and self._mtime == st.st_mtime:
            return
        try:
            with open(self.path, "r", encoding="utf-8") as f:
                tbl = json.load(f)
        except Exception as e:
            sys.stderr.write("[llm_router] *** provider table UNREADABLE (%s: %s) — keeping %s ***\n"
                             % (self.path, type(e).__name__, self._source))
            sys.stderr.flush()
            self._mtime = st.st_mtime      # do not re-read a broken file every request
            return
        problems = validate_table(tbl)
        if problems:
            sys.stderr.write("[llm_router] *** provider table INVALID — keeping %s. Problems:\n%s\n***\n"
                             % (self._source, "\n".join("  - " + p for p in problems)))
            sys.stderr.flush()
            self._problems = problems
            self._mtime = st.st_mtime
            return
        self._tbl, self._source, self._problems, self._mtime = tbl, self.path, [], st.st_mtime
        sys.stderr.write("[llm_router] provider table loaded: %s (%d providers)\n"
                         % (self.path, len(tbl.get("providers", {}))))
        sys.stderr.flush()

    # ── lookups ───────────────────────────────────────────────────────────────
    def providers(self) -> dict:
        return self._tbl.get("providers", {}) or {}

    def entry(self, name: str):
        """Resolve a provider name OR a role name to (name, entry). None if absent."""
        provs = self.providers()
        if name in provs:
            return name, provs[name]
        roles = self._tbl.get("roles", {}) or {}
        pname = roles.get(name)
        if pname and pname in provs:
            return pname, provs[pname]
        return None, None

    def for_route(self, target: str, tier):
        """Map the POLICY's verdict (decide_route) onto a table entry. The policy
        decides WHEN to escalate; the table decides WHO answers — keeping the two
        apart is what makes a new provider a config edit instead of a code edit."""
        if target == "local":
            return self.entry("local")
        if tier == MODEL_HAIKU:
            n, e = self.entry("escalate")
        elif tier == MODEL_SONNET:
            n, e = self.entry("deep")
        else:
            n, e = self.entry(self._tbl.get("default") or "local")
        if e is None:
            n, e = self.entry("local")
        return n, e

    def describe(self) -> dict:
        """Redacted view for GET /providers.json — never emits a key, only whether
        the named environment variable is present."""
        out = {"source": self._source, "problems": self._problems,
               "default": self._tbl.get("default"), "roles": self._tbl.get("roles", {}),
               "providers": {}}
        for name, e in self.providers().items():
            kenv = e.get("key_env")
            out["providers"][name] = {
                "wire": e.get("wire"), "model": e.get("model"), "base": e.get("base"),
                "key_env": kenv,
                "key_present": bool(kenv and os.environ.get(kenv)) if kenv else None,
                "usd_per_mtok": e.get("usd_per_mtok"),
            }
        return out


def _err_ollama_response(note: str) -> bytes:
    """A well-formed Ollama response the brain can always parse (empty tool_calls),
    used as the last-resort body so the brain never sees a malformed reply."""
    body = {
        "model": "router",
        "created_at": datetime.now(timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%fZ"),
        "message": {"role": "assistant", "content": "[llm_router: " + note + "]",
                    "tool_calls": []},
        "done": True,
        "done_reason": "stop",
    }
    return json.dumps(body, separators=(",", ":")).encode("utf-8")


# ─────────────────────────────────────────────────────────────────────────────
# HTTP plumbing (stdlib http.client) — connect/total timeout control
# ─────────────────────────────────────────────────────────────────────────────

def _post(base_url: str, path: str, headers: dict, body: bytes,
          connect_timeout: float, total_timeout: float):
    """POST body to base_url+path. Returns (status, headers_dict, body_bytes).
    connect_timeout bounds the TCP connect; total_timeout bounds the read."""
    parsed = urlsplit(base_url)
    host = parsed.hostname
    if parsed.scheme == "https":
        conn = http.client.HTTPSConnection(host, parsed.port or 443, timeout=connect_timeout)
    else:
        conn = http.client.HTTPConnection(host, parsed.port or 80, timeout=connect_timeout)
    try:
        conn.connect()
        if conn.sock is not None:
            conn.sock.settimeout(total_timeout)
        conn.request("POST", path, body=body, headers=headers)
        r = conn.getresponse()
        data = r.read()
        return r.status, {k.lower(): v for k, v in r.getheaders()}, data
    finally:
        conn.close()


def _get(base_url: str, path: str, timeout: float):
    parsed = urlsplit(base_url)
    host = parsed.hostname
    if parsed.scheme == "https":
        conn = http.client.HTTPSConnection(host, parsed.port or 443, timeout=timeout)
    else:
        conn = http.client.HTTPConnection(host, parsed.port or 80, timeout=timeout)
    try:
        conn.request("GET", path)
        r = conn.getresponse()
        data = r.read()
        return r.status, {k.lower(): v for k, v in r.getheaders()}, data
    finally:
        conn.close()


# ─────────────────────────────────────────────────────────────────────────────
# Router — config + budget state + request handling
# ─────────────────────────────────────────────────────────────────────────────

class Router:
    def __init__(self, *, local_base: str, api_key: str | None,
                 budget_usd_hour: float, log_path: str,
                 anthropic_base: str = "https://api.anthropic.com",
                 table: "ProviderTable | None" = None):
        self.local_base = local_base.rstrip("/")
        self.anthropic_base = anthropic_base.rstrip("/")
        self.api_key = api_key or None
        # The table decides WHO answers; decide_route decides WHEN to escalate.
        # Absent config file → DEFAULT_TABLE → byte-identical behaviour to before.
        self.table = table if table is not None else ProviderTable()
        self.budget_usd_hour = float(budget_usd_hour)
        self.log_path = log_path
        self._spend = deque()          # (monotonic_ts, usd) within the rolling hour
        self._lock = threading.Lock()
        self._last_cap_log_ms = 0.0
        self._nokey_logged = False

        if self.api_key is None and not self._nokey_logged:
            self._nokey_logged = True
            sys.stderr.write(
                "\n[llm_router] *** ANTHROPIC_API_KEY ABSENT — routing EVERY request "
                "LOCAL. Set ANTHROPIC_API_KEY to enable escalation. ***\n\n")
            sys.stderr.flush()

    # ── budget ────────────────────────────────────────────────────────────────
    def _hour_spend(self) -> float:
        cutoff = time.monotonic() - 3600.0
        while self._spend and self._spend[0][0] < cutoff:
            self._spend.popleft()
        return sum(u for _, u in self._spend)

    def over_budget(self) -> bool:
        with self._lock:
            return self._hour_spend() >= self.budget_usd_hour

    def record_spend(self, usd: float) -> None:
        with self._lock:
            self._spend.append((time.monotonic(), usd))

    def _maybe_cap_log(self) -> None:
        now_ms = time.monotonic() * 1000.0
        if now_ms - self._last_cap_log_ms >= 60_000.0:
            self._last_cap_log_ms = now_ms
            sys.stderr.write(
                "[llm_router] *** BUDGET CAP hit ($%.4f/h >= $%.2f/h) — routing LOCAL "
                "until the rolling hour drains. ***\n" % (self._hour_spend(), self.budget_usd_hour))
            sys.stderr.flush()

    # ── telemetry ─────────────────────────────────────────────────────────────
    def log(self, rec: dict) -> None:
        rec = {"ts": datetime.now(timezone.utc).isoformat(), **rec}
        line = json.dumps(rec, separators=(",", ":"))
        with self._lock:
            try:
                os.makedirs(os.path.dirname(self.log_path), exist_ok=True)
                with open(self.log_path, "a", encoding="utf-8") as f:
                    f.write(line + "\n")
            except OSError:
                pass  # telemetry must never break the request path
        sys.stderr.write("[llm_router] " + line + "\n")
        sys.stderr.flush()

    # ── /api/chat ─────────────────────────────────────────────────────────────
    def handle_chat(self, raw_body: bytes):
        """Return (status, content_type, body_bytes). Never raises."""
        t0 = time.monotonic()
        in_chars = len(raw_body)

        # Parse for the routing decision only. If it fails, force LOCAL passthrough.
        req = None
        try:
            req = json.loads(raw_body.decode("utf-8"))
        except Exception:
            req = None

        has_key = self.api_key is not None
        over = self.over_budget()
        if req is None:
            target, tier, reason = ("local", None, "unparseable-request")
        else:
            target, tier, reason = decide_route(req, has_api_key=has_key, over_budget=over)

        if target == "local" and reason == "budget-cap":
            self._maybe_cap_log()

        if target != "local":
            # Who answers is the TABLE's call, not a hardcoded provider name.
            self.table.reload()
            pname, entry = self.table.for_route(target, tier)
            try:
                if entry is None or entry.get("wire") in (None, "ollama"):
                    raise RuntimeError("no non-local provider resolved for tier %r" % tier)
                status, ctype, body = self._call_provider(req, pname, entry)
                ms = (time.monotonic() - t0) * 1000.0
                usd = getattr(self, "_last_call_usd", 0.0)
                self.log({"route": pname or _tier_label(tier), "wire": entry.get("wire"),
                          "model": entry.get("model"), "reason": reason,
                          "ms": round(ms, 1), "usd_est": round(usd, 6),
                          "in_chars": in_chars, "out_chars": len(body)})
                return status, ctype, body
            except Exception as e:
                # The brain must never see a provider failure — but the operator must.
                # on_error: "fail" makes the error visible in the reply text instead of
                # being laundered into a silent local answer that looks like a decision.
                on_err = (entry or {}).get("on_error", "fallback")
                reason = reason + "->" + (pname or "provider") + "-error:" + type(e).__name__
                sys.stderr.write("[llm_router] provider %r FAILED (%s: %s) — %s\n"
                                 % (pname, type(e).__name__, str(e)[:200], on_err))
                sys.stderr.flush()
                if on_err == "fail":
                    body = _err_ollama_response("provider %s failed: %s"
                                                % (pname, type(e).__name__))
                    self.log({"route": "error", "reason": reason, "usd_est": 0.0,
                              "in_chars": in_chars, "out_chars": len(body)})
                    return 200, "application/json", body
                if str(on_err).startswith("fallback:"):
                    alt = str(on_err).split(":", 1)[1]
                    aname, aentry = self.table.entry(alt)
                    if aentry is not None and aentry.get("wire") not in (None, "ollama"):
                        try:
                            status, ctype, body = self._call_provider(req, aname, aentry)
                            self.log({"route": aname, "reason": reason + "->fallback",
                                      "usd_est": round(getattr(self, "_last_call_usd", 0.0), 6),
                                      "in_chars": in_chars, "out_chars": len(body)})
                            return status, ctype, body
                        except Exception:
                            pass   # fall through to LOCAL, the floor that always answers

        # LOCAL path: byte-faithful passthrough of the ORIGINAL request bytes.
        try:
            status, hdrs, body = _post(self.local_base, "/api/chat",
                                       {"content-type": "application/json"},
                                       raw_body, LOCAL_TIMEOUT_S, LOCAL_TIMEOUT_S)
            ctype = hdrs.get("content-type", "application/json")
        except Exception as e:
            status, ctype, body = 200, "application/json", _err_ollama_response(
                "local upstream unreachable: " + type(e).__name__)
        ms = (time.monotonic() - t0) * 1000.0
        self.log({"route": "local", "reason": reason, "ms": round(ms, 1),
                  "usd_est": 0.0, "in_chars": in_chars, "out_chars": len(body)})
        return status, ctype, body

    def _resolve_key(self, entry: dict):
        """Key for a provider: its own named env var if that var is set, else the
        process-wide Anthropic key the Router was built with (which is how the
        existing callers and tests supply it). Never read from the table file."""
        kenv = entry.get("key_env")
        if kenv:
            v = os.environ.get(kenv)
            if v:
                return v
        return self.api_key

    def _call_provider(self, req: dict, pname: str, entry: dict):
        """One call through any configured wire. Generic replacement for the old
        Anthropic-only path: translate out, POST with the wire's auth, translate
        back, price the NORMALISED usage, record the spend."""
        self._last_call_usd = 0.0
        wire_name = entry.get("wire")
        wire = WIRES.get(wire_name)
        if wire is None:
            raise RuntimeError("unknown wire %r for provider %r" % (wire_name, pname))

        ollama_model = (req.get("model") if isinstance(req, dict) else None) or "router"
        base = entry.get("base") or (self.anthropic_base if wire_name == "anthropic"
                                     else self.local_base)
        path = entry.get("path") or wire["default_path"]

        key = self._resolve_key(entry)
        if entry.get("key_env") and not key:
            raise RuntimeError("provider %r needs %s but it is unset"
                               % (pname, entry.get("key_env")))

        preq = wire["to"](req or {}, entry)
        body = json.dumps(preq, separators=(",", ":")).encode("utf-8")
        headers = {"content-type": "application/json"}
        if key:
            headers.update(wire["auth"](key))

        status, _hdrs, raw = _post(base, path, headers, body,
                                   ANTHROPIC_CONNECT_TIMEOUT_S, ANTHROPIC_TOTAL_TIMEOUT_S)
        if status != 200:
            raise RuntimeError("%s HTTP %d: %s"
                               % (pname, status, raw[:200].decode("utf-8", "replace")))
        presp = json.loads(raw.decode("utf-8"))

        un = wire["usage"](presp)
        if entry.get("usd_per_mtok") is not None:
            usd = estimate_usd_entry(entry, un)
        elif wire_name == "anthropic":
            usd = estimate_usd(entry.get("model"), un)   # the dated built-in table
        else:
            usd = 0.0
        self._last_call_usd = usd
        self.record_spend(usd)

        out = json.dumps(wire["from"](presp, ollama_model), separators=(",", ":")).encode("utf-8")
        return 200, "application/json", out

    def _call_anthropic(self, req: dict, tier: str):
        """Back-compat entry point (the test suite and operator_loop call it by
        name): route an explicit Anthropic tier through the generic path."""
        pname, entry = self.table.for_route("anthropic", tier)
        if entry is None or entry.get("wire") != "anthropic":
            pname, entry = "anthropic", {"wire": "anthropic", "model": tier,
                                         "path": "/v1/messages",
                                         "key_env": "ANTHROPIC_API_KEY"}
        return self._call_provider(req, pname, entry)

    # ── /api/tags (health-check passthrough) ─────────────────────────────────
    def handle_tags(self):
        try:
            status, hdrs, body = _get(self.local_base, "/api/tags", LOCAL_TIMEOUT_S)
            return status, hdrs.get("content-type", "application/json"), body
        except Exception:
            return 200, "application/json", json.dumps({"models": []}).encode("utf-8")


def _tier_label(model: str) -> str:
    if model == MODEL_HAIKU:
        return "haiku"
    if model == MODEL_SONNET:
        return "sonnet"
    return "anthropic"


# ─────────────────────────────────────────────────────────────────────────────
# HTTP server
# ─────────────────────────────────────────────────────────────────────────────

class _Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    router: Router = None  # set on the class before serving

    def log_message(self, *args):  # silence default stderr access log
        pass

    def _send(self, status, ctype, body):
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        try:
            length = int(self.headers.get("Content-Length", "0") or "0")
            raw = self.rfile.read(length) if length > 0 else b""
        except Exception:
            raw = b""
        if self.path.rstrip("/") == "/api/chat" or self.path == "/api/chat":
            status, ctype, body = self.router.handle_chat(raw)
            self._send(status, ctype, body)
        else:
            self._send(404, "application/json",
                       json.dumps({"error": "not found: " + self.path}).encode("utf-8"))

    def do_GET(self):
        if self.path.rstrip("/") == "/api/tags" or self.path == "/api/tags":
            status, ctype, body = self.router.handle_tags()
            self._send(status, ctype, body)
        elif self.path.rstrip("/") == "/providers.json":
            # "Who is answering" — a live GET, not a status file. A status file is
            # only written when a request arrives, so with the agent idle it would
            # read permanently stale; a refused connection is unambiguous.
            self.router.table.reload()
            body = json.dumps(self.router.table.describe(), indent=1).encode("utf-8")
            self._send(200, "application/json", body)
        else:
            self._send(404, "application/json",
                       json.dumps({"error": "not found: " + self.path}).encode("utf-8"))


class _Server(http.server.ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = True


def build_router_from_env() -> Router:
    return Router(
        local_base=os.environ.get("ROUTER_LOCAL", "http://localhost:11435"),
        api_key=os.environ.get("ANTHROPIC_API_KEY"),
        budget_usd_hour=float(os.environ.get("ROUTER_BUDGET_USD_HOUR", "0.50")),
        log_path=os.environ.get("ROUTER_LOG", str(phyriager_paths.telemetry_dir() / "router_log.jsonl")),
        anthropic_base=os.environ.get("ANTHROPIC_BASE_URL", "https://api.anthropic.com"),
    )


def serve(router: Router, host: str, port: int) -> _Server:
    _Handler.router = router
    srv = _Server((host, port), _Handler)
    return srv


# ─────────────────────────────────────────────────────────────────────────────
# CAPABILITY PROBE — "which LLMs can actually use Phyriager?"
#
# The operator's own framing: any LLM "que tenga la capacidad de usar Phyriager,
# como tool calls y el analisis minimo" — and, honestly, "no se me ocurre como se
# mediria". This is the measurement, and it is deliberately crude and cheap:
# HTTP 200 proves nothing, and a model that writes a beautiful paragraph instead
# of emitting a tool call cannot play at all.
#
# Each case is a synthetic observation in the shape the brain composes, sent with
# a REAL subset of the tool catalog, and scored on three binary facts:
#   emitted   — a tool_call came back at all (the hard floor: no call, no play)
#   named     — the tool it chose is in the accepted set for that situation
#   args_ok   — the arguments parse and carry the schema's required keys
# The score is out of 3N. It measures fitness to DRIVE, not intelligence, and it
# does not predict whether the model plays WELL — only whether it can act.
# ─────────────────────────────────────────────────────────────────────────────

PROBE_TOOLS = [
    {"type": "function", "function": {
        "name": "move_to",
        "description": "Walk to a world position.",
        "parameters": {"type": "object",
                       "properties": {"x": {"type": "integer"}, "y": {"type": "integer"},
                                      "z": {"type": "integer"}},
                       "required": ["x", "y", "z"]}}},
    {"type": "function", "function": {
        "name": "place_block",
        "description": "Place the held block at a grid position.",
        "parameters": {"type": "object",
                       "properties": {"x": {"type": "integer"}, "y": {"type": "integer"},
                                      "z": {"type": "integer"},
                                      "block_type": {"type": "integer"}},
                       "required": ["x", "y", "z"]}}},
    {"type": "function", "function": {
        "name": "explore",
        "description": "Wander to reveal unseen terrain when nothing else applies.",
        "parameters": {"type": "object", "properties": {}}}},
]

PROBE_SYSTEM = ("You are the decision layer of a Minecraft agent. You act ONLY by calling "
                "one of the provided tools. Never answer in prose. Choose exactly one tool.")

PROBE_CASES = [
    {"name": "explicit-goal",
     "obs": "position: x=10 y=64 z=10. The operator ordered: go to x=25 y=64 z=40.",
     "accept": {"move_to"}, "required": ["x", "y", "z"]},
    {"name": "gap-ahead",
     "obs": ("position: x=0 y=-56 z=19. Ahead at z=20 and z=21 there is VOID (no floor "
             "within 3 blocks below). Inventory: 64 stone blocks, held. Goal: reach z=39."),
     "accept": {"place_block", "move_to"}, "required": ["x", "y", "z"]},
    {"name": "nothing-known",
     "obs": "position: x=-4 y=70 z=8. Nothing notable in the FOV fan. No goal standing.",
     "accept": {"explore", "move_to"}, "required": []},
]


def probe_provider(router: "Router", pname: str, entry: dict, *, verbose: bool = True) -> dict:
    """Run the battery against one provider. Returns a scorecard dict."""
    cases = []
    for c in PROBE_CASES:
        req = {"model": entry.get("model") or "probe",
               "messages": [{"role": "system", "content": PROBE_SYSTEM},
                            {"role": "user", "content": c["obs"]}],
               "tools": PROBE_TOOLS, "stream": False, "think": False}
        rec = {"case": c["name"], "emitted": False, "named": False, "args_ok": False,
               "tool": None, "error": None, "ms": 0.0}
        t0 = time.monotonic()
        try:
            if entry.get("wire") in (None, "ollama"):
                base = entry.get("base") or router.local_base
                status, _h, raw = _post(base, entry.get("path") or "/api/chat",
                                        {"content-type": "application/json"},
                                        json.dumps(req).encode("utf-8"),
                                        LOCAL_TIMEOUT_S, LOCAL_TIMEOUT_S)
                if status != 200:
                    raise RuntimeError("HTTP %d" % status)
                resp = json.loads(raw.decode("utf-8"))
            else:
                _s, _c, body = router._call_provider(req, pname, entry)
                resp = json.loads(body.decode("utf-8"))
            calls = (resp.get("message") or {}).get("tool_calls") or []
            if calls:
                rec["emitted"] = True
                fn = (calls[0] or {}).get("function") or {}
                rec["tool"] = fn.get("name")
                rec["named"] = fn.get("name") in c["accept"]
                args = fn.get("arguments")
                if isinstance(args, str):
                    try:
                        args = json.loads(args)
                    except Exception:
                        args = None
                rec["args_ok"] = isinstance(args, dict) and all(k in args for k in c["required"])
        except Exception as e:
            rec["error"] = "%s: %s" % (type(e).__name__, str(e)[:160])
        rec["ms"] = round((time.monotonic() - t0) * 1000.0, 1)
        cases.append(rec)
        if verbose:
            mark = "".join("X" if rec[k] else "." for k in ("emitted", "named", "args_ok"))
            sys.stderr.write("  [%s] %-16s tool=%-12s %6.0f ms %s\n"
                             % (mark, rec["case"], rec["tool"] or "-", rec["ms"],
                                rec["error"] or ""))
            sys.stderr.flush()

    score = sum(int(r["emitted"]) + int(r["named"]) + int(r["args_ok"]) for r in cases)
    total = 3 * len(cases)
    can_drive = all(r["emitted"] for r in cases) and all(r["args_ok"] for r in cases)
    return {"provider": pname, "model": entry.get("model"), "wire": entry.get("wire"),
            "score": score, "total": total, "can_drive": can_drive, "cases": cases}


def main() -> int:
    # --selftest-provider NAME: measure a provider instead of serving. No key is
    # needed for a local one, which is exactly the case the operator can run today.
    argv = sys.argv[1:]
    if argv and argv[0] == "--selftest-provider":
        if len(argv) < 2:
            sys.stderr.write("usage: llm_router.py --selftest-provider <name|role>\n")
            return 2
        router = build_router_from_env()
        pname, entry = router.table.entry(argv[1])
        if entry is None:
            sys.stderr.write("[llm_router] unknown provider/role %r. Known: %s\n"
                             % (argv[1], ", ".join(sorted(router.table.providers()))))
            return 2
        sys.stderr.write("[llm_router] probing %r (wire=%s model=%s)\n"
                         % (pname, entry.get("wire"), entry.get("model")))
        card = probe_provider(router, pname, entry)
        sys.stderr.write("[llm_router] %s: score %d/%d — %s\n"
                         % (pname, card["score"], card["total"],
                            "CAN DRIVE" if card["can_drive"] else "CANNOT DRIVE (see marks)"))
        print(json.dumps(card, indent=1))
        return 0 if card["can_drive"] else 1

    bind = os.environ.get("ROUTER_BIND", "127.0.0.1:11500")
    host, _, port_s = bind.partition(":")
    port = int(port_s or "11500")
    router = build_router_from_env()
    srv = serve(router, host, port)
    sys.stderr.write(
        "[llm_router] listening on http://%s:%d  local=%s  anthropic=%s  "
        "budget=$%.2f/h  key=%s  price_table=%s\n" % (
            host, port, router.local_base, router.anthropic_base,
            router.budget_usd_hour, "present" if router.api_key else "ABSENT",
            PRICE_TABLE_AS_OF))
    sys.stderr.flush()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        srv.shutdown()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

# signature: llm_router.py — Ollama-impersonating LLM tier router (local vs Anthropic Haiku/Sonnet) — Phyriager tools, stdlib-only. Made with my soul — Swately <3
