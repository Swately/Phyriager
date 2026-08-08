#!/usr/bin/env python3
# tools/vision_ui/tests/test_routines_api.py
# ROUTINE_LIBRARY §4.7 — end-to-end test of the LLM AUTHORING surface on the supervision bridge:
# GET /schema.json and POST /routines.
#
# It runs the REAL bridge as a subprocess against a REAL validate_routine.py subprocess — no mocks,
# no monkeypatching — because the thing under test IS the wiring between three processes and a
# directory. A test that stubbed the validator would prove nothing about the endpoint's whole point
# (surgical error lines coming back in-band).
#
# ISOLATION: the repo is never written to. Every run builds a throw-away tree under tempfile:
#     <tmp>/data/routines/          <- a COPY of brain/data/routines (registries + examples)
#     <tmp>/tools_full/             <- phyriager_paths.py + validate_routine.py + vision_ui/bridge.py
#     <tmp>/tools_novalidator/      <- the same MINUS validate_routine.py (the partial-deploy case)
# with $PHYRIAGER_DATA_DIR pointed at <tmp>/data so the validator reads the copied registries.
# Installs land in the copy and die with the temp dir.
#
# Stdlib only. Run: python tools/vision_ui/tests/test_routines_api.py
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import urllib.error
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
TOOLS = os.path.dirname(os.path.dirname(HERE))          # <root>/tools
ROOT = os.path.dirname(TOOLS)
REAL_ROUTINES = os.path.join(ROOT, 'brain', 'data', 'routines')

_failures = []
_checks = [0]


def check(cond, label):
    _checks[0] += 1
    if cond:
        print('  PASS %s' % label)
    else:
        print('  FAIL %s' % label)
        _failures.append(label)
    return bool(cond)


def free_port():
    s = socket.socket()
    s.bind(('127.0.0.1', 0))
    p = s.getsockname()[1]
    s.close()
    return p


# ── the fixtures ───────────────────────────────────────────────────────────────────────────────
def valid_routine(name='probe_route', rid=900):
    """A minimal routine that PASSES the whole gate: envelope schema, leaf checks, param discipline
    (an int param in a uint slot), pulse discipline (menu => emit once + timeout_ticks >= 2), and a
    tick_bound equal to the recomputation (1 step * 6 ticks * 2 for the enter gate = 12)."""
    return {
        "id": rid, "name": name, "type": "coroutine", "tier": 1,
        "tags": ["inventory", "craft"],
        "params": [{"name": "log_item", "kind": "int", "default": 8, "doc": "log item id"}],
        "doc": "Test fixture for the /routines endpoint. Installed into a temp dir and discarded.",
        "risk": "safe", "capability": "game_action", "version": "1.0",
        "body": {
            "shape": "routinescript.v1", "tick_bound": 12,
            "steps": [{
                "label": "grab_logs", "timeout_ticks": 6,
                "enter": {"kind": "inv_has", "item": "$log_item", "a": 1},
                "act": {"emit": "once",
                        "menu": {"op": "move_item", "click": "pickup", "button": 0, "arg": "$log_item"}},
                "success": {"kind": "timeout_only"}, "on_fail": "abort",
            }],
        },
    }


def broken_routine():
    """Three DIFFERENT classes of fault at once, so the response must carry three distinct exact-path
    lines: an unknown gate kind (leaf check), a float param in a uint slot (param discipline), and a
    declared tick_bound that disagrees with the recomputation."""
    r = valid_routine('probe_broken', 901)
    r['params'].append({"name": "thresh", "kind": "float", "default": 1.5, "doc": "a float"})
    r['body']['tick_bound'] = 999
    r['body']['steps'][0]['success'] = {"kind": "teleport_within"}
    r['body']['steps'][0]['act']['hold_item'] = "$thresh"
    return r


# ── HTTP helpers ───────────────────────────────────────────────────────────────────────────────
def call(base, method, path, body=None, raw_body=None):
    """Return (status, parsed_json). 4xx/5xx bodies are parsed too — on this endpoint the error body
    IS the payload, so a test that only looked at the status would miss the product."""
    data = raw_body if raw_body is not None else (
        json.dumps(body).encode('utf-8') if body is not None else None)
    req = urllib.request.Request(base + path, data=data, method=method)
    if data:
        req.add_header('Content-Type', 'application/json')
    try:
        with urllib.request.urlopen(req, timeout=120) as r:
            return r.status, json.loads(r.read().decode('utf-8'))
    except urllib.error.HTTPError as e:
        payload = e.read().decode('utf-8')
        try:
            return e.code, json.loads(payload)
        except ValueError:
            return e.code, {'_raw': payload}


def wait_ready(base, proc, timeout_s=25):
    """Poll until the bridge answers. Fails loudly (with the child's output) rather than hanging."""
    deadline = time.time() + timeout_s
    while time.time() < deadline:
        if proc.poll() is not None:
            out = proc.stdout.read().decode('utf-8', 'replace') if proc.stdout else ''
            raise RuntimeError('bridge exited early (rc=%s):\n%s' % (proc.returncode, out))
        try:
            with urllib.request.urlopen(base + '/schema.json', timeout=2):
                return True
        except Exception:
            time.sleep(0.2)
    raise RuntimeError('bridge did not become ready within %ss' % timeout_s)


class Bridge:
    """Run one bridge subprocess against a given tools layout + routines dir."""

    def __init__(self, tools_dir, routines_dir, data_dir):
        self.port = free_port()
        self.base = 'http://127.0.0.1:%d' % self.port
        env = dict(os.environ, PHYRIAGER_DATA_DIR=data_dir, PYTHONIOENCODING='utf-8')
        self.proc = subprocess.Popen(
            [sys.executable, os.path.join(tools_dir, 'vision_ui', 'bridge.py'),
             '--port', str(self.port), '--bind', '127.0.0.1', '--routines-dir', routines_dir],
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=env)

    def __enter__(self):
        wait_ready(self.base, self.proc)
        return self

    def __exit__(self, *exc):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=10)
        except subprocess.TimeoutExpired:
            self.proc.kill()
        if self.proc.stdout:
            self.proc.stdout.close()


# ── the tests ──────────────────────────────────────────────────────────────────────────────────
def test_schema(base):
    print('\n[1] GET /schema.json — the whole authoring contract, no token')
    st, p = call(base, 'GET', '/schema.json')
    check(st == 200 and p.get('ok') is True, 'HTTP 200 + ok:true')
    check(isinstance(p.get('schema'), dict) and 'properties' in p['schema'],
          'routine.schema.json is parsed and present')
    acts = (p.get('permitted_actions') or {}).get('actions') or []
    flds = (p.get('perception_fields') or {}).get('fields') or []
    check(len(acts) > 0, 'permitted_actions present (%d actions)' % len(acts))
    check(len(flds) > 0, 'perception_fields present (%d fields)' % len(flds))
    names = [e.get('file') for e in p.get('examples') or []]
    check(names == ['respawn.routine.json', 'craft_planks.routine.json'],
          'both canonical examples present, in order: %s' % names)
    check(all(isinstance(e.get('routine'), dict) and e['routine'].get('body')
              for e in p.get('examples') or []),
          'examples carry the FULL routine JSON (envelope + body), not a descriptor')
    pm = p.get('params_model') or {}
    check(all(k in pm for k in ('slots', 'binds_here', 'literal_only', 'id_space', 'tick_bound')),
          'params_model states slots / binds_here / literal_only / id_space / tick_bound')
    check('p0' in pm.get('slots', '') and 'p2' in pm.get('slots', ''), 'params_model names p0..p2')
    check(set(pm.get('literal_only') or []) ==
          {'act.menu.slot', 'act.yaw', 'act.pitch', 'repeat.count'},
          'literal_only is exactly the set with no MotionStep param binding')
    check('100' in pm.get('id_space', ''), 'params_model states the id >= 100 authorable space')
    return p


def test_dry_run(base, routines_dir):
    print('\n[2] POST /routines?dry_run=1 — a VALID routine validates and installs NOTHING')
    st, p = call(base, 'POST', '/routines?dry_run=1', valid_routine())
    check(st == 200 and p.get('ok') is True, 'HTTP 200 + ok:true')
    check(p.get('validator', {}).get('verdict') == 'PASS', 'validator verdict PASS')
    check('PASS' in (p.get('report') or ''), 'the full validator report came back in-band')
    check(p.get('installed') == [], 'installed[] is empty')
    check(not os.path.isfile(os.path.join(routines_dir, 'probe_route.routine.json')),
          'nothing was written to the routines dir')


def test_broken(base, routines_dir):
    print('\n[3] POST /routines — a BROKEN routine returns the surgical error lines')
    st, p = call(base, 'POST', '/routines', broken_routine())
    check(st == 200, 'HTTP 200 (the error body must reach a client that raises on 4xx)')
    check(p.get('ok') is False, 'ok:false')
    errs = p.get('errors') or []
    check(len(errs) == 3, 'three distinct faults -> three error lines (got %d)' % len(errs))
    check(any('unknown gate kind' in e for e in errs), 'leaf check fired (unknown gate kind)')
    check(any('float->u16' in e for e in errs), 'param discipline fired (float in a uint slot)')
    check(any('tick_bound' in e and 'recomputed' in e for e in errs),
          'tick_bound check fired AND names the recomputed value')
    check(all(e.startswith(('step[', 'tick_bound', 'milestone', 'guard', '<root>')) for e in errs),
          'every line is exact-path prefixed')
    check(p.get('installed') == [], 'nothing installed')
    check(not os.path.isfile(os.path.join(routines_dir, 'probe_broken.routine.json')),
          'the failed routine did not land on disk')


def test_envelope_rejections(base):
    print('\n[4] POST /routines — envelope rejections happen BEFORE the validator runs')
    st, p = call(base, 'POST', '/routines', valid_routine('respawn_impostor', 4))
    check(st == 400 and p.get('ok') is False, 'id 4 -> HTTP 400')
    check('authorable floor' in (p.get('error') or '') and 'MotionScript' in (p.get('error') or ''),
          'the refusal explains the hand-written P0 band')
    st, p = call(base, 'POST', '/routines', valid_routine('probe_route', 99))
    check(st == 400, 'id 99 (just under the floor) -> HTTP 400')
    st, p = call(base, 'POST', '/routines', valid_routine('../escape', 900))
    check(st == 400 and 'snake_case' in (p.get('error') or ''),
          'a traversal-shaped name -> HTTP 400 (the name regex IS the path safety)')
    st, p = call(base, 'POST', '/routines', valid_routine('Bad-Name', 900))
    check(st == 400, 'a non-snake_case name -> HTTP 400')
    r = valid_routine()
    r['id'] = '900'
    st, p = call(base, 'POST', '/routines', r)
    check(st == 400 and "'id' must be an integer" in (p.get('error') or ''),
          'a string id -> HTTP 400')
    st, p = call(base, 'POST', '/routines', raw_body=b'{not json')
    check(st == 400 and 'bad JSON' in (p.get('error') or ''), 'malformed JSON -> HTTP 400')
    st, p = call(base, 'POST', '/routines', raw_body=b'x' * (64 * 1024 + 1))
    check(st == 413, 'a body over the 64 KiB cap -> HTTP 413')


def test_install_and_replace(base, routines_dir):
    print('\n[5] POST /routines — install, then the overwrite rule (409 unless ?replace=1)')
    target = os.path.join(routines_dir, 'probe_route.routine.json')
    st, p = call(base, 'POST', '/routines', valid_routine())
    check(st == 200 and p.get('ok') is True, 'first install -> HTTP 200 + ok:true')
    check(p.get('installed') == [target], 'installed[] names the target file')
    check(p.get('replaced') is False, 'replaced:false on a fresh install')
    check(os.path.isfile(target), 'the file is on disk')
    check(p.get('compile', {}).get('ran') is False,
          'compiler absent -> compile.ran:false and the response SAYS the .json alone was installed')

    st, p = call(base, 'POST', '/routines', valid_routine())
    check(st == 409 and p.get('ok') is False, 'same name without ?replace=1 -> HTTP 409')
    check(p.get('conflict') == target, 'the conflict names the file')
    check(p.get('validator', {}).get('verdict') == 'PASS',
          'the 409 still carries the validation result (the work is not lost)')

    bumped = valid_routine()
    bumped['version'] = '1.1'
    st, p = call(base, 'POST', '/routines?replace=1', bumped)
    check(st == 200 and p.get('ok') is True, 'same name WITH ?replace=1 -> HTTP 200 + ok:true')
    check(p.get('replaced') is True, 'replaced:true')
    with open(target, encoding='utf-8') as f:
        check(json.load(f).get('version') == '1.1', 'the NEW bytes are on disk (version 1.1)')
    check([f for f in os.listdir(routines_dir) if f.startswith('.') and f.endswith('.tmp')] == [],
          'the atomic-install staging file was consumed, none left behind')

    st, p = call(base, 'GET', '/playbook.json')
    check(any(r.get('name') == 'probe_route' for r in p.get('routines') or []),
          'the installed routine now appears in /playbook.json')


def test_compiler_probe(base, tools_dir, routines_dir):
    print('\n[6] POST /routines — the compiler is probed PER REQUEST, not at startup')
    stub = os.path.join(tools_dir, 'routine_compile.py')
    check(not os.path.isfile(stub), 'precondition: no compiler at this point')
    with open(stub, 'w', encoding='utf-8') as f:
        f.write('import sys\n'
                'name = sys.argv[1]\n'
                'print("stub-compiler: compiled %s" % name)\n'
                'sys.exit(3 if name.endswith("_boom") else 0)\n')
    try:
        # The server has been running the whole time: if the probe were done at startup this POST
        # would still report the compiler absent.
        st, p = call(base, 'POST', '/routines', valid_routine('probe_compiled', 902))
        c = p.get('compile') or {}
        check(st == 200 and p.get('ok') is True, 'install -> HTTP 200 + ok:true')
        check(c.get('ran') is True, 'the compiler dropped in mid-run WAS found and run')
        check(c.get('ok') is True and 'stub-compiler: compiled probe_compiled' in (c.get('report') or ''),
              "the compiler's stdout is surfaced in compile.report")

        st, p = call(base, 'POST', '/routines', valid_routine('probe_boom', 903))
        c = p.get('compile') or {}
        check(st == 200, 'a failing compiler still returns 200')
        check(os.path.isfile(os.path.join(routines_dir, 'probe_boom.routine.json')),
              'the VALID .json stays installed even when the compiler fails')
        check(c.get('ok') is False and c.get('returncode') == 3, 'compile.ok:false + the exit code')
        check('exited 3' in (p.get('note') or ''), 'the note declares the compile failure LOUDLY')
    finally:
        os.remove(stub)


def test_validator_absent(tools_novalidator, routines_dir, data_dir):
    print('\n[7] a partial deploy (no validate_routine.py) -> 503, never a crash, never an install')
    with Bridge(tools_novalidator, routines_dir, data_dir) as b:
        st, p = call(b.base, 'POST', '/routines', valid_routine('probe_novalidator', 904))
        check(st == 503 and p.get('ok') is False, 'POST /routines -> HTTP 503')
        check('validator not deployed' in (p.get('error') or ''), 'the error names the cause')
        check(not os.path.isfile(os.path.join(routines_dir, 'probe_novalidator.routine.json')),
              'nothing was installed without a validator')
        st, p = call(b.base, 'GET', '/schema.json')
        check(st == 200 and p.get('ok') is True,
              '/schema.json still serves the contract (it needs no validator)')
        check(p['authoring']['validator']['present'] is False,
              '/schema.json DECLARES the missing validator instead of hiding it')


def main():
    print('=== ROUTINE_LIBRARY §4.7 — bridge authoring API (/schema.json, POST /routines) ===')
    if not os.path.isdir(REAL_ROUTINES):
        print('SKIP: %s not found' % REAL_ROUTINES)
        return 0

    tmp = tempfile.mkdtemp(prefix='phyriager_routines_api_')
    try:
        data_dir = os.path.join(tmp, 'data')
        routines_dir = os.path.join(data_dir, 'routines')
        shutil.copytree(REAL_ROUTINES, routines_dir)

        full = os.path.join(tmp, 'tools_full')
        novalidator = os.path.join(tmp, 'tools_novalidator')
        for layout, extra in ((full, ('validate_routine.py',)), (novalidator, ())):
            os.makedirs(os.path.join(layout, 'vision_ui'))
            shutil.copy2(os.path.join(TOOLS, 'phyriager_paths.py'), layout)
            shutil.copy2(os.path.join(TOOLS, 'vision_ui', 'bridge.py'),
                         os.path.join(layout, 'vision_ui'))
            for fn in extra:
                shutil.copy2(os.path.join(TOOLS, fn), layout)

        print('tmp tree     : %s' % tmp)
        print('routines dir : %s (copy — the repo is never written to)' % routines_dir)

        with Bridge(full, routines_dir, data_dir) as b:
            print('bridge       : %s' % b.base)
            test_schema(b.base)
            test_dry_run(b.base, routines_dir)
            test_broken(b.base, routines_dir)
            test_envelope_rejections(b.base)
            test_install_and_replace(b.base, routines_dir)
            test_compiler_probe(b.base, full, routines_dir)

        test_validator_absent(novalidator, routines_dir, data_dir)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print('\n%d checks, %d failed' % (_checks[0], len(_failures)))
    for f in _failures:
        print('  FAILED: %s' % f)
    print('RESULT:', 'PASS' if not _failures else 'FAIL')
    return 1 if _failures else 0


if __name__ == '__main__':
    raise SystemExit(main())

# Made with my soul - Swately <3
