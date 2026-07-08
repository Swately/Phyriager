# HANDOFF — FR-HONESTVISION: navigate in the dark (max-gamma parity) + numeric light layer

**You are a clean-context Opus.** You make Phyriager able to **navigate in the dark honestly** by
fixing the localmap in the **Minecraft mod** (`F:/phyriager`): remove the light gate (a player at max
brightness sees dim caves — so navigating dim/dark by line-of-sight is parity, not cheating) and add a
**per-cell numeric light layer** (the game's 0..15 light), so the brain reasons about lighting by
NUMBER, not by the LLM's binary frame-brightness. The C++ contract is already pinned by the supervisor.

## The reframe (why this is honest)
A human maxes the brightness/gamma slider and sees in dim light. So the agent perceiving the
**line-of-sight geometry regardless of light** = max-gamma parity, NOT X-ray. **The LoS cull stays** as
the honesty boundary (no seeing through walls). The OLD binary luma gate (cull cells with light < 4) was
a *limitation of the LLM's frame analysis*, not an honesty rule — it made the agent blind in caves it
could actually navigate. We remove it and DISCLOSE the true light per cell.

## Read first
- `apps/voyager_agent/docs/PHYRIAGER_WORLDMODEL_MASTER_PLAN.md` §0 (the parity-not-handicap honesty axis).
- **THE PINNED CONTRACT (already done — mirror it, do NOT change it):**
  `apps/voyager_agent/include/voyager/ShmChannels.hpp` — the `localmap` block + `LocalMapPayload`. The
  payload now has, AFTER `cell[kCells]`, a new `std::uint8_t light[localmap::kCells]`, and
  `kLocalMapVersion == 2`. Read those lines verbatim.

## Repo / process constraints (NON-NEGOTIABLE)
- The mod is in **`F:/phyriager`** — a SEPARATE repo. **NO `// Made with my soul - Swately <3` §9** there.
- **Register every F:/phyriager file you touch in `G:/phyriad/SESSION_LOG.md`** (path + one line).
- **NEVER kill the operator's Minecraft (`javaw.exe`).** When you need the dll/jar rebuilt, STOP and tell
  the operator to close MC; the operator relaunches. You build the jar + dll; you do not touch their process.
- Honesty is operator-vetoed: **keep the LoS raycast cull** (no X-ray). You ONLY remove the *light* gate.

## Deliverables (in the mod's localmap fill — find it via `localmap`/`fillAndPublishLocalMap`/`seenAndLit`)
1. **Remove the light gate:** delete the `getMaxLocalRawBrightness(cellPos) < LUMA_MIN` cull from the
   localmap cell test (keep the `lvl.clip` LoS raycast — that's the honesty boundary). A cell now fills
   (block::* cat | kWalkable) iff a LoS ray from the eye reaches it unobstructed — **regardless of light**.
   (Leave the FOV sight-fan's own luma rule alone if it has one — this is ONLY the localmap.)
2. **Fill the numeric light layer:** for each cell, write `light[idx] = getMaxLocalRawBrightness(cellPos)`
   (0..15). Use the SAME index as `cell[idx]` (`((ly*kSide+lz)*kSide+lx)`). Light is meaningful where
   `cell[idx] != 0`; for UNKNOWN cells write 0.
3. **Bridge + region to v2:** the native bridge (`phyriager_grifo.cpp`) already `#include`s `ShmChannels.hpp`,
   so `LocalMapPayload` now carries `light[]` and `kLocalMapVersion == 2` — pass the light buffer through
   `publishLocalMap` (a second ByteBuffer of `kCells` bytes, written into `payload.light` with the same
   `memcpy`-`kCells` pattern as `cell`). Confirm the region is created with `kLocalMapVersion` (2) — the
   brain opens v2; a v1/v2 mismatch makes `open()` fail (that's the intended ABI guard).

## Validation gates (honest — measured)
1. **In a dim cave**, the supervisor's `localmap_probe` shows a NON-empty map (cells fill where they were
   empty before) and `light[]` values that match what F3 shows (0 in pitch black, low near the agent,
   higher toward a cave mouth / the sky). The honesty proof is unchanged: blocks behind walls are still
   ABSENT (LoS cull intact).
2. The agent (with the brain's B1 nav) **navigates the dark cave** instead of freezing — the supervisor
   live-confirms.
3. No regression in lit areas; `./gradlew build` + the dll relink are clean.

## Done bar
The jar + dll relink clean (operator closes MC), the localmap fills LoS cells in the dark, `light[]` carries
the true 0..15 per cell, and the region is v2. Report what you verified live vs. only built.
**The brain side** (recompile against v2 + optional light-seeking nav + the probe update) **is the
supervisor's integration — do NOT edit `phyriager_brain.cpp` or the brain.**
