# SEENMAP_MASTER_PLAN — la memoria voxel persistente de lo ya visto

**Status:** `designed` (2026-07-10 — nada de esto está construido; toda fila de la
tabla §8 es `designed`). **Plan tier:** **Tier 1** (sustancial, multi-componente;
el test de elevación a Tier 2 se responde explícitamente en §7 — la persistencia
binaria se evaluó como riesgo de corrupción/pérdida y NO califica hoy porque el
contenido es regenerable y la carga es falla-limpia por-slot; los tres triggers
de elevación quedan escritos en §7).
**Companion:** [`SEENMAP_IMPLEMENTATION_STRATEGIES.md`](SEENMAP_IMPLEMENTATION_STRATEGIES.md).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).
**Provenance:** la auditoría de solo-lectura de primera mano de 2026-07-10 del
formato `localmap.v1`, sus consumidores, el fan, la persistencia existente y el
hambre de DeferredOre (**[AUDIT]**, apéndice A; anclas clave re-verificadas de
primera mano en esta sesión: `ShmChannels.hpp:474-520`,
`phyriager_brain.cpp:176-190,395,428-429,649,688,750,1203`, `RouteGraph.hpp:39-53`,
`LandmarkWiring.hpp:1-27`), más las decisiones de diseño de la supervisora de la
misma sesión (memoria-de-lo-visto con staleness honesta, pool D-4 con LRU,
persistencia fría binaria, consumidores por fase, no-goals). Este plan DETALLA
esas decisiones; no las re-litiga.

## §0 — Objetivo y por qué

Hoy la percepción rica del agente es 100 % transiente: el cubo localmap — hasta
117,649 celdas percibidas por snapshot — se descarta íntegro en cada fill
([AUDIT] §6.2: `Voyager.java:1039-1042` limpia todo el cubo; el brain no
persiste de él nada salvo hazards LAVA, `LandmarkWiring.hpp:123-140`).
Consecuencias medidas ([AUDIT] §6): DeferredOre hambreado estructuralmente (el
único camino a la memoria es el fan de 55 rays en el cono de mirada, id fino
solo ≤24 bloques, y solo si supera el tier ya poseído — 17 landmarks de 256 y
9 edges de 1024 tras todas las corridas acumuladas), exploración ciega por
abanico de 8 rumbos, y el freeze nocturno histórico donde el set walkable vivo
degenera y el A* devuelve rutas len-1 (walk-in-place, `PAPER_NOTES` §4 vía el
[DAG] del plan de movimiento).

Este plan crea el **SeenMap**: la memoria voxel persistente de TODO lo que el
agente jamás vio por sus canales gated — como un jugador humano recuerda el
terreno que ya recorrió. Cada snapshot consistente del localmap se funde en
frío (~1 Hz configurable) en un pool fijo de chunks; los hits del fan añaden el
id fino que el localmap no puede dar ([AUDIT] §3: `block_id` u16 a ≤24 bloques
— el camino más rico existe y se usa). La memoria sobrevive restarts del brain
(persistencia fría binaria en `state/`; el juego nunca se reinicia —
VISION.md). Cero cambios al mod, cero cambios al A*.

## §1 — Contrato de diseño (el mecanismo)

1. **Dos fuentes, ambas ya gated — información añadida = 0.** (a) El cubo
   localmap leído con `try_read_consistent` (seqlock, [AUDIT] §1): solo el
   sub-cubo activo `[kRMax−R, kRMax+R]³` se barre en el merge. (b) El fan
   `RawPerception.vision[55]`: hit con `block_id` fino a ≤`VIS_DISCERN_DIST=24`
   ([AUDIT] §3) upserta el id fino por el mismo patrón honesto de
   reconstrucción de coordenada que ya usa `LandmarkWiring` (la inversa exacta
   del `castVision` del mod). Nada más escribe celdas.
2. **Regla de merge honesta — la celda viva SIEMPRE pisa a la memoria; la
   oclusión NUNCA borra.** Una celda VISTA en el snapshot vivo (`cell != 0`)
   sobreescribe incondicionalmente la memoria (verificación-al-revisitar: si el
   mundo cambió, re-verlo corrige el recuerdo). Una celda UNKNOWN del snapshot
   vivo NO toca la memoria: UNKNOWN significa "no vista ESTE snapshot"
   (oclusión / fuera del LoS-cull), no "ausente". Un hueco jamás visto es
   UNKNOWN en el SeenMap para siempre — **cero inferencia, cero interpolación
   de huecos** (constitución: memoria ≠ X-ray).
3. **Staleness honesta por celda.** Cada celda lleva `last_seen` (game_tick
   truncado a u32). Los consumidores declaran su horizonte de staleness
   (`kStaleHorizonTicks`, default 3 días MC — S5); una celda más vieja que el
   horizonte no entra a la unión de nav. La luz almacenada es la ÚLTIMA
   observada — envejece igual y se declara (§6).
4. **Estructura D-4/D-2: pool fijo de chunks + LRU.** Chunk = columna
   16×16×384 (y ∈ [−64, 320), el rango del overworld); celda POD de 8 B
   exactos (§4); pool `kMaxChunks = 256` preasignado íntegro en `start()`
   (zero-alloc steady state, D-2); índice open-addressing de capacidad fija;
   al llenarse el pool, evicción LRU por chunk con escritura-en-evicción del
   chunk sucio (cold path). Todo techo es un `kMax*` explícito (D-4);
   excederlo es rechazo ruidoso, jamás crecimiento silencioso.
5. **Persistencia fría binaria versionada — el archivo es un espejo por-slots,
   no un dump.** `state/seenmap_<world_key>.v1.bin`: filename world-keyed y
   versionado (patrón `routes_<world>.v<N>.json`, `RouteGraph.hpp:39-40`
   verificado) + header con magic/version/schema-hash y refuse-foreign-version
   (D-16; el mismo gate mecánico de los canales SHM — VISION.md). Escritura
   incremental por chunk sucio (cada ~5 min + en evicción + al cierre), CRC
   por slot, carga tolerante a archivo AUSENTE y **falla-limpia por-slot** en
   corrupto (un slot roto se descarta ruidosamente; el resto sobrevive). El
   patrón textual existente NO alcanza este volumen ([AUDIT] §5: routes gasta
   ~134 B/edge en JSON; a 98k celdas/chunk el texto no da los MiB del §4) —
   por eso binario, justificado, no por gusto.
6. **Consumo por síntesis — cero cambios al A*.** Todos los consumidores del
   localmap toman `const LocalMapPayload&` o `*` nullable ([AUDIT] §2). El
   SeenMap se consume sintetizando un `LocalMapPayload` (vivo + memoria
   no-stale rellenando solo los UNKNOWN del vivo) y pasándolo por las firmas
   congeladas existentes. `LocalNav` (hot path) no se toca; las firmas
   `local_nav`/`local_nav_escape`/`local_nav_micro` no cambian.
7. **Cero mod.** El SeenMap es un consumidor puro de canales ya entregados; la
   constitución (la interfaz del mod) queda intacta. Ningún ítem de este plan
   entra al batch de mod de ningún otro plan.

## §2 — No-goals y rechazos con razón

- **Predicción / inferencia de celdas no vistas:** PROHIBIDO por la
  constitución (cheat = ensanchar el canal de información, VISION.md). Ni
  worldgen-priors por celda, ni interpolación de huecos, ni "probablemente hay
  piedra detrás". Un hueco es UNKNOWN.
- **SLAM / pose-estimation:** innecesario — la pose es del grifo, exacta
  (`origin_x/y/z` + posición del agente viajan seqlock-consistentes,
  [AUDIT] §1). No hay problema de localización que resolver.
- **Mapa compartido multi-agente:** fuera; un solo agente.
- **Compresión sofisticada v0:** ni RLE, ni octrees, ni paletas. POD plano de
  8 B (§4); la compresión es un FR futuro si el presupuesto medido lo exige.
- **Volcar el SeenMap crudo al digest del LLM:** jamás — los tiers LLM
  consumen resúmenes (frontera, avistamientos, coberturas), nunca los MiB.
- **Bandas Y de Nether/End:** el chunk v0 es el rango overworld [−64, 320);
  las otras dimensiones entran por FR cuando el DAG las alcance.

## §3 — Cumplimiento de la frontera (VISION.md)

Criterio primero: **cheat = ensanchar el canal de información, nada más.** El
SeenMap añade información nueva = 0: cada celda que contiene fue ENTREGADA por
un canal gated (LoS-cull del localmap, `seen()` raycast — [AUDIT] §3; o el fan
FOV) en algún tick pasado, y lleva el sello de CUÁNDO. Recordar lo visto es
cómputo sobre la interfaz, exactamente la categoría que VISION.md declara
libre ("from that interface outward, the brain may compute anything"): un
humano recuerda el terreno que recorrió de día y navega de noche por memoria.
La honestidad se sostiene por tres reglas mecánicas, no por juicio: (1) solo
escriben celdas los dos ingest de §1.1; (2) lo vivo visto pisa a la memoria
siempre (§1.2); (3) la staleness viaja con el dato y el consumidor la declara
(§1.3). Percepción: sin amendments — este plan no pide NINGÚN campo nuevo.
Actuación: no emite acciones; es memoria.

## §4 — Presupuesto de memoria (la elección numérica)

**Celda de 8 B exactos, sin padding** ([AUDIT] §4):
`cat u16` (2 — cabe el `block_id` FINO u16 del fan, `ShmChannels.hpp:207-215`
vía [AUDIT]) + `flags u8` (1 — walkable / fine-id / reservados) + `light u8`
(1) + `last_seen u32` (4, en offset 4). El u16 de cat es **lo único que
des-hambrea DeferredOre**: el cat de 7 bits del localmap no distingue ids
(`LandmarkWiring.hpp:10-12` verificado — "The localmap CANNOT distinguish fine
ids"). La variante de 4 B (cat u8 coarse) se RECHAZA porque re-hambrea P2; la
de 2 B se RECHAZA porque pierde `last_seen` (la staleness honesta es contrato,
§1.3). Chunk = 98,304 celdas × 8 B = **768 KiB**.

| kMaxChunks | RAM celdas | Cobertura equivalente contigua |
|---|---|---|
| 128 | 96 MiB | ~181×181 bloques |
| **256 (default)** | **192 MiB** | **256×256 bloques** |
| 512 | 384 MiB | ~362×362 bloques |

**Default = 256 (192 MiB), justificación:** (a) el corredor de la pérdida
medida de exploración (tp de 1539 bloques, [DAG] del plan de movimiento) cruza
~97 columnas-chunk — 256 retiene varios corredores completos más la base;
(b) un snapshot con R=12 toca ≤4 columnas-chunk — el working set vivo es ~2 %
del pool, el resto es historia; (c) preasignado UNA vez en `start()`, cero
alloc después (D-2) — el costo es RSS plano, no churn; (d) es un `constexpr`
D-4: cambiarlo es una edición explícita con este párrafo como justificación a
actualizar. El gate P0 MIDE el RSS real (D-11) — 192 MiB es diseño hasta
entonces. **Disco:** el archivo crece 768 KiB por chunk jamás visto hasta
`kFileSlots = 1024` (~768 MiB techo); al techo, chunks nuevos viven solo en
RAM con diagnóstico ruidoso (patrón reject-loud de RouteGraph — nunca evicción
silenciosa de disco).

## §5 — Fases y gates (decisión de la supervisora; consumidores por fase)

| Fase | Deliverable | Gate (verificar de primera mano) |
|---|---|---|
| **P0 — el store** | (1) `SeenMap` core: pool + índice + LRU + merge localmap (~1 Hz configurable, enganchado al bloque populate existente `phyriager_brain.cpp:688` verificado) + ingest fan; (2) persistencia binaria por-slots (load al arranque, save fría ~5 min + evicción + cierre); (3) harness de fixtures deterministas + generador Python de fixtures desde ASCII-art (tooling opcional — mandato políglota); (4) medición de presupuesto | Fixtures: (a) merge honesto — celda viva vista pisa memoria; UNKNOWN vivo NO borra; hueco jamás visto queda UNKNOWN (test negativo: ninguna celda del SeenMap sin ingest previo); (b) LRU — orden de evicción asertado, evicción-escribe-sucio; (c) roundtrip persistencia — save→load bit-idéntico; slot corrompido a mano ⇒ ese slot se descarta ruidosamente y el resto carga; versión foránea ⇒ refuse; archivo ausente ⇒ store vacío sin error; (d) RSS medido ≈ pool + techos, y CERO allocs en steady state (contadores, no confianza) |
| **P1 — nav-fallback + frontera** | (1) **NAV-FALLBACK:** cuando el set walkable VIVO degenera (ruta len-1 con goal pendiente), síntesis `union(vivo, memoria-no-stale)` en un `LocalMapPayload` estático y re-corrida de las firmas congeladas; preferencia por lo visto fresco = **dos pasadas lexicográficas** (vivo-primero; unión solo si vivo degenera — v0 del "costo extra por celda-de-memoria", §6 explica por qué no hay costo finito sin tocar el A* congelado); (2) **EXPLORACIÓN POR FRONTERA** seen/unseen: target = celda walkable vista adyacente a lo jamás visto, reemplaza el abanico ciego de 8 rumbos de ExploreDrive cuando la cobertura del SeenMap supera umbral | Fixture del freeze: cubo vivo con walkable colapsado (len-1) + SeenMap sembrado con el terreno ⇒ la unión encuentra ruta len>1 hacia el goal; fixture de staleness: la celda stale NO entra a la unión; fixture de frontera: el target es una celda vista-walkable frontera, jamás una UNKNOWN. En vivo: una noche completa sin walk-in-place (telemetría: cero ciclos stuck len-1 nocturnos con goal activo); la exploración por frontera reduce re-visita (cobertura nueva/minuto vs abanico ciego, medida) |
| **P2 — des-hambreado de ore** | (1) Avistamientos de mena persisten en el SeenMap (coarse ORE en todo el cubo; species fina donde el fan discierne ≤24) con resumen por-chunk consultado por el digest/recall — el filtro de tier se aplica AL CONSULTAR, no al almacenar (revierte el hambre estructural de `classify`, [AUDIT] §6.1); (2) integración ore-priors: dig-target por banda Y del prior (tabla D-13 con `source`) donde la memoria no contradiga | Fixture: celda ORE a >24 bloques en el cubo localmap ⇒ persiste ⇒ recall la devuelve como goal aunque el fan nunca la discirniera ⇒ nav la persigue. En vivo: **un avistamiento de mena a >24 bloques recuperado y perseguido** (telemetría: goal originado en SeenMap, llegada verificada) — el caso hoy imposible ([AUDIT] §6.1: una vez con pico de hierro, el hierro ya no se registra nunca) |

Orden: P0 completo (fixtures verdes + presupuesto medido) antes de cablear P1;
P1 antes de P2 (el recall de ore usa la misma síntesis/consulta). El cableado
en `phyriager_brain.cpp` lo hace la supervisora (convención B1: los módulos no
editan el glue).

## §6 — Muros honestos

- **El costo finito por celda-de-memoria NO es implementable sin tocar el
  A*.** El [AUDIT] fija que `LocalNav` es hot path NO-tocar con firmas
  congeladas, y el `LocalMapPayload` no tiene canal de proveniencia por celda.
  La preferencia por lo fresco se implementa v0 como preferencia LEXICOGRÁFICA
  (vivo-primero, unión-si-degenera) — más fuerte que un costo finito en el
  caso común, distinta en el caso mixto. Si la evidencia medida muestra rutas
  oscilando por fantasmas de memoria, el sesgo finito entra por FR con seam
  explícito en `build_graph` — trigger escrito en §7 fila 3.
- **`last_seen` es u32 truncado de game_tick:** horizonte ~6.8 años de juego a
  20 Hz; sin manejo de wraparound v0 (declarado, no silencioso).
- **La luz recordada es la última observada:** una celda vista de día recuerda
  su luz diurna; los consumidores de luz (p.ej. `find_light_frontier`) deben
  tratar la luz de memoria como stale-por-defecto. V0: la síntesis de nav
  copia la luz de memoria tal cual y lo declara; ningún consumidor de luz
  nuevo se construye sobre memoria.
- **El freeze nocturno citado es HISTÓRICO (pre-FR-HONESTVISION):** hoy el
  localmap llena celdas sin gate de luz ([AUDIT] §3), así que el reproductor
  en vivo puede no existir ya en su forma original. El fixture P1 es sintético
  y cubre la CLASE general (degeneración del walkable vivo por oclusión /
  encierro / R chico), no solo la noche; el criterio en vivo se re-verifica
  contra el juego real, no contra el recuerdo del bug.
- **La síntesis solo consulta chunks residentes en pool:** el fault-in de
  disco es cold path del ingest (al cruzar frontera de chunk), nunca del
  camino de nav. Un chunk en disco pero no en pool es invisible para la nav de
  ese tick — declarado; el pool de 256 hace el caso raro (§4b).
- **El fan no trae luz por-ray:** el upsert de fan actualiza cat/last_seen,
  nunca light — la luz solo viene del cubo localmap.
- **Techos de disco:** al llenarse `kFileSlots`, la memoria nueva deja de
  persistir (ruidoso); sobrevive en RAM hasta evicción. El agente puede
  RE-OLVIDAR terreno viejo bajo presión de pool+disco — es el precio del D-4 y
  queda telemetriado, no oculto.

## §7 — Riesgos (T1 — con el test de elevación a T2 respondido)

| Riesgo | Clase | Mitigación | ¿Eleva a T2? |
|---|---|---|---|
| Corrupción del archivo binario (crash a media escritura, torn write) | pérdida de datos | Escritura por-slot + CRC por slot + directorio actualizado tras el dato; carga falla-limpia POR SLOT (descarta el roto, ruidoso) + refuse-foreign-version (D-16); el contenido es CACHE DE PERCEPCIÓN REGENERABLE — perderlo cuesta re-exploración, nunca estado irrecuperable (lessons/routes/landmarks viven en sus propios stores, intocados) | **NO hoy.** Triggers escritos: (1) si el SeenMap se vuelve dueño AUTORITATIVO de estado no-regenerable (p.ej. landmarks migran exclusivamente a él); (2) si la persistencia gana un hilo propio (concurrencia nueva); (3) si el formato gana un paso de compactación/rewrite que destruya el estado previo sin copia. Cualquiera ⇒ elevar a T2 + RISK_REGISTER antes de código |
| Hitch del loop por I/O de evicción (768 KiB write en el hilo del brain) | rendimiento | Evicción-escritura solo en el cold block (~1 Hz); escrituras por pasada acotadas (`kMaxChunkWritesPerSave`, round-robin del resto); MEDIDO en el gate P0 (peor-caso del tick con evicción) | NO |
| Rutas por fantasmas de memoria (terreno cambió, memoria no-stale miente) | corrección in-game | Horizonte de staleness + la regla §1.2 (al acercarse, lo vivo pisa y el recovery re-rutea — el lazo existente); telemetría de fallbacks activados | NO. Si la evidencia exige costo finito por celda: FR con seam en `build_graph` (no elevación de tier — es corrección de sesgo, no riesgo nuevo) |
| RSS de 192 MiB inaceptable en el host | rendimiento | Es un `constexpr` D-4 con tabla §4; gate P0 lo mide; bajar a 128 es una edición de una línea + re-medición | NO |
| Colisión/llenado del índice de chunks | robustez | Capacidad fija 2× pool, open addressing; lleno ⇒ reject-loud (patrón RouteGraph), jamás sobrescritura silenciosa | NO |
| Wraparound de `last_seen` u32 | corrección | Horizonte 6.8 años declarado (§6); fuera de alcance operacional real | NO |

Ningún riesgo abierto de clase crash/device-loss, concurrencia nueva,
seguridad, data-loss irreversible o dogma en juego ⇒ **Tier 1 se sostiene**;
los tres triggers de elevación quedan escritos (fila 1).

## §8 — Tabla de estado honesto

| Componente | Estado |
|---|---|
| SeenMap core (pool + índice + LRU + merge + ingest fan) | `designed` |
| Persistencia binaria por-slots + load/save/evict | `designed` |
| Harness fixtures + generador Python ASCII-art | `designed` |
| Nav-fallback por síntesis (P1) | `designed` |
| Exploración por frontera seen/unseen (P1) | `designed` |
| Des-hambreado ore + resumen por-chunk (P2) | `designed` |
| Tabla ore-priors por banda Y | `designed` (patrón harvest existente; datos no recolectados) |

---

## Apéndice A — [AUDIT] La auditoría de solo-lectura (resumen; primera mano 2026-07-10)

Fuentes: `ShmChannels.hpp`, `Voyager.java`, `phyriager_grifo.cpp`,
`phyriager_brain.cpp`, `LocalNav.{hpp,cpp}`, `LandmarkWiring.hpp`,
`ObtainExecutor.{hpp,cpp}`, `LandmarkMemory.hpp`, `RouteGraph.{hpp,cpp}`,
`state/` real. Anclas clave re-verificadas en la sesión de este plan.

- **Formato `localmap.v1`** (SHM `phyriager.localmap.v1`, ABI v2):
  `kRMax=24`, `kSide=49`, `kCells=117,649` (`ShmChannels.hpp:475-477`);
  `kRDefault=12` (:480). Celda 1 B: `0=UNKNOWN`; si no, cat 7 bits
  (`kCatMask=0x7F`) | `kWalkable=0x80` (:471-479). Cats block::* AIR..STONE
  (:29-41). Cubo paralelo `light[kCells]` u8 0..15, v2 FR-HONESTVISION
  (:508-510, :520). Payload `LocalMapPayload` (:502-511): origin i32×3,
  eye f32×2, `active_r` u32 (0=pausado), `game_tick` u64, cell[], light[] —
  **235,336 B ≈ 230 KiB**; indexación `((ly*kSide+lz)*kSide+lx)`, agente en
  (24,24,24). Header 16 B con seqlock (:488-493); TODO el dato per-snapshot en
  el payload (racional anti-tearing :483-487). Lectura consistente =
  `ipc::ShmRegion::try_read_consistent` (`ShmRegion.hpp:205-220`, 3 intentos).
  El brain pide R fijo=12 (`phyriager_brain.cpp:1757`); cadencia del mod con
  R>8 = cada 8 ticks = **2.5 Hz** (`Voyager.java:200,521-526`).
- **Consumidores brain-side:** todos toman `const LocalMapPayload&` o `*`
  nullable — **el seam natural es sintetizar un payload y pasarlo por las
  firmas existentes, cero cambios al A***. LocalNav hot path (`build_graph`
  `LocalNav.cpp:198-406`, BSS estático, 8192 nodos), firmas congeladas
  (`LocalNav.hpp:66,90,106`); `lmwire::agent_enclosed`
  (`LandmarkWiring.hpp:192-210`); ObtainExecutor acepta `lm` NULO
  (`ObtainExecutor.hpp:130-136`) — donde hoy pasa null, memoria puede
  sustituir. Glue: buffer estático `lm_snapshot` (`phyriager_brain.cpp:395`);
  **enganche de ingesta = el bloque `loop_n % kLmPopulateEvery == 0`**
  (:688-691, ~2 Hz, ya lee el snapshot) sin tocar el tick de nav (:1202-1213,
  20 Hz); enganche de fallback = cada sitio
  `(localmap_open && try_read_consistent) ? &lm_snapshot : nullptr`.
- **Cómo se llena:** único escritor = `fillAndPublishLocalMap`
  (`Voyager.java:1028-1089`); walkable = pasable + head-room + piso sturdy
  (:1056-1067); aire plano queda UNKNOWN (:1070); **gate de honestidad =
  `seen()` LoS raycast** (:1072-1076, :1108-1124). Gate de luz: NO existe ya
  (FR-HONESTVISION, :1096-1101); `LUMA_MIN=4` solo para entidades. **El fan es
  canal DISTINTO** (no escribe el localmap): `castVision` → `vision[55]`,
  11×5, ±55°H×±35°V, `RAY_MAX=96`; cat grueso siempre; **id fino u16 solo
  ≤`VIS_DISCERN_DIST=24`** (`Voyager.java:128,1005-1008`); ~5 Hz.
- **Presupuesto:** celda localmap 2 B/voxel (dos arrays de 117,649 B). Celda
  SeenMap 8 B propuesta y tabla 128/256/512 chunks → 96/192/384 MiB (§4). El
  u16 de cat des-hambrea DeferredOre (`LandmarkWiring.hpp:10-12`).
- **Persistencia existente:** `PHYRIAGER_STATE_DIR` default `G:/Phyriager/state`
  (`phyriager_brain.cpp:182-183`); world_key = componente final de
  `PHYRIAGER_WORLD_DIR` (:176-190); filename `routes_<world>.v<N>.json`
  (`RouteGraph.hpp:39-40`); JSON hand-rolled versionado, refuse-foreign,
  tolerante-a-ausente/falla-limpio-en-corrupto (:41-48); cold-write
  `kLmSaveEvery=1200` ≈ 60 s (:429, :750-753) + shutdown (:1937-1940). Los 3
  stores son TEXTO (~134 B/edge) — no escala a los MiB del SeenMap; el
  precedente transplantable es la cadencia fría + el versionado, no el
  encoding. Anomalía registrada: `landmarks.json` vive en `brain/data/` con
  `"_world":"default"`, no world-keyed (:371-372).
- **Por qué DeferredOre está hambreado (estructural):** (1) solo nace del fan
  (id fino ≤24, cono de mirada) y solo si `need > best_tier`
  (`LandmarkWiring.hpp:83`) — con pico de hierro, el hierro no se registra
  nunca más; (2) el cubo rico se descarta íntegro cada fill; (3) populate
  ~2 Hz; (4) estado real medido: 17/256 landmarks, 9/1024 edges. Intención
  confirmada: `PAPER_NOTES.md:82` ("terrain seen by day (SeenMap,
  T1-planned)") y :119 (el light-gate se secuencia DESPUÉS del SeenMap);
  `MOVEMENT_CATALOG_IMPLEMENTATION_STRATEGIES.md:233` lo marca plan propio.
