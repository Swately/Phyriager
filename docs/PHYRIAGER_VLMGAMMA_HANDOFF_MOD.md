# HANDOFF — FR-VLMGAMMA: capture the VLM frame at max brightness (so Vista-2 sees dim scenes)

**You are a clean-context Opus.** You make Phyriager's Vista-2 VLM able to **describe dim/dark scenes** by
having the Minecraft mod publish its captured frame **brightened to max-gamma equivalent** — the honest
equivalent of a player maxing the brightness slider. Mod-side only (`F:/phyriager`); the brain's VLM luma
gate is the supervisor's small follow-up.

## The reframe (why it's honest)
Same axis as the rest (PARITY, not handicap): a human maxes the brightness/gamma slider and sees in dim
light. So brightening the captured frame to that level is parity, not cheating. Today the frame is captured
at default gamma → dark caves render near-black → the brain's VLM worker hits its luma gate (`luma < 40 →
skip VLM`) → no scene description underground. We brighten the captured pixels so the VLM gets a usable
image (the same content a max-gamma player would see).

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` §0 (the parity honesty axis) +
  `PHYRIAGER_HONESTVISION_HANDOFF_MOD.md` (the same max-gamma reframe, applied there to the localmap).
- The mod's frame-capture path in `F:/phyriager` (grep `frame`, `FrameCapture`, `framehi`, the GL readback
  that fills `phyriager.frame.v1` / `framehi.v1`). The contract: `apps/voyager_agent/include/voyager/
  ShmChannels.hpp` `frame::*` / `frame_hi::*` (RGB pixel buffers) — **do NOT change the contract** (size /
  format stay; you only change the PIXEL VALUES written).

## Deliverable
- In the mod's frame capture, **post-process the captured RGB to a max-gamma / brightened version before
  publishing** to `frame.v1` (and `framehi.v1` for INSPECT). Apply a brightness/gamma boost equivalent to
  the max in-game brightness slider (e.g. a gamma curve `out = 255·(in/255)^(1/γ)` with γ ≈ 2.0–2.4, or
  match Minecraft's own brightness LUT if easily reachable). Tune so a dim cave (default luma ~10–20)
  becomes clearly readable (luma well above the brain's 40 gate) WITHOUT blowing out already-lit scenes
  (clamp at 255). Keep it cheap (a per-pixel curve over the existing buffer; no extra allocation per frame
  if avoidable).
- Do NOT change the frame resolution, channel count, or the SHM contract — only the pixel intensities.

## Constraints
- **Repo/process:** `F:/phyriager` is a SEPARATE repo — **no §9** there; **register touched files in
  `G:/phyriad/SESSION_LOG.md`**; **never kill the operator's MC** (when the jar needs rebuilding, tell the
  operator to close MC). Build the jar/dll; don't touch their process.
- **Honesty (operator-vetoed):** this is a BRIGHTNESS boost on what the camera already SEES (parity with a
  max-gamma player) — it does NOT reveal anything outside the rendered view. No X-ray, no extra geometry.
- Efficiency: a per-pixel curve over the captured buffer; reuse the buffer, no per-frame heap if possible.

## Validation gates (honest)
1. In a dim cave, the published `frame.v1` is visibly brighter (a supervisor `frame_dump` shows luma now
   ≳ 60 where it was ~15); lit/surface scenes are not blown out (no large saturated regions).
2. After the supervisor lowers/clears the brain's VLM luma gate, the VLM worker produces a real digest of a
   dark cave (instead of "skip VLM"). (That brain-side gate change is the supervisor's, not yours.)
3. `gradlew build` + the dll relink clean.

## Done bar
The jar rebuilds clean (operator closes MC), the captured frame is brightened to max-gamma parity, the SHM
contract is untouched. Report verified-live vs. only-built. **Do NOT edit `phyriager_brain.cpp` or the VLM
luma gate — that brain follow-up is the supervisor's.**
