# SEENMAP_IMPLEMENTATION_STRATEGIES — sitios de edición + validación por estrategia

**Status:** `designed`. **Tier:** 1 (ver el header del
[`MASTER_PLAN`](SEENMAP_MASTER_PLAN.md) para la clasificación y los tres
triggers de elevación a T2).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).

**Disciplina de anclaje (mandato de referencia verificable, FDP):** los sitios
citados abajo provienen de la auditoría **[AUDIT]** (apéndice A del
MASTER_PLAN, primera mano 2026-07-10); las anclas load-bearing se re-verificaron
en esta sesión (`ShmChannels.hpp:474-520`,
`phyriager_brain.cpp:176-190,395,428-429,649,688,750,1203`,
`RouteGraph.hpp:39-53`, `LandmarkWiring.hpp:1-27`). Números de línea de
archivos no re-leídos se citan "vía [AUDIT]"; el implementador re-verifica la
línea exacta al editar. Cero referencias fabricadas.

---

## S1 — SeenMap core (`brain/{include/voyager/SeenMap.hpp, src/SeenMap.cpp}` NUEVOS) — P0

**PODs (D-4/D-8; estilo de los PODs voyager existentes):**

```cpp
namespace seenmap {
inline constexpr int  kChunkSide   = 16;
inline constexpr int  kWorldYMin   = -64, kWorldYSpan = 384;   // overworld [−64, 320); Nether/End = FR futuro
inline constexpr std::size_t kChunkCells = 16 * 16 * 384;      // 98,304
inline constexpr std::size_t kMaxChunks  = 256;                // §4 MASTER_PLAN: 192 MiB, justificado
inline constexpr std::size_t kHashSlots  = 512;                // 2× pool, open addressing, potencia de 2

struct SeenCell {                       // 8 B exactos, sin padding (§4 MASTER_PLAN)
    std::uint16_t cat;                  // block::* coarse (0..10) O block_id fino u16 (flag kFineId)
    std::uint8_t  flags;                // bit0 kWalkable, bit1 kFineId, bit2.. reservados
    std::uint8_t  light;                // última luz observada 0..15 (solo del cubo localmap)
    std::uint32_t last_seen;            // low-32 de game_tick, clampeado a ≥1; 0 == JAMÁS VISTA
};
static_assert(sizeof(SeenCell) == 8);
static_assert(std::is_trivially_copyable_v<SeenCell>);

struct SeenChunk {
    std::int32_t  cx, cz;               // coord de chunk = floor(world/16)
    std::uint32_t last_touch;           // LRU (tick de brain)
    std::uint32_t max_last_seen;        // para el orden de carga al arranque
    std::uint8_t  dirty;                // pendiente de persistir
    OreSummary    ore;                  // S7 (POD fijo, K=8 entradas)
    SeenCell      cell[kChunkCells];    // índice: ((y - kWorldYMin)*16 + (z&15))*16 + (x&15)
};
} // namespace seenmap
```

- **Marcador de vista:** `last_seen == 0` = jamás vista (el ingest clampa el
  tick a ≥1). Resuelve la ambigüedad AIR=0/UNKNOWN=0 del localmap sin gastar
  un bit: en el SeenMap una celda de aire VISTA (walkable) tiene
  `last_seen != 0`.
- **Pool + índice:** `std::array<SeenChunk, kMaxChunks>` como miembro de un
  objeto con storage estático (BSS, patrón `lm_snapshot`/LocalNav BSS vía
  [AUDIT]) — preasignado en `start()`, cero alloc después (D-2). Índice open
  addressing `(cx,cz)→pool_idx` de `kHashSlots` fijos; lleno ⇒ reject-loud
  (patrón RouteGraph, `RouteGraph.hpp:33-37` verificado — jamás sobrescritura
  silenciosa).
- **API (todo `noexcept`, D-7):** `start(state_dir, world_key)` (preasigna +
  load S2); `touch(cx,cz) → SeenChunk*` (pool hit | fault-in de disco S2 |
  fresh; puede evict-write — SOLO llamable en cold paths);
  `peek(cx,cz) → const SeenChunk*` (solo pool, sin I/O — el único lookup
  permitido en caminos de nav); `ingest_localmap(const LocalMapPayload&,
  now)`; `ingest_fan(const RawPerception&, now)`; `save_dirty(budget)`;
  `shutdown()`.
- **LRU:** `last_touch` por chunk; al insertar con pool lleno, evicciona el
  mínimo; si `dirty`, se escribe a su slot ANTES de reciclar (cold path, §7
  fila 2 del MASTER_PLAN — el hitch se mide, no se asume).
- **Telemetría (kinds existentes):** eventos fríos de evicción / fault-in /
  reject-loud por el EventLog existente; sin kind nuevo salvo necesidad
  demostrada.
- **Tamaño estimado:** hpp ~300 líneas; cpp ~280 (target, no medición).

## S2 — Persistencia binaria por-slots (`SeenMap.cpp`, sección fría) — P0

**Archivo:** `state/seenmap_<world_key>.v1.bin` — `state_dir` y `world_key`
llegan del glue (ya computados en `phyriager_brain.cpp:176-190`, verificado);
filename versionado = patrón `routes_<world>.v<N>.json` (`RouteGraph.hpp:39-40`).

**Formato (fixed-slot, escritura incremental — el rewrite-total de 192 MiB se
RECHAZA como cadencia):**

- **Header (región de 64 KiB reservada):** `magic 'PHSM' u32` + `version u32`
  + `schema_hash u32` (FNV compile-time sobre
  `{sizeof(SeenCell), kChunkCells, kWorldYMin, kWorldYSpan, kFileSlots}`) +
  `world[64]` + directorio de `kFileSlots = 1024` entradas
  `{cx i32, cz i32, max_last_seen u32, crc32 u32, used u8}`. Mismatch de
  magic/version/schema ⇒ **refuse íntegro, ruidoso** (D-16, el gate mecánico
  de los canales SHM — VISION.md).
- **Slots:** fijos de 768 KiB a continuación; el archivo CRECE por append de
  slot (768 KiB por chunk jamás visto), techo `kFileSlots` ⇒ reject-loud y el
  chunk queda RAM-only (§6 MASTER_PLAN).
- **Protocolo de escritura por chunk (torn-write acotado por-slot):**
  (1) write del slot de datos (seek + 768 KiB) + flush; (2) write de la
  entrada de directorio con el CRC nuevo (≤20 B) + flush. Un crash entre (1)
  y (2) deja CRC viejo ≠ datos nuevos ⇒ ese slot se descarta al load
  (ruidoso); el resto del archivo sobrevive. Sin rename global, sin
  compactación (trigger T2 §7 si alguna vez se propone).
- **Load (`start()`):** valida header; ordena entradas `used` por
  `max_last_seen` descendente; carga las primeras `kMaxChunks` al pool
  verificando CRC (slot roto ⇒ descartado ruidoso, entrada liberada); el
  resto queda en disco para fault-in. Archivo AUSENTE ⇒ store vacío, sin
  error (patrón RouteGraph/Lessons verificado).
- **Fault-in (`touch` en cold path):** chunk no-en-pool pero en directorio ⇒
  read 768 KiB + CRC; frecuencia acotada por cruces de frontera de chunk
  (≥16 bloques entre eventos).
- **Cadencias:** `save_dirty` cada `kSeenSaveEvery = 6000` loops ≈ 5 min
  (mismo mecanismo del cold block que `kLmSaveEvery=1200`,
  `phyriager_brain.cpp:429,750` verificado) con presupuesto
  `kMaxChunkWritesPerSave = 32` por pasada (≈24 MiB peor caso, round-robin
  del resto); + evict-write; + `shutdown()` (patrón :1937-1940 vía [AUDIT]).
- **Tamaño estimado:** ~300 líneas frías.

## S3 — Ingesta (localmap + fan) + wiring del glue — P0

- **`ingest_localmap`:** recorre SOLO el sub-cubo activo
  `[kRMax−active_r, kRMax+active_r]³` del payload ([AUDIT] §3; `active_r==0`
  = pausado ⇒ no-op). Por celda viva `cell != 0`: mundo =
  `origin + (lx,ly,lz)`; `touch` del chunk (cold path — este ingest ES el
  cold block); upsert: `cat = cat_coarse(7 bits)` **salvo** que la celda ya
  tenga `kFineId` y el coarse coincida en categoría (el id fino no se degrada
  por una re-vista coarse — pero si la categoría CAMBIÓ, lo vivo pisa TODO,
  regla §1.2); `flags.kWalkable` del bit alto; `light` del cubo paralelo;
  `last_seen = max(1, (u32)game_tick)`. **Celda viva UNKNOWN ⇒ NO tocar la
  memoria** (oclusión ≠ ausencia — la regla de honestidad central, asertada
  en S4a).
- **`ingest_fan`:** por ray con hit del `vision[55]`: coordenada mundo por la
  inversa de `castVision` — REUTILIZAR el helper de reconstrucción existente
  de `LandmarkWiring` (D-16, un solo dueño de esa inversa; el implementador
  ubica el símbolo exacto y lo factoriza si es privado); a
  `dist ≤ VIS_DISCERN_DIST=24` ⇒ `cat = block_id fino` + `kFineId`; más lejos
  ⇒ coarse; `last_seen` siempre; `light` NUNCA (el fan no trae luz por-ray —
  muro §6 del MASTER_PLAN).
- **Wiring (lo hace la supervisora — convención B1, los módulos no editan
  `phyriager_brain.cpp`):** dentro del bloque
  `loop_n % kLmPopulateEvery == 0` (:688-691 verificado, ~2 Hz, ya tiene
  `lm_snap` leído consistente), con divisor propio
  `kSeenIngestEvery = 20` loops ≈ **1 Hz default, configurable** (decisión de
  la supervisora); `ingest_fan` en la misma cadencia sobre la percepción del
  loop. El tick de nav (:1202-1213, 20 Hz) NO se toca.
- **Tamaño estimado:** ~200 líneas.

## S4 — Harness de fixtures + generador Python (`brain/tests/voyager_seenmap_test.cpp` + `tools/seenmap_fixtures/gen_fixtures.py` NUEVOS) — P0

- Mismo estilo que los tests voyager existentes (fixtures deterministas =
  payloads `LocalMapPayload` sintéticos + aserciones sobre el estado del
  store y los archivos producidos en un `state_dir` temporal).
- **(a) Merge honesto:** vivo-visto pisa memoria (celda cambia de SOLID a AIR
  al re-verla ⇒ memoria = AIR); UNKNOWN vivo no borra (celda vista antes +
  UNKNOWN ahora ⇒ memoria intacta con su `last_seen` viejo); test NEGATIVO:
  tras N ingests, toda celda con `last_seen != 0` es trazable a una celda
  entregada por un fixture — cero celdas inventadas, cero interpolación.
- **(b) LRU + evicción:** orden de evicción asertado por `last_touch`
  sembrado; evict de chunk dirty produce el slot en disco ANTES del reciclo.
- **(c) Persistencia:** roundtrip save→load bit-idéntico; slot corrompido a
  mano (flip de un byte) ⇒ SOLO ese chunk se descarta (ruidoso) y el resto
  carga; `version`/`schema_hash` foráneos ⇒ refuse íntegro; archivo ausente ⇒
  vacío sin error; el protocolo torn-write simulado (datos nuevos + CRC
  viejo) ⇒ slot descartado.
- **(d) Presupuesto (D-11, medido no asumido):** RSS del harness con pool
  lleno ≈ 192 MiB + techos declarados; contador de allocs = 0 en steady state
  tras `start()`.
- **Generador Python (tooling opcional — mandato políglota):**
  `gen_fixtures.py` toma capas ASCII-art (un char = una categoría; `#`=SOLID,
  `.`=AIR-walkable, `~`=WATER, `!`=LAVA, `o`=ORE, `?`=UNKNOWN…) y emite el
  fixture binario/`.inc` con el layout EXACTO de `LocalMapPayload`
  (`((ly*kSide+lz)*kSide+lx)`, verificado) — los escenarios P1 (freeze,
  staleness, frontera) se escriben como dibujos revisables, no como bucles
  C++ opacos. Round-trip test: ASCII→payload→ASCII idéntico.
- **Tamaño estimado:** ~500 líneas C++ + ~150 Python.

## S5 — NAV-FALLBACK por síntesis (`SeenMap.{hpp,cpp}` + wiring) — P1

- **`synthesize(const LocalMapPayload& live, LocalMapPayload& out, u32 now)
  noexcept`:** copia el vivo; por cada celda UNKNOWN del cubo, consulta la
  memoria vía `peek` (SOLO pool — sin I/O, muro §6) con caché de los ≤16
  punteros de columna-chunk que cruza el cubo de 49³; rellena si
  `last_seen != 0 && now − last_seen ≤ kStaleHorizonTicks` (cat coarse — el
  fino se degrada a su categoría para el payload — + walkable + light
  declarada-stale). Buffer `out` estático dedicado (230 KiB BSS, patrón
  `lm_snapshot`).
- **`kStaleHorizonTicks = 72,000` (3 días MC) default, configurable.**
  Razonamiento pinned: el caso motor (terreno visto de día, navegado de
  noche) exige ≥1 día (24,000 ticks); el terreno en survival PVE cambia poco
  sin el propio agente; el costo de un fantasma es un re-ruteo (lo vivo pisa
  al acercarse + el lazo de recovery existente), no una pérdida — 3 días
  compra utilidad con riesgo acotado. Se re-calibra con telemetría, no por
  gusto.
- **Trigger + dos pasadas (preferencia lexicográfica, §6 del MASTER_PLAN):**
  en el tick de nav, si `local_nav` sobre el payload VIVO devuelve ruta
  degenerada (len ≤ 1) con goal pendiente ⇒ `synthesize` + re-corrida de LA
  MISMA firma congelada sobre el payload sintetizado. `LocalNav` no se toca
  (hot path NO-tocar, firmas congeladas — [AUDIT] §2); el costo finito por
  celda-de-memoria queda FR-gated con el trigger escrito (MASTER_PLAN §7
  fila 3). Sitio de enganche: el bloque de nav (:1203-1213 verificado) y los
  sitios `? &lm_snapshot : nullptr` donde un payload sintetizado puede
  sustituir el nullptr (patrón [AUDIT] §2) — cableado por la supervisora.
- **Telemetría:** evento frío por fallback activado (cuenta el criterio vivo
  del gate P1: cero ciclos stuck len-1 nocturnos con goal activo).
- **Tamaño estimado:** ~150 líneas + wiring.

## S6 — Exploración por frontera seen/unseen (`SeenMap.cpp` + ExploreDrive) — P1

- **Prefiltro chunk-granular (barato):** contador `n_seen` por chunk
  (mantenido en ingest); chunk frontera = `n_seen > 0` con vecino 4-conexo
  ausente-del-directorio o `n_seen == 0`.
- **`find_seen_frontier(agent, out_target) noexcept`:** anillo creciente de
  chunks alrededor del agente (solo pool, `peek`); target = celda
  vista-walkable más cercana al vecino no-visto — **jamás una celda UNKNOWN
  como target** (asertado en fixture; la frontera se pisa desde lo visto). Es
  el espejo memoria-amplia de `find_frontier` del LocalNav
  (`LocalNav.cpp:409-429` vía [AUDIT]) — se imita el criterio, no se toca el
  código.
- **Integración:** ExploreDrive usa el target de frontera como goal cuando la
  cobertura local supera umbral (`kMinChunksForFrontier`, p.ej. 4 chunks con
  `n_seen` significativo); si no, conserva el abanico ciego de 8 rumbos
  (degradación honesta, no reemplazo big-bang). Cadencia de decisión de
  explore (~segundos) ⇒ cold path.
- **Gate medido:** cobertura nueva/minuto vs abanico ciego (telemetría
  comparada, mismo bioma/seed de sesión).
- **Tamaño estimado:** ~150 líneas.

## S7 — Des-hambreado DeferredOre + ore-priors (`SeenMap.cpp` + digest/recall + `brain/data/ore_priors_<ver>.json` NUEVO) — P2

- **`OreSummary` por chunk (POD, D-4):** `K = 8` entradas
  `{id u16, fine u8, y i16, x i32, z i32, tick u32}` mantenidas EN INGEST
  (celda que deviene ORE coarse o id-fino de mena del fan); reemplazo =
  más-viejo/menor-tier. **Almacenamiento incondicional; el filtro de tier se
  aplica AL CONSULTAR** — revierte el hambre estructural de `classify`
  (`LandmarkWiring.hpp:83` vía [AUDIT]: hoy, con pico de hierro, el hierro no
  se registra nunca más).
- **Consulta:** `best_ore_sighting(need, have_tier, agent) → coord` escanea
  los resúmenes del pool (256 × 8 entradas = 2,048 comparaciones, trivial);
  el digest/recall existente (recall → nav goal, `phyriager_brain.cpp:732-740`
  vía [AUDIT]) consulta el SeenMap ADEMÁS de LandmarkMemory — LandmarkMemory
  no se toca (engine pinned); el SeenMap es la memoria de avistamientos que
  la des-hambrea por fuera.
- **Species honesta:** ORE coarse sin species = "mena vista aquí, especie por
  confirmar al acercarse" (el fan la discierne a ≤24 en la aproximación);
  jamás se reporta especie no discernida.
- **Ore-priors (D-13, datos como datos):** `ore_priors_<ver>.json` con banda
  Y por mena, harvesteado del jar (worldgen rules — coordinar con la tarea de
  harvest en vuelo; D-16, un solo dueño) o wiki con `source:"wiki"` (V2 hasta
  oráculo). Dig-target por banda Y del prior **donde la memoria no
  contradiga**: si el SeenMap tiene cobertura en esa banda cerca y registra
  la mena en otra coordenada, la memoria (evidencia de primera mano) gana
  sobre el prior (conocimiento general).
- **Gate:** el fixture y el criterio vivo del MASTER_PLAN §5-P2 (mena a >24
  bloques recuperada y perseguida).
- **Tamaño estimado:** ~250 líneas + tabla de datos.

---

## Orden de implementación

1. **S1 + S4 juntos** (el store sin harness no es afirmable) → fixtures (a),
   (b) verdes.
2. **S2** → fixtures (c), (d) verdes + presupuesto RSS/allocs MEDIDO.
3. **S3** (ingesta + wiring por la supervisora) → smoke en vivo: chunks
   creciendo + archivo persistiendo + reload tras restart del brain con el
   juego vivo (el grifo sobrevive — VISION.md).
4. **S5** → fixture del freeze verde → criterio vivo (noche sin
   walk-in-place).
5. **S6** → gate de cobertura medida.
6. **S7** (tras el harvest de ore-priors) → fixture + criterio vivo de mena
   a >24.

Total estimado del plan: ~1,900-2,300 líneas nuevas brain-side + ~150 Python
+ **0 líneas de mod** (targets de diseño, no mediciones — se reportan reales
al cierre de cada fase).

## Explícitamente fuera de alcance (rastreado en otro lado)

- Amendments de percepción — PERCEPTION_CONTRACT, gated por operador. Este
  plan no pide NINGUNO.
- El light-gate re-secuenciado (`PAPER_NOTES.md:119` vía [AUDIT]) — después
  del SeenMap, decisión aparte.
- MotionScript / técnicas de movimiento — plan propio
  ([`MOVEMENT_CATALOG_MASTER_PLAN.md`](MOVEMENT_CATALOG_MASTER_PLAN.md));
  este plan solo le da mejor mapa.
- Migración de `landmarks.json` a `state/` world-keyed (anomalía [AUDIT] §5)
  — registrada, no se arregla aquí (D-16, un cambio un dueño).
- Compresión del store / Nether-End Y-bands / mapa multi-agente — no-goals
  §2 del MASTER_PLAN; entran por FR si el DAG o el presupuesto medido lo
  exigen.
