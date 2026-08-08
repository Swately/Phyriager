# NIGHT AUDIT — the supervisor's overnight feedback loop over the player agent

> Operator directive 2026-08-09: the superior session audits the player LLM's work periodically
> through the night. This file IS the procedure (it survives compaction; the wakeup prompt points
> here). State between audits: `docs/night_audit_state.md` (append-only log the operator reads
> in the morning).

## THE ROUND CYCLE (operator 2026-08-09: "cada auditoría, nueva ronda con mejoras")

When a player round ENDS (its task notification arrives, or an audit finds it DONE/DEAD):
1. Verify its report first-hand (playbook/lessons/outbox quotes).
2. BUILD the top items of its audit list (small, high-leverage fixes only — big items go to
   the morning queue), commit + deploy.
3. LAUNCH the next player round (Opus agent, the round-2 prompt pattern: inheritance pointers
   → lessons in /schema.json, the previous round's routines by id, what is NEW this round,
   the chain, the protocol, the audit mandate). Log the round transition in the state file.
This is the environment-training loop: knowledge accumulates in the ENVIRONMENT (routines,
lessons, endpoints), not in any model's weights. Rounds so far: R1 (blocked at wood/water →
14-item audit), R2 (launched with /items.json + standing goto/float + vitals fields;
/trace.json added mid-round).

## Each wakeup (~30 min cadence)

1. **Read the surfaces** (never the agent's transcript — context overflow):
   - `curl http://192.168.100.63:8877/status.json` → hp / tick / say (the player narrates here).
   - `curl .../outbox.json` → new acks + completion records since the last audit.
   - `curl .../playbook.json` → routine names (authoring progress).
   - `curl .../lessons.json` → lesson count.
2. **Compare vs the last entry** in night_audit_state.md. Verdict, one of:
   - **PROGRESSING** — new successful runs / new routines / inventory advancing. No action.
   - **THRASHING** — the same failure ≥4× without a strategy change → SendMessage the player ONE
     short corrective directive (name the loop, point at the lesson/surface it is missing).
   - **BLOCKED** — no new outbox entries across two audits with the agent still alive → nudge
     with SendMessage; if it does not respond by the next audit, note it and let its
     completion notification arrive (do not kill it — its final report carries the audit half).
   - **DONE/DEAD** — its task notification arrived: verify the report's quotes first-hand
     (outbox/lessons/playbook), update the foto mental, STOP the wakeup loop (ScheduleWakeup
     stop:true), and prepare the morning verdict + build-queue from its audit list.
3. **Append one entry** to night_audit_state.md: timestamp, tick, hp, new-records count, new
   routines, verdict, action taken.
4. **Do not build anything overnight** — the player owns the game; the supervisor only steers.
   Exception: the bridge/brain DOWN (no HTTP response twice) → orphan-safe restart via the
   deploy bats on C:\PhyriagerShare, then re-arm nothing (the player manages its own modes).
5. Player agent id for SendMessage: the most recent "Phyriager player" agent (see the session's
   agent list); message style: 2-4 sentences, imperative, one correction per message.

Baseline (first audit, ~launch+20 min): hp 20 (self-recovered from 0.3), say "PLAYER LLM
online. Goal: iron pickaxe. Step 1: find wood." Authored: chop_at, dig_down_hand (ran to
success), close_screen, craft_by_result, force_move. Friction: close_screen rejected 3x on the
install→hot-load race (lesson exists; watching for self-correction). Verdict: PROGRESSING.

Made with my soul - Swately <3
