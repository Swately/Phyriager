#!/usr/bin/env python3
# tools/bot_auth.py — authenticate the BOT's Minecraft account, headless, without ever
# handling a password.
#
# ── WHY IT IS BUILT THIS WAY ─────────────────────────────────────────────────────────────
# The obvious design — a web form that asks for the Microsoft email and password — is the
# shape of a phishing page, and it does not work anyway: Microsoft accounts carry MFA and
# the password grant is not permitted for these scopes.
#
# This uses the OAuth 2.0 DEVICE CODE FLOW, which exists precisely for machines with no
# browser. The operator authorises on Microsoft's own domain, in their own browser; this
# process only ever sees a short code and, later, a token. **No credential passes through
# Phyriager at any point.** The HTML page this serves displays a code and a status; it has
# no password field, and it must never grow one.
#
# ── THE CHAIN (verified against minecraft.wiki/w/Microsoft_authentication, 2026-08-03) ────
#   1. device code   -> login.microsoftonline.com/consumers/oauth2/v2.0/devicecode
#   2. poll token    -> login.microsoftonline.com/consumers/oauth2/v2.0/token
#   3. Xbox Live     -> user.auth.xboxlive.com/user/authenticate
#   4. XSTS          -> xsts.auth.xboxlive.com/xsts/authorize   (rp://api.minecraftservices.com/)
#   5. Minecraft     -> api.minecraftservices.com/authentication/login_with_xbox
#   6. entitlement   -> api.minecraftservices.com/entitlements/mcstore
#   7. profile       -> api.minecraftservices.com/minecraft/profile   (name + uuid)
# The `consumers` tenant and the `XboxLive.signin` scope are both REQUIRED; the wiki is
# explicit that the next endpoint fails unhelpfully otherwise.
#
# ── WHAT YOU MUST PROVIDE ────────────────────────────────────────────────────────────────
# A client id from your OWN Azure application ($PHYRIAGER_MS_CLIENT_ID or --client-id).
# Two things about it, both from the wiki and both easy to trip over:
#   * the app must use the `consumers` tenant;
#   * a NEW Azure app must be approved for the Minecraft API through Mojang's form, or
#     api.minecraftservices.com answers 403 no matter how correct everything else is.
# Borrowing another project's client id is not an option here: it is their registration,
# not ours.
#
# ── TOKENS ───────────────────────────────────────────────────────────────────────────────
# The refresh token is written to the state directory (git-ignored) so the bot can renew
# itself unattended after the one human authorisation. It is a credential: treat the file
# the way you would an SSH key. Nothing is ever logged that could reconstruct it.
#
# Stdlib only.
import argparse
import http.server
import json
import os
import stat
import sys
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

import phyriager_paths

# ── endpoints ────────────────────────────────────────────────────────────────────────────
MS_DEVICECODE = "https://login.microsoftonline.com/consumers/oauth2/v2.0/devicecode"
MS_TOKEN      = "https://login.microsoftonline.com/consumers/oauth2/v2.0/token"
XBL_AUTH      = "https://user.auth.xboxlive.com/user/authenticate"
XSTS_AUTH     = "https://xsts.auth.xboxlive.com/xsts/authorize"
MC_LOGIN      = "https://api.minecraftservices.com/authentication/login_with_xbox"
MC_STORE      = "https://api.minecraftservices.com/entitlements/mcstore"
MC_PROFILE    = "https://api.minecraftservices.com/minecraft/profile"

SCOPE = "XboxLive.signin offline_access"   # offline_access is what yields a refresh token
TOKEN_FILE = "bot_account.json"


# ── tiny HTTP helpers (stdlib; no requests dependency) ───────────────────────────────────
def _post(url, payload, headers=None, form=False, timeout=30):
    if form:
        body = urllib.parse.urlencode(payload).encode()
        hdrs = {"Content-Type": "application/x-www-form-urlencoded"}
    else:
        body = json.dumps(payload).encode()
        hdrs = {"Content-Type": "application/json", "Accept": "application/json"}
    hdrs.update(headers or {})
    req = urllib.request.Request(url, data=body, headers=hdrs, method="POST")
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read().decode() or "{}")
    except urllib.error.HTTPError as e:
        raw = e.read().decode(errors="replace")
        try:
            return e.code, json.loads(raw or "{}")
        except json.JSONDecodeError:
            return e.code, {"_raw": raw[:400]}


def _get(url, bearer, timeout=30):
    req = urllib.request.Request(url, headers={"Authorization": f"Bearer {bearer}",
                                               "Accept": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=timeout) as r:
            return r.status, json.loads(r.read().decode() or "{}")
    except urllib.error.HTTPError as e:
        raw = e.read().decode(errors="replace")
        try:
            return e.code, json.loads(raw or "{}")
        except json.JSONDecodeError:
            return e.code, {"_raw": raw[:400]}


# ── the chain ────────────────────────────────────────────────────────────────────────────
def start_device_code(client_id):
    """Ask Microsoft for a device code. Returns the payload with user_code + verification_uri."""
    st, d = _post(MS_DEVICECODE, {"client_id": client_id, "scope": SCOPE}, form=True)
    if st != 200:
        raise RuntimeError(f"device code request failed ({st}): {d.get('error_description') or d}")
    return d


def poll_for_token(client_id, device_code, interval, expires_in, on_tick=None):
    """Poll until the operator authorises, the code expires, or Microsoft refuses."""
    deadline = time.monotonic() + max(30, int(expires_in))
    wait = max(1, int(interval))
    while time.monotonic() < deadline:
        time.sleep(wait)
        st, d = _post(MS_TOKEN, {"grant_type": "urn:ietf:params:oauth:grant-type:device_code",
                                 "client_id": client_id, "device_code": device_code}, form=True)
        if st == 200:
            return d
        err = d.get("error")
        if err == "authorization_pending":
            if on_tick:
                on_tick(int(deadline - time.monotonic()))
            continue
        if err == "slow_down":
            wait += 5
            continue
        raise RuntimeError(f"authorisation failed: {err}: {d.get('error_description')}")
    raise RuntimeError("the device code expired before it was authorised")


def refresh(client_id, refresh_token):
    st, d = _post(MS_TOKEN, {"grant_type": "refresh_token", "client_id": client_id,
                             "refresh_token": refresh_token, "scope": SCOPE}, form=True)
    if st != 200:
        raise RuntimeError(f"refresh failed ({st}): {d.get('error_description') or d}")
    return d


def minecraft_token(ms_access_token):
    """Microsoft access token -> Minecraft access token + profile. Raises with a readable
    reason at whichever hop fails, because a bare 401 three calls deep is unreadable."""
    st, xbl = _post(XBL_AUTH, {
        "Properties": {"AuthMethod": "RPS", "SiteName": "user.auth.xboxlive.com",
                       "RpsTicket": f"d={ms_access_token}"},
        "RelyingParty": "http://auth.xboxlive.com", "TokenType": "JWT"})
    if st != 200:
        raise RuntimeError(f"Xbox Live rejected the token ({st}): {xbl}")
    xbl_token = xbl["Token"]
    uhs = xbl["DisplayClaims"]["xui"][0]["uhs"]

    st, xsts = _post(XSTS_AUTH, {
        "Properties": {"SandboxId": "RETAIL", "UserTokens": [xbl_token]},
        "RelyingParty": "rp://api.minecraftservices.com/", "TokenType": "JWT"})
    if st == 401:
        # The documented, and genuinely common, failure: no Xbox profile, or a child account.
        raise RuntimeError(f"XSTS refused this account ({xsts.get('XErr')}): it usually means the "
                           f"account has no Xbox profile yet, or is a child account without "
                           f"family consent. Sign in once at minecraft.net, then retry.")
    if st != 200:
        raise RuntimeError(f"XSTS failed ({st}): {xsts}")
    xsts_token = xsts["Token"]

    st, mc = _post(MC_LOGIN, {"identityToken": f"XBL3.0 x={uhs};{xsts_token}"})
    if st != 200:
        raise RuntimeError(f"Minecraft login failed ({st}): {mc}. A 403 here usually means the "
                           f"Azure app has not been approved for the Minecraft API.")
    mc_token = mc["access_token"]

    st, ent = _get(MC_STORE, mc_token)
    owns = bool(ent.get("items")) if st == 200 else False

    st, prof = _get(MC_PROFILE, mc_token)
    if st != 200:
        raise RuntimeError(f"this account has no Minecraft profile ({st}): {prof}. It probably "
                           f"does not own the game, or has never set a username.")
    return {"mc_access_token": mc_token, "name": prof.get("name"), "uuid": prof.get("id"),
            "owns_game": owns, "expires_in": mc.get("expires_in")}


# ── token store ──────────────────────────────────────────────────────────────────────────
def token_path():
    return phyriager_paths.state_dir() / TOKEN_FILE


def save_tokens(d):
    p = token_path()
    p.parent.mkdir(parents=True, exist_ok=True)
    p.write_text(json.dumps(d, indent=2) + "\n", encoding="utf-8")
    try:                       # best-effort 0600; no-op where the platform ignores it
        os.chmod(p, stat.S_IRUSR | stat.S_IWUSR)
    except OSError:
        pass
    return p


def load_tokens():
    p = token_path()
    return json.loads(p.read_text(encoding="utf-8")) if p.is_file() else None


# ── shared state for the status page ─────────────────────────────────────────────────────
STATE = {"phase": "idle", "user_code": None, "verification_uri": None,
         "message": "Not started.", "profile": None, "error": None}
_LOCK = threading.Lock()


def set_state(**kw):
    with _LOCK:
        STATE.update(kw)


def snapshot():
    with _LOCK:
        return dict(STATE)


def run_flow(client_id):
    """The whole authorisation, start to finish. Updates STATE as it goes."""
    try:
        set_state(phase="requesting", message="Asking Microsoft for a device code…", error=None)
        dc = start_device_code(client_id)
        set_state(phase="waiting", user_code=dc["user_code"],
                  verification_uri=dc.get("verification_uri") or "https://microsoft.com/link",
                  message="Waiting for you to authorise on Microsoft's site.")
        tok = poll_for_token(client_id, dc["device_code"], dc.get("interval", 5),
                             dc.get("expires_in", 900),
                             on_tick=lambda s: set_state(message=f"Waiting… {s}s left"))
        set_state(phase="exchanging", message="Authorised. Exchanging for a Minecraft token…")
        mc = minecraft_token(tok["access_token"])
        save_tokens({"refresh_token": tok.get("refresh_token"), "client_id": client_id,
                     "name": mc["name"], "uuid": mc["uuid"], "saved_at": int(time.time())})
        set_state(phase="done", profile={"name": mc["name"], "uuid": mc["uuid"],
                                         "owns_game": mc["owns_game"]},
                  message=f"Signed in as {mc['name']}.")
    except Exception as e:                       # noqa: BLE001 — surfaced verbatim to the page
        set_state(phase="error", error=str(e), message="Authorisation failed.")


# ── status page (NO credential fields, by design) ────────────────────────────────────────
PAGE = """<!doctype html><meta charset=utf-8><title>Phyriager · bot sign-in</title>
<style>
 body{font:16px/1.55 system-ui,sans-serif;max-width:44rem;margin:3rem auto;padding:0 1rem;
      background:#11131a;color:#e6e8ef}
 code{background:#1c1f2a;padding:.15em .4em;border-radius:4px}
 .code{font:700 2.4rem/1.2 ui-monospace,monospace;letter-spacing:.16em;background:#1c1f2a;
       padding:1rem 1.2rem;border-radius:10px;display:inline-block;margin:.6rem 0}
 a{color:#8ab4ff} .err{color:#ff8a8a;white-space:pre-wrap}
 .ok{color:#8ae6a2} .muted{color:#98a0b3;font-size:.92rem}
 .note{border-left:3px solid #3a4056;padding:.3rem 0 .3rem 1rem;margin:1.4rem 0}
</style>
<h1>Sign the bot in</h1>
<div id=body>Loading…</div>
<div class=note><strong>This page will never ask for your password.</strong>
You authorise on Microsoft's own site; this server only ever sees a short code and,
afterwards, a token. If any page claiming to be Phyriager asks you to type a Microsoft
password, it is not this one.</div>
<script>
async function tick(){
  const s = await (await fetch('/status')).json();
  const b = document.getElementById('body');
  if(s.phase==='waiting'){
    b.innerHTML = `<p>Open <a href="${s.verification_uri}" target=_blank rel=noopener>`
      + `${s.verification_uri}</a> and enter this code:</p>`
      + `<div class=code>${s.user_code}</div><p class=muted>${s.message}</p>`;
  } else if(s.phase==='done'){
    b.innerHTML = `<p class=ok>Signed in as <strong>${s.profile.name}</strong></p>`
      + `<p class=muted>UUID <code>${s.profile.uuid}</code><br>`
      + `owns the game: ${s.profile.owns_game}</p>`;
  } else if(s.phase==='error'){
    b.innerHTML = `<p class=err>${s.error}</p>`;
  } else {
    b.innerHTML = `<p class=muted>${s.message}</p>`;
  }
}
tick(); setInterval(tick, 2000);
</script>
"""


class Handler(http.server.BaseHTTPRequestHandler):
    def _send(self, code, body, ctype):
        data = body.encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        if self.path.startswith("/status"):
            self._send(200, json.dumps(snapshot()), "application/json")
        elif self.path in ("/", "/index.html"):
            self._send(200, PAGE, "text/html; charset=utf-8")
        else:
            self._send(404, "not found", "text/plain")

    def log_message(self, *a):        # quiet; the flow reports its own progress
        pass


def main(argv=None):
    ap = argparse.ArgumentParser(description="Sign the Phyriager bot in to Minecraft (device code flow).")
    ap.add_argument("--client-id", default=os.environ.get("PHYRIAGER_MS_CLIENT_ID"),
                    help="Azure application (client) id; or set $PHYRIAGER_MS_CLIENT_ID")
    ap.add_argument("--port", type=int, default=8899)
    ap.add_argument("--bind", default="127.0.0.1",
                    help="0.0.0.0 exposes the status page to the LAN — a deliberate choice, "
                         "not a default")
    ap.add_argument("--status", action="store_true", help="print the stored account and exit")
    args = ap.parse_args(argv)

    if args.status:
        t = load_tokens()
        if not t:
            print(f"no stored account at {token_path()}")
            return 1
        print(f"account : {t.get('name')}  ({t.get('uuid')})")
        print(f"stored  : {token_path()}")
        print(f"refresh : {'present' if t.get('refresh_token') else 'MISSING'}")
        return 0

    if not args.client_id:
        print("No client id. Set $PHYRIAGER_MS_CLIENT_ID or pass --client-id.\n"
              "It comes from YOUR Azure application registration:\n"
              "  * the app must use the `consumers` tenant\n"
              "  * a new app must be approved for the Minecraft API, or api.minecraftservices.com\n"
              "    answers 403 however correct everything else is\n"
              "See https://minecraft.wiki/w/Microsoft_authentication", file=sys.stderr)
        return 2

    threading.Thread(target=run_flow, args=(args.client_id,), daemon=True).start()
    srv = http.server.ThreadingHTTPServer((args.bind, args.port), Handler)
    print(f"[bot-auth] status page: http://{args.bind}:{args.port}/")
    print("[bot-auth] no password is ever requested; authorise on Microsoft's site.")
    try:
        while True:
            srv.handle_request()
            if snapshot()["phase"] in ("done", "error"):
                # keep serving briefly so the page can show the final state
                end = time.monotonic() + 20
                while time.monotonic() < end:
                    srv.handle_request()
                break
    except KeyboardInterrupt:
        pass
    s = snapshot()
    if s["phase"] == "done":
        print(f"[bot-auth] signed in as {s['profile']['name']} ({s['profile']['uuid']})")
        print(f"[bot-auth] refresh token stored at {token_path()}")
        return 0
    print(f"[bot-auth] {s.get('error') or 'not completed'}", file=sys.stderr)
    return 1


if __name__ == "__main__":
    raise SystemExit(main())

# Made with my soul - Swately <3
