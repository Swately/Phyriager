# MOVEMENT_CATALOG_MASTER_PLAN — el catálogo de técnicas de movimiento (MotionScript)

**Status:** `designed` (2026-07-10 — nada de esto está construido; toda fila de la
tabla §8 es `designed`). **Plan tier:** **Tier 1** (sustancial, multi-componente;
el test de elevación a Tier 2 se responde explícitamente en §7 — ningún riesgo de
clase crash/pérdida-de-datos/concurrencia-nueva/seguridad/dogma califica hoy; si
el batch de mod P1 llegara a exigir mover offsets o `sizeof` de `RawCommand`, este
plan se ELEVA a T2 antes de tocar código).
**Companion:** [`MOVEMENT_CATALOG_IMPLEMENTATION_STRATEGIES.md`](MOVEMENT_CATALOG_IMPLEMENTATION_STRATEGIES.md).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).
**Provenance:** dos auditorías de primera mano de 2026-07-10 — el inventario del
canal de acción (**[ABI]**, apéndice A) y la demanda de movimiento del DAG +
pérdidas históricas (**[DAG]**, apéndice B) — más las decisiones de diseño del
supervisor de la misma sesión (mecanismo MotionScript, fases por dependencia de
ABI, prioridad por ranking [DAG], rechazos §2). Este plan DETALLA esas decisiones;
no las re-litiga.

## §0 — Objetivo y por qué

La misión ([`../VISION.md`](../VISION.md)) exige técnicas de movimiento que hoy no
existen o mueren en el canal: el agente perdió HOY 2+ corridas en un pozo
auto-cavado de 35 bloques, perdió el 95 % de una corrida en livelock acuático, y
se ahogó cavando recto hacia agua no vista ([DAG] §A). Del lado del canal, el
campo `jump` de `RawCommand` está MUERTO (el brain lo escribe en 14+ sitios; el
mod jamás lee el offset 9 — [ABI] §1), no existen `sneak` ni `sprint` comandados,
y la semántica latest-value del SHM hace imposible garantizar coreografías
tick-exactas desde el brain ([ABI] §3).

Este plan crea el **catálogo de movimiento**: cada técnica = una rutina compilada
parametrizada (datos + predicados) ejecutada por un **secuenciador tick-preciso
brain-side** (el *MotionScript executor*), con gates de feedback perceptual entre
pasos y aborto honesto, testeable con fixtures deterministas, que entra al
catálogo bajo el gate FR (ciclo de crecimiento N1/N2/N3 de VISION.md).

Regla que gobierna la selección ([DAG] §B): **las capacidades de mayor valor no
son espectaculares — son las de anti-pérdida de la fase actual** (escape
vertical, agua, descenso, noche). El bridging/MLG espectacular vale cero hoy y
es bloqueante en 2 fases; se declara + stub, se activa después, sin rediseño.

## §1 — Contrato de diseño (el mecanismo MotionScript)

1. **MotionScript executor — UN secuenciador, N scripts-como-datos.** Un módulo
   brain-side (`MotionScript.{hpp,cpp}`) que ejecuta scripts de input
   parametrizados: cada script = secuencia acotada de pasos POD, cada paso =
   {duración/timeout en ticks de brain + los campos de `RawCommand` que el paso
   posee + gate de entrada + gate de éxito + gate de aborto}. Los gates son
   predicados sobre percepción: delta-pos/vel, onGround-INFERIDO (la percepción
   no entrega onGround — se infiere de delta-y sostenido), vitals (aire/salud/
   hambre), inventario. Fallo de gate ⇒ **aborto honesto**: el script termina con
   outcome=aborted, suelta todos los campos que poseía, y el resultado va a
   telemetría (`prim_s`/`prim_e`, kinds ya existentes — [DAG] fuentes;
   `EventLog.hpp:18-19` verificado). Nunca un replay ciego temporizado donde un
   predicado perceptual es posible.
2. **Cada técnica = datos + predicados, no código nuevo por técnica.** Los
   scripts son PODs D-8 en tablas D-4 (`std::array`, `kMaxScripts`/`kMaxSteps`
   explícitos); los parámetros formales (altura, dirección, longitud) son slots
   del script (la parametrización N2 nace nativa). Una técnica entra al catálogo
   solo por el gate FR de VISION.md (§ growth cycle): consume solo el contrato de
   percepción + emite solo acciones de jugador + pasa verificación de oráculo +
   el Q-gate de `PHYRIAGER_FR.md`.
3. **Un DRIVE más, no un framework paralelo (D-12).** El executor se integra a la
   arbitración existente (`arb::` en `AgentBlackboard.hpp:74` + el patrón de
   drives POD {act, urgency} de `SurvivalDrives.hpp`): un script activo corre con
   la urgencia del solicitante y es **preemptible** — el veto de supervivencia
   (URG_AIR=95, URG_CREEPER=90…) aborta el script, jamás al revés. Recovery
   conserva la propiedad de sus maniobras (`Maneuver` enum, `Recovery.hpp:28-34`:
   PillarUp/BuildStair/StaircaseDown/WaterBucketMLG ya declaradas); MotionScript
   hospeda las técnicas NUEVAS con timing gated; migraciones de Recovery a
   scripts solo vía FR N2 cuando dos formas converjan — sin reescritura big-bang.
4. **Respeto a la semántica del canal — el muro central ([ABI] §3).** El SHM es
   latest-value sin cola: brain y mod a ~20 Hz sin sincronía de fase, jitter ±1
   tick, y un seq intermedio puede perderse por sobreescritura en <50 ms. Reglas
   duras del executor: (a) máximo UN bump de seq por tick de brain; (b) pulsos
   de-dupeados por seq espaciados ≥2 ticks de brain (garantiza ≥1 poll del mod
   entre escrituras bajo cadencia nominal); (c) donde el juego exige exactitud de
   game-tick (pillar-jump: jump + place en la ventana airborne), la vía robusta
   es el **patrón PLACE ya probado**: pulso de-dupeado por seq ejecutado
   mod-side — el mod, que sí vive en el tick, ejecuta la micro-secuencia; el
   brain la comanda una vez ([ABI] §4, riesgo de diseño). "Tick-preciso
   brain-side" significa preciso respecto a ticks de BRAIN con gates de
   feedback; nunca se afirma exactitud de game-tick que el canal no da.
5. **Datos de timing como DATOS (D-13/D-16).** Los cooldowns por arma entran como
   tabla harvesteada del jar (atributos de ataque) o de wiki con `source:"wiki"`,
   siguiendo el patrón S1/S4 del
   [`ADVANCEMENT_GRAPH_MASTER_PLAN`](ADVANCEMENT_GRAPH_MASTER_PLAN.md) — nunca
   constantes de memoria en el código.
6. **Zero-alloc steady state (D-2).** Carga/parseo de tablas en frío; el tick del
   executor no aloca; noexcept (D-7) en el paso caliente.

## §2 — No-goals y rechazos con razón

- **Breezily / god-bridging y flourishes humanos de speedrun:** RECHAZADOS. Son
  técnica de destreza humana; sneak-bridge con timing sobrehumano (legítimo:
  VISION.md, cómputo libre tras la percepción gated) domina en resultado sin la
  fragilidad. Decisión del supervisor, 2026-07-10.
- **Toda técnica que [ABI] muestre imposible sin ensanchar percepción:**
  RECHAZADA por construcción — cheat = ensanchar el canal de información
  (VISION.md §frontera), y este plan no toca percepción en absoluto.
- **Perception amendments** (potion effects, raycast al suelo…) — fuera; viven en
  PERCEPTION_CONTRACT §3, gated por operador.
- **TIM-class frame-precisos** (shield block, deflect, mace smash) — fuera de
  este plan (FRs de catálogo posteriores); este plan solo deja el mecanismo
  (gates + pulsos mod-side) listo para hospedarlos.
- **Re-litigar la arquitectura de Recovery/LocalNav** — el fix "trampa
  locomotriz + escape vertical" está EN VUELO (task #7 de la sesión); este plan
  coordina con él, no lo duplica (D-16).

## §3 — Cumplimiento de la frontera (VISION.md)

Criterio primero: **cheat = ensanchar el canal de información, nada más**
(VISION.md); la actuación entra SOLO por el canal de input de jugador y "the game
itself gates actuation". Clasificación [ABI] §4 de cada cambio de mod, adoptada:

| Cambio | Clasificación [ABI] | Ceremonia |
|---|---|---|
| Honrar `jump` (offset 9, campo contratado desde v1) | **Maintenance** pura — información añadida = 0 | Ninguna (política de recompilación, VISION.md) |
| Campo `sneak` (byte de `_pad[3]@29`) | **Action-extension** — el ESTADO sneak ya se percibe (`RawVitals.sneaking`); no ensancha información | FR ligero + ratificación del operador + bump `kChannelVersion` 3→4 |
| Campo `sprint` (byte @30) | igual que sneak; definir interacción con la heurística cliente | ídem |
| Place-at-feet-en-salto (relajar `onGround` en `PhyriagerClient.java:297`) | **Maintenance** — regla de ejecución del mod, no gate de honestidad; el juego sigue gateando la colocación | Ninguna; requiere honrar `jump` primero |
| (opcional) flag jump-pulse-por-seq (byte @31 o @99) | Action-extension | ídem sneak |

Los 4 bytes de pad libres de `RawCommand` ([ABI]: `_pad[3]@29-31` + `_pad_c0@99`)
absorben todo P1 **sin crecer `sizeof(112)` ni mover offset alguno**; el guard es
el ya previsto: bump de versión + relaunch coordinado (`ShmChannels.hpp:356-358`
vía [ABI]). P0 y P2+ no tocan el mod en absoluto.

## §4 — Fases y gates (dependencia de ABI, decisión del supervisor)

| Fase | Deliverable | Gate (verificar de primera mano) |
|---|---|---|
| **P0 — ABI actual, cero mod** | (1) MotionScript executor + harness de fixtures deterministas (ChannelSim con semántica latest-value + fase de poll sembrada); (2) **MLG water bucket** (detección de caída por delta-y + UN click de use con hold del slot del cubo + re-recogida del agua); (3) **critical-chain melee** (press-edges espaciados al cooldown del arma desde la tabla de datos + kite entre swings); (4) **descenso seguro** (guard de altura de caída acumulada + preferencia StaircaseDown/ControlledDrop≤3 sobre vertical, coordinado con task #7); (5) swim-out degradado (rumbo-a-tierra sobre el auto-jump cliente en agua — adición por ranking [DAG] #2, marcada DEGRADADA hasta P1) | Fixtures: (a) invariantes de canal — ≤1 seq-bump/tick y espaciado ≥2 ticks de pulsos, asertados bajo fase de poll adversaria; (b) MLG en fixture de caída sintética ⇒ use exactamente 1 vez dentro de la ventana + aborto honesto si el cubo no está en inventario; (c) melee ⇒ ningún par de edges a distancia < cooldown(arma) de la tabla; (d) descenso ⇒ el fixture de pozo NUNCA produce excavación vertical >3 sin escalera. En vivo: 1 MLG sobrevivido de caída ≥10 con cubo; sesión de combate nocturno con ≥80 % de swings a carga ≥0.9 (medido por telemetría) |
| **P1 — batch de mod, UN jar** | Los 4 ítems §3 (jump/sneak/sprint/place-at-feet + opcional jump-pulse) **encolados con los ítems ya pendientes del mod** (fan-v2, dead-man, hardness) en una sola recompilación + bump 3→4 + relaunch coordinado | ABI: el brain viejo REHÚSA attach al canal v4 (el guard mecánico dispara — verificado en vivo); `jump` comandado produce salto observable (delta-y en telemetría); sneak/sprint responden a comando; los tests brain-side de Recovery que dependían de jump (`voyager_recovery_test.cpp:97-431`, hoy verdes contra un campo muerto) pasan ahora contra ejecución REAL en vivo |
| **P2 — post-batch** | (1) **pillar-up vivo** (la primitive Recovery ya es closed-loop, solo estaba mod-gated); (2) **sneak-bridge** (Nether-ready: declarado + fixture, activación al entrar al Nether); (3) sprint-jump travel (gap ≤4); (4) head-hitter túnel 2-alto con retorno conocido | Fixtures por técnica (geometría sembrada en MockWorld) + en vivo: escapar un pozo de ≥10 bloques por pilar SIN tp externo (la pérdida de hoy, revertida); sneak-bridge cruza un gap de 8 en fixture sin caída; túnel 2-alto de 32 bloques con path de retorno asertado en el mapa local |
| **P3 — crecimiento por FR** | Parametrización N2 del catálogo: `bridge(dirección, longitud)`, `tower(altura)`, generalizaciones que surjan de pares de scripts con la misma forma | Cada entrada pasa el gate de admisión de rutinas de VISION.md + el Q-gate FR; el catálogo rechaza en compile-time exceder `kMaxScripts` |

Orden: P0 completo antes de pedir el batch P1 (el harness es prerequisito de todo
lo demás — sin fixtures no hay gate). P1 es UNA decisión de operador (ratificación
action-extension + relaunch). P2 depende de P1. P3 es continuo tras P2.

## §5 — Prioridad dentro de fase (el ranking [DAG], adoptado sin edulcorar)

Fase actual (piedra→hierro): 1. escape vertical de pozo (chokepoint de recursos
completo; mitad construida — BuildStair vivo, pillar mod-gated → P2#1);
2. escape de agua (la mayor pérdida acumulada del historial → degradado en P0,
robusto en P1); 3. descenso seguro (barato, previene crear la trampa de #1 →
P0); 4. supervivencia nocturna (cama ya funciona; SeenMap es plan aparte —
task #5); 5. timing de combate (→ P0); 6. sprint-travel (→ P2, necesita P1);
7. head-hitter (→ P2). Honestidad de fase: **bridging sobre lava/vacío tiene
valor CERO hoy** y se vuelve necesario en Nether (absoluto en End) — por eso
sneak-bridge es P2 "declarado + fixture", no antes. MLG vale hoy como seguro
anti-muerte-de-caída y como ejercicio canónico del mecanismo de gates; su
advancement (Caves & Cliffs) es de fase futura — no se infla.

## §6 — Muros honestos

- **El canal no da exactitud de game-tick desde el brain** ([ABI] §3): holds de
  duración mínima 1-2 ticks con jitter ±1; entrega de un seq individual NO
  garantizada si se sobreescribe en <50 ms. Todo script se diseña bajo esas
  reglas (§1.4); lo que las exceda va al patrón pulso-mod-side o no se hace.
- **MLG sin raycast al suelo:** la percepción actual no entrega distancia al
  suelo bajo los pies verificada; el trigger de use es por delta-y acumulado +
  hold de use en el tramo final (dispara al entrar en alcance), NO por
  proximidad medida. El implementador verifica primera-mano qué entrega
  `RawPerception.vision[55]` hacia abajo ANTES de fijar el predicado; si un ray
  útil existe, se usa; si no, NO se pide amendment de percepción por esto.
- **Cooldown-data es V2 hasta oráculo:** las filas wiki de la tabla de cooldowns
  quedan `source:"wiki"` hasta verificación en vivo (el gate P0-en-vivo la da).
- **El auto-jump/auto-sprint cliente no es del brain** ([ABI] §2): en P0 el
  swim-out y cualquier salto son cortesía de la heurística cliente
  (`PhyriagerClient.java:162,195`) — se declara degradado, nunca se reporta como
  capacidad comandada hasta P1.
- **Telemetría de muerte es cualitativa hoy** ([DAG] hueco 2): no hay kind de
  muerte propio; los gates en-vivo que cuentan muertes usan el read-back de
  stats (`ProgressReader`, ya shipped) — no un contador inventado.
- **La lista nominal de las 40 primitivas de Odyssey no está en el corpus**
  ([DAG] §C): el baseline comparativo cita solo conteo + categorías verificadas;
  el fetch de primera mano queda pendiente para el paper, no bloquea este plan.

## §7 — Riesgos (T1 — con el test de elevación a T2 respondido)

| Riesgo | Clase | Mitigación | ¿Eleva a T2? |
|---|---|---|---|
| Drift de ABI en P1 (brain/mod desincronizados) | corrección | El guard mecánico existente: magic + `kChannelVersion` rehúsan attach (VISION.md, verificado); bump 3→4 + relaunch coordinado; los bytes van a pad SIN mover offsets/sizeof | NO — no hay concurrencia nueva ni layout movido. **SI el batch exigiera mover offsets/sizeof: SÍ, elevar antes de codificar** |
| Sobreescritura de pulsos (seq perdido <50 ms) | corrección | Regla dura §1.4 (espaciado ≥2 ticks) + fixture adversario de fase de poll | NO — pérdida de un input de juego, no de datos |
| Script colgado (gate que nunca dispara) | robustez | Timeout obligatorio POR PASO (campo del POD, no opcional) + aborto honesto + prim_e a telemetría | NO |
| Preempción a mitad de coreografía deja estado de juego a medias (p.ej. bloque colocado, cubo usado) | pérdida in-game | El veto de supervivencia SIEMPRE gana (vivir > limpieza); cada script declara su paso de "soltar campos" en el aborto; la pérdida material es del dominio normal del agente y queda telemetriada | NO — pérdida de estado de JUEGO, recuperable; no data-loss del sistema |
| Relajar `onGround` del place (P1) coloca bloques indeseados | pérdida in-game | Gate solo cuando el salto es COMANDADO (`cmdJump`), el gate de MINING se conserva ([ABI] §4d); fixture + smoke en vivo | NO |
| Interacción sprint comandado vs heurística cliente (override/OR ambiguo) | corrección | Decisión pinned en STRATEGIES §S4 (OR con veto: el brain puede forzar Y vetar); test de ambos lados | NO |

Ningún riesgo abierto de clase crash/device-loss, concurrencia nueva, seguridad,
data-loss irreversible o dogma en juego ⇒ **Tier 1 se sostiene**. El único
trigger de elevación queda escrito (fila 1).

## §8 — Tabla de estado honesto

| Componente | Estado |
|---|---|
| MotionScript executor + PODs + integración arbitration | `designed` |
| Harness fixtures + ChannelSim | `designed` |
| Scripts P0 (MLG, melee, descenso, swim-out degradado) | `designed` |
| Tabla de cooldowns por arma | `designed` (patrón harvest existente; datos no recolectados) |
| Batch de mod P1 | `designed` (clasificación [ABI] hecha; ratificación de operador PENDIENTE) |
| Técnicas P2 (pillar vivo, sneak-bridge, sprint-jump, head-hitter) | `designed` (PillarUp closed-loop existe brain-side, mod-gated) |
| Crecimiento P3 (N2) | `designed` (mecanismo; cero entradas) |

---

## Apéndice A — [ABI] Inventario del canal de acción (resumen; auditoría de primera mano 2026-07-10)

Fuentes: `ShmChannels.hpp`, `Voyager.java`, `PhyriagerClient.java`,
`VoyagerBridge.java`, `phyriager_grifo.cpp`, `phyriager_brain.cpp`.

- **`RawCommand`** (`ShmChannels.hpp:295-340`, `sizeof==112` asertado en
  `:341-343`; decode real en `Voyager.applyCommand`, `Voyager.java:626-752`):
  campos APLICADOS = seq, attack@10, use@11, yaw/pitch@12/16, move_x/z@20/24,
  has_move@28, say@32, craft@96, inspect@98, craft_item@100, hold_slot@102,
  map_range@103, smelt_item@104, curate_item@106, drop_item@108, hold_item@110.
  Campos MUERTOS = `walk@8` y **`jump@9`** (0 lecturas en todo mod/src; el brain
  lo escribe en `Recovery.cpp:347-580`, `LocalNav.cpp:992`,
  `phyriager_brain.cpp:1011-1324` y los tests lo verifican
  `voyager_recovery_test.cpp:97-431` — todo muere en el mod; los únicos saltos
  reales son la heurística cliente `PhyriagerClient.java:162,195`).
- **Pad libre:** 4 bytes exactos — `_pad[3]@29-31` (`ShmChannels.hpp:304`) +
  `_pad_c0@99` (`:311`) — sneak/sprint/offhand/jump-pulse caben sin mover nada;
  guard previsto = bump `kChannelVersion` (`:354-365`) + relaunch.
- **Síntesis de inputs:** attack = hold + press-edge sintético
  (`KeyMapping.click`, `PhyriagerClient.java:63-65`; pulso de combate solo a
  cooldown ≥0.9, `:178-187`/`:216-225`); use = hold por defecto (`:128`) + pulso
  PLACE de EXACTAMENTE 1 client tick de-dupeado por seq (`:285-317`); gate de
  place = `p.onGround() && blockFace` (`:297`). Sneak/sprint/offhand comandados:
  INEXISTENTES.
- **Timing:** mod muestrea el SHM cada server tick (20 Hz,
  `Voyager.java:304,506`); grifo entrega solo seq nuevo
  (`phyriager_grifo.cpp:184-186`); brain a ~20 Hz
  (`phyriager_brain.cpp:1908`), escribe si `command_dirty` (`:1732,1756-1758`).
  Canal latest-value sin cola: holds con jitter ±1 tick; seqs sobreescribibles
  en <50 ms; pulsos de-dupeados por seq = exactamente-una-vez SI se entregan.
- **Clasificación de extensiones** (criterio VISION.md:20,31-33,39-47): honrar
  jump = Maintenance (~10 líneas, cero ABI); sneak/sprint/offhand =
  action-extension (~25-30 líneas c/u, FR ligero + ratificación + bump);
  place-at-feet-en-salto = Maintenance (~5-10 líneas, requiere jump primero).
- **Riesgo de diseño:** coreografía tick-exacta (pillar-jump) NO garantizable
  desde el brain; vía robusta = patrón PLACE (pulso por seq, micro-secuencia
  mod-side).

## Apéndice B — [DAG] Demanda de movimiento (resumen; auditoría de primera mano 2026-07-10)

Fuentes: `ADVANCEMENTS_DAG.md`, `PHYRIAGER_LOGBOOK.md`, `PHYRIAGER_HANDOFF.md`,
`state/lessons.jsonl`, `PAPER_NOTES.md`, `PHYRIAGER_LOCOMOTION_MASTER_PLAN.md`,
`docs/research/front_skill_libraries.json`, telemetría
`events_20260710_*.jsonl`.

- **Pérdidas históricas clave:** ahogamiento por cavar a agua no vista
  (`PHYRIAGER_HANDOFF.md:44`); muertes nocturnas HARD (`:38-42`); 76 % de
  comandos "Stuck—escaping" pre-B1 (`PHYRIAGER_LOCOMOTION_MASTER_PLAN.md:11-13`);
  livelock acuático 95 % de una corrida (16 909/17 739 comandos, LOGBOOK G-8/E-5);
  trampa L4 de agua irrecuperable sin tp (lessons.jsonl l.1); HOY 2026-07-10:
  pozo auto-cavado de 35 bloques = 2+ corridas perdidas (PAPER_NOTES §46-1/§5,
  eventos stuck ciclando a L4 en `events_20260710_110739/113516.jsonl`); 20
  bloques cavados SIN cerebro (falta dead-man); walk-in-place nocturno (fan
  gateado por luz vacía el set walkable, PAPER_NOTES §4).
- **Ranking fase actual:** 1 escape vertical (chokepoint hierro→diamante→Nether;
  BuildStair vivo, pillar MOD-GATED); 2 escape de agua (mayor pérdida
  acumulada); 3 descenso seguro; 4 noche (cama ya funciona; SeenMap aparte);
  5 timing de combate (press-edge ya diagnosticado, lesson 10); 6 sprint-travel
  (pérdida medida: 0 adv/28 min en desierto sin madera, tp de 1539 bloques);
  7 head-hitter.
- **Fases futuras:** Nether ⇒ bridging sobre lava NECESARIO (fortalezas, debris),
  strider, combate sube; End ⇒ bridging sobre vacío + sneak-edge ABSOLUTOS,
  MLG para Great View/Caves & Cliffs, pilar masivo Y318 (Star Trader).
- **Baseline comparativo:** Voyager = primitivas escritas a mano
  (mineBlock/craftItem/placeItem/exploreUntil; locomoción fina dentro de
  Mineflayer, nunca expuesta al LLM); Plan4MC = 3 categorías RL fijas; Odyssey =
  40 primitivas + 183 composicionales (lista nominal NO en el corpus — hueco
  declarado); hallazgo transversal: NINGÚN sistema expone acciones motoras
  crudas al LLM — la frontera primitiva/parametrizada la fijan los diseñadores
  en build-time, exactamente el patrón del toolkit §2 de Phyriager y de este
  catálogo.
