#!/usr/bin/env python3
"""
test_llm_router.py — gates for the Phyriager LLM tier router.

Stdlib only, no network to the real world: both upstreams (real Ollama and the
Anthropic Messages API) are stubbed with local ThreadingHTTPServers. Asserts:

  1. LOCAL round-trip is a byte-faithful passthrough of the request AND response.
  2. Anthropic translation both ways:
       - Ollama request -> Anthropic (system lifted, tools -> input_schema).
       - Anthropic tool_use -> Ollama tool_calls[{function:{name, arguments:<OBJECT>}}].
  3. Routing triggers (stall / failed-attempt / long / escalate / lessons) -> anthropic;
     trivial single-step -> local; tier = haiku (routine) vs sonnet (deep/repeated).
  4. Budget cap flips escalation to local.
  5. Anthropic upstream error -> transparent LOCAL fallback (brain gets a valid response).

Run:  python tools/tests/test_llm_router.py
"""

import json
import os
import sys
import threading
import http.server
import http.client
import importlib.util

HERE = os.path.dirname(os.path.abspath(__file__))
ROUTER_PATH = os.path.join(HERE, os.pardir, "llm_router.py")

_spec = importlib.util.spec_from_file_location("llm_router", ROUTER_PATH)
lr = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(lr)


# ─────────────────────────────────────────────────────────────────────────────
# tiny assert harness
# ─────────────────────────────────────────────────────────────────────────────
_PASS = 0
_FAIL = 0


def check(cond, name):
    global _PASS, _FAIL
    if cond:
        _PASS += 1
        print("  ok   " + name)
    else:
        _FAIL += 1
        print("  FAIL " + name)


# ─────────────────────────────────────────────────────────────────────────────
# Stub upstreams
# ─────────────────────────────────────────────────────────────────────────────
# LOCAL (real-Ollama) stub — records the exact request bytes it received and
# replies with a fixed Ollama /api/chat body.
LOCAL_REPLY = json.dumps({
    "model": "qwen3:1.7b",
    "message": {"role": "assistant", "content": "moving",
                "tool_calls": [{"function": {"name": "explore", "arguments": {}}}]},
    "done": True,
}, separators=(",", ":")).encode("utf-8")

_local_seen = {"body": None, "path": None}


class _LocalStub(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0") or "0")
        _local_seen["body"] = self.rfile.read(n) if n else b""
        _local_seen["path"] = self.path
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(LOCAL_REPLY)))
        self.end_headers()
        self.wfile.write(LOCAL_REPLY)

    def do_GET(self):
        body = json.dumps({"models": [{"name": "qwen3:1.7b"}]}).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


# ANTHROPIC stub — records the request it received, replies with a Messages API
# tool_use response (native object input) + usage. Can be flipped to error mode.
_anthropic_seen = {"body": None, "path": None, "headers": None}
_anthropic_mode = {"mode": "ok"}  # "ok" | "error"

ANTHROPIC_REPLY = {
    "id": "msg_stub",
    "type": "message",
    "role": "assistant",
    "model": "claude-haiku-4-5-20251001",
    "content": [
        {"type": "text", "text": "heading to the tree"},
        {"type": "tool_use", "id": "toolu_1", "name": "move_to",
         "input": {"x": 108, "y": 64, "z": 205}},
    ],
    "stop_reason": "tool_use",
    "usage": {"input_tokens": 1200, "output_tokens": 40},
}


class _AnthropicStub(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def do_POST(self):
        n = int(self.headers.get("Content-Length", "0") or "0")
        _anthropic_seen["body"] = self.rfile.read(n) if n else b""
        _anthropic_seen["path"] = self.path
        _anthropic_seen["headers"] = {k.lower(): v for k, v in self.headers.items()}
        if _anthropic_mode["mode"] == "error":
            body = json.dumps({"type": "error",
                               "error": {"type": "overloaded_error", "message": "boom"}}).encode()
            self.send_response(529)
        else:
            body = json.dumps(ANTHROPIC_REPLY).encode("utf-8")
            self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)


def _start(handler_cls):
    srv = lr._Server(("127.0.0.1", 0), handler_cls)
    t = threading.Thread(target=srv.serve_forever, daemon=True)
    t.start()
    return srv, "http://127.0.0.1:%d" % srv.server_address[1]


def _post_router(router_base, body_obj):
    body = json.dumps(body_obj).encode("utf-8")
    p = lr.urlsplit(router_base)
    conn = http.client.HTTPConnection(p.hostname, p.port, timeout=30)
    conn.request("POST", "/api/chat", body=body,
                 headers={"content-type": "application/json"})
    r = conn.getresponse()
    data = r.read()
    conn.close()
    return r.status, data


# ─────────────────────────────────────────────────────────────────────────────
# Fixtures — requests in the brain's exact shape
# ─────────────────────────────────────────────────────────────────────────────
TOOLS = [{
    "type": "function",
    "function": {
        "name": "move_to",
        "description": "Walk to a world coordinate.",
        "parameters": {
            "type": "object",
            "properties": {"x": {"type": "number"}, "y": {"type": "number"},
                           "z": {"type": "number"}},
            "required": ["x", "y", "z"],
        },
    },
}]


def trivial_req():
    return {
        "model": "qwen3:1.7b",
        "messages": [
            {"role": "system", "content": "You are an autonomous Minecraft player."},
            {"role": "user", "content": "Position: (1,64,1) | Health: 20 | Food: 20 | "
                                        "BiomeId: 1 | Inventory: (empty)\nvision: a forest ahead"},
        ],
        "tools": TOOLS,
        "stream": False,
        "think": False,
    }


def stall_req():
    r = trivial_req()
    r["messages"][1]["content"] += ("\nvision[inspect]: ahead: wall of stone; right: cliff; "
                                    "behind: water; left: trees but unreachable")
    return r


def repeated_failure_req():
    r = trivial_req()
    r["messages"][1]["content"] += ("\nlessons: avoid move_to (108,64,205): fn-returned-false "
                                    "repeatedly; the leg failed and could not reach the tree")
    return r


# ─────────────────────────────────────────────────────────────────────────────
# Tests
# ─────────────────────────────────────────────────────────────────────────────

def test_routing_decisions():
    print("[T1] routing decisions (pure decide_route)")
    r_ok = lambda req, over=False: lr.decide_route(req, has_api_key=True, over_budget=over)

    tgt, tier, _ = r_ok(trivial_req())
    check(tgt == "local" and tier is None, "T1a trivial digest -> local")

    tgt, tier, reason = r_ok(stall_req())
    check(tgt == "anthropic", "T1b vision[inspect] stall -> anthropic")
    check(tier == lr.MODEL_SONNET, "T1c confirmed inspect stall -> sonnet tier")
    check("stall-marker" in reason, "T1d reason names stall-marker")

    esc = trivial_req()
    esc["messages"][1]["content"] += "\nplease escalate this decision"
    tgt, tier, _ = r_ok(esc)
    check(tgt == "anthropic" and tier == lr.MODEL_HAIKU,
          "T1e explicit escalate (routine) -> haiku")

    tgt, tier, reason = r_ok(repeated_failure_req())
    check(tgt == "anthropic" and tier == lr.MODEL_SONNET,
          "T1f repeated failures + lessons-contradiction -> sonnet")

    long_req = trivial_req()
    long_req["messages"][1]["content"] = "x" * (lr.MSG_LEN_ESCALATE_THRESHOLD + 10)
    tgt, _, reason = r_ok(long_req)
    check(tgt == "anthropic" and "msg-too-long" in reason, "T1g oversized digest -> anthropic")

    # single failed marker (routine) -> haiku
    one_fail = trivial_req()
    one_fail["messages"][1]["content"] += "\nENV: last move_to timed out"
    tgt, tier, _ = r_ok(one_fail)
    check(tgt == "anthropic" and tier == lr.MODEL_HAIKU,
          "T1h single failed-attempt -> haiku")

    # no key -> local regardless of stall
    tgt, tier, reason = lr.decide_route(stall_req(), has_api_key=False, over_budget=False)
    check(tgt == "local" and reason == "no-api-key", "T1i no key -> local even on stall")

    # over budget -> local
    tgt, _, reason = lr.decide_route(stall_req(), has_api_key=True, over_budget=True)
    check(tgt == "local" and reason == "budget-cap", "T1j over budget -> local")


def test_translation_pure():
    print("[T2] translation (pure functions)")
    areq = lr.ollama_to_anthropic(trivial_req(), lr.MODEL_HAIKU)
    check(areq["model"] == lr.MODEL_HAIKU, "T2a model set to tier")
    check("system" in areq and "Minecraft" in areq["system"],
          "T2b system message lifted to top-level system")
    check(all(m["role"] != "system" for m in areq["messages"]),
          "T2c no system role left in messages")
    check(areq["messages"][0]["role"] == "user", "T2d first message is user")
    check(areq["tools"][0]["name"] == "move_to"
          and "input_schema" in areq["tools"][0]
          and areq["tools"][0]["input_schema"]["required"] == ["x", "y", "z"],
          "T2e tool function.parameters -> input_schema")
    check("parameters" not in areq["tools"][0], "T2f no leftover 'parameters' key")

    sreq = lr.ollama_to_anthropic(stall_req(), lr.MODEL_SONNET)
    check(sreq.get("thinking") == {"type": "disabled"}, "T2g sonnet path disables thinking")

    # response translation -> arguments MUST be a native object
    oresp = lr.anthropic_to_ollama(ANTHROPIC_REPLY, "qwen3:1.7b")
    tc = oresp["message"]["tool_calls"]
    check(len(tc) == 1 and tc[0]["function"]["name"] == "move_to",
          "T2h tool_use -> tool_calls[function.name]")
    check(isinstance(tc[0]["function"]["arguments"], dict)
          and tc[0]["function"]["arguments"]["x"] == 108,
          "T2i arguments is a NATIVE OBJECT (not an escaped string)")
    check(oresp["message"]["content"] == "heading to the tree",
          "T2j text blocks concatenated into content")
    check(oresp["message"]["role"] == "assistant" and oresp["done"] is True,
          "T2k ollama message shape (role/done)")


def test_local_passthrough():
    print("[T3] LOCAL byte-faithful passthrough")
    lsrv, lbase = _start(_LocalStub)
    try:
        router = lr.Router(local_base=lbase, api_key="sk-fake",
                           budget_usd_hour=0.50,
                           log_path=os.path.join(HERE, "_t_router_log.jsonl"),
                           anthropic_base="http://127.0.0.1:1")  # unused here
        srv = lr.serve(router, "127.0.0.1", 0)
        rbase = "http://127.0.0.1:%d" % srv.server_address[1]
        t = threading.Thread(target=srv.serve_forever, daemon=True)
        t.start()
        req = trivial_req()
        status, data = _post_router(rbase, req)
        check(status == 200, "T3a status 200")
        # response bytes are the stub's reply verbatim
        check(data == LOCAL_REPLY, "T3b response bytes byte-faithful to Ollama stub")
        # request bytes forwarded verbatim (byte-for-byte)
        check(_local_seen["body"] == json.dumps(req).encode("utf-8"),
              "T3c request forwarded byte-for-byte to local Ollama")
        check(_local_seen["path"] == "/api/chat", "T3d forwarded to /api/chat")
        srv.shutdown()
    finally:
        lsrv.shutdown()


def test_anthropic_roundtrip():
    print("[T4] ANTHROPIC translation round-trip (live stub)")
    _anthropic_mode["mode"] = "ok"
    lsrv, lbase = _start(_LocalStub)
    asrv, abase = _start(_AnthropicStub)
    try:
        router = lr.Router(local_base=lbase, api_key="sk-fake",
                           budget_usd_hour=0.50,
                           log_path=os.path.join(HERE, "_t_router_log.jsonl"),
                           anthropic_base=abase)
        srv = lr.serve(router, "127.0.0.1", 0)
        rbase = "http://127.0.0.1:%d" % srv.server_address[1]
        threading.Thread(target=srv.serve_forever, daemon=True).start()

        status, data = _post_router(rbase, stall_req())
        check(status == 200, "T4a status 200")
        resp = json.loads(data)
        # brain-shape response with native-object arguments
        tc = resp["message"]["tool_calls"]
        check(tc[0]["function"]["name"] == "move_to"
              and isinstance(tc[0]["function"]["arguments"], dict)
              and tc[0]["function"]["arguments"]["z"] == 205,
              "T4b anthropic tool_use -> ollama tool_calls (object args)")
        # request the router SENT to anthropic was translated
        sent = json.loads(_anthropic_seen["body"])
        check(_anthropic_seen["path"] == "/v1/messages", "T4c posted to /v1/messages")
        check(sent["model"] == lr.MODEL_SONNET, "T4d escalated to sonnet model")
        check("system" in sent and sent["tools"][0]["name"] == "move_to"
              and "input_schema" in sent["tools"][0],
              "T4e outgoing request has system + translated tools")
        check(_anthropic_seen["headers"].get("x-api-key") == "sk-fake"
              and _anthropic_seen["headers"].get("anthropic-version") == lr.ANTHROPIC_VERSION,
              "T4f auth + version headers present")
        # budget was charged
        check(router._hour_spend() > 0.0, "T4g spend recorded from usage")
        srv.shutdown()
    finally:
        lsrv.shutdown()
        asrv.shutdown()


def test_budget_cap_flip():
    print("[T5] budget cap flips escalation to local")
    _anthropic_mode["mode"] = "ok"
    lsrv, lbase = _start(_LocalStub)
    asrv, abase = _start(_AnthropicStub)
    try:
        # tiny cap so one call blows the hour budget
        router = lr.Router(local_base=lbase, api_key="sk-fake",
                           budget_usd_hour=0.0001,
                           log_path=os.path.join(HERE, "_t_router_log.jsonl"),
                           anthropic_base=abase)
        # pre-spend above the cap
        router.record_spend(0.01)
        check(router.over_budget(), "T5a over budget after pre-spend")
        srv = lr.serve(router, "127.0.0.1", 0)
        rbase = "http://127.0.0.1:%d" % srv.server_address[1]
        threading.Thread(target=srv.serve_forever, daemon=True).start()

        _anthropic_seen["body"] = None
        status, data = _post_router(rbase, stall_req())
        resp = json.loads(data)
        check(status == 200, "T5b status 200")
        # served by the LOCAL stub, not anthropic
        check(resp["message"]["tool_calls"][0]["function"]["name"] == "explore",
              "T5c budget cap -> served by LOCAL stub")
        check(_anthropic_seen["body"] is None, "T5d anthropic NOT called while capped")
        srv.shutdown()
    finally:
        lsrv.shutdown()
        asrv.shutdown()


def test_anthropic_error_fallback():
    print("[T6] anthropic upstream error -> transparent local fallback")
    _anthropic_mode["mode"] = "error"
    lsrv, lbase = _start(_LocalStub)
    asrv, abase = _start(_AnthropicStub)
    try:
        router = lr.Router(local_base=lbase, api_key="sk-fake",
                           budget_usd_hour=0.50,
                           log_path=os.path.join(HERE, "_t_router_log.jsonl"),
                           anthropic_base=abase)
        srv = lr.serve(router, "127.0.0.1", 0)
        rbase = "http://127.0.0.1:%d" % srv.server_address[1]
        threading.Thread(target=srv.serve_forever, daemon=True).start()

        status, data = _post_router(rbase, stall_req())
        resp = json.loads(data)
        check(status == 200, "T6a status 200 despite anthropic 529")
        # fell back to LOCAL stub — brain gets a valid Ollama response
        check(resp["message"]["tool_calls"][0]["function"]["name"] == "explore",
              "T6b fell back to LOCAL stub on anthropic error")
        check(isinstance(resp["message"]["tool_calls"][0]["function"]["arguments"], dict),
              "T6c fallback response is well-formed for the brain")
        srv.shutdown()
    finally:
        _anthropic_mode["mode"] = "ok"
        lsrv.shutdown()
        asrv.shutdown()


def main():
    for fn in (test_routing_decisions, test_translation_pure, test_local_passthrough,
               test_anthropic_roundtrip, test_budget_cap_flip, test_anthropic_error_fallback):
        fn()
    print("\n%d passed, %d failed" % (_PASS, _FAIL))
    # clean up the temp log
    try:
        os.remove(os.path.join(HERE, "_t_router_log.jsonl"))
    except OSError:
        pass
    return 1 if _FAIL else 0


if __name__ == "__main__":
    sys.exit(main())
