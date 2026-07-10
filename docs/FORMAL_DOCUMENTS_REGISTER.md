# FORMAL_DOCUMENTS_REGISTER — Phyriager fork

Indexed inventory of the fork's formal documents (instantiates Phyriad's
`FORMAL_DOCUMENT_PROTOCOL` + `PLAN_TIER_PROTOCOL` in this project, per the operator's
direction to carry Phyriad's protocols into Phyriager). New formal docs enter here in
the same change.

| Doc | Type (Diátaxis) | Tier / class | Status | Notes |
|---|---|---|---|---|
| [`VISION.md`](VISION.md) | explanation (identity/contract) | — | frozen 2026-07-08 | The objective + honesty frontier + tiers + growth cycle; changes only by explicit operator discussion |
| [`PERCEPTION_CONTRACT.md`](PERCEPTION_CONTRACT.md) | reference (contract) | — | **DRAFT v1** | TIER-A/B/C + first-hand bridge audit; §3 amendments + §4 leak-fixes pending operator ratification |
| [`RESEARCH_SYNTHESIS.md`](RESEARCH_SYNTHESIS.md) | explanation (research record) | — | shipped 2026-07-08 | 8-front research, adversarial verify 34C/2R; verification levels declared in header |
| [`ADVANCEMENTS_DAG.md`](ADVANCEMENTS_DAG.md) | reference (data) | — | shipped 2026-07-08 | 126 advancements Java 26.2, capability-classified; member checklists pending harvest (P0/S3) |
| [`PHYRIAGER_FR.md`](PHYRIAGER_FR.md) + [`PHYRIAGER_FR_IMPL.md`](PHYRIAGER_FR_IMPL.md) | process + reference | — | active (inherited from the canonical tree) | The recursive FR gate |
| [`PHYRIAGER_CANON.md`](PHYRIAGER_CANON.md), [`PHYRIAGER_DOGMA_EXTENSION.md`](PHYRIAGER_DOGMA_EXTENSION.md), [`PHYRIAGER_LOGBOOK.md`](PHYRIAGER_LOGBOOK.md), [`PHYRIAGER_HANDOFF.md`](PHYRIAGER_HANDOFF.md) | mixed | — | active (inherited) | Identity / dogmas / evidence log / continuation |
| [`planning/ADVANCEMENT_GRAPH_MASTER_PLAN.md`](planning/ADVANCEMENT_GRAPH_MASTER_PLAN.md) | process (plan) | **Tier 1** | **`shipping` (C++ side)** | P0–P8 built + audited + committed 2026-07-08; live-game smokes pending (game-gated) |
| [`planning/ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES.md`](planning/ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES.md) | process (strategies) | Tier 1 (pair) | **`shipping` (C++ side)** | S1–S9 landed; S2 corrected from P1 recon (players/ paths, composite death truth) |
| [`reference/SAVE_READBACK_SCHEMA.md`](reference/SAVE_READBACK_SCHEMA.md) | reference (data/contract) | — (P1 deliverable) | shipped 2026-07-08 | Advancements/stats JSON schema verified first-hand against the live `Phyriager` save; closes the P1 research gap; flags path (`players/` nesting) + version (26.1.2 vs 26.2) divergences from the plan docs |
| [`planning/MOVEMENT_CATALOG_MASTER_PLAN.md`](planning/MOVEMENT_CATALOG_MASTER_PLAN.md) | process (plan) | **Tier 1** | `designed` 2026-07-10 | Movement-technique catalog (MotionScript executor + feedback gates); phases P0–P3 by ABI dependency; built on the [ABI]/[DAG] first-hand audits (inline appendices); T2-elevation trigger written in §7 |
| [`planning/MOVEMENT_CATALOG_IMPLEMENTATION_STRATEGIES.md`](planning/MOVEMENT_CATALOG_IMPLEMENTATION_STRATEGIES.md) | process (strategies) | Tier 1 (pair) | `designed` 2026-07-10 | S1–S7 edit sites (MotionScript PODs, ChannelSim harness, P0 scripts, the P1 mod batch per [ABI] file:line, P2 techniques, cooldown data, N2 growth) |
| [`planning/SEENMAP_MASTER_PLAN.md`](planning/SEENMAP_MASTER_PLAN.md) | process (plan) | **Tier 1** | `designed` 2026-07-10 | Persistent voxel memory of everything ever seen (gated channels only — memory ≠ X-ray; live always overrides); fixed chunk pool (256 → 192 MiB, cell 8 B) + LRU + cold slotted binary persistence; phases P0 store / P1 nav-fallback+frontier / P2 ore de-starving; built on the [AUDIT] first-hand audit (inline appendix); T2-elevation triggers written in §7 |
| [`planning/SEENMAP_IMPLEMENTATION_STRATEGIES.md`](planning/SEENMAP_IMPLEMENTATION_STRATEGIES.md) | process (strategies) | Tier 1 (pair) | `designed` 2026-07-10 | S1–S7 edit sites (SeenMap PODs + pool, per-slot binary format + torn-write protocol, localmap/fan ingest + glue hooks, fixture harness + ASCII-art Python generator, synthesized-payload nav-fallback, seen/unseen frontier, ore summaries + priors) |
