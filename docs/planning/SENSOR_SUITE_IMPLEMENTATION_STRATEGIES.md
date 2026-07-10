# SENSOR_SUITE_IMPLEMENTATION_STRATEGIES — sitios de edición + validación por estrategia

**Status:** `designed` (APROBADO-EN-DISEÑO; implementación GATED en la
verificación en vivo de Ola 3/v4 — ver el header del
[`MASTER_PLAN`](SENSOR_SUITE_MASTER_PLAN.md)). **Tier:** 1 (ver el header del
MASTER_PLAN para la clasificación y el trigger de elevación a T2).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).

**Disciplina de anclaje (mandato de referencia verificable, FDP):** los sitios
citados abajo provienen del censo **[CENSO]** (apéndice A del MASTER_PLAN,
auditoría de solo-lectura de primera mano 2026-07-10); las anclas load-bearing
se re-verificaron en esta sesión (`SubtitleCaptureMixin.java:20-28`,
`PhyriagerSound.java:34-41,48-62`, `Combat.cpp:56-63,104-131,148-166`,
`ShmDataTap.cpp:618-706`, `phyriager_brain.cpp:728-767`,
`ShmChannels.hpp:148-263`). Los sitios de decompilado mojmap se citan vía
[CENSO] con nivel [V1]; números de línea de archivos no re-leídos se citan "vía
[CENSO]" y el implementador re-verifica la línea exacta al editar. Cero
referencias fabricadas.

---

## S1 — Espejo ABI v5 (`brain/include/voyager/ShmChannels.hpp` + `docs/reference/PHYRIAGER_ABI_V5.md` NUEVO) — P0

**Primero el doc, luego el header** (patrón v4: el byte-a-byte autoritativo es
el reference doc; el header lo espeja con `static_assert`).

**PODs nuevos (D-4/D-8, estilo de los PODs existentes del header):**

```cpp
// ── v5: bloque escalar (8 B exactos, tras container[]) ──
std::uint8_t dimension;        // 0 overworld · 1 nether · 2 end
std::uint8_t xp_pct;           // 0..100 — la barra, no el float crudo
std::uint8_t sleep_state;      // bit0 in-bed, bit1 respawn-set
std::uint8_t hurt_sector;      // 16-way relativo a yaw (22.5°); 255 = sin daño reciente
std::uint8_t hurt_ticks;       // hurtTime restante (decae); 0 = sin daño
std::uint8_t effect_count;
std::uint8_t boss_count;
std::uint8_t action_bar_seq;   // incrementa por mensaje nuevo (latest-value)

struct alignas(4) Effect { std::uint8_t id, amp; std::uint16_t secs; };   // 4 B
Effect effects[kMaxEffects];   // kMaxEffects = 36 (How Did We Get Here? = 34)

struct Boss { std::uint8_t color_kind, pct; char name[22]; };             // 24 B
Boss bosses[kMaxBoss];         // kMaxBoss = 2 (dragón + wither); 3º = drop ruidoso

struct alignas(4) Crosshair {  // el pick del propio juego (reach-limited)
    float tdx, tdy, tdz;       // relativo al jugador
    std::uint16_t id;          // block_id o species según kind; 0 = unknown
    std::uint8_t  kind;        // 0 none · 1 block · 2 entity
    std::uint8_t  _pad;
} crosshair;                   // 16 B

char action_bar[48];           // truncado, misma clase que Snd.text[24]
```

- **Pads reutilizados (+0 B):** `Ent::_pad` u16 → `species` (índice a
  `entity_table_<ver>.json`; 0 = unknown) — `ShmChannels.hpp:187` verificado;
  `Inv::_pad` u16 → `durability_pct u8 + inv_flags u8` (255 = N/A, espejo del
  `GearSlot` existente) — `:200` verificado.
- **`Snd` v5 (32→36 B, transitorio):**
  `{float dx_legacy, dz_legacy; std::uint8_t sector, band, flags, _rsv; char text[24]}`
  — `sector` 0..15 relativo a yaw; `band` 0 near(<8) / 1 mid(<24) / 2 far
  (≤range); `flags` bit0 = legacy_valid. Los f32 legacy quedan PROHIBIDOS para
  consumidores (S4d los aserta) y se retiran en un bump posterior mundano tras
  el gate de paridad.
- **Bump + guards:** `kChannelVersion` 4→5; `static_assert(sizeof(Effect)==4)`,
  `sizeof(Boss)==24`, `sizeof(Crosshair)==16`, `sizeof(Snd)==36`, y el
  `sizeof(RawPerception)` final que fije el ABI doc (~3200, §4 del
  MASTER_PLAN). `sizeof(RawCommand)==112` intacto (el assert existente lo
  vigila — cero colisión con MOVEMENT_CATALOG S4e).
- **Constantes con nombre:** `namespace dim`, `namespace bosscolor`,
  `kMaxEffects/kMaxBoss/kActionBarLen` — techos D-4 explícitos.
- **Tamaño estimado:** header ~120 líneas nuevas; ABI doc ~200 (targets, no
  mediciones).

## S2 — Captura mod de los sensores nuevos (`Voyager.java` + hooks cliente + `phyriager_grifo.cpp`) — P0

Sitios vía [CENSO] (el implementador re-verifica línea exacta al editar):

- **(a) Efectos:** server-side en el pack de percepción —
  `player.getActiveEffects()` (0 hits hoy en `Voyager.java`, [CENSO] §3-1):
  por efecto `{id (tabla S7), amplifier, duración en segundos}`. Duración
  exacta = paridad pantalla-inventario ([CENSO]: `EffectsInInventory` la
  muestra numérica). Efectos con `showIcon()==false` se OMITEN (el humano no
  los ve — la envolvente manda).
- **(b) Daño-fuente:** server-side, sin mixin — `LivingEntity.getHurtDir()` +
  `hurtTime` del `ServerPlayer` ([CENSO] §3-2 [V1]): sector 16-way = yaw del
  daño − yaw del jugador, cuantizado; `hurt_ticks` = `hurtTime`. Sin daño
  reciente ⇒ `hurt_sector=255, hurt_ticks=0`.
- **(c) XP / dimensión / sleep:** `experienceProgress` ×100 → u8;
  `level.dimension()` → enum; `isSleeping()` + respawn-position presente →
  bits. Todos en el pack de vitals existente (`packVitals`,
  `Voyager.java:1094-1126` vía [CENSO] Apéndice A del contrato).
- **(d) Durabilidad en `inv[]`:** en el pack de inventario existente
  (`Voyager.java:535-567` vía contrato), espejo del `durabilityPct` ya escrito
  para `gear[]` (`:1259-1266` vía contrato) — mismo helper, D-16.
- **(e) Bossbar:** CLIENT-side (`BossHealthOverlay.events`, [CENSO] §3-5 [V1]
  — la copia cliente ES lo que el humano ve; el server la envía por
  proximidad/dimensión = el gate vanilla): hook cliente → estático sincronizado
  (patrón `PhyriagerSound`) → drain en el publish. `pct` = progreso ×100 (la
  barra muestra fracción, jamás HP numérico).
- **(f) Action-bar:** hook cliente sobre el set del overlay-message (el sitio
  exacto donde `Gui` recibe el texto — el implementador lo ubica en el
  decompilado; patrón mixin observe-only del SubtitleCaptureMixin) → estático
  sincronizado → `action_bar[48]` + `action_bar_seq++` al drain.
- **(g) Crosshair-target:** CLIENT-side `mc.hitResult` +
  `mc.crosshairPickEntity` ([CENSO] §3-9 [V1] — los mismos que usa
  `renderCrosshair` para el attack-indicator): block-hit ⇒ `kind=1`,
  `id=block_id` (tabla FR-10; legítimo: el pick vanilla es reach-limited ≈5
  bloques ≪ `kVisDiscernDist=24`); entity-hit ⇒ `kind=2`, `id=species`.
  Mismo transporte cliente→server que (e)/(f).
- **(h) Especie fina:** en el pack de entidades existente (dentro del gate
  FOV+LoS+luz que ya corre, `Voyager.java:508-520` vía contrato):
  `species = entity_table.getOrDefault(type_id, 0)` al `Ent._pad` reutilizado.
- **(i) Grifo:** la firma JNI de `publishPerception` crece (precedente v4:
  `UnsatisfiedLinkError` si dll vieja — rebuild jar+dll JUNTOS, checklist del
  ABI doc); `phyriager_grifo.cpp` copia los campos nuevos bajo el MISMO
  seqlock por-snapshot (cero mecanismo de consistencia nuevo).
- **Tamaño estimado:** ~220 líneas Java + ~60 C++ grifo.

## S3 — Oído cuantizado mod-side (`SubtitleCaptureMixin.java` + `PhyriagerSound.java` + `Voyager.java`) — P0

- **(a) Mixin:** reenviar los DOS datos hoy descartados que la envolvente
  exige: el parámetro `range` (firma `:23` verificada — hoy ignorado) para el
  cap, y NADA más (`dy` sigue descartándose — §1.3 del MASTER_PLAN, con razón).
  `PhyriagerSound.record(text, x, z, range)`.
- **(b) Cap de audibilidad (cierra §4-3):** en `record`, descartar si
  `horiz(pos − listener) > range` — el mismo predicado que el
  `Subtitle.isAudibleFrom` vanilla aplica en render y el HEAD-mixin saltaba
  ([CENSO] §1 [V1]). El listener pos viene del cliente en el momento del
  record (semántica vanilla).
- **(c) Ring:** guarda `{text, x, z, range}` (el ring de
  `PhyriagerSound.java:26-29` gana un array `range[]`; cap 8 y reset del drain
  intactos, `:48-62` verificado).
- **(d) Drain cuantizado (`Voyager.java:634` vía [CENSO] + `drainInto`):**
  por sonido: `sector = quantize16(atan2(delta) − yaw)` (yaw server-side del
  jugador en el publish — la MISMA convención de rumbo que `snd_bearing` del
  digest, `ShmDataTap.cpp:627-634` verificado, para que 4 ⊂ 16 sea exacto);
  `band` por near<8 / mid<24 / far≤range; escribe también los legacy
  `dx/dz` + `flags.legacy_valid=1` (transitorio, S4d).
- **(e) Subtítulos-ON como código:** al init del cliente, si
  `options.showSubtitles()` está OFF, el mod lo activa y lo loguea ruidoso (el
  jugador-agente activa sus propios subtítulos; elimina la muerte silenciosa
  del oído — [CENSO] §1, dependencia no declarada). Verificación PRE:
  `options.txt` del perfil real.
- **Tamaño estimado:** ~60 líneas Java.

## S4 — Migración brain de los consumidores de `sounds[]` + harness de paridad (`Combat.cpp`, `ShmDataTap.cpp`, glue, `brain/tests/voyager_sensor_suite_test.cpp` NUEVO) — P0 (mismo cambio que S1/S3)

La tabla de impacto es la del [CENSO] §2; anclas re-verificadas:

- **(a) `Combat.cpp` candidatos (`:123-131`):** `Cand` gana
  `{sector u8, band u8}` para HEARD; `range` de heard pasa a ordinal de banda
  (near=4, mid=16, far=48 como representantes — solo para el ORDEN, jamás
  reportados como distancia). El orden "heard hostile más cercano" (`:166`)
  queda de 3 niveles; empates en banda se resuelven por recencia (índice del
  ring, newest-first — declarado). El path creeper intacto (`:155`
  `|| !c.seen`).
- **(b) Lock-match (`:150-152`):** para candidatos HEARD, el matching
  euclidiano `horiz(c.dx − st.locked_dx, …) ≤ kLockTol` se reescribe a
  **igualdad de banda + distancia circular de sector ≤1** (22.5° de
  tolerancia); para SEEN no cambia (los entities siguen entregando dx/dz —
  la visión tiene otra envolvente). `CombatState` guarda
  `locked_sector/locked_band` para locks HEARD.
- **(c) Flee/face (`:209-216,243-250` vía [CENSO]):** cuando el elegido es
  HEARD, `face_yaw` = centro del sector (error ≤±11.25°); el vector de flee
  usa el unit-vector del sector. Aceptable para flee ([CENSO] §2).
- **(d) Prohibición del legacy, asertada:** los consumidores usan
  EXCLUSIVAMENTE `sector/band`; un test grep-style (o wrapper de acceso que el
  harness inyecta) aserta que ningún sitio de `brain/src` fuera del harness lee
  `dx_legacy/dz_legacy`. El harness de paridad es el ÚNICO lector legítimo.
- **(e) `ShmDataTap.cpp` (`:686-706` verificado):** `snd_bearing(dx,dz)` pasa
  a `snd_bearing(sector)` (colapso 16→4 F/R/L/B — misma convención de rumbo,
  S3d); la distancia `%.0f` pasa a etiqueta `near/mid/far`; el marcador `!`
  (<4 bloques, `:701`) pasa a `band==near` (ampliación 4→8 declarada).
- **(f) Telemetría sfx (`phyriager_brain.cpp:750-767` verificado — el cableado
  lo edita la supervisora, convención B1):** `event_log.sfx` deja la posición
  absoluta reconstruida (`:761-763`) y emite `sector+band+text` (degradación
  honesta de telemetría — MASTER_PLAN §6).
- **(g) Harness de paridad antes/después (el gate central):** fixtures
  deterministas de `RawPerception` (corpus: los escenarios de combate de
  `voyager_*_test` existentes + casos sembrados: creeper detrás, hostil oído en
  cada banda, lock sostenido con jitter de sector) corridos por AMBOS caminos —
  el `combat_decide` viejo (leyendo legacy) y el nuevo (cuantizado) — asertando
  **misma `CombatAct` + misma clase de candidato elegido** por fixture;
  divergencias enumeradas una a una y aceptadas-con-razón o corregidas. En
  vivo: comparación de telemetría de combate (kills/flees/muertes por sesión)
  antes/después — gate de no-regresión.
- **Tamaño estimado:** ~150 líneas de migración + ~350 de harness.

## S5 — Consumo mínimo P0 (telemetría ya cableada + digest) — P0

- **(a) `dim` al slot env existente:** `phyriager_brain.cpp:740-743` verificado
  — el `event_log.env(..., /*dim*/0, ...)` lleva el comentario "no dimension
  field in the ABI"; pasa a `p.dimension`. Una línea; la edita la supervisora
  (B1).
- **(b) Digest LLM (`ShmDataTap.cpp`, el bloque de `:677-706`):** añadir al
  formato existente, en este orden de valor: `fx:[speed2@1:30,...]` (efectos,
  máx 3 mostrados), `boss:[dragon:73%]` si `boss_count>0`, `hurt:B!` si
  `hurt_ticks>0` (sector colapsado F/R/L/B), `bar:"..."` si action-bar nueva.
  El SeenMap-style resumen, no volcado (los 36 efectos jamás se listan
  completos — techo de línea).
- **(c) Fixtures:** por campo nuevo, un fixture de digest (percepción sembrada
  ⇒ substring esperado en la línea).
- **Tamaño estimado:** ~80 líneas.

## S6 — Consumidores de conducta P1 (`Combat.cpp`, `Mining`/`ObtainExecutor`, planner/WorldGraph, husbandry) — P1

- **(a) Daño-fuente → evidencia de amenaza (`Combat.cpp`):** si
  `hurt_ticks>0` y ningún candidato SEEN/HEARD matchea el sector (±1), se
  inyecta un candidato sintético `{sector, band=near, hostile, seen=false}` —
  cierra el hueco "hoy solo health-drop + velocity" ([CENSO] §4 fila 3). El
  candidato caduca con `hurt_ticks`. Fixture: daño desde atrás sin sonido ⇒
  giro al sector correcto.
- **(b) Crosshair → puntería de minado:** donde viva el swing de minado
  (Mining/ObtainExecutor — el implementador ubica el dueño real primero,
  D-16), gate opcional "no attack hasta `crosshair.kind==1 &&
  crosshair.id==target_id`" con timeout honesto (si el pick no coincide en N
  ticks, se re-orienta, no se cuelga). Métrica antes/después: tasa de
  swing-al-bloque-equivocado (la clase chop-precision).
- **(c) Efectos → planner/WorldGraph:** los requisitos de efecto de los nodos
  del DAG (*A Furious Cocktail* et al.) se vuelven VERIFICABLES: postcondición
  "efecto X activo" tras beber/comer, precondición para pasos que lo exigen.
  V0 = verificación (el planner constata), no estrategia de brewing (esa es un
  arc futuro; no se infla). El dueño exacto (`WorldGraph`/`VoyagerPlannerLogic`)
  lo ubica el implementador — ambos existen en `brain/src`, verificado.
- **(d) Especie → husbandry/catálogos:** los consumidores de breeding/caza que
  hoy razonan por bucket (`ent::PASSIVE`) ganan la especie real para *Two by
  Two* / catálogos gato-lobo. El dueño real (HuntCook/husbandry) lo ubica el
  implementador; NO es `SpeciesChoice.hpp` (verificado esta sesión: eso es
  especies de ÍTEM — familias de madera).
- **(e) Bossbar → digest + fixture:** el feedback de pelea queda observable
  (S5b) + fixture del formato; el consumo de combate real llega con el arc del
  End (declarado, no construido aquí).
- **Tamaño estimado:** ~250 líneas netas + fixtures.

## S7 — Tablas de datos (`brain/data/effect_table_<ver>.json` + `entity_table_<ver>.json` NUEVAS) — P0

- Harvest del jar (extensión del patrón `tools/harvest` de FR-10/11, mismo que
  `item_table_26.1.2.json`/`block_table_26.1.2.json` shipped en `brain/data/`):
  registro de mob-effects → `{id, name}` (≈33 entradas, cabe en u8); registro
  de entity-types → `{id, name}` (índice u16). El mod y el brain cargan la
  MISMA tabla (D-16, single source); id 0 = unknown.
- **Validación:** spot-check ≥5 efectos y ≥10 especies contra el jar; el
  fixture de S2h usa la tabla real.
- **Tamaño estimado:** ~60 líneas de harvest + datos.

---

## Orden de implementación

0. **PRE (bloqueante):** Ola 3/v4 verificada en vivo (checklist
   `PHYRIAGER_ABI_V5.md` no arranca antes — gate de secuencia del MASTER_PLAN).
1. **S1** (ABI doc + espejo header; compila con static_asserts) + **S7**
   (tablas — baratas, desbloquean S2).
2. **S4g harness primero** (los fixtures de paridad se escriben ANTES de tocar
   los consumidores — el "antes" del antes/después es el código actual).
3. **S3 + S4 juntos** (la cuantización y su migración son UN cambio — doctrina)
   → paridad verde.
4. **S2** (captura de los sensores nuevos) + **S5** (consumo mínimo) → build
   conjunto jar+dll+brain, UN reinicio coordinado, smokes de campo P0.
5. **Update del `PERCEPTION_CONTRACT`** en el mismo cambio del bump (§2
   absorbe, §3 resuelve 1-8, §4-3 CERRADO).
6. **S6** (P1, por el orden de valor: daño → crosshair → efectos → especie →
   bossbar) → gates vivos P1.
7. **Post:** bump mundano de retiro del legacy del oído tras el gate de
   paridad en vivo.

Total estimado del plan: ~900-1,100 líneas brain-side + ~280 Java/mod + ~60
grifo + 2 tablas de datos (targets de diseño, no mediciones — se reportan
reales al cierre de cada fase).

## Explícitamente fuera de alcance (rastreado en otro lado)

- El canal de COMANDO (sneak/sprint/jump-pulse) —
  [`MOVEMENT_CATALOG_MASTER_PLAN.md`](MOVEMENT_CATALOG_MASTER_PLAN.md) S4; v5
  no lo toca (offset 31 reservado intacto).
- El light-gate del fan (`§4-1/2` del contrato) — secuenciado post-SeenMap
  (decisión pinned en `PERCEPTION_CONTRACT §2.1`); NO entra en este paquete.
- SeenMap — plan propio ([`SEENMAP_MASTER_PLAN.md`](SEENMAP_MASTER_PLAN.md));
  cero solape (aquel no pide campos; este no toca memoria).
- Toasts, chat completo, encantamientos, scoreboard, partículas, `dy` del oído
  — no-goals §2 del MASTER_PLAN, cada uno con su razón; entran por FR si un
  consumidor real + el DAG lo exigen.
- Estrategia de brewing / pelea de dragón — arcs futuros; aquí solo se vuelve
  OBSERVABLE su evidencia.
