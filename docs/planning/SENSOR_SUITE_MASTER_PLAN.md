# SENSOR_SUITE_MASTER_PLAN — la suite de sensores ABI v5 (envolvente humana por sentido)

**Status:** `designed` (2026-07-10 — **APROBADO-EN-DISEÑO** por doctrina de la
supervisora; nada de esto está construido; toda fila de la tabla §8 es `designed`).
**Gate de secuencia (no negociable):** la implementación NO arranca hasta que la
**Ola 3 / ABI v4 esté verificada EN VIVO** (espejo brain + reinicio coordinado +
smokes de campo del [`PHYRIAGER_ABI_V4.md`](../reference/PHYRIAGER_ABI_V4.md) §4)
— no se apilan dos bumps de ABI sin verificar el primero.
**Plan tier:** **Tier 1** (sustancial, multi-componente; el test de elevación a
Tier 2 se responde explícitamente en §7 — ningún riesgo de clase
crash/concurrencia-nueva/seguridad/data-loss-irreversible/dogma califica hoy; los
triggers de elevación quedan escritos).
**Companion:** [`SENSOR_SUITE_IMPLEMENTATION_STRATEGIES.md`](SENSOR_SUITE_IMPLEMENTATION_STRATEGIES.md).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).
**Provenance:** el censo de sensores de solo-lectura de primera mano de 2026-07-10
(**[CENSO]**, apéndice A; anclas clave re-verificadas de primera mano en esta
sesión: `SubtitleCaptureMixin.java:20-28` (el parámetro `range` en la firma, :23),
`PhyriagerSound.java:34-41,48-62`, `Combat.cpp:56-63,123-131,150-155,166`,
`ShmDataTap.cpp:625-634,686-706`, `phyriager_brain.cpp:728-748` (env, slot `dim=0`)
y `:750-767` (sfx — **corrige la ancla `:727-744` del [CENSO]**),
`ShmChannels.hpp:151,163,187,200,224-227`), más la **doctrina de la supervisora**
de la misma sesión: vara única de envolvente humana por sentido, oído cuantizado
16-way con migración secuenciada, orden de sensores por valor a la escalera, UN
solo amendment package v5, fases P0/P1, gates medibles y no-goals. Este plan
DETALLA esas decisiones; no las re-litiga.

## §0 — Objetivo y por qué

La percepción actual (ABI v4 staged) tiene dos clases de defecto que el [CENSO]
midió campo por campo:

1. **Un sentido que EXCEDE la envolvente humana:** el oído entrega `dx/dz`
   flotantes de precisión completa ([CENSO] §1; `Snd{f32 dx,dz; …}`,
   `ShmChannels.hpp:224-227` verificado), cuando lo que un humano recibe es
   TRES estados de flecha en el overlay de subtítulos + paneo estéreo continuo
   horizontal + atenuación de volumen — y además el mixin ignora el parámetro
   `range` que el juego SÍ le pasa (`SubtitleCaptureMixin.java:23` verificado),
   oyendo sonidos que el overlay vanilla NO mostraría por distancia (el leak
   §4-3 del [`PERCEPTION_CONTRACT`](../PERCEPTION_CONTRACT.md), ahora con
   evidencia de decompilado [CENSO] §1).
2. **Sentidos que un humano SÍ tiene y el canal no porta:** efectos de poción
   (blocker #1 — *A Furious Cocktail* / *How Did We Get Here?* hoy literalmente
   inobservables), dirección del daño recibido, fracción de XP, durabilidad en
   `inv[]`, bossbar, action-bar, especie fina de entidad, dimensión, sleep,
   crosshair-target ([CENSO] §3, ancla HUD vanilla `Gui.render` [V1]).

Este plan crea la **suite de sensores v5**: un solo amendment package que
(a) cuantiza el oído a su envolvente humana real cerrando el leak §4-3, con la
migración de sus consumidores EN EL MISMO cambio, y (b) añade los sensores
faltantes por orden de valor a la escalera de advancements, cada uno cuantizado
a la fidelidad con que el humano lo lee en pantalla. Coste total ≈ +296 B sobre
el `sizeof` v4 de 2904 ([CENSO] §4) — bajo una página de 4K; el canal SHM lo
absorbe.

## §1 — Contrato de diseño (la vara y el mecanismo)

1. **Vara única = ENVOLVENTE HUMANA por sentido (doctrina, no negociable).**
   Cada campo nuevo porta lo que un humano percibe por pantalla + audio,
   cuantizado a su fidelidad real. Un campo que exceda la envolvente es ESP
   (prohibido); un campo que sub-porte arbitrariamente mutila al agente sin
   ganar honestidad. La envolvente de cada sensor se ancla en la superficie
   vanilla verificada del [CENSO] (decompilado mojmap [V1]), no en intuición.
2. **UN amendment package.** Todo v5 entra junto: un solo bump
   `kChannelVersion` 4→5, un solo reinicio coordinado (jar + dll + brain), un
   solo update del `PERCEPTION_CONTRACT` (§2.1-pattern + cierre del §4-3) en el
   mismo cambio. Ratificable por traspaso (el patrón
   `ratificaciones_por_recomendacion` de `PERCEPTION_CONTRACT §2.1`), PERO como
   el operador pidió el oído explícitamente, el paquete queda
   **APROBADO-EN-DISEÑO** ya — lo único pendiente es el gate de secuencia del
   header (Ola 3/v4 verificada en vivo primero).
3. **Oído v5 — cuantizar el leak, no re-capturarlo.** El campo pasa de
   `dx/dz` exactos a **rumbo de 16 sectores (22.5°) relativo al yaw + banda de
   distancia near/mid/far + cap de `range`** (el parámetro hoy ignorado se
   aplica — cierra §4-3 en el mismo cambio). Bandas: near <8 / mid <24 / far
   ≤range — el corte 24 reutiliza el precedente `kVisDiscernDist=24`
   (`ShmChannels.hpp:163` verificado). **`dy` NO se añade**: el [CENSO] fija
   que ningún canal humano vanilla lo resuelve (overlay = 3 estados sin
   vertical [V1]; HRTF off por defecto [V2]) — la doctrina lo condicionaba a
   ese veredicto y el veredicto es negativo. Sobre los 16 sectores: el [CENSO]
   recomendó 8 como superset defendible; la supervisora fijó 16 — sigue DENTRO
   de la envolvente porque el canal humano más fuerte (paneo estéreo OpenAL)
   es CONTINUO horizontal, y 16 sectores son estrictamente menos información
   que ese continuo; el overlay solo justificaría 3. Punto elegido del lado
   conservador del continuo; decisión de la supervisora, detallada aquí, no
   re-litigada.
4. **Migración secuenciada del oído (doctrina).** Los 4 consumidores actuales
   de `sounds[]` ([CENSO] §2: Combat candidatos/lock-match/flee, ShmDataTap
   digest, telemetría sfx) se adaptan **EN EL MISMO cambio** al formato
   cuantizado. El campo viejo (`dx/dz` exactos) **no se elimina** hasta que el
   nuevo demuestre **paridad de conducta** con fixtures antes/después: viaja
   como legacy en el wire v5 (+8 B por entrada, transitorio), PROHIBIDO para
   todo consumidor fuera del harness de paridad (asertado por test, no por
   confianza), y se retira en el siguiente bump natural una vez el gate de
   paridad esté verde — jamás un big-bang que apueste el combate a una
   reescritura sin red.
5. **Cuantización direccional coherente entre sentidos.** El daño-fuente usa
   los MISMOS 16 sectores relativos al yaw que el oído: la señal humana real es
   angular y gruesa en ambos (tilt de cámara hacia la fuente
   [`ClientboundHurtAnimationPacket`, CENSO §3-2 V1] / paneo estéreo). El
   [CENSO] propuso `f32 hurt_yaw`; la doctrina exige cuantizar a la señal
   humana → `u8 hurt_sector` (16-way) + `u8 hurt_ticks`. Un float exacto de
   yaw-de-daño excedería lo que el tilt de cámara comunica.
6. **Datos como datos (D-13/D-16).** Los ids finos entran por tabla
   versionada harvesteada del jar, patrón FR-10/11 ya shipped
   (`item_table`/`block_table`): `effect_table_<ver>.json` (efectos) y
   `entity_table_<ver>.json` (especie fina). Nunca constantes de memoria.
7. **Aditividad + guard mecánico.** Todo POD (D-8), campos nuevos en el tail o
   en pads existentes (`Ent._pad` u16 → species, `Inv._pad` u16 → durabilidad,
   ambos +0 B — `ShmChannels.hpp:187,200` verificados); `static_assert` de
   `sizeof` y offsets; el brain v4 REHÚSA attach al canal v5 (`SchemaMismatch`,
   el gate mecánico de VISION.md). El canal de COMANDO no se toca en absoluto
   (el byte reservado @31 del MOVEMENT_CATALOG S4e queda intacto — cero
   colisión entre planes).

## §2 — No-goals y rechazos con razón

- **OCR de la pantalla propia:** la vía TIER-A estructurada existe exactamente
  para evitar ese trabajo titánico (VISION.md, fairness line). Ningún sensor de
  este plan lee píxeles.
- **Partículas como feed estructurado:** RECHAZADO ([CENSO] §3-10, juicio
  adoptado). Los frames YA las capturan como píxeles (`FrameCapture.java:22-26`
  vía [CENSO]); un feed estructurado out-resolvería al humano a distancia
  (se cullean, son píxeles). El patrón correcto ya existe: estado del entity
  gateado por visión (`entflag` BREEDABLE). Si una señal concreta se vuelve
  blocker, se porta como estado gateado FOV+LoS caso por caso, por FR.
- **Toasts de advancement:** OMITIDOS — la decisión que la doctrina delegó al
  [CENSO] sale negativa: la verdad de completion ya viene del save-read
  (`ProgressReader`, shipped; `PERCEPTION_CONTRACT §3-7`) y el toast solo
  aporta el evento en vivo. Redundante hoy; si la latencia de detección se
  vuelve blocker medido, entra por FR.
- **Chat read-back completo:** DIFERIDO. En survival singleplayer los hints de
  gameplay viven en la action-bar (que SÍ entra); el canal de chat completo
  (+68 B) entra por FR cuando un consumidor real lo pida.
- **Scoreboard:** OMITIDO, declarado — en survival singleplayer sin comandos
  está vacío ([CENSO] §3-8); valor ≈0 para el DAG.
- **Encantamientos de gear (+12 B):** DIFERIDOS — end-game ([CENSO] escalera
  #10); entran por FR con el arc de enchanting, no antes.
- **`dy` del oído:** NO — §1.3 (ningún canal humano vanilla lo resuelve).
  Re-visitable por FR solo si el perfil del agente activa Directional
  Audio/HRTF como opción de jugador declarada.
- **TIER-C intacto:** nada de HP numérico de mobs (el bossbar entrega FRACCIÓN
  u8, que es lo que la barra muestra), saturación, XP crudo total, roster de
  entidades tras muros, contenedores sin abrir ni X-ray. Ningún campo de este
  plan toca esa lista.

## §3 — Cumplimiento de la frontera (VISION.md + PERCEPTION_CONTRACT)

Criterio primero: **cheat = ensanchar el canal de información, nada más.** Cada
sensor del paquete porta una superficie que el humano YA ve (ancla [V1] del
[CENSO] en `Gui.render`), a su fidelidad de lectura real:

| Sensor | Superficie humana ([CENSO]) | TIER | Fidelidad portada |
|---|---|---|---|
| Efectos de poción | iconos HUD + pantalla de inventario (nombre + duración exacta + nivel) | **A** | id + amp + segundos exactos (paridad pantalla-inventario, misma clase que `container[]`) |
| Daño-fuente | tilt de cámara hacia la fuente + knockback (ya en vitals) | **A** | sector 16-way + ticks recientes — NUNCA el float exacto |
| XP fracción | barra de 182 px | **A** | `u8` 0..100 (un f32 excedería la lectura visual) |
| Durabilidad en `inv[]` | barrita por slot del inventario | **A** | `u8` pct en `Inv._pad` (+0 B) |
| Bossbar | barra superior, visible solo si el server la envía (proximidad/dimensión = el gate vanilla) | **B** | nombre + color + FRACCIÓN u8 — jamás HP numérico |
| Action-bar | `renderOverlayMessage` (hints de gameplay) | **A** | texto truncado + seq |
| Dimensión / sleep | obvias en pantalla (niebla roja, void / overlay de cama) | **A** | `u8` c/u |
| Especie fina de entidad | silueta reconocible | **B** | `u16` en `Ent._pad` (+0 B), MISMO gate FOV+LoS+luz existente — sub-restricción, no leak |
| Crosshair-target | la cruz + attack-indicator (`Minecraft.hitResult` [V1]) | **B** | el pick del propio juego, reach-limited (~5 bloques ≪ `kVisDiscernDist=24`) — id fino legítimo |
| Oído cuantizado | overlay 3-estados + estéreo continuo + fade de edad | **B** | 16 sectores + 3 bandas + cap `range` — REDUCE información vs hoy (cierra §4-3) |

Actuación: cero cambios — el canal de comando no se toca. El
`PERCEPTION_CONTRACT` se actualiza en el mismo cambio (§5 change policy: §2
absorbe los sensores, §3 marca resueltos 1-8, §4-3 se marca CERRADO).

## §4 — Presupuesto ABI v5 y la escalera (orden de valor, doctrina + [CENSO])

Baseline: v4 staged `sizeof(RawPerception) == 2904`
([`PHYRIAGER_ABI_V4.md`](../reference/PHYRIAGER_ABI_V4.md) §1). Todo POD,
aditivo (tail + pads); el byte-a-byte autoritativo lo fija
`reference/PHYRIAGER_ABI_V5.md` (deliverable P0, patrón del doc v4) — los números
de abajo son diseño hasta el `static_assert`.

| # | Sensor | TIER | Bytes | Justificación de valor (la escalera) |
|---|---|---|---|---|
| 1 | **Efectos** `effect_count + Effect{id u8, amp u8, secs u16}[36]` | A | **+145→+148 c/pad** | Blocker #1: gate de brewing/end-game — *A Furious Cocktail* (17) / *How Did We Get Here?* (34 efectos) hoy inobservables |
| 2 | **Bossbar** `boss_count + Boss{color_kind u8, pct u8, name[22]}[2]` | B | **+49→+52 c/pad** | *Free the End* / wither: sin él la pelea de boss no tiene feedback de progreso |
| 3 | **Daño-fuente** `hurt_sector u8 + hurt_ticks u8` | A | **+2** | Supervivencia: hoy solo health-drop + velocity; con sector el reflejo orienta la respuesta |
| 4 | **Oído cuantizado** `Snd → {sector u8, band u8, flags u8, _rsv u8, dx/dz legacy f32×2, text[24]}` | B | **+32 transitorio → ±0 al retirar legacy** | Fix de honestidad (cierra §4-3); coste real = la migración §1.4 |
| 5 | **Especie fina** (`Ent._pad` → `species u16`) | B | **+0** | *Monster Hunter* / *Two by Two* / catálogos gato-lobo; sub-restricción dentro del gate existente |
| 6 | **dimension + xp_pct + sleep** (empacados en el bloque escalar) | A | **+3** | Triviales (§3-3/4/8 del contrato); la telemetría env ya tiene el slot `dim` cableado esperándolo (`phyriager_brain.cpp:740-743` verificado: `/*dim*/0` con comentario "no dimension field in the ABI") |
| 7 | **Durabilidad en `inv[]`** (`Inv._pad` → `durability_pct u8 + flags u8`) | A | **+0** | Paridad pantalla-inventario; alimenta el loop MP-2 |
| 8 | **Crosshair-target** `{tdx,tdy,tdz f32; id u16; kind u8; _pad u8}` | B | **+16** | Percepción + actuación: ataca la clase de bugs chop-precision (el ray central del fan ya se usa como proxy, `ShmDataTap.cpp:637` verificado — esto entrega el pick exacto) |
| 9 | **Action-bar** `text[48] + seq u8` | A | **+49→+52 c/pad** | Hints de gameplay ("You can only sleep at night") que hoy se pierden |

**Bloque escalar de 8 B** (dimension, xp_pct, sleep, hurt_sector, hurt_ticks,
effect_count, boss_count, action_bar_seq) + arrays (144+48+16+48) + crecimiento
de `sounds[]` (+32 transitorio) ⇒ **total ≈ +296 → `sizeof` ≈ 3200** (alineación
8; ≈3168 tras retirar el legacy del oído). Bajo una página de 4K. Los sensores
se implementan TODOS en el único package — el orden de la tabla es orden de
valor (gobierna prioridad de smoke-tests y de consumidores P1), no un orden de
entrega parcial.

## §5 — Fases y gates (doctrina; consumidores por fase)

| Fase | Deliverable | Gate (verificar de primera mano) |
|---|---|---|
| **PRE** (bloqueante) | Ola 3 / v4 verificada en vivo (checklist §4 del doc v4) | El brain v3 rehúsa attach a v4 observado; smokes de campo v4 verdes. **Sin esto, v5 no arranca** |
| **P0 — espejo + captura + migración del oído** | (1) `reference/PHYRIAGER_ABI_V5.md` (byte-a-byte, patrón v4); (2) espejo `ShmChannels.hpp` v5 (bump 4→5 + static_asserts); (3) captura mod: efectos, daño-fuente, xp/dim/sleep, bossbar, action-bar, crosshair, especie, inv-durabilidad (Voyager + hooks cliente + grifo JNI); (4) oído cuantizado mod-side (cap `range` + sector/banda) + **migración de los 4 consumidores brain EN EL MISMO cambio** + harness de paridad antes/después; (5) consumo mínimo de telemetría ya cableada: `dim` al slot env existente, sfx a sector/banda, efectos/boss/action-bar al digest LLM; (6) `PERCEPTION_CONTRACT` actualizado; (7) tablas `effect_table`/`entity_table` harvesteadas (S7) | ABI: brain v4 rehúsa attach a v5 (observado, no asumido). Smoke por campo con el canal de supervisor (build-phase, fuera del contrato): poción → `effects[]` con secs decreciendo; daño → `hurt_sector` apunta a la fuente ±1 sector; portal → `dimension`; orbes → `xp_pct`; "You can only sleep at night" → action-bar; bloque apuntado → crosshair id. Oído: fixtures de paridad verdes (§6) + subtítulos ON garantizado (S3). Fixtures nuevas por sensor en el harness |
| **P1 — consumidores de conducta** | (1) efectos → precondiciones/postcondiciones de efecto observables en el planner/WorldGraph (los nodos del DAG con requisito de efecto se vuelven verificables); (2) daño-fuente → evidencia de amenaza en Combat (daño reciente SIN candidato visto/oído crea candidato direccional por sector); (3) crosshair → verificación de puntería en el minado (Mining/ObtainExecutor: no swing hasta que el pick coincida con el target — ataca chop-precision); (4) especie → husbandry/catálogos (breeding por especie real); (5) bossbar → digest + fixture del feedback de pelea (el consumo de combate real llega con el arc del End — declarado, no inflado) | Fixture por consumidor + criterio vivo medible: (a) daño desde atrás sin candidato ⇒ el agente se orienta al sector correcto (telemetría, N eventos); (b) tasa de swing-al-bloque-equivocado medida antes/después del gate de crosshair; (c) una poción real consumida ⇒ el planner verifica el efecto activo como postcondición; (d) un breeding de especie correcta guiado por `species` (no por bucket PASSIVE) |

Orden: PRE completo → P0 completo (paridad del oído verde incluida) → P1. El
retiro del legacy `dx/dz` del oído es un bump posterior mundano (T0) una vez el
gate de paridad quede verde en vivo. El cableado en `phyriager_brain.cpp` lo
hace la supervisora (convención B1: los módulos no editan el glue).

## §6 — Muros honestos

- **Paridad del oído ≠ identidad.** Cuantizar degrada: el orden "heard hostile
  más cercano" (`Combat.cpp:166` verificado) pasa de continuo a 3 bandas; el
  lock-match euclidiano (`:150-152`) se reescribe a igualdad sector+banda con
  tolerancia ±1 sector; el rumbo de flee gana error ≤±11.25° (16 sectores). El
  gate de paridad es **de CONDUCTA** (misma decisión de combate en el corpus de
  fixtures; divergencias enumeradas y aceptadas-con-razón una a una), no de
  bits. El path creeper NO se degrada: heard creeper ya es siempre imminent sin
  rango (`Combat.cpp:155` `|| !c.seen`, verificado).
- **La dependencia de subtítulos-ON es real y hoy no está verificada.** [CENSO
  V1 decompilado]: con `showSubtitles` OFF el overlay no se registra como
  listener y el mixin jamás dispara — el oído muere en silencio. Mitigación
  como código en S3 (el mod garantiza la opción ON al init del cliente, como
  jugador que activa sus propios subtítulos — declarado); `options.txt` no se
  encontró bajo `G:\Phyriager` — punto de verificación PRE.
- **El daño-fuente es polling, no evento.** `hurtDir`/`hurtTime` se leen
  server-side a 20 Hz; daños múltiples dentro de una ventana de poll colapsan
  al último (declarado). `hurt_sector=255` = sin daño reciente.
- **La telemetría sfx pierde la posición absoluta.** Hoy reconstruye
  `px+dx, pz+dz` (`phyriager_brain.cpp:761-763` verificado); con el oído
  cuantizado el evento pasa a sector+banda+texto. Es telemetría (observabilidad,
  no percepción): se degrada honestamente y se declara — la alternativa
  (conservar exactos solo para telemetría) mantendría vivo el leak por la
  puerta trasera.
- **El digest LLM casi no cambia:** `snd_bearing` ya cuantiza a F/R/L/B
  (`ShmDataTap.cpp:627-634` verificado; 4 ⊂ 16); la distancia `%.0f` pasa a
  etiqueta de banda y el marcador `!` (<4 bloques) pasa a band==near (<8) —
  ligera ampliación del marcador, declarada.
- **Bossbar: 2 slots.** Dragón + wither simultáneos cubren el DAG; un tercer
  boss simultáneo se dropea con diagnóstico ruidoso (D-4, techo explícito).
- **Action-bar es latest-value:** mensajes consecutivos dentro de un intervalo
  de publish pueden perderse (semántica del canal, igual que el resto); `seq`
  permite al brain detectar cambio, no garantizar entrega.
- **Truncamientos declarados:** `Boss.name[22]`, `action_bar[48]` — misma
  clase que `Snd.text[24]` existente.
- **`secs` de efecto es u16:** techo 65535 s ≈ 18 h > cualquier poción; efectos
  infinitos (beacon) se clampan al techo con flag — declarado en el ABI doc.
- **El consumo real del bossbar (pelea de dragón) es de fase futura** — P1
  entrega digest + fixture; no se infla como capacidad de combate de boss.

## §7 — Riesgos (T1 — con el test de elevación a T2 respondido)

| Riesgo | Clase | Mitigación | ¿Eleva a T2? |
|---|---|---|---|
| Bumps apilados (v5 sobre una v4 no verificada) | corrección ABI | El gate de secuencia del header (PRE bloqueante, doctrina); el guard mecánico rehúsa attach en cualquier drift | NO — el guard es el mecanismo probado (v2→v3→v4) |
| Regresión de combate por la cuantización del oído | corrección in-game | Migración secuenciada §1.4: legacy en el wire + consumidores prohibidos-de-legacy asertados por test + fixtures de paridad antes/después + gate vivo de no-regresión (kills/flees/muertes comparadas, [gate de no-regresión del operador]) | NO — pérdida de conducta de juego, recuperable y medible; el legacy da rollback barato |
| Oído muerto en silencio (subtítulos OFF) | robustez | Mitigación como código: el mod garantiza `showSubtitles` ON al init (S3) + verificación PRE de `options.txt` | NO |
| `UnsatisfiedLinkError` (jar v5 contra dll vieja — la firma JNI de `publishPerception` crece) | corrección | Precedente v4 documentado: rebuild jar+dll+brain JUNTOS, checklist del ABI doc; el fallo es ruidoso e inmediato, no corrupción | NO |
| Tabla de efectos/especies desincronizada del jar | corrección | Patrón FR-10/11 shipped: tabla versionada `<ver>.json` harvesteada, id 0 = unknown declarado; mismatch de versión = tabla no carga, ruidoso | NO |
| Colisión con el batch MOVEMENT_CATALOG (canal de comando) | coordinación | v5 es perception-only; `RawCommand` intacto (offset 31 reservado del S4e no se toca); asertado por `static_assert(sizeof(RawCommand)==112)` existente | NO. **SI algún ítem exigiera tocar offsets/sizeof de `RawCommand` o el mecanismo seqlock del canal: SÍ, elevar antes de codificar** |
| Torn-read de los campos nuevos | consistencia | Cero mecanismo nuevo: todo viaja bajo el seqlock existente por-snapshot (el racional anti-tearing del canal, sin hilos nuevos) | NO — no hay concurrencia nueva |

Ningún riesgo abierto de clase crash/device-loss, concurrencia nueva, seguridad,
data-loss irreversible o dogma en juego ⇒ **Tier 1 se sostiene**; el trigger de
elevación queda escrito (fila 6).

## §8 — Tabla de estado honesto

| Componente | Estado |
|---|---|
| `reference/PHYRIAGER_ABI_V5.md` (byte-a-byte) | `designed` |
| Espejo `ShmChannels.hpp` v5 + bump 4→5 | `designed` |
| Captura mod (efectos/daño/xp/dim/sleep/bossbar/action-bar/crosshair/especie/inv-dur) | `designed` |
| Oído cuantizado mod-side (cap range + sector/banda) | `designed` |
| Migración de consumidores de `sounds[]` + harness de paridad | `designed` |
| Consumo mínimo P0 (env dim / sfx / digest) | `designed` |
| Consumidores de conducta P1 | `designed` |
| Tablas `effect_table_<ver>.json` / `entity_table_<ver>.json` | `designed` (patrón harvest existente; datos no recolectados) |
| Update del `PERCEPTION_CONTRACT` (§2/§3/§4-3) | `designed` (mismo cambio que el bump) |

---

## Apéndice A — [CENSO] El censo de sensores (resumen; auditoría de solo-lectura de primera mano 2026-07-10)

Baseline doctrinal: `VISION.md:20-33` (cheat = ensanchar el canal) +
`PERCEPTION_CONTRACT.md:26-39` (tiers A/B/C). Niveles: [V1] = verificado de
primera mano en código/decompilado (el decompilado mojmap es el cache loom real
de MC 26.1.2 — fuente [V1]); [V2] = comportamiento conocido no re-verificado.
Anclas clave re-verificadas en la sesión de este plan (lista en Provenance).

- **Oído actual:** mixin HEAD sobre el hook exacto del HUD vanilla
  (`SubtitleCaptureMixin.java:20-28`) → `PhyriagerSound.record` (ring
  newest-first cap 8, `PhyriagerSound.java:34-41`) → drain a
  `RawPerception.sounds[8]` como deltas XZ mundo de precisión completa
  (`Snd{f32 dx,dz; char text[24]}`, `ShmChannels.hpp:224-227`). Descarta: sin
  subtítulo, `isRelative()`, **el parámetro `range` que el juego pasa** (:23 —
  el filtro vanilla de audibilidad se aplica solo en render, que el HEAD-mixin
  salta = leak §4-3 con evidencia de código), y **`dy` disponible en el hook**.
  [V1 decompilado] Lo que el humano recibe: flechas de TRES estados (cono
  frontal ±60° sin flecha; `<`/`>` por signo — no hay "detrás" ni vertical),
  cero distancia numérica (solo gate de audibilidad + fade de edad
  255→75/3000 ms), más el estéreo real (paneo continuo horizontal + atenuación;
  sin vertical confiable [V2]). Dependencia no declarada: con `showSubtitles`
  OFF el overlay no se registra como listener → el mixin jamás dispara.
- **Consumidores de `sounds[]`:** `Combat.cpp:56-63` (substrings del texto —
  intacto), `:123-131` (candidatos con dx/dz crudos — ROMPE el orden por rango),
  `:150-152` (lock-match euclidiano — se reescribe), `:155` (`|| !c.seen`: el
  path creeper NO se rompe), `:209-216,243-250` (face_yaw/flee — degrada
  aceptablemente), `ShmDataTap.cpp:625-634,686-706` (digest ya cuantiza F/R/L/B
  — casi compatible), `phyriager_brain.cpp:750-767` (telemetría sfx con posición
  absoluta — se degrada, es telemetría), `VisionLight.cpp:29-34` (declara no
  consumir — no afectado).
- **Censo de lo no capturado** (ancla [V1] `Gui.render`): efectos de poción
  (`renderEffects`; duración exacta en pantalla de inventario; 0 hits de
  `getActiveEffects` en `Voyager.java`), daño-fuente
  (`ClientboundHurtAnimationPacket(id, yaw)` de `LivingEntity.getHurtDir()`;
  legible server-side sin mixin de cliente), fracción de XP
  (`Player.experienceProgress`), durabilidad en `inv[]` (el humano ve la
  barrita; `gear[]` ya la lleva), bossbar (`BossHealthOverlay`: nombre +
  progreso + color; el server la envía por proximidad/dimensión = el gate
  vanilla), action-bar/chat (`renderOverlayMessage`/`renderChat` — hoy solo se
  ESCRIBE), crosshair-target (`Minecraft.hitResult`/`crosshairPickEntity` — el
  ray central del fan es proxy, no el pick), dimensión, sleep, especie fina
  (`Ent._pad` u16 libre), scoreboard (vacío en survival SP), toasts
  (redundantes con save-read §3-7), partículas (rechazadas — los frames ya las
  capturan; precedente = estado gateado del entity).
- **Presupuesto:** v4 staged `sizeof == 2904`; núcleo 1-7 del censo +212 B;
  completo ≈ +328. Este plan adopta el paquete de §4 (~+296 transitorio).
  Prerrequisito de secuencia: v5 DESPUÉS de Ola 3 (espejo brain de v4,
  pendiente).
