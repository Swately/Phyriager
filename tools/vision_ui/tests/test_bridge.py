#!/usr/bin/env python3
# tools/vision_ui/tests/test_bridge.py
# Synthetic-writer validation for the VISION_UI S1 bridge (no live game needed).
#
# Builds the REAL Windows named mapping (header layout + byte pattern derived from
# bridge.OFFSETS_V3 — the C++-generated offsets, never hand-derived) and proves the
# bridge's four load-bearing contracts:
#   A  consistent seqlock read + ABSOLUTE geometry reconstruction match the writer
#   B  seqlock retry on a torn (odd-seq) write ⇒ keeps last snapshot, recovers
#   C  ABI version mismatch is REFUSED LOUDLY (sticky, never silently reinterpreted)
#   D  /frame.png: synthetic frame.v1 ⇒ a valid stdlib PNG
#   E  end-to-end SSE: /events yields a perception + status frame; a telemetry line
#      appended to the tail dir is passed through; a real smoke file is tailed too.
#   G  PIVOT deltas: /localmap.bin (404 absent; synthetic 49^3 round-trip: origin +
#      sampled cells/light; status.localmap) + /frame.png X-Frame-Seq/ETag 304 skip.
#
# Run:  python tests/test_bridge.py        (from tools/vision_ui/)
#
import contextlib
import io
import mmap
import os
import struct
import sys
import threading
import time
import urllib.request

try:  # rich unicode in the report shouldn't die on a cp1252 console
    sys.stdout.reconfigure(encoding='utf-8')
    sys.stderr.reconfigure(encoding='utf-8')
except Exception:
    pass

sys.path.insert(0, os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
import bridge  # noqa: E402

OFF = bridge.OFFSETS_V3
PERC_TOTAL = OFF['header']['size'] + OFF['perception_size']
FRAME_TOTAL = OFF['frame']['header_size'] + OFF['frame']['payload_size']

_fails = []


def check(cond, msg):
    print(("  PASS " if cond else "  FAIL ") + msg)
    if not cond:
        _fails.append(msg)


# ── synthetic perception writer ────────────────────────────────────────────────
def w_u32(mm, off, v):
    struct.pack_into('<I', mm, off, v & 0xFFFFFFFF)


def w_i32(mm, off, v):
    struct.pack_into('<i', mm, off, v)


def w_u64(mm, off, v):
    struct.pack_into('<Q', mm, off, v)


def w_f32(mm, off, v):
    struct.pack_into('<f', mm, off, v)


def w_u16(mm, off, v):
    struct.pack_into('<H', mm, off, v & 0xFFFF)


def w_u8(mm, off, v):
    mm[off] = v & 0xFF


def w_str(mm, off, s, length):
    b = s.encode('utf-8')[:length - 1]
    mm[off:off + len(b)] = b
    mm[off + len(b)] = 0


# Known ground-truth values the read-back must reproduce.
GT = dict(px=100.5, py=64.0, pz=-200.25, yaw=90.0, pitch=0.0,
          health=20.0, food=18, biome="desert",
          air=300, armor=5, xp=7, held_cat=3, held_dur=59,
          tod=6000, is_day=1, light=15, weather=0, caps=0x21,
          ent_dx=3.0, ent_dy=0.0, ent_dz=4.0, ent_cat=2, ent_flags=1,
          center_dist=10.0, center_cat=1, center_block=10)


def write_perception(mm, version=3, seq=0):
    H = OFF['header']
    P = OFF['p']
    V = OFF['vit']
    vb = P['vitals']
    # zero the whole region first
    mm[0:PERC_TOTAL] = b'\x00' * PERC_TOTAL
    # header
    w_u32(mm, H['seq'], seq)
    w_u32(mm, H['agent_pid'], 4242)
    w_u32(mm, H['version'], version)
    w_u32(mm, H['magic'], OFF['magic'])   # magic LAST (producer contract)
    # scalars — payload fields are addressed from the MAPPING base = header['size'] + field.
    base = H['size']
    w_u64(mm, base + P['game_tick'], 123456)
    w_f32(mm, base + P['px'], GT['px'])
    w_f32(mm, base + P['py'], GT['py'])
    w_f32(mm, base + P['pz'], GT['pz'])
    w_f32(mm, base + P['yaw'], GT['yaw'])
    w_f32(mm, base + P['pitch'], GT['pitch'])
    w_f32(mm, base + P['health'], GT['health'])
    w_u8(mm, base + P['food'], GT['food'])
    w_str(mm, base + P['biome'], GT['biome'], P['biome_len'])
    # vitals
    w_i32(mm, base + vb + V['air'], GT['air'])
    w_i32(mm, base + vb + V['armor'], GT['armor'])
    w_i32(mm, base + vb + V['xp_level'], GT['xp'])
    w_i32(mm, base + vb + V['sneaking'], 0)
    w_i32(mm, base + vb + V['held_cat'], GT['held_cat'])
    w_i32(mm, base + vb + V['held_durability'], GT['held_dur'])
    w_i32(mm, base + vb + V['time_of_day'], GT['tod'])
    w_i32(mm, base + vb + V['is_day'], GT['is_day'])
    w_i32(mm, base + vb + V['light_level'], GT['light'])
    w_i32(mm, base + vb + V['weather'], GT['weather'])
    w_i32(mm, base + vb + V['caps'], GT['caps'])
    # one entity
    w_u8(mm, base + P['entity_count'], 1)
    E = OFF['ent']
    eo = base + P['entities']
    w_f32(mm, eo + E['dx'], GT['ent_dx'])
    w_f32(mm, eo + E['dy'], GT['ent_dy'])
    w_f32(mm, eo + E['dz'], GT['ent_dz'])
    w_u8(mm, eo + E['cat'], GT['ent_cat'])
    w_u8(mm, eo + E['flags'], GT['ent_flags'])
    # vision: all 55 open (dist=RAY_MAX) except center ray idx = 2*11+5 = 27
    VF = OFF['vis']
    ray_max = OFF['fan']['ray_max']
    for idx in range(P['vis_rays']):
        vo = base + P['vision'] + idx * P['vis_stride']
        w_f32(mm, vo + VF['dist'], ray_max)
        w_u16(mm, vo + VF['cat'], 0)
        w_u16(mm, vo + VF['block_id'], 0)
    center = 2 * OFF['fan']['cols'] + 5
    vo = base + P['vision'] + center * P['vis_stride']
    w_f32(mm, vo + VF['dist'], GT['center_dist'])
    w_u16(mm, vo + VF['cat'], GT['center_cat'])
    w_u16(mm, vo + VF['block_id'], GT['center_block'])
    # gear[0] mainhand present
    G = OFF['gear_f']
    go = base + P['gear']
    w_u16(mm, go + G['item_id'], 777)
    w_u8(mm, go + G['durability_pct'], 88)
    w_u8(mm, go + G['slot_kind'], 0)


# ── TESTS ───────────────────────────────────────────────────────────────────────
def test_A_consistent(mm):
    print("[A] consistent seqlock read + ABSOLUTE geometry")
    write_perception(mm, version=3, seq=0)
    r = bridge.PerceptionReader()
    check(r.live(), "attach + magic/ABI gate passes")
    payloads = []
    for _ in range(3):
        raw, torn = r.read_raw()
        assert raw is not None
        payloads.append(bridge.decode_perception(raw))
        time.sleep(0.01)
    d = payloads[0]
    check(all(p['pos'] == d['pos'] and p['t'] == d['t'] for p in payloads),
          "3 consecutive reads are consistent (same tick+pos)")
    check(d['pos'] == {'x': 100.5, 'y': 64.0, 'z': -200.25}, "player pos round-trips")
    check(d['yaw'] == 90.0 and d['biome'] == 'desert', "yaw + biome round-trip")
    check(d['air'] == 300 and d['armor'] == 5 and d['light'] == 15 and d['caps'] == 0x21,
          "vitals (air/armor/light/caps) round-trip")
    check(d['held'] == {'cat': 3, 'dur': 59}, "held {cat,dur} round-trips")
    # entity ABSOLUTE = feet + delta
    e = d['entities'][0]
    check(e == {'x': 103.5, 'y': 64.0, 'z': -196.25, 'cat': 2, 'flags': 1},
          "entity ABSOLUTE pos = feet + (dx,dy,dz)  ->  %r" % e)
    # center ray: eye=(100.5, 65.62, -200.25); yaw 90° pitch 0 ⇒ dir=(-1,0,0); hit x = 100.5-10
    cray = d['rays'][2 * 11 + 5]
    check(abs(cray['hx'] - 90.5) < 1e-3 and abs(cray['hy'] - 65.62) < 1e-3
          and abs(cray['hz'] - (-200.25)) < 1e-3,
          "center ray hit = eye + dir*dist (ABSOLUTE)  ->  (%s,%s,%s)"
          % (cray['hx'], cray['hy'], cray['hz']))
    check(cray['cat'] == 1 and cray['block_id'] == 10 and cray['dist'] == 10.0,
          "center ray cat/block_id/dist")
    open_ray = d['rays'][0]
    check(open_ray['dist'] == 96.0, "corner ray is open (dist==96)")
    check(len(d['rays']) == 55, "55 rays reconstructed")
    print("  --- 3 consecutive perception payloads (pos/yaw/tick/1st entity/center ray): ---")
    for i, p in enumerate(payloads):
        cr = p['rays'][27]
        print("   [%d] t=%d pos=%s yaw=%s ent0=%s ray27=(%.1f,%.2f,%.2f cat=%d)"
              % (i, p['t'], p['pos'], p['yaw'], p['entities'][0],
                 cr['hx'], cr['hy'], cr['hz'], cr['cat']))
    r.shm.detach()


def test_B_torn(mm):
    print("[B] seqlock retry on a torn write ⇒ keeps last snapshot, recovers")
    write_perception(mm, version=3, seq=0)
    r = bridge.PerceptionReader()
    raw0, torn0 = r.read_raw()
    check(raw0 is not None and not torn0, "first read is clean (seeds last snapshot)")
    # simulate a writer mid-update: seq odd for the whole read window
    bridge.struct.pack_into('<I', mm, OFF['header']['seq'], 1)
    raw1, torn1 = r.read_raw()
    check(torn1 is True, "odd seq ⇒ read reports torn=True after retries")
    check(raw1 == raw0, "torn read returns the LAST GOOD snapshot (not garbage)")
    # writer finishes: bump seq even and change px
    base = OFF['header']['size']
    w_f32(mm, base + OFF['p']['px'], 7.0)
    bridge.struct.pack_into('<I', mm, OFF['header']['seq'], 2)
    raw2, torn2 = r.read_raw()
    d2 = bridge.decode_perception(raw2)
    check(not torn2 and d2['pos']['x'] == 7.0, "recovers on next even seq (px now 7.0)")
    r.shm.detach()


def test_C_version(mm):
    print("[C] ABI version mismatch REFUSED loudly")
    write_perception(mm, version=2, seq=0)   # wrong ABI
    r = bridge.PerceptionReader()
    err = io.StringIO()
    with contextlib.redirect_stderr(err):
        live1 = r.live()
        live2 = r.live()   # sticky
    loud = err.getvalue()
    check(live1 is False and live2 is False, "live() returns False on version mismatch (sticky)")
    check(r._refused is True, "reader marked refused")
    check('REFUSED' in loud and 'version' in loud, "a LOUD refusal was printed:\n     %s"
          % loud.strip())
    r.shm.detach()
    # restore v3 for later tests
    write_perception(mm, version=3, seq=0)


def test_D_frame():
    print("[D] /frame.png from a synthetic frame.v1 ⇒ valid PNG")
    F = OFF['frame']
    fm = mmap.mmap(-1, FRAME_TOTAL, tagname=F['name'], access=mmap.ACCESS_WRITE)
    fm[0:FRAME_TOTAL] = b'\x00' * FRAME_TOTAL
    w_u32(fm, F['h_seq'], 0)
    w_u32(fm, F['h_version'], F['version'])
    w_u32(fm, F['h_w'], F['w'])
    w_u32(fm, F['h_h'], F['h'])
    w_u32(fm, F['h_channels'], F['channels'])
    w_u8(fm, F['h_flip_v'], 0)
    w_u32(fm, F['h_magic'], F['magic'])   # magic last
    # gradient payload
    hdr = F['header_size']
    row = bytearray()
    for x in range(F['w']):
        row += bytes(((x * 255) // F['w'], 128, 255 - (x * 255) // F['w']))
    for y in range(F['h']):
        fm[hdr + y * F['w'] * 3: hdr + (y + 1) * F['w'] * 3] = bytes(row)
    fr = bridge.FrameReader()
    check(fr.live(), "frame grifo attach + gate passes")
    png = None
    got = fr.read_rgb()
    check(got is not None, "seqlock frame read")
    if got:
        w, h, rgb, flip, seq = got
        check(seq == 0, "frame read returns the publish seq (%d)" % seq)
        png = bridge.encode_png(w, h, rgb, flip)
    check(png is not None and png[:8] == b'\x89PNG\r\n\x1a\n', "PNG signature present")
    if png:
        iw, ih = struct.unpack('>II', png[16:24])   # IHDR width/height
        check(iw == 384 and ih == 216, "PNG IHDR dims = 384x216 (%dx%d), %d bytes" % (iw, ih, len(png)))
    fr.shm.detach()
    fm.close()
    return


def test_E_sse(mm, telemetry_dir):
    print("[E] end-to-end SSE: /events perception + status + telemetry passthrough")
    write_perception(mm, version=3, seq=0)

    class Args:
        pass
    a = Args()
    a.telemetry_dir = telemetry_dir
    a.mind = 'G:/Phyriager/tools/mindview/phyriager_mind.json'
    a.digest = 'G:/Phyriager/does_not_exist/DIGEST.json'   # absent ⇒ degrade
    bridge.Handler.sources = bridge.Sources(a)
    bridge.Handler.state_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

    httpd = bridge.Server(('127.0.0.1', 0), bridge.Handler)
    port = httpd.server_address[1]
    t = threading.Thread(target=httpd.serve_forever, daemon=True)
    t.start()
    time.sleep(0.2)

    # a) /frame.png over HTTP (synthetic frame still mapped from test_D? it was closed —
    #    create a fresh frame region here so the route has a source)
    F = OFF['frame']
    fm = mmap.mmap(-1, FRAME_TOTAL, tagname=F['name'], access=mmap.ACCESS_WRITE)
    fm[0:FRAME_TOTAL] = b'\x00' * FRAME_TOTAL
    w_u32(fm, F['h_version'], F['version'])
    w_u32(fm, F['h_w'], F['w'])
    w_u32(fm, F['h_h'], F['h'])
    w_u32(fm, F['h_channels'], F['channels'])
    w_u32(fm, F['h_magic'], F['magic'])
    try:
        with urllib.request.urlopen('http://127.0.0.1:%d/frame.png' % port, timeout=3) as resp:
            body = resp.read()
        check(resp.headers.get('Content-Type') == 'image/png' and body[:8] == b'\x89PNG\r\n\x1a\n',
              "GET /frame.png ⇒ image/png (%d bytes)" % len(body))
    except Exception as e:
        check(False, "GET /frame.png raised: %r" % e)

    # b) open the SSE stream and collect frames
    captured = {'perception': None, 'status': None, 'telemetry': None}
    wrote_telemetry = {'done': False}

    def append_telemetry():
        # write a NEW events file (torn-tolerant: split across two writes)
        time.sleep(0.4)
        p = os.path.join(telemetry_dir, 'events_99999999_000000.jsonl')
        line = ('{"t":500,"w":1783517430000,"k":"plan","d":{"goal":278,"prim":"Mine",'
                '"item":271,"method":"branch_mine","need":8,"have":4,"digest":"SSE test line"}}')
        with open(p, 'wb') as f:
            f.write(line[:40].encode()); f.flush()   # torn: first half, no newline
            time.sleep(0.15)
            f.write(line[40:].encode() + b'\n'); f.flush()
        wrote_telemetry['done'] = True

    threading.Thread(target=append_telemetry, daemon=True).start()

    ev, data = None, None
    try:
        with urllib.request.urlopen('http://127.0.0.1:%d/events' % port, timeout=6) as resp:
            deadline = time.time() + 5
            for raw in resp:
                line = raw.decode('utf-8', 'replace').rstrip('\n')
                if line.startswith('event: '):
                    ev = line[7:]
                elif line.startswith('data: '):
                    data = line[6:]
                    if ev in captured and captured[ev] is None:
                        captured[ev] = data
                if all(captured.values()) or time.time() > deadline:
                    break
    except Exception as e:
        check(False, "SSE read raised: %r" % e)

    check(captured['perception'] is not None, "received event: perception")
    check(captured['status'] is not None, "received event: status")
    check(captured['telemetry'] is not None, "received event: telemetry (tailer picked up new file, torn-tolerant)")
    if captured['perception']:
        pj = bridge.json.loads(captured['perception'])
        check(pj['pos'] == {'x': 100.5, 'y': 64.0, 'z': -200.25}, "SSE perception pos matches writer")
        print("   perception SSE: t=%s pos=%s yaw=%s rays=%d ent0=%s"
              % (pj['t'], pj['pos'], pj['yaw'], len(pj['rays']), pj['entities'][0] if pj['entities'] else None))
    if captured['status']:
        sj = bridge.json.loads(captured['status'])
        check(sj['shm'] is True and sj['abi'] == 3 and sj['digest'] is False
              and sj.get('localmap') is False,
              "status: shm=True abi=3 digest=False localmap=False (degrade)  ->  %r" % sj)
    if captured['telemetry']:
        print("   telemetry SSE: %s" % captured['telemetry'])
        tj = bridge.json.loads(captured['telemetry'])
        check(tj.get('k') == 'plan' and tj['d'].get('digest') == 'SSE test line',
              "telemetry passthrough is the raw pinned envelope {t,w,k,d}")

    httpd.shutdown()
    fm.close()


def test_G_localmap_and_304(mm, telemetry_dir):
    print("[G] PIVOT deltas: /localmap.bin round-trip + /frame.png X-Frame-Seq 304 path")
    L = OFF['localmap']
    LM_TOTAL = L['header_size'] + L['payload_size']
    write_perception(mm, version=3, seq=0)

    class Args:
        pass
    a = Args()
    a.telemetry_dir = telemetry_dir
    a.mind = 'G:/Phyriager/tools/mindview/phyriager_mind.json'
    a.digest = 'G:/Phyriager/does_not_exist/DIGEST.json'
    bridge.Handler.sources = bridge.Sources(a)
    bridge.Handler.state_dir = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    httpd = bridge.Server(('127.0.0.1', 0), bridge.Handler)
    port = httpd.server_address[1]
    threading.Thread(target=httpd.serve_forever, daemon=True).start()
    time.sleep(0.2)
    base_url = 'http://127.0.0.1:%d' % port

    # a) channel ABSENT -> 404
    try:
        urllib.request.urlopen(base_url + '/localmap.bin', timeout=3)
        check(False, "GET /localmap.bin with absent channel should 404")
    except urllib.error.HTTPError as e:
        check(e.code == 404, "GET /localmap.bin (channel absent) -> %d" % e.code)

    # b) create the synthetic localmap region: deterministic 49^3 pattern
    lm = mmap.mmap(-1, LM_TOTAL, tagname=L['name'], access=mmap.ACCESS_WRITE)
    lm[0:LM_TOTAL] = b'\x00' * LM_TOTAL
    w_u32(lm, L['h_seq'], 0)
    w_u32(lm, L['h_version'], L['version'])
    pb = L['header_size']
    GT_ORIGIN = (-124, 15, 987)
    GT_R, GT_TICK = 12, 777888
    w_i32(lm, pb + L['origin_x'], GT_ORIGIN[0])
    w_i32(lm, pb + L['origin_y'], GT_ORIGIN[1])
    w_i32(lm, pb + L['origin_z'], GT_ORIGIN[2])
    w_u32(lm, pb + L['active_r'], GT_R)
    w_u64(lm, pb + L['game_tick'], GT_TICK)
    n = L['cells']
    cells_pat = bytes(((i * 7 + 3) & 0xFF) for i in range(n))
    light_pat = bytes((i % 16) for i in range(n))
    lm[pb + L['cell']: pb + L['cell'] + n] = cells_pat
    lm[pb + L['light']: pb + L['light'] + n] = light_pat
    w_u32(lm, L['h_magic'], L['magic'])   # magic last

    # c) round-trip over HTTP: header + sampled cells/light
    try:
        with urllib.request.urlopen(base_url + '/localmap.bin', timeout=3) as resp:
            body = resp.read()
        expect_len = 28 + 2 * n
        check(len(body) == expect_len, "/localmap.bin body length %d (28 + 2*%d)" % (len(body), n))
        ox, oy, oz, ar, tick, side = struct.unpack_from('<iiiiQI', body, 0)
        check((ox, oy, oz) == GT_ORIGIN, "origin round-trips -> (%d,%d,%d)" % (ox, oy, oz))
        check(ar == GT_R and tick == GT_TICK and side == 49,
              "active_r/game_tick/side round-trip -> r=%d tick=%d side=%d" % (ar, tick, side))
        cells = body[28:28 + n]
        light = body[28 + n:28 + 2 * n]
        # sample: first, an arbitrary interior index, the center cell (24,24,24), the last
        center = ((24 * 49 + 24) * 49 + 24)
        for idx in (0, 1234, center, n - 1):
            check(cells[idx] == cells_pat[idx] and light[idx] == light_pat[idx],
                  "cell+light[%d] match pattern (cell=%d light=%d)" % (idx, cells[idx], light[idx]))
        # status now reports the channel live
        st = bridge.Handler.sources.status()
        check(st['localmap'] is True, "status.localmap flips True when the channel is up -> %r" % st)
    except Exception as e:
        check(False, "/localmap.bin round-trip raised: %r" % e)

    # d) /frame.png 304 path: fresh frame region with an EVEN nonzero seq
    F = OFF['frame']
    fm = mmap.mmap(-1, FRAME_TOTAL, tagname=F['name'], access=mmap.ACCESS_WRITE)
    fm[0:FRAME_TOTAL] = b'\x00' * FRAME_TOTAL
    w_u32(fm, F['h_seq'], 6)
    w_u32(fm, F['h_version'], F['version'])
    w_u32(fm, F['h_w'], F['w'])
    w_u32(fm, F['h_h'], F['h'])
    w_u32(fm, F['h_channels'], F['channels'])
    w_u32(fm, F['h_magic'], F['magic'])
    try:
        with urllib.request.urlopen(base_url + '/frame.png', timeout=3) as r1:
            _ = r1.read()
            seq_hdr = r1.headers.get('X-Frame-Seq')
        check(seq_hdr == '6', "200 response carries X-Frame-Seq (%r)" % seq_hdr)
        # matching seq -> 304, no body
        req = urllib.request.Request(base_url + '/frame.png', headers={'X-Frame-Seq': seq_hdr})
        try:
            urllib.request.urlopen(req, timeout=3)
            check(False, "matching X-Frame-Seq should yield 304")
        except urllib.error.HTTPError as e:
            check(e.code == 304 and e.headers.get('X-Frame-Seq') == '6' and e.read() == b'',
                  "matching X-Frame-Seq -> 304, empty body, echoes X-Frame-Seq")
        # stale seq -> full 200 again
        req = urllib.request.Request(base_url + '/frame.png', headers={'X-Frame-Seq': '4'})
        with urllib.request.urlopen(req, timeout=3) as r3:
            body3 = r3.read()
        check(r3.status == 200 and body3[:8] == b'\x89PNG\r\n\x1a\n',
              "stale X-Frame-Seq -> full 200 PNG (%d bytes)" % len(body3))
        # If-None-Match ETag form also honoured
        req = urllib.request.Request(base_url + '/frame.png', headers={'If-None-Match': '"6"'})
        try:
            urllib.request.urlopen(req, timeout=3)
            check(False, "matching If-None-Match should yield 304")
        except urllib.error.HTTPError as e:
            check(e.code == 304, "matching If-None-Match ETag -> 304")
    except Exception as e:
        check(False, "/frame.png 304-path raised: %r" % e)

    httpd.shutdown()
    lm.close()
    fm.close()


def test_F_real_telemetry():
    print("[F] tail the REAL telemetry smoke file (passthrough of a recorded event)")
    real_dir = 'G:/Phyriager/telemetry'
    tl = bridge.TelemetryTailer(real_dir)
    if not tl.has_source():
        check(False, "no real events_*.jsonl present in %s" % real_dir)
        return
    tl.pos = 0        # force replay-from-start to demonstrate over the REAL file
    tl.path = tl._newest()
    lines = tl.poll()
    check(len(lines) > 0, "tailed %d real recorded events from %s" % (len(lines), os.path.basename(tl.path)))
    if lines:
        print("   first real telemetry line (as passed through SSE): %s" % lines[0])
        obj = bridge.json.loads(lines[0])
        check(set(('t', 'w', 'k', 'd')).issubset(obj), "real line is the pinned {t,w,k,d} envelope")


def main():
    print("=== VISION_UI S1 bridge — synthetic validation ===")
    print("perception mapping total = %d bytes (header %d + payload %d)"
          % (PERC_TOTAL, OFF['header']['size'], OFF['perception_size']))
    mm = mmap.mmap(-1, PERC_TOTAL, tagname=OFF['perception_name'], access=mmap.ACCESS_WRITE)
    tmpdir = os.path.join(os.path.dirname(os.path.abspath(__file__)), '_tmp_telemetry')
    os.makedirs(tmpdir, exist_ok=True)
    for f in os.listdir(tmpdir):
        with contextlib.suppress(OSError):
            os.remove(os.path.join(tmpdir, f))
    try:
        test_A_consistent(mm)
        test_B_torn(mm)
        test_C_version(mm)
        test_D_frame()
        test_E_sse(mm, tmpdir)
        test_F_real_telemetry()
        test_G_localmap_and_304(mm, tmpdir)
    finally:
        mm.close()
    print("\n=== %s ===" % ("ALL PASS" if not _fails else "FAILURES: %d" % len(_fails)))
    for f in _fails:
        print("  - " + f)
    return 1 if _fails else 0


if __name__ == '__main__':
    sys.exit(main())
# Made with my soul - Swately <3
