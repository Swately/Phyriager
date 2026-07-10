# MOVEMENT_CATALOG_IMPLEMENTATION_STRATEGIES — sitios de edición + validación por estrategia

**Status:** `designed`. **Tier:** 1 (ver el header del
[`MASTER_PLAN`](MOVEMENT_CATALOG_MASTER_PLAN.md) para la clasificación y el
trigger de elevación a T2).
**Registered in:** [`../FORMAL_DOCUMENTS_REGISTER.md`](../FORMAL_DOCUMENTS_REGISTER.md).

**Disciplina de anclaje (mandato de referencia verificable, FDP):** los sitios
brain-side citados abajo fueron verificados de primera mano esta sesión
(`Recovery.hpp`, `AgentBlackboard.hpp`, `SurvivalDrives.hpp`, `EventLog.hpp`,
`ToolCatalog.hpp`, el árbol `brain/{include,src,tests}` listado). Los sitios del
mod y del grifo se citan vía el inventario **[ABI]** (apéndice A del MASTER_PLAN),
auditoría de primera mano de 2026-07-10 con file:line. Números de línea de `.cpp`
no leídos esta sesión no se citan — el implementador grepa el símbolo. Cero
referencias fabricadas.

---

## S1 — MotionScript core (`brain/{include/voyager/MotionScript.hpp, src/MotionScript.cpp}` NUEVOS) — P0

**Formato de script (PODs D-4/D-8, estilo de los PODs existentes en
`brain/include/voyager/pods/ActionPods.hpp`):**

```cpp
enum class GateKind : std::uint8_t {
    None, TimeoutOnly,
    DeltaYBelow, DeltaYAbove,      // caída / ascenso (delta-pos por tick, ventana N)
    OnGroundInferred,              // |delta-y| < eps sostenido M ticks (la percepción NO da onGround)
    SpeedBelow, PosWithin,         // vel / llegada
    AirBelow, HealthBelow, FoodAbove,   // vitals
    InvHas, HoldingItem,           // inventario / mano
};
struct GateSpec  { GateKind kind; float a, b; std::uint16_t item; };  // parámetros crudos
struct MotionStep {
    std::uint16_t max_ticks;       // timeout OBLIGATORIO del paso (ticks de brain)
    std::uint16_t field_mask;      // qué campos de RawCommand posee este paso (bit por campo)
    // valores comandados (espejo parcial de RawCommand; solo los del mask se aplican):
    std::uint8_t  attack, use, has_move, jump;   // jump inerte hasta P1 (campo hoy muerto, [ABI] §1)
    float         yaw, pitch, move_x, move_z;
    std::uint16_t hold_item; std::uint8_t hold_slot_bits;
    std::uint8_t  pulse;           // 1 = de-dupe por seq (patrón PLACE): espaciado ≥2 ticks forzado por el executor
    GateSpec enter, success, abort;  // entrada (espera acotada) / éxito / aborto honesto
};
inline constexpr std::size_t kMaxScriptSteps = 8;
inline constexpr std::size_t kMaxScripts     = 32;
struct MotionScriptDef {
    std::uint16_t id; char name[24];
    std::uint8_t  n_steps; std::array<MotionStep, kMaxScriptSteps> steps;
    float p0, p1, p2;              // slots de parámetros formales (N2: altura/dirección/longitud)
};
struct MotionScriptState {         // default-construible, como RecoveryState (Recovery.hpp:41-42)
    std::uint16_t active_id; std::uint8_t step; std::uint16_t ticks_in_step;
    float urgency_lease;           // urgencia del drive solicitante mientras el script corre
    // snapshot de referencia para gates delta (y base, pos base, tick base)…
};
```

- **Executor:** `motionscript::step(const RawPerception&, MotionScriptState&,
  RawCommand&, EventLog&) noexcept` — evalúa gates, aplica los campos del
  `field_mask` del paso activo, avanza/aborta. Zero-alloc, sin heap, un solo
  bump de seq por tick como máximo (regla §1.4 del MASTER_PLAN, ASERTADA en
  tests, no confiada).
- **Invariante de pulsos:** si `pulse==1`, el executor impone ≥2 ticks de brain
  desde el último bump antes de emitir (mitiga la sobreescritura <50 ms del
  canal latest-value, [ABI] §3).
- **Integración a arbitración (D-12 — un drive más, no framework paralelo):**
  un slot POD `ScriptRequest {script_id, p0..p2, urgency}` en `AgentBlackboard`
  (mismo patrón de los slots existentes); el dispatch del brain (donde hoy
  despacha el acto de máxima urgencia insatisfecha, patrón documentado en
  `SurvivalDrives.hpp:6-8`) activa el script con la urgencia del solicitante;
  **preempción**: cualquier urgencia estrictamente mayor que `urgency_lease`
  (el veto de supervivencia `arb::URG_AIR=95` etc., `AgentBlackboard.hpp:85-130`)
  aborta con outcome=aborted y suelta los campos. El cableado del brain loop lo
  hace el supervisor (mismo protocolo que B1: los módulos no editan
  `phyriager_brain.cpp`).
- **Catálogo:** tabla `std::array<MotionScriptDef, kMaxScripts>` poblada en frío;
  el registro para el tier LLM sigue el patrón FR-3 ya consumido
  (`phyriad::catalog::ToolRegistry`, `ToolCatalog.hpp:11,22-30`) — una tool
  `motion_script(id, params)` registrada junto a las action-tools existentes,
  no un registry nuevo.
- **Telemetría (D-16, kinds pinned):** reutiliza `prim_s`/`prim_e`
  (`EventLog.hpp:18-19`) con `prim="ms:<name>"`; el `why` del `prim_e` lleva el
  gate que disparó (`"abort:AirBelow@step2"`). Sin kind nuevo salvo necesidad
  demostrada.
- **Tamaño estimado:** hpp ~250 líneas; cpp ~450; total S1 ~700 (target, no
  medición).

## S2 — Harness de fixtures + ChannelSim (`brain/tests/voyager_motionscript_test.cpp` NUEVO) — P0

- Mismo estilo que los tests voyager existentes (`voyager_recovery_test.cpp`,
  MockWorld en `brain/include/voyager/MockWorld.hpp`): fixtures deterministas =
  secuencias de `RawPerception` sintéticas (caída, agua, pozo) + aserciones
  sobre la secuencia de `RawCommand` emitida.
- **ChannelSim (la pieza nueva):** modelo determinista del canal latest-value —
  buffer de 1 comando, "poll del mod" a fase configurable (0..49 ms sembrada),
  detección de seq perdido por sobreescritura. Aserta los dos invariantes duros:
  ≤1 seq-bump por tick y cero pulsos perdidos bajo TODA fase de poll con el
  espaciado ≥2 ticks; y DEMUESTRA (test negativo) que sin el espaciado los
  pulsos se pierden — el muro del MASTER_PLAN §6 queda testeado, no narrado.
- Gates delta-y: fixture de caída con jitter ±1 tick sembrado ⇒ el gate dispara
  dentro de la ventana declarada.
- **Tamaño estimado:** ~450 líneas + fixtures.

## S3 — Scripts P0 (datos + predicados; cero mod) — P0

1. **`ms:mlg_bucket`** — enter: `DeltaYBelow` sostenido (caída real, no step-down);
   pasos: (1) `hold_item=water_bucket` + `pitch=+90`; (2) hold `use=1` en el
   tramo final (trigger por delta-y acumulado + margen — ver muro §6 del
   MASTER_PLAN: SIN raycast-al-suelo verificado, el implementador verifica
   primero qué da `vision[55]` hacia abajo); (3) re-recogida: `use` sobre la
   fuente + gate `InvHas(water_bucket)`. Abort: `InvHas(bucket)==false` al
   entrar (aborto honesto inmediato).
2. **`ms:melee_chain`** — press-edges espaciados a `ceil(20/attack_speed)+1`
   ticks del arma en mano (tabla S6); entre swings, `move_z<0` (kite). Nota
   honesta: el cliente YA gatea el pulso a cooldown ≥0.9
   ([ABI]: `PhyriagerClient.java:178-187,216-225`) — el script hace que los
   edges NO se desperdicien (cada toggle 0→1 del brain llega cuando el arma
   está cargada), no inventa un gate nuevo.
3. **Descenso seguro** — NO es un script nuevo: es (a) un guard transversal del
   executor (delta-y acumulado > umbral sin `ms:mlg_bucket` activo ⇒ señal a
   blackboard) + (b) preferencia de maniobra ya existente
   (`Maneuver::StaircaseDown/ControlledDrop`, `Recovery.hpp:31`) sobre vertical.
   COORDINAR con el fix en vuelo de task #7 (trampa locomotriz + escape
   vertical) antes de tocar Recovery — D-16, un solo dueño.
4. **`ms:swim_out` (DEGRADADO hasta P1)** — `has_move` hacia la celda de tierra
   más cercana del mapa local + confiar el ascenso al auto-jump cliente en agua
   ([ABI]: `PhyriagerClient.java:162,195`); gate de éxito `OnGroundInferred`;
   se reporta y telemetría como degradado. En P1 se le añade `jump=1` comandado
   y deja de serlo. Adición por ranking [DAG] #2 (la mayor pérdida histórica).
- **Tamaño estimado:** los 4 = entradas de tabla + ~6 predicados nuevos en el
  evaluador de gates; ~250 líneas netas.

## S4 — Batch de mod P1 (UN jar, con los ítems ya encolados fan-v2/dead-man/hardness) — P1

Sitios por [ABI] §4 (auditoría de primera mano; el implementador re-verifica
línea exacta al editar):

- **(a) Honrar `jump`:** leer offset 9 en `Voyager.applyCommand` → volatile
  `cmdJump`; OR en el `keyJump.setDown` de las ramas A/B del cliente. ~10
  líneas, 2 archivos, cero cambio de ABI (campo contratado desde v1).
  Maintenance.
- **(b) `sneak`:** byte `_pad[3]@29` (`ShmChannels.hpp:304`) → decode +
  `keyShift.setDown`. ~25-30 líneas ambos lados.
- **(c) `sprint`:** byte @30. **Decisión pinned aquí (riesgo §7 fila 6 del
  MASTER_PLAN): semántica de 2 bits — `00` heurística cliente (hoy), `01`
  forzar ON, `10` vetar OFF** — el brain puede forzar Y vetar sin perder el
  default; el heurístico actual (`PhyriagerClient.java:164-165,197` vía [ABI])
  queda como caso `00`.
- **(d) place-at-feet-en-salto:** `PhyriagerClient.java:297` —
  `p.onGround() || cmdJump` SOLO cuando el salto es comandado; el gate onGround
  del MINING (`:239,243`) se conserva intacto. ~5-10 líneas; requiere (a).
- **(e) opcional jump-pulse-por-seq:** byte @31 — salto de 1 client tick
  de-dupeado por seq (patrón PLACE), la pieza que habilita pillar-jump robusto
  en P2. Misma ceremonia que (b).
- **Ceremonia:** FR ligero (action-extension, clasificación [ABI] adoptada en
  MASTER_PLAN §3) + ratificación del operador + bump `kChannelVersion` 3→4
  (`ShmChannels.hpp:354-365` vía [ABI]) + relaunch coordinado. `sizeof(112)` y
  todos los offsets INTACTOS — el `static_assert` existente lo aserta en
  compile-time.
- **Validación:** el brain v3 rehúsa attach a v4 (observado, no asumido); smoke
  en vivo por campo (salto observable en delta-y; sneak visible en
  `RawVitals.sneaking`; sprint forzado/vetado observable en velocidad); los
  tests de Recovery que hoy pasan contra el campo muerto
  (`voyager_recovery_test.cpp:97-431` vía [ABI]) se re-corren con ejecución
  real.
- **Tamaño estimado:** ~80-100 líneas totales entre `ShmChannels.hpp`,
  `Voyager.java`, `PhyriagerClient.java` + los ítems ya encolados del batch
  (fuera de este plan, mismo jar).

## S5 — Técnicas P2 (post-batch) — P2

- **Pillar-up vivo:** cero código nuevo previsto — `Maneuver::PillarUp` ya es
  closed-loop brain-side (`Recovery.hpp:28-34,55-61`: base-y + head-clear, no
  replay temporizado); estaba mod-gated por (a)+(d). Gate: pozo ≥10 en vivo sin
  tp. Si (e) shipped, la variante pulso-por-seq entra como script
  `ms:pillar_jump` (jump+place en un client tick, mod-side).
- **`ms:sneak_bridge`:** sneak ON + avanzar al borde + place PLACE-pattern +
  repetir; gate por paso `OnGroundInferred` + conteo de bloques del inventario.
  Nether-ready: fixture completo YA en P2, activación cuando el DAG lo pida
  ([DAG]: valor cero hoy, necesario en Nether/End) — declarado + fixture, sin
  estreno prematuro.
- **`ms:sprint_jump`:** sprint forzado (S4c) + jump comandado a distancia del
  gap (gap ≤4, toolkit §2 del plan de locomoción); fixture de gap en MockWorld.
- **Head-hitter túnel:** parámetro de geometría del minado existente (túnel
  2-alto con retorno conocido) más que script nuevo — se implementa donde viva
  el minado direccional (Mining/ObtainExecutor; el implementador ubica el
  dueño real primero), con el guard de descenso de S3.3.
- **Tamaño estimado:** ~300 líneas netas + fixtures.

## S6 — Datos de timing (`brain/data/combat_cooldowns_<ver>.json` NUEVO) — P0

- Harvest de atributos de ataque por arma desde el jar (extensión mínima del
  patrón `tools/harvest` del
  [`ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES §S1`](ADVANCEMENT_GRAPH_IMPLEMENTATION_STRATEGIES.md));
  filas no presentes en el jar → wiki con `source:"wiki"` (D-13, V2 hasta
  oráculo). Cargada en frío a tabla `kMax`-bounded; consumida por
  `ms:melee_chain`.
- **Validación:** spot-check ≥5 armas vs wiki; el test de S2 usa la tabla real.

## S7 — Crecimiento P3 (el catálogo bajo FR) — P3

- Los slots `p0..p2` de S1 hacen la parametrización N2 nativa:
  `bridge(dirección, longitud)`, `tower(altura)` = generalizaciones de pares de
  scripts con la misma forma, levantadas como FR por el Q-gate de
  `PHYRIAGER_FR.md` — nunca añadidas silenciosamente.
- Gate de admisión (VISION.md): consume solo percepción contratada + emite solo
  acciones de jugador + oráculo en vivo + Q-gate. `kMaxScripts=32` es el techo
  D-4; subirlo es un cambio explícito, no un push_back.

---

## Orden de implementación

1. **S1 + S2 juntos** (el executor sin harness no es afirmable) → gate de
   fixtures verde.
2. **S6** (tabla de cooldowns; barata, desbloquea melee).
3. **S3** (los 4 P0) → gates en vivo de P0.
4. **Pausa de ratificación:** FR action-extension al operador → **S4** (el
   batch, UN jar) → smokes ABI/campo.
5. **S5** (P2, por el orden del ranking: pillar → sprint-jump → head-hitter →
   sneak-bridge-fixture).
6. **S7** continuo.

Total estimado del plan: ~1 800-2 200 líneas nuevas brain-side + ~100 en el mod
(targets de diseño, no mediciones — se reportan reales al cierre de cada fase).

## Explícitamente fuera de alcance (rastreado en otro lado)

- Amendments de percepción (raycast-al-suelo, potion effects…) —
  PERCEPTION_CONTRACT §3, gated por operador. Este plan NO pide ninguno.
- TIM-class frame-precisos (shield/deflect/mace) — FRs futuros; S4(e) deja el
  mecanismo de pulso listo.
- SeenMap / walk-in-place nocturno — plan propio (task #5).
- El fix de trampa locomotriz + escape vertical EN VUELO (task #7) — S3.3
  coordina, no duplica.
- Dead-man del mod (dig sin cerebro, [DAG]/PAPER_NOTES §5) — ya encolado en el
  batch del mod, fuera de este plan; S4 solo comparte el jar.
