# Throwaway: capture the frame EXACTLY as MotionSense consumes it — RAW SHM bytes
# (NO flip_v applied, matching phyriager_brain.cpp which feeds motion_frame.px raw),
# tick-aligned with the perception grifo (both carry game_tick). Read-only attach via
# the bridge's own reader classes (OpenFileMapping FILE_MAP_READ — never creates a region).
import os, sys, json, struct, time

VU = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "tools", "vision_ui")
sys.path.insert(0, VU)
import bridge  # noqa: E402  (definitions only; __main__ guarded)

OUTDIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ms_capture_shm")
os.makedirs(OUTDIR, exist_ok=True)

O = bridge.OFFSETS_V3
F = O["frame"]

fr = bridge.FrameReader()
pr = bridge.PerceptionReader()

def read_frame_full(retries=4):
    """Seqlock read: (seq, game_tick, flip_v, w, h, rgb) or None. Grabs rgb+tick+flip in
    one consistent window (mirrors FrameReader.read_rgb but also pulls h_game_tick)."""
    if not fr.live():
        return None
    shm = fr.shm
    seq_off = F["h_seq"]
    for _ in range(retries):
        s0 = shm.u32(seq_off)
        if s0 & 1:
            continue
        w = shm.u32(F["h_w"]); h = shm.u32(F["h_h"])
        game_tick = struct.unpack("<Q", shm.copy(F["h_game_tick"], 8))[0]
        flip_v = shm.copy(F["h_flip_v"], 1)[0]
        rgb = shm.copy(F["header_size"], F["payload_size"])
        s1 = shm.u32(seq_off)
        if s0 == s1 and (s1 & 1) == 0:
            return (s1, game_tick, flip_v, w, h, rgb)
    return None

def read_perc():
    """(perc_tick, yaw, pitch, px, py, pz) or None — raw grifo floats, no rounding."""
    raw, torn = pr.read_raw()
    if raw is None:
        return None
    P = O["p"]
    return (
        struct.unpack_from("<Q", raw, P["game_tick"])[0],
        struct.unpack_from("<f", raw, P["yaw"])[0],
        struct.unpack_from("<f", raw, P["pitch"])[0],
        struct.unpack_from("<f", raw, P["px"])[0],
        struct.unpack_from("<f", raw, P["py"])[0],
        struct.unpack_from("<f", raw, P["pz"])[0],
    )

# ---- capture: dense series, each sample = near-simultaneous (frame, perception) ----
samples = []
DUR = 12.0
tstart = time.monotonic()
last_seq = None
while (time.monotonic() - tstart) < DUR and len(samples) < 400:
    f = read_frame_full()
    p = read_perc()
    if f is None or p is None:
        time.sleep(0.01)
        continue
    seq, ftick, flip_v, w, h, rgb = f
    if seq == last_seq:   # frame not advanced — skip storing a duplicate
        time.sleep(0.008)
        continue
    last_seq = seq
    ptick, yaw, pitch, px, py, pz = p
    samples.append({
        "seq": seq, "ftick": ftick, "ptick": ptick, "flip_v": int(flip_v),
        "w": w, "h": h, "yaw": yaw, "pitch": pitch, "pos": [px, py, pz],
        "rgb": rgb, "wall": time.monotonic(),
    })
    time.sleep(0.008)

print("captured %d distinct-frame samples; flip_v=%s w=%s h=%s" %
      (len(samples), samples[0]["flip_v"] if samples else "?",
       samples[0]["w"] if samples else "?", samples[0]["h"] if samples else "?"))
if samples:
    ys = [s["yaw"] for s in samples]; ps = [s["pitch"] for s in samples]
    print("  yaw range [%.1f, %.1f] pitch range [%.2f, %.2f]" %
          (min(ys), max(ys), min(ps), max(ps)))

def yaw_delta(a, b):
    return (b - a + 180.0) % 360.0 - 180.0

def dpos(a, b):
    return sum((b["pos"][k] - a["pos"][k]) ** 2 for k in range(3)) ** 0.5

# ---- form pairs ~200 ms apart (production MotionSense cadence is ~5 Hz) -------------
SPACING = 0.18   # s: prev/cur ~one 5 Hz step apart, matching the real feed cadence
pairs = []
j = 0
for k in range(len(samples)):
    if j <= k:
        j = k + 1
    while j < len(samples) and (samples[j]["wall"] - samples[k]["wall"]) < SPACING:
        j += 1
    if j >= len(samples):
        break
    a, b = samples[k], samples[j]
    dyaw = yaw_delta(a["yaw"], b["yaw"])
    dpit = b["pitch"] - a["pitch"]
    dp = dpos(a, b)
    rot = (dyaw * dyaw + dpit * dpit) ** 0.5
    tick_skew = (b["ptick"] - b["ftick"], a["ptick"] - a["ftick"])
    pairs.append({"k": k, "a": a, "b": b, "dyaw": dyaw, "dpitch": dpit,
                  "dpos": dp, "rot": rot, "tick_skew": tick_skew})

# prefer moderate-to-large rotation (5..45 deg keeps skew a small fraction) + tiny dpos
rot_pairs = [p for p in pairs if 3.0 < p["rot"] < 60.0 and p["dpos"] < 0.05]
rot_pairs.sort(key=lambda p: (p["dpos"] * 20.0 - min(p["rot"], 30.0)))

print("consecutive pairs=%d  rotation-only(3<rot<60, dpos<0.05)=%d" % (len(pairs), len(rot_pairs)))
for p in rot_pairs[:10]:
    print("  k=%d seq %d->%d ftick %d->%d dyaw=%.2f dpitch=%.2f dpos=%.4f skew(f-p)=%s" %
          (p["k"], p["a"]["seq"], p["b"]["seq"], p["a"]["ftick"], p["b"]["ftick"],
           p["dyaw"], p["dpitch"], p["dpos"], p["tick_skew"]))

# ---- export the top pairs: prev.rgb / cur.rgb (RAW, as MotionSense sees) + pair.txt --
export = rot_pairs[:6]
manifest = []
for idx, p in enumerate(export):
    pd = os.path.join(OUTDIR, "pair%02d" % idx)
    os.makedirs(pd, exist_ok=True)
    with open(os.path.join(pd, "prev.rgb"), "wb") as f:
        f.write(p["a"]["rgb"])
    with open(os.path.join(pd, "cur.rgb"), "wb") as f:
        f.write(p["b"]["rgb"])
    a, b = p["a"], p["b"]
    with open(os.path.join(pd, "pair.txt"), "w") as f:
        # yaw_prev pitch_prev yaw_cur pitch_cur  px_prev py_prev pz_prev  px_cur py_cur pz_cur
        f.write("%.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n" % (
            a["yaw"], a["pitch"], b["yaw"], b["pitch"],
            a["pos"][0], a["pos"][1], a["pos"][2],
            b["pos"][0], b["pos"][1], b["pos"][2]))
    manifest.append({"dir": "pair%02d" % idx, "flip_v": a["flip_v"],
                     "dyaw": round(p["dyaw"], 3), "dpitch": round(p["dpitch"], 3),
                     "dpos": round(p["dpos"], 4), "seq_prev": a["seq"], "seq_cur": b["seq"],
                     "ftick": [a["ftick"], b["ftick"]], "ptick": [a["ptick"], b["ptick"]],
                     "yaw": [round(a["yaw"], 3), round(b["yaw"], 3)],
                     "pitch": [round(a["pitch"], 3), round(b["pitch"], 3)]})

with open(os.path.join(OUTDIR, "manifest.json"), "w") as f:
    json.dump({"flip_v": samples[0]["flip_v"] if samples else None,
               "exported": manifest}, f, indent=1)
print("exported %d pairs -> %s" % (len(export), OUTDIR))
