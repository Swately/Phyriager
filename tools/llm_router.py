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

import phyriager_paths
from __future__ import annotations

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
                 anthropic_base: str = "https://api.anthropic.com"):
        self.local_base = local_base.rstrip("/")
        self.anthropic_base = anthropic_base.rstrip("/")
        self.api_key = api_key or None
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

        if target == "anthropic":
            try:
                status, ctype, body = self._call_anthropic(req, tier)
                ms = (time.monotonic() - t0) * 1000.0
                usd = getattr(self, "_last_call_usd", 0.0)
                self.log({"route": _tier_label(tier), "reason": reason,
                          "ms": round(ms, 1), "usd_est": round(usd, 6),
                          "in_chars": in_chars, "out_chars": len(body)})
                return status, ctype, body
            except Exception as e:
                # Transparent LOCAL fallback — the brain must never see the failure.
                reason = reason + "->anthropic-error-fallback:" + type(e).__name__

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

    def _call_anthropic(self, req: dict, tier: str):
        self._last_call_usd = 0.0
        ollama_model = (req.get("model") if isinstance(req, dict) else None) or "router"
        areq = ollama_to_anthropic(req or {}, tier)
        body = json.dumps(areq, separators=(",", ":")).encode("utf-8")
        headers = {
            "content-type": "application/json",
            "x-api-key": self.api_key,
            "anthropic-version": ANTHROPIC_VERSION,
        }
        status, _hdrs, raw = _post(self.anthropic_base, "/v1/messages", headers, body,
                                   ANTHROPIC_CONNECT_TIMEOUT_S, ANTHROPIC_TOTAL_TIMEOUT_S)
        if status != 200:
            raise RuntimeError("anthropic HTTP %d: %s" % (status, raw[:200].decode("utf-8", "replace")))
        aresp = json.loads(raw.decode("utf-8"))
        usd = estimate_usd(tier, aresp.get("usage", {}) or {})
        self._last_call_usd = usd
        self.record_spend(usd)
        ollama_resp = anthropic_to_ollama(aresp, ollama_model)
        out = json.dumps(ollama_resp, separators=(",", ":")).encode("utf-8")
        return 200, "application/json", out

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


def main() -> int:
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
