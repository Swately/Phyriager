# Throwaway: capture real (frame, yaw, pitch, pos) records from the live vision bridge
# while the agent rotates, then export rotation-only pairs as stdlib-friendly .rgb blobs
# + a plain-text pair.txt for the offline MotionSense C++ harness.
import json, os, threading, time, urllib.request, io
from PIL import Image

BRIDGE = "http://localhost:8877"
OUTDIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "ms_capture")
os.makedirs(OUTDIR, exist_ok=True)

# ---- background SSE reader: keep the latest perception snapshot ----------------
latest = {"lock": threading.Lock(), "p": None, "wall": 0.0}
def sse_reader():
    req = urllib.request.Request(BRIDGE + "/events")
    with urllib.request.urlopen(req) as r:
        ev = None
        for raw in r:
            line = raw.decode("utf-8", "replace").rstrip("\n")
            if line.startswith("event:"):
                ev = line[6:].strip()
            elif line.startswith("data:") and ev == "perception":
                try:
                    d = json.loads(line[5:].strip())
                except Exception:
                    continue
                with latest["lock"]:
                    latest["p"] = d
                    latest["wall"] = time.monotonic()
th = threading.Thread(target=sse_reader, daemon=True); th.start()

# wait for first perception
t0 = time.monotonic()
while True:
    with latest["lock"]:
        if latest["p"] is not None: break
    if time.monotonic() - t0 > 5: raise SystemExit("no perception in 5s")
    time.sleep(0.02)

def grab_frame():
    wt0 = time.monotonic()
    req = urllib.request.Request(BRIDGE + "/frame.png")
    with urllib.request.urlopen(req) as r:
        seq = r.headers.get("X-Frame-Seq")
        buf = r.read()
    wt1 = time.monotonic()
    return int(seq) if seq is not None else -1, buf, 0.5 * (wt0 + wt1)

def yaw_delta(a, b):
    d = (b - a + 180.0) % 360.0 - 180.0
    return d

# ---- main capture loop ----------------------------------------------------------
records = []
N_TARGET = 70
DUR_MAX = 14.0
tstart = time.monotonic()
i = 0
while len(records) < N_TARGET and (time.monotonic() - tstart) < DUR_MAX:
    seq, buf, wframe = grab_frame()
    with latest["lock"]:
        p = latest["p"]; pwall = latest["wall"]
    im = Image.open(io.BytesIO(buf)).convert("RGB")
    rgb = im.tobytes()  # 384*216*3
    fname = "frame_%03d.rgb" % i
    with open(os.path.join(OUTDIR, fname), "wb") as f:
        f.write(rgb)
    rec = {
        "i": i, "seq": seq, "rgb": fname,
        "yaw": float(p["yaw"]), "pitch": float(p["pitch"]),
        "pos": [float(p["pos"]["x"]), float(p["pos"]["y"]), float(p["pos"]["z"])],
        "t": p.get("t"),
        "skew_ms": round((wframe - pwall) * 1000.0, 1),
    }
    records.append(rec)
    i += 1
    time.sleep(0.12)

# ---- select rotation-only pairs: big |dyaw|+|dpitch|, tiny |dpos|, seq advanced --
def dpos(a, b):
    return sum((b["pos"][k] - a["pos"][k]) ** 2 for k in range(3)) ** 0.5

pairs = []
for k in range(len(records) - 1):
    a, b = records[k], records[k + 1]
    if a["seq"] == b["seq"]:  # frame did not advance
        continue
    dyaw = yaw_delta(a["yaw"], b["yaw"])
    dpit = b["pitch"] - a["pitch"]
    dp = dpos(a, b)
    rot = (dyaw * dyaw + dpit * dpit) ** 0.5
    pairs.append({"k": k, "prev": a, "cur": b, "dyaw": dyaw, "dpitch": dpit,
                  "dpos": dp, "rot": rot})

# rank: prefer large rotation, small translation
rot_pairs = [p for p in pairs if p["rot"] > 2.0 and p["dpos"] < 0.04]
rot_pairs.sort(key=lambda p: (p["dpos"] * 30.0 - p["rot"]))  # small dpos, big rot first

print("captured %d records, %d valid consecutive pairs, %d rotation-only pairs" %
      (len(records), len(pairs), len(rot_pairs)))
for p in rot_pairs[:8]:
    print("  pair k=%d seq %d->%d dyaw=%.2f dpitch=%.2f dpos=%.4f skew(prev,cur)=(%s,%s)ms" %
          (p["k"], p["prev"]["seq"], p["cur"]["seq"], p["dyaw"], p["dpitch"], p["dpos"],
           p["prev"]["skew_ms"], p["cur"]["skew_ms"]))

# export the top pairs into pairXX/ dirs with prev.rgb, cur.rgb, pair.txt
export = rot_pairs[:5]
manifest = []
for idx, p in enumerate(export):
    pd = os.path.join(OUTDIR, "pair%02d" % idx)
    os.makedirs(pd, exist_ok=True)
    for who, rec in (("prev", p["prev"]), ("cur", p["cur"])):
        src = os.path.join(OUTDIR, rec["rgb"])
        with open(src, "rb") as fsrc, open(os.path.join(pd, who + ".rgb"), "wb") as fdst:
            fdst.write(fsrc.read())
    # pair.txt: yaw_prev pitch_prev yaw_cur pitch_cur  px_prev py_prev pz_prev  px_cur py_cur pz_cur
    with open(os.path.join(pd, "pair.txt"), "w") as ftxt:
        pr, cu = p["prev"], p["cur"]
        ftxt.write("%.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n" % (
            pr["yaw"], pr["pitch"], cu["yaw"], cu["pitch"],
            pr["pos"][0], pr["pos"][1], pr["pos"][2],
            cu["pos"][0], cu["pos"][1], cu["pos"][2]))
    manifest.append({"dir": "pair%02d" % idx, "dyaw": p["dyaw"], "dpitch": p["dpitch"],
                     "dpos": p["dpos"], "seq_prev": p["prev"]["seq"], "seq_cur": p["cur"]["seq"]})

with open(os.path.join(OUTDIR, "poses.json"), "w") as f:
    json.dump({"records": records, "exported_pairs": manifest}, f, indent=1)
print("exported %d pairs to %s" % (len(export), OUTDIR))
