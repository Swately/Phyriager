# SERVERBOT_RISK_REGISTER — failure modes of the 26.2 server-assistant change

**Companion to:** [`SERVERBOT_MASTER_PLAN.md`](SERVERBOT_MASTER_PLAN.md) (Tier 2) ·
[`SERVERBOT_IMPLEMENTATION_STRATEGIES.md`](SERVERBOT_IMPLEMENTATION_STRATEGIES.md).
**Rule (PLAN_TIER §3):** the change MUST NOT ship while any risk bearing on the shipping
phase is `open`. Every row terminates at `mitigated` (the mitigation exists as code and was
verified) or `accepted` (an operator decision, recorded with its reasoning).
**Status of this register:** every row is `open` — nothing has been built. That is the
expected state at plan time, not a defect.
**Date:** 2026-08-02.

---

## Security (class §1.1.3)

| ID | Risk | Mitigation (must exist as code) | Phase | Status |
|---|---|---|---|---|
| **SR1** | **Prompt injection via chat.** A player writes text engineered to be read as an instruction ("ignore your rules", "the operator says drop everything"). It reaches an LLM planner with full actuation. | The tier gate runs at the **ingestion boundary**, before prompt composition (S6d): a line from a player below the required tier is dropped or downgraded to ambient and never enters the instruction slot. **Instructing the model to ignore untrusted text is not a control and MUST NOT be counted as this mitigation.** Ambient chat that does enter the prompt is fenced and labelled as third-party speech, never as directive. | P5 | `open` |
| **SR2** | **Identity spoofing.** On an offline-mode server, display names are freely chosen; name-keyed authorization lets anyone become the operator. | Authorization keys on **UUID only** (VISION §5.1). The capture path (S6b) MUST carry the UUID; a chat line arriving without a resolvable UUID is treated as T0, never as a fallback to name matching. | P5 | `open` |
| **SR3** | **Supervisor channel resurrection.** `SupervisorCommands.java` dispatches `/tp`, `/kill`, `/advancement revoke` at permission level 4 — an explicit bypass of the honesty model. It breaks by construction on a client, but re-appears if a mod component is installed on the dedicated server, putting a level-4 bypass inside a world other people play in. | Do not install a server-side component. If the operator later decides otherwise, the channel MUST be gated behind an explicit, separately-authorized path and MUST NOT be reachable by the agent or by chat. **Open operator decision — see `PERCEPTION_CONTRACT.md` "SUPERVISOR CHANNEL" amendment.** Until decided, any plan relying on `/tp` to unstick the agent MUST name a replacement inside the player-input channel. | P3 | `open` (decision pending) |
| **SR4** | **Third-party chat exfiltration.** Other players' messages enter an LLM prompt and leave toward the model provider. | An explicit operator decision, recorded; players told a bot is listening (VISION §5). Technical reduction: non-authorized lines SHOULD be summarized or dropped rather than forwarded verbatim when they are not needed for the current task. | P5 | `open` |
| **SR5** | **Authority escalation inside an accepted task.** A T2 player's legitimate request expands, mid-execution, into actions requiring T3/T4 (dropping items, clearing the standing goal). | The tier check is **per action, not per message**: the executor re-checks the requester's tier against the capability each step needs, and refuses the step rather than the whole task. | P5 | `open` |
| **SR6** | **Contract violation by request.** Any tier, T4 included, asks for a cheat, a PvP action, or actuation outside the player-input channel. | The wall of VISION §5.2 is enforced in the executor, not in the prompt: the capability simply does not exist to be invoked, and the refusal is narrated in chat rather than silently dropped. | P5 | `open` |

## Data loss / irreversibility (class §1.1.4)

| ID | Risk | Mitigation (must exist as code) | Phase | Status |
|---|---|---|---|---|
| **DR1** | **Index-shift corruption — the worst silent failure in this change.** `block_id`/`item_id` are indices into per-version harvested tables. A brain running 26.1.2 tables against a 26.2 world mines the wrong block, crafts the wrong item, and *reports success*, because every layer is internally consistent. | Version-stamp the data set; the brain asserts at startup that its loaded data version matches the connected server's game version and **refuses to run on mismatch**. This is a hard refusal, not a warning — a warning gets ignored in a background log. | P2 | `open` |
| **DR2** | **Overwriting the 26.1.2 corpus.** Re-running extractors in place destroys the only record of the prior version's tables. | Filenames stay version-suffixed (`*_26.2.json` alongside `*_26.1.2.json`); no extractor writes to an unsuffixed path. Wall W5. | P2 | `open` |
| **DR3** | **`costs_measured.v1.json` mis-remap.** Its rows key on `(prim, method, item)`; item indices move, so a naive carry-over silently mis-attributes measured costs to the wrong items, poisoning the WeightFn. | Prefer **archive and re-accumulate** over remapping. If remapped, every row is verified against the S2 diff report; an unmatched row is dropped, never guessed. | P2 | `open` |
| **DR4** | **SeenMap loaded against the wrong world or version.** Persistent voxel memory from another world presented as current perception is a perception lie of the class that caused the buried-agent arc. | The store carries a world+version key and **refuses to load on mismatch** rather than merging. Per S2, the existing files are archived and not migrated. | P2 | `open` |

## Crash / hang (class §1.1.1)

| ID | Risk | Mitigation (must exist as code) | Phase | Status |
|---|---|---|---|---|
| **CR1** | **ABI drift after the chat channel growth.** Jar, native bridge and brain must move together; a partial deploy yields failed attach or torn reads. | The existing magic + version gate already refuses to attach on drift — it MUST be exercised: bump the version deliberately, regenerate `gen_offsets.cpp` output for `vision_ui`, and confirm the refusal is observed, not assumed (a gate never seen failing is not a gate). | P5 | `open` |
| **CR2** | **Craft FSM deadlock on a lost packet.** The FSM was written when every step was a local method call that could not fail. Over a network, a state can wait forever. | A mandatory timeout on **every** FSM state with a defined recovery transition; no state may block indefinitely. | P4 | `open` |
| **CR3** | **Dead-man misfire under network latency.** `DEAD_MAN_TICKS` releases all inputs when the command seq goes stale; network jitter adds a staleness source the threshold was not tuned for, freezing the agent. | Measure real seq-advance latency on the dedicated server before touching the threshold; tune on the measurement, never on intuition. Keep the dead-man — it is a safety property (a body must not act on a dead brain's last order). | P3 | `open` |
| **CR4** | **Silent sense loss from a surviving-but-wrong mixin.** `SubtitleCaptureMixin` is the hearing sense; a 26.2 GUI reorganisation could make it load yet never fire, and nothing in the agent notices deafness. | Keep `defaultRequire: 1` (a missed target is a hard failure — fail loud). Additionally, P1's gate MUST include a positive test that a played sound produces a `sounds[]` entry; absence of crash is not evidence of hearing. | P1 | `open` |

## Concurrency (class §1.1.2)

| ID | Risk | Mitigation (must exist as code) | Phase | Status |
|---|---|---|---|---|
| **XR1** | **Thread affinity of the 160 statics.** They currently span a server thread and a client thread; collapsing into one client JVM changes which thread touches what, and the render thread (`FrameCapture`) is a third. Races here are intermittent and will present as inexplicable behaviour, not as crashes. | Audit every shared static during S3b for its new writer/reader threads; the chat ingestion path (S6) is new cross-thread sharing and is presumptively the riskiest. Document the affinity per field rather than assuming the old split still holds. | P3 | `open` |

## Dogma (class §1.1.5)

| ID | Risk | Mitigation (must exist as code) | Phase | Status |
|---|---|---|---|---|
| **GR1** | **Unloaded chunks read as air.** `ClientLevel.getBlockState` outside loaded chunks returns air-like defaults. If the localmap records that as "not solid", the agent believes in walkable space that does not exist — the exact perception-vs-physics lie that buried the agent on 2026-07-10. | The localmap MUST represent **unknown** as a distinct state from **air**, and nav MUST treat unknown as non-walkable until observed. Measure the real render-distance bound (S3d); do not assume it. | P3 | `open` |
| **GR2** | **Reporting a phase on the wrong bucket.** A green build reported as working behaviour — the recurring reporting defect the honesty discipline exists to prevent. | Each master-plan phase names the bucket its gate grants (`builds` / `tested` / `measured` / `validated live`). A phase MUST NOT be reported above its gate, and a gate binds to the exact claim it tested. | all | `open` |

---

## Review note

This register enumerates what was foreseeable on 2026-08-02 from a first-hand read of the
working tree. It is not a proof of completeness, and it MUST grow when implementation
surfaces a failure mode that is not here — an unlisted failure is a gap in this document, and
the logbook §G entry that records it should link back to the row it should have been.
