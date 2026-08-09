package swately.dev.phyriager.client;

import net.fabricmc.api.ClientModInitializer;
import net.fabricmc.fabric.api.client.event.lifecycle.v1.ClientTickEvents;
import net.fabricmc.fabric.api.client.keymapping.v1.KeyMappingHelper;
import net.minecraft.client.KeyMapping;
import net.minecraft.client.Minecraft;
import net.minecraft.client.gui.screens.DeathScreen;
import net.minecraft.client.gui.screens.inventory.AbstractContainerScreen;
import net.minecraft.client.gui.screens.inventory.AbstractFurnaceScreen;
import net.minecraft.client.gui.screens.inventory.CraftingScreen;
import net.minecraft.client.gui.screens.inventory.InventoryScreen;
import net.minecraft.client.player.LocalPlayer;
import net.minecraft.core.BlockPos;
import net.minecraft.util.Mth;
import net.minecraft.world.phys.BlockHitResult;
import net.minecraft.world.phys.HitResult;
import swately.dev.phyriager.Phyriager;
import swately.dev.phyriager.Voyager;

/**
 * Client-side input driver for the Phyriager agent. (Piece C + BUILD-C).
 *
 * The external brain (via the grifo) decides; the server tick decodes its command into
 * {@link Voyager}'s shared state. Here, each CLIENT tick, we drive the player with REAL
 * input that faithfully executes the brain's discrete micro-steps:
 *
 * <ul>
 *   <li><b>MINING</b> (has_move=0, cmdAttack, crosshair on block): aim at brain's look via smooth
 *       MAX_TURN rate; hold keyAttack ONLY while {@code p.onGround()} — never while airborne,
 *       which would invoke the 5× block-break-time penalty (logged when skipped).</li>
 *   <li><b>COMBAT</b> (cmdAttack, crosshair on entity): pulse keyAttack only when
 *       {@code p.getAttackStrengthScale(0f) >= 0.9f} (full-damage hits; logged when fired).</li>
 *   <li><b>STEPPING</b> (has_move=1, !cmdAttack): walk toward the target; hop on horizontal
 *       collision or water; sprint on a clear far straightaway.</li>
 *   <li><b>PLACE</b> (has_move=0, cmdUse, holdSlotReq≥0, crosshair on block face): aim at
 *       brain's look (MAX_TURN), then pulse keyUse ONCE per command seq while on ground and
 *       the crosshair is a block face — de-duped so a single brain command places exactly one
 *       block (not a stack). Logged for observability. (BUILD-C)</li>
 * </ul>
 *
 * KEYBOARD SAFETY: while INACTIVE the driver touches NO input, so normal play is never
 * overridden. Keys are released exactly ONCE on the active→inactive transition.
 */
public class PhyriagerClient implements ClientModInitializer {

    private static boolean wasDriving    = false;
    private static float   scanPhase     = 0.0f;   // drives the look-around sweep while stepping far
    private static int airborneCmdTicks = 0; // landing-brake flight counter: a REAL gap flight is
                                             // 8-14 airborne ticks; a run-up bump is 1-2. Braking on
                                             // every bump killed sprint momentum mid-approach.
    private static float bridgePitch = 76.0f; // (legacy sweep seed, superseded by the aim lock)
    // BRIDGE FSM latch (operator's live read: "se acomoda, se des-agacha, da vueltas, se cae").
    // The brain replans per tick and its step FLAPS between bridge (sneak+use) and walk — sneak
    // flickered mid-overhang (clamp released → fall) and the aim whipsawed between the face and
    // the walk target (the spinning). The latch makes the maneuver STATEFUL client-side: one
    // bridge command arms N ticks of locked stance; the aim point is computed ONCE per support
    // block and only re-derived when the body advances onto the next block.
    private static int      bridgeLatch = 0;
    private static BlockPos bridgeSup   = null;      // non-null = stance armed (yaw locked)
    private static float    bridgeStanceYaw = 0.0f;  // locked once per maneuver (re-locks on >30° corner)
    private static int      bridgePhase = 0;         // operator's exact sequence: 0=TURN (no move keys,
                                                     // rotate to face AWAY) → 1=STANCE (sneak+back held,
                                                     // pitch easing) → 2=PLACE (sneak+back+use held, the
                                                     // three never released). Holding use/back during
                                                     // the turn was the lateral-drift death: backing
                                                     // while facing sideways walked the body off-line.
    private static double   bridgeLastX = 0, bridgeLastZ = 0;  // TP detector (release on teleport)
    private static double   bAimX, bAimY, bAimZ;

    // BUILD-C: de-dupe for PLACE — track the last cmdSeq for which we fired keyUse so that a
    // single brain command (one seq) places exactly one block even though the client runs at 20 Hz
    // while the brain updates at ~1-5 Hz (the same command stays live for several client ticks).
    private static long    lastPlaceSeq  = -1L;

    // PRESS-EDGE (bytecode-verified in 1.21.11 mojmap): Minecraft.handleKeybinds fires startAttack
    // ONLY inside {@code while (keyAttack.consumeClick())} — the click COUNT, which a physical press
    // increments and {@code setDown(true)} does NOT. startAttack is the canonical break-STARTER and
    // the ONLY entity-melee path (continueAttack handles blocks alone). Holding the key without an
    // edge therefore (a) never melees an entity and (b) intermittently fails to BEGIN a block break
    // (operator-observed: a single human click "unsticks" the agent's held swing). These trackers
    // fire one synthetic press edge — {@link KeyMapping#click} — exactly where a human would click:
    // the mining-hold 0→1 transition, a block retarget while holding, and each combat cooldown pulse.
    private static boolean  wasMineHolding = false;
    private static BlockPos lastMinePos    = null;
    private static boolean  wasCombatPulse = false;

    // ── DEAD-MAN: stop applying a stale command when the brain goes silent ──────────────────
    // The client runs at 20 Hz while the brain updates at ~1–5 Hz; the SAME command stays live for
    // several client ticks (normal). But if the brain STALLS (crash / hand-off relay), the last
    // command keeps applying forever — on 2026-07-10 the agent dug 20 blocks with atk=1 held for
    // ~60 s during a relay, no brain, no human click. If the command seq has not advanced for
    // DEAD_MAN_TICKS client ticks (~2 s) we RELEASE every sustained input (move/atk/use/jump/sneak/
    // sprint); the camera may keep its last look. Re-arms the instant a new seq arrives.
    // INPUT-TRUTH CONFESSOR state (read-back of the previous tick + the body effects it produced).
    private static int    ioPrevCount = 0;
    private static int    ioPlaced    = 0;
    private static double ioPrevX = 0, ioPrevZ = 0;

    private static final int DEAD_MAN_TICKS = 40;   // ~2 s @20 Hz (a healthy brain bumps seq far sooner)
    private static long      lastSeenSeq    = Long.MIN_VALUE;
    private static int       staleTicks     = 0;
    private static boolean   deadManActive  = false;

    /** One synthetic attack-key press edge (clickCount++ → handleKeybinds → startAttack). */
    private static void pressAttackEdge(Minecraft mc) {
        KeyMapping.click(KeyMappingHelper.getBoundKeyOf(mc.options.keyAttack));
    }

    /** Classify the client's open screen for perception (Voyager.OS_*). "A human sees their screen." */
    private static int classifyScreen(Minecraft mc) {
        // MC 26.2: the open screen moved off Minecraft onto the dedicated Gui class
        // (javap-verified against minecraft-clientonly-deobf-26.2: Gui.screen() -> Screen).
        final var sc = mc.gui.screen();
        if (sc == null)                                return Voyager.OS_NONE;
        // DEATH first: it is the one screen whose meaning changes what the agent should DO, and it
        // used to fall through to OS_OTHER alongside pause and chat. A dead agent whose stall reads
        // as generic "some screen open" cannot tell a paused game from a corpse.
        if (sc instanceof DeathScreen)                 return Voyager.OS_DEATH;
        if (sc instanceof CraftingScreen)              return Voyager.OS_CRAFTING;
        if (sc instanceof AbstractFurnaceScreen)       return Voyager.OS_FURNACE;   // furnace/blast/smoker
        if (sc instanceof InventoryScreen)             return Voyager.OS_INVENTORY; // own E screen
        if (sc instanceof AbstractContainerScreen)     return Voyager.OS_CHEST;     // chest/barrel/shulker/…
        return Voyager.OS_OTHER;                                                     // pause/chat/non-container
    }

    /** Resolve the 2-bit sprint field (Voyager.cmdSprint): 0=client heuristic, 1=force ON, 2=veto OFF. */
    private static boolean resolveSprint(boolean heuristic) {
        return switch (Voyager.cmdSprint) {
            case 1 -> true;      // brain forces sprint ON
            case 2 -> false;     // brain vetoes sprint OFF
            default -> heuristic; // 00 (or 11): keep the client heuristic
        };
    }

    // Active vision: head turns at a human rate (no instant snap) so the FOV sweeps the scene
    // as it moves (active perception), and side-to-side while wandering far targets.
    private static final float  MAX_TURN  = 7.0f;   // degrees per tick (~140°/s)
    private static final float  SCAN_AMP  = 28.0f;  // ± horizontal sweep while exploring
    private static final float  PITCH_AMP = 18.0f;  // ± vertical glance while exploring
    private static final double SCAN_FAR  = 18.0;   // beyond this distance sweep; closer, focus
    // NAV-C: aim-settled threshold for the MINING gate — don't swing while still turning toward the
    // target cell. Once within AIM_EPS degrees of the brain's commanded look on both axes the aim
    // is considered settled and the attack key may be held (subject to onGround + onBlock).
    private static final float  AIM_EPS   = 12.0f;  // degrees

    /** Turn {@code cur} toward {@code target} by at most {@code maxStep}° (shortest-arc). */
    private static float approachAngle(float cur, float target, float maxStep) {
        return cur + Mth.clamp(Mth.wrapDegrees(target - cur), -maxStep, maxStep);
    }

    @Override
    public void onInitializeClient() {
        // SERVERBOT P3: the agent registers HERE now, not from the common entrypoint. Its tick and
        // its command are client-side, because Phyriager plays as a client on a dedicated server.
        swately.dev.phyriager.Voyager.register();
        ClientTickEvents.END_CLIENT_TICK.register(PhyriagerClient::onClientTick);
        // ADDRESSED CHAT (ABI v6): the agent's only ear. PhyriagerChat drops everything that is
        // not addressed with the activation token, so ambient chat never leaves this process.
        //   Chat — a real player message: the sender is a GameProfile from the PACKET, which is
        //          the only speaker identity worth trusting (text can claim anything).
        //   Game — a system line. Many servers route player chat through a plugin as a system
        //          message, in which case NO structural sender exists; we record "?" so the
        //          brain's whitelist rejects it. Degrading to "heard but not obeyed" is the
        //          safe direction — inventing a sender from the text would not be.
        net.fabricmc.fabric.api.client.message.v1.ClientReceiveMessageEvents.CHAT.register(
            (message, signed, sender, params, ts) ->
                swately.dev.phyriager.PhyriagerChat.record(
                    sender != null ? sender.name() : "?", message.getString()));
        net.fabricmc.fabric.api.client.message.v1.ClientReceiveMessageEvents.GAME.register(
            (message, overlay) -> {
                if (!overlay) swately.dev.phyriager.PhyriagerChat.record("?", message.getString());
            });
        // FR-PHYRIAGER-5b: Vista-2 frame capture hook (LevelRenderEvents.END_MAIN).
        // Registers once; fires only while Voyager.active and handle != 0.
        FrameCapture.register();
    }

    private static void onClientTick(Minecraft mc) {
        final LocalPlayer p = mc.player;
        if (p == null) return;

        // ABI v4 perception: publish what GUI the client is showing (a human always sees their screen).
        // Server-thread perception reads Voyager.openScreen; set it every client tick, active or not.
        Voyager.openScreen = classifyScreen(mc);

        final var keyForward = mc.options.keyUp;
        final var keyBack    = mc.options.keyDown;    // BACKWARD BRIDGE (obstacle course 6)
        final var keyJump    = mc.options.keyJump;
        final var keyAttack  = mc.options.keyAttack;
        final var keyUse     = mc.options.keyUse;
        final var keySprint  = mc.options.keySprint;
        final var keyShift   = mc.options.keyShift;   // sneak (ABI v4 action channel)

        // ── Inactive: do NOT touch input. Release once on the active→inactive edge. ──
        if (!Voyager.active) {
            if (wasDriving) {
                keyForward.setDown(false);
                keyBack.setDown(false);
                keyJump.setDown(false);
                keyAttack.setDown(false);
                keyUse.setDown(false);
                keySprint.setDown(false);
                keyShift.setDown(false);
                wasDriving      = false;
                wasMineHolding  = false;   // PRESS-EDGE trackers: re-arm for the next activation
                lastMinePos     = null;
                wasCombatPulse  = false;
                deadManActive   = false;   // dead-man re-arms on the next activation
                staleTicks      = 0;
            }
            return;
        }
        wasDriving = true;

        // ── INPUT-TRUTH CONFESSOR (operator question 2026-08-08: "¿puede mantener los inputs
        // presionados?") ────────────────────────────────────────────────────────────────────────
        // Read BEFORE this tick writes anything: the state a previous tick's setDown left behind,
        // i.e. what actually SURVIVED. Vanilla has exactly two clobbers (26.2 bytecode, verified):
        // Gui.setScreen(non-null) → KeyMapping.releaseAll(), and MouseHandler.grabMouse →
        // KeyMapping.setAll() (re-samples the PHYSICAL keyboard). Both are one-shot events, not a
        // per-tick reset — so a hold that dies has a mod-side cause, and this line names it.
        // Beside the key bits, the BODY effects that prove the hold reached the game:
        //   crouch  — KeyboardInput.tick() reads keyShift.isDown() every tick
        //   d       — per-tick displacement (a sneak-walk is ~0.065 blocks/tick)
        //   placed  — cumulative main-hand decrements; Minecraft.handleKeybinds() fires
        //             startUseItem() while keyUse.isDown() with rightClickDelay=4 → 5 places/s
        {
            final int cnt = p.getMainHandItem().getCount();
            // A placement consumes EXACTLY one. A death/drop empties the stack in a single tick —
            // counting that as placements inflated a 4-block run to "placed=64" in the first trial.
            if (ioPrevCount - cnt == 1) ioPlaced++;
            final double dstep = Math.abs(p.getX() - ioPrevX) + Math.abs(p.getZ() - ioPrevZ);
            final boolean loud = bridgeLatch > 0 || Voyager.cmdUse || Voyager.cmdSneak;
            if (loud || (p.tickCount % 40) == 0) {
                Phyriager.LOGGER.info(
                    "[Phyriager] [io] held(sh={} bk={} us={}) cmd(sn={} us={} mv={}) body(crouch={} grd={} d={} using={}) "
                    + "pos=({},{},{}) hand={}x placed={} seq={} stale={} latch={} ph={} scr={}",
                    keyShift.isDown(), keyBack.isDown(), keyUse.isDown(),
                    Voyager.cmdSneak, Voyager.cmdUse, Voyager.hasTarget,
                    p.isCrouching(), p.onGround(), String.format("%.3f", dstep), p.isUsingItem(),
                    String.format("%.2f", p.getX()), String.format("%.2f", p.getY()),
                    String.format("%.2f", p.getZ()),
                    cnt, ioPlaced, Voyager.cmdSeq, staleTicks, bridgeLatch, bridgePhase,
                    Voyager.openScreen);
            }
            ioPrevCount = cnt; ioPrevX = p.getX(); ioPrevZ = p.getZ();
        }

        // ── DEAD-MAN: if the brain has published nothing for DEAD_MAN_TICKS, release every sustained
        // input and stand down until a fresh command arrives (camera keeps its last look). ──
        // LIVENESS ≠ DECISION (2026-08-08): this watched Voyager.cmdSeq, which only changes when the
        // brain DECIDES something new. A brain that was alive and simply holding its stance looked
        // dead 2 s later, so every held key was released on a 3 s cycle — measured as a sneak that
        // switched itself off mid-stance, which at a ledge is the fall. cmdApplies counts FRESH
        // payloads (decision or heartbeat @31), which is what "the brain is alive" actually means.
        final long seqNow = Voyager.cmdApplies;
        if (seqNow != lastSeenSeq) { lastSeenSeq = seqNow; staleTicks = 0; }
        else                       { staleTicks++; }
        if (staleTicks > DEAD_MAN_TICKS) {
            keyForward.setDown(false);
            keyBack.setDown(false);
            keyJump.setDown(false);
            keyAttack.setDown(false);
            keyUse.setDown(false);
            keySprint.setDown(false);
            keyShift.setDown(false);
            wasMineHolding = false; lastMinePos = null; wasCombatPulse = false;
            if (!deadManActive) {
                deadManActive = true;
                Phyriager.LOGGER.info(
                    "[Phyriager] [dead-man] no fresh command (applies={}) for > {} ticks — releasing all held inputs",
                    seqNow, DEAD_MAN_TICKS);
            }
            return;   // apply nothing this tick (camera untouched)
        }
        if (deadManActive) {
            deadManActive = false;
            Phyriager.LOGGER.info("[Phyriager] [dead-man] fresh command (applies={}) — resuming input", seqNow);
        }

        // Sneak (ABI v4): the brain holds shift for edge-safety / sneak-bridge. 0 (v3 brain) = never sneak.
        keyShift.setDown(Voyager.cmdSneak);

        // BRIDGE LATCH — the countdown is WALL-CLOCK, decremented here, once per client tick.
        // It used to tick only inside BRANCH A, so a maneuver that ended with the move target
        // cleared froze the latch mid-count (observed live: latch=14 ph=2 held for minutes with
        // mv=false). A stale armed latch hijacks the NEXT walk command into the backward stance —
        // a 180° turn and a creep away from the goal instead of a step toward it.
        if (bridgeLatch > 0 && --bridgeLatch == 0) { bridgeSup = null; bridgePhase = 0; }

        // FR-WORLDMODEL B2 — hold_slot mirror: the brain forces a hotbar tool BEFORE mine/attack.
        // The server already set its selectedSlot (authoritative for the drop); here we keep the
        // CLIENT in lockstep so it mines/places with the right item (full break speed + correct HUD).
        // -1 = leave the hotbar alone (normal play untouched).
        final int wantSlot = Voyager.holdSlotReq;
        if (wantSlot >= 0 && wantSlot < 9 && p.getInventory().getSelectedSlot() != wantSlot) {
            p.getInventory().setSelectedSlot(wantSlot);
        }

        // Use key: default to brain's cmdUse (handles INTERACT — hold furnace, open chest, etc.).
        // The PLACE branch below overrides this to a one-shot pulse when de-dupe applies.
        keyUse.setDown(Voyager.cmdUse);

        // ── BRANCH A: has a move target — STEPPING or MOVING COMBAT ──────────────────
        if (Voyager.hasTarget) {
            final double dx   = Voyager.targetX - p.getX();
            final double dz   = Voyager.targetZ - p.getZ();
            final double dist = Math.sqrt(dx * dx + dz * dz);
            // OBSTACLE-COURSE-2 root cause (2026-08-08): 1.0 here froze ALL cell-by-cell A* walking.
            // follow_step targets the NEXT CELL CENTER — as close as ~0.5-0.73 from a cell-boundary
            // position — so a 1.0 radius declared "arrived" without ever pressing forward; the brain
            // re-emitted the same cell, TOUCH-NAV honestly marked it walk-in-place-blocked, and the
            // 1-wide course's only edge got severed (A* no-path from then on). 0.35 > the 0.28
            // blocks/tick sprint step, so no orbiting; coarse far targets are unaffected.
            if (dist < 0.35) {                 // arrived → stop, await next command
                Voyager.hasTarget = false;
                keyForward.setDown(false);
                keyBack.setDown(false);
                keyJump.setDown(false);
                keySprint.setDown(false);
                keyAttack.setDown(false);
                return;
            }

            // Face the move target (smooth turn at MAX_TURN).
            final float targetYaw = (float) Math.toDegrees(Math.atan2(-dx, dz));

            // ── BRIDGE branch (obstacle course 6): cmdSneak + cmdUse + a move target ─────
            // The classic sneak-bridge: creep (sneak already held via cmdSneak above) toward the
            // target; when the support under the point ahead is gone (the lip), stop, aim
            // steeply down-forward at the current support block's far vertical face, and pulse
            // use once per brain seq — each placement extends the floor one cell; the creep
            // resumes on the new block. The brain re-plans per tick, so the cycle self-advances.
            // ── BACKWARD BRIDGE — the operator's "memoria muscular" (obstacle course 6) ──
            // The human technique, verbatim: face AWAY from travel (down-back at ~77°), hold
            // sneak + hold USE + walk BACKWARD. The crosshair rests on the last block's face by
            // construction at every step, the sneak clamp stops the body at each edge, MC's own
            // held-use repeat places the moment a face is under the crosshair, and the body backs
            // onto the fresh block. ONE fixed stance — no per-block aiming, no overhang math.
            // (The forward-overhang FSM this replaces needed four instrumented iterations and
            // still fought its own motion; the backward stance is self-stabilizing.)
            // Operator's hand-practice refinement: hold shift + BACK + use SIMULTANEOUSLY from
            // the first tick — the sneak overhang is so generous that "el angulo sale solo": the
            // crosshair lands on the face naturally WHILE walking backward, and held use places
            // continuously. No settle gate (it flickered with the body's own micro-motion — the
            // exact self-disturbance the operator kept observing). The stance yaw locks ONCE per
            // maneuver; a >30° target shift (a genuine corner) re-locks it.
            final boolean bridgeCmd = Voyager.cmdSneak && Voyager.cmdUse && !Voyager.cmdAttack;
            if (bridgeCmd) {
                if (bridgeSup == null
                        || Math.abs(Mth.wrapDegrees((bridgeStanceYaw - 180.0f) - targetYaw)) > 30.0f) {
                    bridgeStanceYaw = Mth.wrapDegrees(targetYaw + 180.0f);
                    bridgeSup = BlockPos.containing(p.getX(), p.getY() - 0.5, p.getZ()); // marker: stance armed
                    bridgePhase = 0;                              // restart the sequence
                }
                bridgeLatch = 15;
            }
            if (bridgeLatch > 0 && !Voyager.cmdAttack) {
                // (the countdown itself lives at the top of the tick — wall-clock, not branch-clock)
                // TP DETECTOR: a >5-block jump in one tick = the operator's respawn contraption
                // moved the body — release everything (the stance kept backing at the spawn
                // point and walked off the START platform: two deaths from that).
                final double tpd = Math.abs(p.getX() - bridgeLastX) + Math.abs(p.getZ() - bridgeLastZ);
                bridgeLastX = p.getX(); bridgeLastZ = p.getZ();
                if (tpd > 5.0 && bridgePhase > 0) {
                    bridgeLatch = 0; bridgePhase = 0; bridgeSup = null;
                    keyBack.setDown(false); keyUse.setDown(false);
                    return;
                }
                keyForward.setDown(false);
                keyJump.setDown(false);
                keySprint.setDown(false);
                keyAttack.setDown(false);
                p.setYRot(approachAngle(p.getYRot(), bridgeStanceYaw, MAX_TURN));
                final float yawErr2 = Math.abs(Mth.wrapDegrees(p.getYRot() - bridgeStanceYaw));
                switch (bridgePhase) {
                    case 0 -> {   // TURN: rotate in place — NO movement keys, NO use.
                        keyShift.setDown(true);   // sneaking through the turn is harmless + safe
                        keyBack.setDown(false);
                        keyUse.setDown(false);
                        if (yawErr2 <= 8.0f) bridgePhase = 1;
                    }
                    case 1 -> {   // STANCE: sneak+back held; the pitch eases down.
                        keyShift.setDown(true);
                        keyBack.setDown(true);
                        keyUse.setDown(false);
                        p.setXRot(approachAngle(p.getXRot(), 77.0f, MAX_TURN));
                        if (p.getXRot() >= 60.0f) bridgePhase = 2;
                    }
                    case 2 -> {   // PLACE: the three held, never released while the latch lives.
                        keyShift.setDown(true);
                        keyBack.setDown(true);
                        keyUse.setDown(true);
                        p.setXRot(approachAngle(p.getXRot(), 77.0f, MAX_TURN));
                    }
                }
                if ((p.tickCount % 40) == 0)
                    Phyriager.LOGGER.info("[Phyriager] [bridge] phase={} (yaw={}, pitch={})",
                            bridgePhase, String.format("%.1f", p.getYRot()), String.format("%.1f", p.getXRot()));
                return;
            }
            keyBack.setDown(false);
            bridgeSup = null;
            bridgePhase = 0;

            if (!Voyager.cmdAttack) {
                // ── STEPPING: move to target, no attack ─────────────────────────────
                float desiredPitch = 0.0f;
                float desiredYaw   = targetYaw;
                if (dist > SCAN_FAR) {
                    // Glance around while wandering far: horizontal AND vertical sweep so the
                    // FOV samples the scene — not tunnel-vision on the waypoint.
                    scanPhase += 0.12f;
                    desiredYaw   += (float) (Math.sin(scanPhase) * SCAN_AMP);
                    desiredPitch  = (float) (Math.sin(scanPhase * 0.6) * PITCH_AMP);
                }
                p.setYRot(approachAngle(p.getYRot(), desiredYaw,   MAX_TURN));
                p.setXRot(approachAngle(p.getXRot(), desiredPitch, MAX_TURN));

                // STEERING GATE (obstacle course 2, 2026-08-08): face-before-walk. Walking at full
                // speed while the yaw slews at MAX_TURN traces an arc — a 90° turn is ~13 ticks of
                // forward motion in the WRONG heading (~2 blocks), which swung the body off a 1-wide
                // rail into a void death (trace: fall dy=-284.6 at the course's first corner). Near
                // targets demand precision: hold forward until the heading error is inside the cone.
                // Far targets keep the old fluid behavior (the arc is harmless on open ground, and
                // the scan sweep deliberately wobbles desiredYaw out there).
                final float yawErr = Math.abs(Mth.wrapDegrees(targetYaw - p.getYRot()));
                // MEASURE-THEN-LEAP (obstacle course 6, operator's live read: "no se detiene a
                // medir y salta directo al vacio"): a commanded JUMP demands a TIGHT launch cone.
                // At 35° a diagonal 2.83-block flight lands ~1.6 blocks off the pad — and worse,
                // the wide cone held forward at the lip while still turning, walking the body off
                // the edge before the jump ever fired. 10° forces the vanilla parkour discipline:
                // stand on the pad, settle the heading (the visible "measuring" pause), THEN run
                // the short strip and launch aligned. Straight jumps are unaffected (heading is
                // already settled from the approach).
                final float cone = Voyager.cmdJump ? 10.0f : 35.0f;
                final boolean aligned = (dist > SCAN_FAR && !Voyager.cmdJump) || yawErr <= cone;
                keyForward.setDown(aligned);
                // LIP-JUMP (obstacle course 4): a commanded gap-jump pressed at first alignment
                // launches from the pad CENTER and wastes ~1.5 blocks of arc before the edge —
                // three undershoot deaths traced live at (-1.5,14.2)/(-1.5,12.9)/(-0.7,7.6). The
                // vanilla parkour move is run-to-the-lip-then-jump: press jump ONLY once the
                // support under the point ~0.45 ahead (toward the target) is gone. Collision-hop
                // (step-up at a wall) and swimming keep the old immediate jump.
                // LANDING BRAKE (obstacle course 5): touching down from a commanded flight with
                // forward+sprint still held slides the body across a 1x1 pad and off its far
                // edge (sprint momentum ~0.3 blocks/tick). On the touchdown tick, release
                // forward+sprint for one tick — the next command re-aligns and continues.
                final boolean touchdown = Voyager.cmdJump && p.onGround() && airborneCmdTicks >= 4;
                airborneCmdTicks = (Voyager.cmdJump && !p.onGround()) ? airborneCmdTicks + 1 : 0;
                if (touchdown) {
                    keyForward.setDown(false);
                    keySprint.setDown(false);
                    keyJump.setDown(false);
                    keyAttack.setDown(false);
                    return;
                }
                boolean lipJump = false;
                if (Voyager.cmdJump && aligned && p.onGround() && dist > 1e-3) {
                    final double inx = dx / dist, inz = dz / dist;
                    final double ahx = p.getX() + inx * 0.45;
                    final double ahz = p.getZ() + inz * 0.45;
                    final BlockPos lp = BlockPos.containing(ahx, p.getY() - 0.6, ahz);
                    lipJump = mc.level != null
                           && mc.level.getBlockState(lp).getCollisionShape(mc.level, lp).isEmpty();
                }
                keyJump.setDown(aligned && (p.horizontalCollision || p.isInWater()
                                  || (Voyager.cmdJump && (lipJump || !p.onGround()))));   // hop / swim / lip-launch (hold once airborne)
                // Sprint on the open straightaway: not colliding, far enough, fed enough.
                // ABI v4: the brain may force ON / veto OFF via the 2-bit sprint field (default = this heuristic).
                keySprint.setDown(resolveSprint(aligned && dist > 3.0 && !p.horizontalCollision
                                  && p.getFoodData().getFoodLevel() > 6));
                keyAttack.setDown(false);
                return;
            }

            // ── MOVING COMBAT (has_move=1, cmdAttack=1): chase + hit when cooldown ready ─
            // Face the target; keep pitch neutral (the entity is at roughly eye level).
            p.setYRot(approachAngle(p.getYRot(), targetYaw, MAX_TURN));
            p.setXRot(approachAngle(p.getXRot(), 0.0f,      MAX_TURN));

            final HitResult hr = mc.hitResult;
            if (hr != null && hr.getType() == HitResult.Type.ENTITY) {
                // COMBAT: pulse keyAttack only at full-scale damage (cooldown ready).
                final float scale = p.getAttackStrengthScale(0f);
                final boolean fullHit = scale >= 0.9f;
                keyAttack.setDown(fullHit);
                if (fullHit && !wasCombatPulse) {
                    pressAttackEdge(mc);   // entity melee happens ONLY in startAttack → needs the edge
                    Phyriager.LOGGER.info(
                        "[Phyriager] [combat] full-scale hit fired (scale={}, moving, edge)",
                        String.format("%.2f", scale));
                }
                wasCombatPulse = fullHit;
            } else {
                // Crosshair not on entity while moving-attack: don't swing blindly.
                keyAttack.setDown(false);
                wasCombatPulse = false;
            }

            keyForward.setDown(true);
            keyJump.setDown(p.horizontalCollision || p.isInWater() || Voyager.cmdJump);
            // No sprint during active combat by default (can't close + swing at full speed reliably);
            // the brain can still force it (ABI v4 sprint field 01) for a sprint-approach.
            keySprint.setDown(resolveSprint(false));
            return;
        }

        // ── BRANCH B: no move target — MINING, STANDING COMBAT, PLACE, or LOOK ──────
        keyForward.setDown(false);
        keyBack.setDown(false);
        keyJump.setDown(Voyager.cmdJump);   // ABI v4: commanded jump (enables pillar-up: jump + place below)
        keySprint.setDown(false);

        if (Voyager.cmdAttack) {
            // The brain sends has_move=0 + attack=1 for dig-steps. Aim at its per-cell look
            // (smooth MAX_TURN approach: the look is recalculated each tick in applyCommand).
            p.setYRot(approachAngle(p.getYRot(), Voyager.lookYaw,   MAX_TURN));
            p.setXRot(approachAngle(p.getXRot(), Voyager.lookPitch, MAX_TURN));

            final HitResult hr = mc.hitResult;
            if (hr != null && hr.getType() == HitResult.Type.ENTITY) {
                // ── STANDING COMBAT: entity walked into melee range while the brain aimed ──
                // Pulse keyAttack only when the attack cooldown is fully charged (full damage).
                final float scale = p.getAttackStrengthScale(0f);
                final boolean fullHit = scale >= 0.9f;
                keyAttack.setDown(fullHit);
                if (fullHit && !wasCombatPulse) {
                    pressAttackEdge(mc);   // entity melee happens ONLY in startAttack → needs the edge
                    Phyriager.LOGGER.info(
                        "[Phyriager] [combat] full-scale hit fired (scale={}, standing, edge)",
                        String.format("%.2f", scale));
                }
                wasCombatPulse = fullHit;
            } else {
                // ── MINING (NAV-C): reach + aim gate ──────────────────────────────────
                // Hold keyAttack ONLY when ALL three conditions hold:
                //   onGround — preserves the 5× airborne break-time penalty rationale.
                //   onBlock  — the crosshair (mc.hitResult) is a BLOCK within the game's
                //              ~4.5-block reach; a MISS means the target is out of arm's
                //              reach and holding the attack key is wasted effort.
                //   settled  — the smooth-turn (approachAngle above) has brought the look
                //              within AIM_EPS degrees of the brain's commanded yaw/pitch
                //              on both axes; never swing mid-turn (the crosshair is still
                //              sweeping across unintended blocks).
                // This makes it structurally impossible to hold the click on an out-of-reach
                // block: when out of reach the brain's NAV (NAV-A/B) steps the agent closer.
                final boolean onGround = p.onGround();
                final boolean onBlock  = (hr != null && hr.getType() == HitResult.Type.BLOCK);
                final boolean settled  = Math.abs(Mth.degreesDifference(p.getYRot(), Voyager.lookYaw))   < AIM_EPS
                                      && Math.abs(Mth.degreesDifference(p.getXRot(), Voyager.lookPitch)) < AIM_EPS;
                final boolean wantMine = onGround && onBlock && settled;
                keyAttack.setDown(wantMine);
                // PRESS-EDGE: fire the synthetic click a human would give — on the hold's 0→1
                // transition and on a block RETARGET while holding (the next leaves/log cell).
                // startDestroyBlock early-outs when already destroying the same target (verified
                // MultiPlayerGameMode bytecode), so a redundant edge is harmless by construction.
                if (wantMine) {
                    final BlockPos minePos = ((BlockHitResult) hr).getBlockPos();
                    if (!wasMineHolding || !minePos.equals(lastMinePos)) {
                        pressAttackEdge(mc);
                        Phyriager.LOGGER.info(
                            "[Phyriager] [mine] press-edge click fired (pos={})", minePos);
                        lastMinePos = minePos;
                    }
                } else {
                    lastMinePos = null;
                }
                wasMineHolding = wantMine;
                if (onGround && !onBlock) {
                    // Target is out of reach or no block at the crosshair: don't swing.
                    // The brain should issue a move-closer command; NAV-A/B provides this.
                    Phyriager.LOGGER.info(
                        "[Phyriager] [mine] target out of reach / no block at crosshair"
                        + " — not swinging (brain should move closer)");
                }
                if (!onGround) {
                    Phyriager.LOGGER.info(
                        "[Phyriager] [mine] airborne — skipping attack (5× break-time penalty avoided)");
                }
            }
            return;
        }

        // ── BUILD-C: PLACE branch — symmetric to MINING ─────────────────────────────
        // Triggered when the brain requests a block placement:
        //   cmdUse=1  — use key (place a block / interact with a surface)
        //   holdSlotReq≥0 — the brain pinned a specific hotbar slot (the block to place)
        //   has_move=0 (hasTarget=false, already handled above)
        //   lookYaw/lookPitch pointing at the support face (set by the brain each tick)
        //
        // Distinguishes PLACE from pure INTERACT (open chest, use furnace): those have
        // holdSlotReq=-1 (no pinned slot) and fall through to BRANCH C below.
        if (Voyager.cmdUse && Voyager.holdSlotReq >= 0) {
            // Smooth aim at the brain's look (the support face centre, recalculated each tick).
            p.setYRot(approachAngle(p.getYRot(), Voyager.lookYaw,   MAX_TURN));
            p.setXRot(approachAngle(p.getXRot(), Voyager.lookPitch, MAX_TURN));
            keyAttack.setDown(false);

            // De-dupe: fire keyUse for EXACTLY ONE client tick per brain command seq.
            // Without this, a single brain tick (1 command) would remain active for ~4-20 client
            // ticks and place a stack of blocks instead of one. cmdSeq is set in applyCommand
            // (server thread, volatile) and increments with every new brain command.
            final HitResult hr = mc.hitResult;
            final boolean blockFace = hr != null && hr.getType() == HitResult.Type.BLOCK;
            // ABI v4 place-at-feet: relax the onGround gate to allow placing WHILE AIRBORNE, but ONLY when
            // the brain is commanding a jump (Voyager.cmdJump) — this PLACE branch is already purpose-owned
            // (cmdUse + a pinned hotbar slot), so the pair "jump + place block below" is the pillar-up move.
            // The MINING onGround gate above is untouched (the 5× airborne break-time penalty still stands).
            final boolean canPlace  = (p.onGround() || Voyager.cmdJump) && blockFace;

            if (canPlace && Voyager.cmdSeq != lastPlaceSeq) {
                // Fire: keyUse was already set true by the early line above — leave it true.
                lastPlaceSeq = Voyager.cmdSeq;
                Phyriager.LOGGER.info(
                    "[Phyriager] [place] block placement fired (seq={}, slot={}, yaw={}, pitch={})",
                    Voyager.cmdSeq, Voyager.holdSlotReq,
                    String.format("%.1f", Voyager.lookYaw),
                    String.format("%.1f", Voyager.lookPitch));
            } else {
                // De-dupe already fired, or conditions not met (airborne / no block face):
                // override the early keyUse.setDown(true) to prevent spam-stacking.
                keyUse.setDown(false);
                if (!canPlace) {
                    // Conditions not met: reset de-dupe so it retries on the next tick when
                    // the crosshair lands on a block face and the agent touches down.
                    // (lastPlaceSeq stays — the brain must send a NEW command for the next block.)
                }
            }
            return;
        }

        // ── BRANCH C: no target, no attack, no place — INSPECT / look ───────────────
        // One-shot look: the brain snapped the camera to a specific heading (e.g. INSPECT
        // mode looking at a scene). Instant snap here is intentional — no smooth approach.
        // Also handles pure INTERACT (cmdUse + holdSlotReq=-1): keyUse is already set from
        // the early line; the game processes it as "hold use" (open chest, use furnace, etc.).
        keyAttack.setDown(false);
        if (Voyager.hasLook) {
            p.setYRot(Voyager.lookYaw);
            p.setXRot(Voyager.lookPitch);
            Voyager.hasLook = false;    // one-shot: cleared until the next command sets it
        }
    }
}
// Made with my soul - Swately <3
