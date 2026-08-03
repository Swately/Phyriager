# Throwaway: watch the live grifos and CAPTURE rotation-only pairs the moment the
# agent turns. Faithful to production: RAW SHM RGB (no flip), perception yaw/pitch/pos.
# Keeps a rolling ~1s ring of (frame,perception) samples; when yaw changes enough over
# ~200 ms with tiny translation, exports the (prev~200ms, cur) pair. Stops at N pairs.
import os, sys, json, struct, time

sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "vision_ui"))
import bridge  # noqa: E402

OUTDIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ms_rot_pairs2")
os.makedirs(OUTDIR, exist_ok=True)
O = bridge.OFFSETS_V3; F = O["frame"]; P = O["p"]
fr = bridge.FrameReader(); pr = bridge.PerceptionReader()

def read_frame_full(retries=4):
    if not fr.live(): return None
    shm = fr.shm; seq_off = F["h_seq"]
    for _ in range(retries):
        s0 = shm.u32(seq_off)
        if s0 & 1: continue
        gt = struct.unpack("<Q", shm.copy(F["h_game_tick"], 8))[0]
        flip_v = shm.copy(F["h_flip_v"], 1)[0]
        rgb = shm.copy(F["header_size"], F["payload_size"])
        s1 = shm.u32(seq_off)
        if s0 == s1 and (s1 & 1) == 0:
            return (s1, gt, flip_v, rgb)
    return None

def read_perc():
    raw, _ = pr.read_raw()
    if raw is None: return None
    return (struct.unpack_from("<Q", raw, P["game_tick"])[0],
            struct.unpack_from("<f", raw, P["yaw"])[0],
            struct.unpack_from("<f", raw, P["pitch"])[0],
            struct.unpack_from("<f", raw, P["px"])[0],
            struct.unpack_from("<f", raw, P["py"])[0],
            struct.unpack_from("<f", raw, P["pz"])[0])

def yaw_delta(a, b): return (b - a + 180.0) % 360.0 - 180.0

N_WANT = 10
DUR_MAX = 240.0
ring = []            # rolling recent samples
captured = []
t0 = time.monotonic()
last_export_wall = -1.0
print("watching for rotation (up to %.0fs, want %d pairs)..." % (DUR_MAX, N_WANT))
while len(captured) < N_WANT and (time.monotonic() - t0) < DUR_MAX:
    f = read_frame_full(); p = read_perc()
    if f is None or p is None:
        time.sleep(0.01); continue
    seq, ftick, flip_v, rgb = f
    ptick, yaw, pitch, px, py, pz = p
    now = time.monotonic()
    s = {"seq": seq, "ftick": ftick, "ptick": ptick, "flip_v": int(flip_v),
         "yaw": yaw, "pitch": pitch, "pos": [px, py, pz], "rgb": rgb, "wall": now}
    if ring and ring[-1]["seq"] == seq:
        # same frame; still refresh yaw? keep newest sample's pose but avoid dup rgb store
        ring[-1] = s
    else:
        ring.append(s)
    # prune ring to ~1.2 s
    while ring and (now - ring[0]["wall"]) > 1.2:
        ring.pop(0)
    # find a partner ~200 ms back
    prev = None
    for cand in ring:
        if 0.16 <= (now - cand["wall"]) <= 0.26:
            prev = cand
    if prev is None:
        time.sleep(0.008); continue
    dyaw = yaw_delta(prev["yaw"], yaw)
    dpit = pitch - prev["pitch"]
    dp = (sum((s["pos"][k] - prev["pos"][k])**2 for k in range(3))) ** 0.5
    rot = (dyaw*dyaw + dpit*dpit) ** 0.5
    if rot > 4.0 and dp < 0.12 and (now - last_export_wall) > 0.30 and prev["seq"] != seq:
        idx = len(captured)
        pd = os.path.join(OUTDIR, "pair%02d" % idx); os.makedirs(pd, exist_ok=True)
        with open(os.path.join(pd, "prev.rgb"), "wb") as fp: fp.write(prev["rgb"])
        with open(os.path.join(pd, "cur.rgb"), "wb") as fp: fp.write(rgb)
        with open(os.path.join(pd, "pair.txt"), "w") as fp:
            fp.write("%.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n" % (
                prev["yaw"], prev["pitch"], yaw, pitch,
                prev["pos"][0], prev["pos"][1], prev["pos"][2],
                px, py, pz))
        rec = {"dir": "pair%02d" % idx, "flip_v": int(flip_v),
               "dyaw": round(dyaw, 3), "dpitch": round(dpit, 3), "dpos": round(dp, 4),
               "seq": [prev["seq"], seq], "ftick": [prev["ftick"], ftick],
               "ptick": [prev["ptick"], ptick], "dt_s": round(now - prev["wall"], 3),
               "yaw": [round(prev["yaw"], 3), round(yaw, 3)],
               "pitch": [round(prev["pitch"], 3), round(pitch, 3)]}
        captured.append(rec)
        last_export_wall = now
        print("  CAPTURED pair%02d dyaw=%.2f dpitch=%.2f dpos=%.4f dt=%.3fs ftickskew(p-f)=%d,%d"
              % (idx, dyaw, dpit, dp, now - prev["wall"], prev["ptick"]-prev["ftick"], ptick-ftick))
    time.sleep(0.008)

with open(os.path.join(OUTDIR, "manifest.json"), "w") as fp:
    json.dump({"captured": captured}, fp, indent=1)
print("done: %d pairs in %.1fs -> %s" % (len(captured), time.monotonic()-t0, OUTDIR))
