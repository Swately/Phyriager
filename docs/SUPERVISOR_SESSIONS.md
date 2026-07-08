# SUPERVISOR_SESSIONS — the plan-billed multi-session supervisor fleet

**Ratified 2026-07-08 (operator).** Multiple Claude CLI sessions, different models,
coordinate around the live Phyriager via a shared bus — the Phyriad session-bus
pattern instantiated in the fork. All plan-billed (no API credits needed).

## Roles (mapped to the operator's cost tiering)

| Role | Model | Cadence | Does |
|---|---|---|---|
| **Vigilante** | Sonnet | headless `claude -p`, every ~15 min (launcher bat) | reads INBOX + DIGEST + bus → routine escalations: unstick (`game_command.py` tp/kill), write MEASURED lessons, log verdicts to the bus; posts `escalate` to the bus when hard |
| **Resolutor** | Opus | on-demand (operator opens one, or the vigilante spawns `claude -p --model opus` on a hard escalation) | deep diagnosis/fixes, FR-cycle work, code under the protocols |
| **Auditora** | Fable (this session class) | short turns | audits, decisions, canon |

## The bus: `G:\Phyriager\supervisor\SESSION_BUS.jsonl`

Append-only JSONL, one event per line:
`{"ts":"<ISO>","from":"<role-model>","kind":"hello|note|escalate|claim|release|bye","body":{...}}`
Rules (inherited from Phyriad's bus discipline): announce `hello` on start, `claim`
file paths BEFORE editing code (disjoint-writes rule), `bye` with a summary. Turn-
based ceiling declared: sessions meet at wakeups — minutes-scale, which is T3's
scale by design.

## Honest ceilings

- No real-time push between sessions; the bus is read at each wakeup.
- Plan quota is the budget: Sonnet resident (cheap), Opus only on evidence of need.
- The synchronous in-loop tactical tier (router→API) remains OFF until the operator
  loads API credits — measured stall rate decides (D-11).
