# RESEARCH_SYNTHESIS — the all-advancements vision research (2026-07-08)

**Status:** research synthesis, supervisor-reviewed. **Type:** informe (fork-internal
research record, not a Phyriad canon doc). **Provenance:** workflow
`phyriager-vision-research` (run `wf_30940dd6-8d8`): 15 agents — 8 research fronts
(6 web + 2 first-hand local code audits), adversarial verification pass re-fetching
primary sources, Opus synthesis. Raw per-front corpus: [`research/`](research/).

**Verification levels (honesty header):**
- Claims marked **[CONFIRMADO]** were re-fetched first-hand from the primary source
  by a dedicated adversarial verifier agent (delegated verification — V2).
- **2 claims REFUTED** by that pass and corrected herein: (1) VPT's scale numbers
  (real: 0.5B-param foundation model; ~70k h are *internet* video, contractor video
  ~4,500 h; the "230k h RL" figure appears nowhere in the paper) — VPT's *position*
  as the pixels-only/native-input precedent stands; (2) the 1080 Ti FP16 GFLOPS
  figure was misattributed to a specific SKU page (the 1:64 Pascal ratio and order
  of magnitude are correct).
- Single-source / unverified claims are declared in §6 — do not launder them as
  facts downstream.

The six sections below are the synthesis verbatim (supervisor-reviewed against the
front corpus).

---
## Lista de necesidades — de abajo-arriba (clases-de-capacidad del DAG × auditoría del grifo front 7 × lecciones SOTA)

Base de derivación: las 126 advancements de Java 26.2 se descomponen en clases de capacidad (NAV-S/U/N/E, MINE, CRAFT, SMELT, CMB-M/R/B, BREW, ENCH, TRADE, BREED, FARM, FISH, RIDE, EXP-B, EXP-S, RS, TIM). Cruzándolas con lo que el grifo ya entrega (front 7) y con la lección central de GITM/DEPS (el techo lo pone la **expresividad de la capa de acción**, no el tamaño del planner — GITM llegó a 262/262 tech-tree y 67.5% diamante con GPT-3.5 congelado + scripts) resulta esta lista.

### Capa PERCEPCIÓN
- [EXISTE] Vitals propios (health, food, air, armor, xp_level, on_fire, sprint/sneak), posición/yaw/pitch, bioma, luz, clima, held item + durabilidad, `caps` — `RawVitals`/`RawPerception`.
- [EXISTE] Inventario/hotbar/gear/contenedor-abierto (sin gate, es HUD propio); visión FOV (55 rayos, 96 bloques); localmap 49³ + luz; audición por subtítulos.
- [FALTA] **Efectos de estado / pociones** (iconos buff/debuff del HUD). Bloqueante para *How Did We Get Here?* (34 efectos simultáneos) y *A Furious Cocktail* (17). Sin esto, las dos advancements de mayor dificultad son *inobservables* por el cerebro. Prioridad #1 de percepción.
- [FALTA] **Identidad fina de entidad (especie)**. Hoy 7 buckets coarse (ent::*). Necesario para *Monster Hunter*/*Monsters Hunted* (~41 mobs), *Two by Two* (~26 especies), *A Complete Catalogue* (11 gatos), *The Whole Pack* (9 lobos), variantes de rana. NOTA: esto es una *sub-restricción* del grifo, no una fuga — un humano ve la especie por silueta; añadirla DENTRO del gate FOV+LoS+luz existente es justo (ver fairness).
- [FALTA] **Barras de jefe** (Wither/Ender Dragon HP). Necesario para *Free the End*, *Withering Heights* → *Beaconator*. Va como TIER-B (gated por proximidad/dimensión), no TIER-A.
- [FALTA] **Dimensión (Overworld/Nether/End)**. Hoy solo `biome`. Barato, visualmente obvio; útil para lógica de ruta 3-dimensiones.
- [FALTA] **Encantamientos de ítems propios** (glint/nivel). Para *Very Very Frightening* (Channeling), *Over-Overkill* (mace Density/Breach), *Sky's the Limit* (elytra).
- [FALTA] **Lectura de progreso de advancements** — el cerebro no sabe cuándo ganó una. Recomendación front 8: leer `world/advancements/<uuid>.json` (verdad-de-tierra vanilla, gratis). Esquema por-criterio NO verificado aún (hueco).
- [PARCIAL] XP-bar fracción (hoy solo nivel entero); texto de action-bar / chat entrante / toasts de advancement (no hay canal de lectura, solo escritura `say`).

### Capa RUTINAS-MODOS TIER-0 (reflejo C++, sin LLM)
- [EXISTE] Obtain-primitives mine/craft/smelt (RecipePlanner + RecipeManager real, FR-SMELT v2); navegación DIGNAV + localmap; drivers survival/shelter/threat; ProgressWatchdog (StallReason).
- [PARCIAL] Combate melee/ranged (comando attack/use + threat driver existen; falta rutina de puntería de largo alcance para *Sniper Duel* ≥50 bloques, *Bullseye* ≥30).
- [FALTA — clase TIM, candidatas al reflejo real-time de milisegundos] bloqueo-de-escudo (*Not Today*), deflexión de fireball (*Return to Sender*), tiro perforante multi-mob (*Arbalistic* 5, *Two Birds* 2 phantoms), smash de mace tras caída (*Over-Overkill*), control de caída bajo Levitation (*Great View*), tridente Channeling con timing de rayo (*Very Very Frightening*), Wind Charge launch. El planner LLM NO puede darles reacción frame-level.
- [FALTA] BREW (rutina de brewing stand), ENCH (mesa de encantar), TRADE (aldeanos), BREED/tame, FISH, RIDE (strider/boat), FARM completo — no evidenciados en la auditoría; asumir [FALTA] hasta verificación de primera mano.

### Capa PLANIFICACIÓN LLM LOCAL (Fast Mind)
- [PARCIAL] Planner local ya existe (VoyagerPlannerLogic) seleccionando/parametrizando modos.
- [FALTA] Catálogo de rutinas descrito a **nivel-goal** (no atómico, no entidad) con precondición/postcondición — la prueba controlada Goal-Oriented-Graph muestra 72.3% vs 0% cuando se fragmenta a nivel-entidad. Añadir docstring name+one-liner siempre-residente + schema JSON completo solo al seleccionar (progressive disclosure, crítico en el budget de contexto de la 1080 Ti).
- [FALTA] Decodificación con **gramática GBNF** que fuerce JSON/tool-call sintácticamente válido (única palanca fuerte de fiabilidad para un modelo 4-8B; sub-7B emite tool-calls malformadas más allá de single-step).

### Capa TIER ESTRATÉGICO (Slow Mind, API frontier — aún no existe)
- [FALTA] Todo. Ver `stack_llm_recomendado`: invocación event-driven (milestone/stall/low-confidence), handoff asíncrono no-bloqueante, gate de presupuesto duro, prompt-cache de 1h sobre bloque estático, digest-de-estado compacto.

### Capa TELEMETRÍA
- [PARCIAL] Único artefacto estructurado: `phyriager_mind.json` sobrescrito ~2 Hz, sin historia.
- [FALTA] **Log append-only (JSONL)** — prerequisito de cualquier replay post-mortem (patrón Voyager EventRecorder). Sin esto, ninguno de los 3 fallos nombrados (muere de noche / loop nav / stall de descenso) es diagnosticable a posteriori.
- [FALTA] **Serializar el StuckSignal ya computado** (level, StallReason, escalated_urg) — dato descartado cada tick; costo cero, valor máximo.
- [FALTA] **Hook de muerte** (Fabric server-side death event + DamageSource/killer). Cero infraestructura hoy; `world/stats/<uuid>.json` (`minecraft:killed_by`) da verdad-de-tierra parcial gratis.
- [FALTA] Audit-record por invocación de LLM (tick, tier decisor, input digest, output) en vez de prints truncados a stderr; contadores attempt/success por rutina (patrón completed/failed_tasks.json).
- [FALTA — bug] Repuntar la ruta de escritura de `mind.json` (hoy apunta a `G:/phyriad/...`, no al fork `G:/Phyriager/...`; ambos archivos rancios desde 2026-06-03).

### Capa INFRAESTRUCTURA / HOT-RELOAD
- [EXISTE] Guardia ABI por canal (magic+version, `SchemaMismatch` ruidoso; supervisor reconstruye mod+brain juntos).
- [EXISTE] Modelo de crecimiento offline bajo FR-gate + hot-restart del cerebro sin reiniciar el juego (validado como superior al loop de auto-autoría de Voyager/JARVIS-1, que Phyriad prohíbe por diseño).
- [FALTA] Linter offline pre-FR de duplicados por similitud de embedding (θ≈0.9, patrón GoG) integrado al FR-gate, como sugerencia al revisor — NUNCA como mutación autónoma en runtime.
- [FALTA — limpieza] Marcar `voyager_jni.cpp` como referencia-histórica (código muerto, no compilado, colisiona símbolos JNI).


---

## Contrato de percepción TIER-A/B/C recomendado (reconciliando front 4 con lo que el grifo ya entrega, front 7)

**Marco de fairness (framing correcto):** Phyriager corre en singleplayer PvE → el debate "bot = trampa" (Baritone/Hypixel) es sobre justicia hacia *otros humanos* en un servidor, estructuralmente inaplicable. La vara que SÍ aplica es la norma académica de equivalencia-humana MineRL/VPT/MineDojo (sin peeking de estado privilegiado, sin capacidad fabricada) — que Phyriad ya sostiene por su propia disciplina de verificabilidad. Precedente fuerte: MineDojo separa su baseline no-privilegiado (RGB, voxels 3×3×3, inventario, vitals, posición, bioma/luz) de sus voxels-largos/lidar "restricted in favor of fairness" (= X-ray/ESP) — casi exactamente el split A/C, de un paper cuyos autores usaron la palabra "fairness".

### TIER-A — estructurado libre, sin gate (auto-referencial al jugador: HUD/F3/GUI abierta)
health; hunger (**solo el entero visible** — NO exponer saturation/exhaustion, floats ocultos); armor; **xp_level + fracción de la barra** (NO el total crudo de puntos XP, nunca mostrado); inventario/hotbar/gear/offhand (id, count, durabilidad) cuando la pantalla es abrible bajo demanda; held main/off; **iconos de efecto de poción + tiempo restante**; XYZ/bloque/chunk + facing + yaw/pitch + dimensión + bioma + luz-a-los-pies + día (todos F3, paridad-debug); contenido de la GUI abierta (crafting/horno/cofre/trade).

**Ya entregado (EXISTE):** casi todo TIER-A. **Trampa a evitar:** el grifo ya es correcto en no exponer saturation ni XP crudo; mantenerlo así.

### Lista de ENMIENDA — campos HUD faltantes SEGUROS de AÑADIR al contrato
1. **Efectos de estado/pociones** — es HUD (esquina sup-der), hoy ausente en `RawVitals`. AÑADIR a TIER-A. Bloqueante para *How Did We Get Here?* / *A Furious Cocktail*.
2. **Fracción de barra XP** — completar el `xp_level` entero. TIER-A.
3. **Dimensión id** — hoy solo `biome`. Visualmente obvia. TIER-A.
4. **Encantamientos de ítems propios** (glint/nivel) — HUD del propio inventario. TIER-A.
5. **Texto de chat entrante / toasts de advancement / action-bar** — un humano los lee en pantalla. AÑADIR canal de lectura. TIER-A (para chat/action-bar); el estado real de advancements léase de `world/advancements/<uuid>.json`.
6. **Estado de sueño/respawn/bed-spawn** — TIER-A.
7. **Especie fina de entidad** — hoy colapsada a 7 buckets. Esto NO es una fuga sino una **sub-restricción**: un humano distingue vaca/oveja/villager y zombie/skeleton por silueta. AÑADIR la especie fina PERO **dentro del gate TIER-B existente** (FOV+LoS+luz), no incondicional.
8. **Barra de jefe (Wither/Ender Dragon HP)** — AÑADIR, pero como **TIER-B** (gated por la condición vanilla exacta de proximidad/dimensión que hace aparecer la barra), no TIER-A: es HUD *proximity-gated*.

### TIER-B — visible solo bajo condición (gate = como el propio F3 "Targeted Entity/Block": single-raycast, NO omnisciente)
(i) tipo/identidad de entidad — gate = raycast del crosshair la toca ∧ dentro de render distance ∧ luz suficiente; (ii) posición aproximada de entidad — mismo gate, solo lo que está en el frame renderizado, no persistido tras salir de vista; (iii) identidad/estado de bloque no-crosshair — gate = la cara del bloque está realmente renderizada (no ocluida) y con luz adecuada; (iv) info de sonido (qué sonó, rumbo grueso `<`/`>`) — gate = el sistema vanilla de subtítulos realmente lo dispararía (respetando fade y el corte de distancia 1.20.3); (v) barras de jefe — gate = la condición vanilla exacta.

**Ya entregado:** el grifo aplica gate FOV (cos 0.40) + LoS clip + oscuridad (brightness<4 de noche) a entidades, y gate de identidad-fina de bloque a 24 bloques. Correcto.

### Fugas del grifo que DEBEN gatearse (front 7)
1. **`vision[].cat` (categoría coarse de bloque) sin límite de distancia NI gate de luz** — a 96 bloques o en oscuridad total el cerebro aún distingue ORE vs STONE vs LOG a fidelidad plena, imposible para un humano. Es la fuga de visión más fuerte. AÑADIR gate de oscuridad + considerar coarsening por distancia (la identidad-fina `block_id` sí está gated a 24 bloques; alinear).
2. **Asimetría de oscuridad** — entidades requieren luz≥4 de noche, pero el abanico de visión de bloques nunca lee luz. Codificar la regla como deliberada o corregir la asimetría (front 7 recomienda añadir el gate a `castVisionRay` para consistencia con FR-HONESTVISION).
3. **Audición sin cap explícito de distancia** — la honestidad descansa solo en el culling implícito del motor de sonido vanilla. AÑADIR un cap explícito en `PhyriagerSound.record` (espejo del patrón de gate explícito FOV/interact/localmap).
4. **`px/py/pz` y `yaw/pitch` a precisión float** — visible solo vía F3 (toggle vanilla estándar, no un mod). Es paridad-debug defendible, pero **clasificarla explícitamente** en el contrato como decisión deliberada, no dejarla implícita.

### TIER-C — prohibido (nunca visible bajo condición vanilla alguna; precedente directo: privileged-obs de MineDojo + no-peeking de MineRL)
Identidad de mineral/bloque tras geometría no-rota (X-ray, universalmente trampa, baneable en servers); roster completo de entidades con coords exactas a través de muros/luz (ESP = lo que da el lidar privilegiado de MineDojo); **HP numérico exacto de cualquier mob no-jefe** (vanilla nunca lo expone, ni F3); contenido de contenedores no-abiertos; localización de estructuras derivada de seed/generación; total crudo de XP y saturation float; cualquier campo de conveniencia-de-research sin análogo humano real.


---

## Stack LLM recomendado para la 1080 Ti + cableado de 3 tiers

**Restricciones duras del hardware (Pascal GP102, cc 6.1, 11 GB, sin tensor cores):** FP16 ~1:64 de FP32 (≈177-180 GFLOPS — la cifra 177.2 fue mal-atribuida a un SKU específico pero el ratio 1:64 y el orden de magnitud son correctos, verdict); ancho de banda 484 GB/s [CONFIRMADO, techpowerup]. **Runtime: solo llama.cpp/Ollama.** vLLM requiere cc≥7.0 (dep flash-attention) — 3 fuentes primarias convergen en "no soportado, usuarios se rinden"; NO invertir tiempo. exllamav2 sin soporte Pascal confirmado. Ollama soporta cc 5.0+ (driver 570+). Bug: flash-attention de llama.cpp en Pascal usa fallback "vec" (sin tensor) y **crashea >~24K contexto** → mantener contexto modesto. Fuentes: github.com/vllm-project/vllm/issues/963,19542; docs.ollama.com/gpu; github.com/ggml-org/llama.cpp/issues/22032.

**tok/s reales (planificar con el número real, no el bench):** bench crudo 1080 Ti Llama-2-7B Q4_0 = tg128 ~62 tok/s [CONFIRMADO, llama.cpp discussions/15013]; pero generación real Ollama en GTX 1080 (más débil que la Ti) = Qwen3-8B 31.74 / Llama3.1-8B 34.64 tok/s [CONFIRMADO, xda]. **Fiabilidad tool-calling:** sub-7B emite tool-calls malformadas más allá de single-step (PromptQuorum ~3000 llamadas); incluso 1-3B fine-tuneados topan ~65.74%/55.62% BFCL (TinyLLM arXiv:2511.22138). Como el planner solo selecciona/parametriza modos fijos (mayormente single-step), 4-8B con GBNF-grammar es el piso pragmático.

### OPCIÓN A — par co-residente siempre-caliente (default recomendado)
MiniCPM-V-4.6 (~1.2B, archivo Q4_K_M del LM 529 MB + mmproj, <1.5 GB total) como VLM de vistazo permanente + **Qwen3 4B** (Q4_K_M ~2.5-3 GB) como planner permanente. Pesos combinados ~4-4.5 GB → ~6.5 GB libres para KV, OLLAMA_MAX_LOADED_MODELS=2 sin swap jamás. Planner envuelto en gramática GBNF derivada del schema de tools + schema lo más shallow/single-step posible. **Latencia estimada:** ~2-4 s end-to-end para el planner 4B (extrapolado de 30-65 tok/s; medir en-repo antes de comprometer combate). Trade-off: el backbone ~0.8B de MiniCPM-V-4.6 es muy inferior al MiniCPM-V-2.6 8B (OpenCompass 65.2) → fidelidad de escena en frames complejos no verificada; tratarlo como el vistazo rápido, no la fuente-de-verdad.

### OPCIÓN B — tier estratégico periódico con swap secuencial
Cuando A marca ambigüedad, cold-swap a Qwen2.5-VL-7B-Instruct Q5_K_M (5.4 GB [CONFIRMADO]) o Qwen3-VL-8B para una lectura de alta fidelidad, luego swap-back. **NO co-reside con planner 8B** (5.4+~6 GB+KV > 11 GB) → secuencial, gated por keep_alive corto. **Latencia de swap NO medida (hueco)** — presupuestar empíricamente antes de usar en algo latency-sensitive.

### OPCIÓN C — VLM al iGPU AMD vía Vulkan, liberando 11 GB para el planner
Números Vulkan iGPU: 7B Q4 12-20 tok/s, 3B Q4 30-50 tok/s (Radeon 780M RDNA3 — el iGPU real del rig NO está identificado, hueco). Deja Qwen3 8B (~6 GB) solo en la 1080 Ti con máximo headroom de KV. Aísla dominios de fallo VLM/planner; costo = VLM más lento + arquitectura iGPU no verificada.

### Cableado de 3 tiers (patrón HLA, arXiv:2312.15224, mapeo 1:1)
- **Tier 0 REFLEX** = C++, continuo ms-scale (esquivar, path, hazard) = "Executor".
- **Tier 1 TÁCTICO** = LLM local Ollama, cadencia media, emite macro-goals/selección-de-modo (no acciones crudas) = "Fast Mind".
- **Tier 2 ESTRATÉGICO** = API frontier, invocado raro y **asíncrono** = "Slow Mind".

**Triggers (event-driven, NO polling):** (1) milestone (advancement ganada/fallada — curriculum de Voyager); (2) stall/anomalía (el **StallReason del ProgressWatchdog ya computado** — costo cero); (3) baja confianza del táctico (cascada FrugalGPT/RouteLLM); (4) timer-backstop de staleness. Todo subordinado al gate de presupuesto.

**Handoff asíncrono (RAE+UPOM / AgileThinker — su resultado concurrente>reactivo-solo>planning-solo es soporte empírico directo):** disparar la request en canal de fondo, Tier 0/1 sigue ejecutando el plan-vigente, mergear la respuesta como parche-prioritario cuando aterrice (5-90 s por latencias medidas). Coalescer llamadas duplicadas.

**Mecanismo de presupuesto:** cap duro $/token por hora/día en el orquestador C++ (patrón LiteLLM `max_budget_per_session`) ANTES de disparar; degradar a táctico-solo + auto-crítica Reflexion local cuando se agote. **Prompt-cache Anthropic:** breakpoint `ttl='1h'` (sin beta header) al final del bloque ESTÁTICO grande (árbol de advancements, conocimiento crafting, playbook) → 0.1× en lecturas, mín 1024 tokens; digest dinámico pequeño sin cachear después. Batch API 50% off (apila con cache) solo para trabajo diferible (curriculum/review overnight). **Modelo default:** Sonnet-5 ($2/$10, →$3/$15 tras 2026-08-31) / GPT-5.4 ($2.50/$15) con reasoning bajo para llamadas rutinarias; reservar Opus 4.8 ($5/$25) / GPT-5.5 ($5/$30) high-effort para pocas decisiones duras — coincide con la convención de presupuesto del operador y con el cliff de latencia (no-reasoning ~5-20 s vs high-effort 30 s-varios min, tolerable solo async).

**Digest de estado (LLM-State, arXiv:2311.17406):** JSON compacto — advancements ganadas/faltantes, resumen inventario, posición/bioma/tiempo, goal-stack, últimos-N eventos, y solo la lista de amenazas *perception-gated* (honesta FOV/luz). Bloque dinámico pequeño (<2-8k) tras el estático cacheado.


---

## Mapa del DAG de advancements (Java Edition 26.2)

**Total: 126** [CONFIRMADO por doble WebFetch + suma interna 16+23+9+47+31=126]. Distribución por tab: Minecraft **16**, Nether **23**, The End **9**, Adventure **47**, Husbandry **31**. Fuente: minecraft.wiki/w/Advancement.

**Naturaleza del DAG:** el campo "parent" es relación de **display/árbol**, no un lock de código (cada trigger dispara independiente). Los chokepoints abajo son dependencias prácticas de gameplay, no locks forzados.

### Chokepoints
- **Raíces de tab** (Minecraft/Nether/End/Adventure/Husbandry) = casi gratis, agrupación UI, no gates de dificultad. No presupuestar tiempo de planner en ellas.
- **Acquire Hardware / Isn't It Iron Pick** (tab Minecraft) = el chokepoint de recursos más importante del grafo entero: pico de hierro → diamante (Diamonds!/Enchanter) y obsidiana → We Need to Go Deeper → **todo el tab Nether (23)** → Eye Spy → The End? → **todo el tab End (9)**.
- **Monster Hunter** (Adventure) = hub de 6 hijos directos, ~9 descendientes (todas las de kill melee/ranged).
- **Minecraft: Trial(s) Edition** (Adventure) = único gate a todo el contenido de Trial Chamber (6 descendientes).
- **Free the End** (The End) = gate del tab End post-dragón (elytra, huevo, End City); único chokepoint que exige el jefe canónico final.

### Las ~10 más difíciles (consenso comunidad + complejidad de trigger) con clases de capacidad
1. **How Did We Get Here?** (Nether, oculta) — 34 efectos de estado simultáneos [CONFIRMADO 34]. BREW+TIM+CMB-B(varios)+FARM. Requiere arena preparada (beacon+conduit+warden+breeze+pociones) en una ventana temporal solapada. Pick #1 universal.
2. **Cover Me in Debris** (Nether) — set netherite completo. MINE+SMELT+CRAFT. Grind de rareza de Ancient Debris.
3. **Adventuring Time** (Adventure) — visitar **54 biomas** Overworld [CONFIRMADO 54]. EXP-B+NAV. Grind de exploración/seed.
4. **Arbalistic** (Adventure, oculta) — 5 mobs únicos de un tiro de ballesta. CMB-R+TIM.
5. **Two Birds, One Arrow** — 2 phantoms de una flecha perforante. CMB-R+TIM.
6. **Monsters Hunted** — matar los ~41 mobs hostiles. CMB-M/R+EXP-B+NAV-N/E (roster de 3 dimensiones).
7. **A Complete Catalogue / The Whole Pack** — 11 variantes de gato / 9 de lobo. BREED+EXP (spawns bioma/village-locked).
8. **Sniper Duel / Bullseye** — kills de precisión de largo alcance (≥50 / ≥30 bloques). CMB-R+TIM.
9. **Great View From Up Here** (End) — 50 bloques de Levitation de Shulker y sobrevivir. NAV-E+CMB-R+TIM.
10. **Over-Overkill** — 100 HP de daño en un smash de mace. CMB-M+TIM (build-dependiente).

**Casi-imposibles:** NINGUNA confirmada imposible en solo-survival sin cheats — la categoría "All Advancements" activa de speedrun.com (runs ~51 min a ~15 h, sin cheats) prueba que el set completo es solo-completable. *How Did We Get Here?* y *Adventuring Time* son de tiempo/setup no-acotado, no bloqueadas. **Punto novedoso honesto:** ningún sistema IA/hobbyist ataca la lista de advancements vanilla — todos miden ObtainDiamond/tech-tree-262-items. Phyriager bajo su frontera de honestidad sería un objetivo genuinamente novel (no como claim de publicación, solo hecho de scoping interno).

**Reparto por tier:** clase **TIM** (timing-preciso) → tier reflejo C++ (el LLM no da reacción frame-level). Clases BREW/exploración-amplia/breeding-colección → planning LLM local + secuenciación estratégica (staging de 17-34 efectos, checklist de biomas, alineación de tiro multi-mob).

### Escalera de milestones natural que implica el DAG
- **Primeras 10 (early-tech):** Minecraft → Stone Age → Getting an Upgrade → Acquire Hardware → Suit Up → Isn't It Iron Pick → Hot Stuff/Ice Bucket → Diamonds! → We Need to Go Deeper (+ raíces gratis Adventure/Husbandry). Domina MINE/CRAFT/SMELT/NAV-S/U.
- **Mid-game (clusters):** entrada plena al Nether (fortress/bastion, blaze rods, wither skeleton skulls, striders), Local Brewery, cadena beacon (Withering Heights → Bring Home the Beacon → Beaconator), trading/villager (What a Deal!, Hired Help), Eye Spy → The End?, y el grueso de Adventure/Husbandry de farming/breeding trivial.
- **End-game (clusters):** Free the End + tab End completo (elytra, dragon egg, End City); luego los ~10 grinds duros (crawl de 54 biomas, roster de 41 mobs, variantes gato/lobo, ritual de potion-stacking, set netherite, combate-de-precisión) — el "long tail" que separa "beat the game" de "all advancements".


---

## Decisiones que solo el operador puede tomar (cada una con recomendación)

1. **Identidad fina de especie en el contrato de percepción.** ¿Añadir la especie exacta (hoy 7 buckets coarse)? *Recomendación: SÍ, dentro del gate TIER-B existente (FOV+LoS+luz).* Es una sub-restricción, no una fuga — un humano ve la especie por silueta; sin ella, Monster Hunter/Two by Two/variantes gato-lobo son inobservables. Bajo riesgo de fairness.

2. **Opción de stack LLM (A / B / C).** *Recomendación: A como default* (MiniCPM-V-4.6 + Qwen3 4B co-residentes, siempre calientes, cero swap). Escalar a **C** (VLM al iGPU vía Vulkan) solo si la fidelidad de escena del VLM 1.2B resulta insuficiente en test in-repo — pero primero identificar el iGPU real del rig.

3. **Cap de presupuesto del tier frontier ($/día o $/hora).** *Recomendación: cap duro en el orquestador C++, Sonnet-5/GPT-5.4 como default, Opus/GPT-5.5 solo para decisiones duras raras;* degradación graciosa a táctico-solo + Reflexion local al agotarse. Coincide con la restricción de presupuesto del operador (junio 2026 garantizado).

4. **Proveedor del tier estratégico (Anthropic vs OpenAI).** *Recomendación: Anthropic* — prompt-cache de 1h sin beta header sobre el bloque estático grande (árbol de advancements + playbook) da 0.1× en cada llamada dentro de la ventana, y coincide con la familiaridad del operador. OpenAI solo si se necesita la latencia sub-segundo de GPT-5.4-nano/mini para algo específico.

5. **Prioridad de las grind-advancements casi-imposibles.** ¿Atacar *How Did We Get Here?* / *Adventuring Time* ahora o diferirlas? *Recomendación: diferir a sub-proyectos-ritual dedicados* (arena preparada, ejecución en ventana tight); secuenciar primero la escalera de milestones (first-10 → mid-game → End) donde el reflejo C++ + planner local rinden.

6. **Aprobar el FR de telemetría (bug de ruta + log append-only + serializar StuckSignal + hook de muerte).** *Recomendación: SÍ, es barato y de valor máximo* — sin log persistente ninguno de los 3 fallos nombrados (muere de noche / loop nav / stall de descenso) es diagnosticable a posteriori. Repuntar la ruta de `mind.json` (hoy apunta a `G:/phyriad/...`).

7. **Gate de luz en el abanico de visión de bloques.** ¿Añadir el gate de oscuridad a `castVisionRay` (aceptar el costo) o documentar la asimetría como deliberada? *Recomendación: añadir el gate* para consistencia con el loop de entidades y con FR-HONESTVISION; la fuga actual (categoría de bloque a 96 bloques en oscuridad total) es la más fuerte del grifo.

8. **Planner fine-tuneado bespoke (estilo Odyssey LLaMA-3 sobre 390k QA del wiki).** ¿Entrenar/hospedar uno en la 1080 Ti? *Recomendación: diferir* — la restricción 11 GB/cc-6.1 lo hace una pregunta de factibilidad separada; el catálogo compilado + GBNF + Qwen3 4-8B es suficiente para el rol single-step del planner, y GITM prueba que el techo lo pone la capa de acción, no el planner.


---

## Huecos de investigación (crítico de completitud)

### Modalidades NO cubiertas por ningún front
- **Lectura de progreso de advancements y causa de muerte.** Ningún front investigó cómo el cerebro *sabe* que ganó una advancement o *por qué* murió. Front 8 propone leer `world/advancements/<uuid>.json` (existencia confirmada) y `world/stats/<uuid>.json` (`minecraft:killed_by`), pero **el esquema exacto por-criterio de advancements NO fue verificado de primera mano** (dos WebFetch fallaron, uno HTTP 402) — tratar como hueco, no cita. No existe hook de muerte en mod ni cerebro.
- **Chat entrante / toasts / action-bar / enchantment glint / boss-bar HP / dimensión.** Campos que un humano ve pero que el grifo no entrega; ningún front midió el costo/mecánica de añadir el canal de lectura.

### Claims que descansan en fuente única / extracción no verificada (baja confianza)
- **Odyssey** (números del benchmark long-term/dynamic/exploration): extracción PDF falló repetidamente; solo arquitectura/skill-count verificados. **EvoSkill** (auto-generalización): sin quotes directos, direccionalmente plausible, no confirmado. **MineEvolve** (Accept-predicate, 143 skills/191 remedies/1216 tokens/0.25s): pase único de extracción, corroborado vía HTML mirror pero sin doble-fuente independiente en el pase original.
- **OpenTelemetry GenAI span-tree, JARVIS-1 12.5%, escalado de latencia por reasoning-effort (10.5/28.8/65.6 s):** V2 (síntesis de búsqueda), re-fetchar antes de cualquier doc formal.
- **Números de barra-de-jefe** (Wither 24 chunks/3.5 bloques; Dragon 192 bloques de (0,192,0)): WebSearch-sintetizados, re-verificar contra minecraft.wiki/w/Bossbar directamente.
- **Baritone "solo loaded chunks, no ESP"** y **regla no-simulator-peeking de BASALT**: paráfrasis IA de README/PDF, no quote verificado carácter-a-carácter.

### NÚMERO REFUTADO — no lavar como hecho
- **VPT "250M params / 70,000 h video de contractor / 230,000 h RL"** = REFUTADO. Real: modelo foundation 0.5B params; las ~70k h son video de **internet** (no contractor); contractor ~4,500 h; la cifra 230k h RL no aparece en el paper. El posicionamiento en el espectro de honestidad (VPT = solo-píxeles + input nativo) SÍ se sostiene; los números de escala NO.
- **1080 Ti FP16 177.2 GFLOPS** mal-atribuido al SKU MSI Gaming Trio (valor real de ese SKU ~180 GFLOPS/~11.5 TFLOPS); el ratio 1:64 Pascal y el orden de magnitud son correctos. Bandwidth 484 GB/s CONFIRMADO. La matemática del stack se sostiene.

### Gaps técnicos que exigen medición in-repo antes de comprometer
- **Fidelidad de VLM en escenas Minecraft:** NO existe benchmark de captioning-accuracy sobre frames vanilla (los papers MC evalúan éxito de acción, no percepción cruda). Medir a mano alimentando frames reales de Phyriager a los candidatos.
- **Latencia de model-swap en Ollama** (viabilidad de Opción B): sin número sourced.
- **Latencia del Tier-1 táctico local en la 1080 Ti:** ningún front la midió de primera mano; el budget-math del handoff asíncrono depende de ella.
- **iGPU AMD real del rig:** no identificado; los números Vulkan son de un Radeon 780M, pueden no transferir.
- **Aphrodite/exllamav2 soporte Pascal:** solo blog secundario, no verificado.

### Listas enumeradas faltantes (necesarias para checklists programáticas)
No se cosecharon los nombres completos de: 54 biomas (Adventuring Time), ~41 mobs (Monster Hunter/Monsters Hunted), ~40 alimentos (A Balanced Diet), 11 gatos, 9 lobos, ~26 especies breedables. El cerebro necesita estas listas literales para marcar "qué variante falta". Contenido 2026 nuevo (Sulfur Cube, Dried Ghast, Spear/Mob Kabob, Heart Transplanter) está fuera del knowledge-cutoff (ene 2026): solo confirmación wiki-texto, mecánica sin verificar de primera mano contra el mod 26.x en juego.

### Ausencia estructural
- **Ningún sistema IA/hobbyist ha intentado "All Advancements"** — no hay baseline contra el cual calibrar. Búsqueda no-inglesa/grey-literature fuera de scope; posible que existan intentos hobbyist no indexados.


---

