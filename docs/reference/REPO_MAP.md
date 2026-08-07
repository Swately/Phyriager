# REPO_MAP — where everything lives (repo + live deployment)

**Reference doc.** The inventory of Phyriager's files: what is where, in the source repo
(`F:\Phyriad\projects\Phyriager`) and in the live deployment on the OMEN
(`C:\Users\Swately\AppData\Roaming\.minecraft`). Written 2026-08-06 so new scripts and routines have
a known home instead of accreting chaotically. Companion to `docs/planning/COCKPIT_MASTER_PLAN.md`
(the routine catalog) and `docs/planning/ROUTINE_AUTOMATA_MASTER_PLAN.md` (the declarative routine format).

---

## §1 — Source repo layout (tracked)

| Path | Type | What it holds |
|---|---|---|
| `CMakeLists.txt` | build | top-level C++ orchestrator (framework pillars → brain); build from HERE, not `brain/` |
| `brain/` | code (C++) | **the body**: `include/voyager/*.hpp`, `src/*.cpp`, `src/tools/*.cpp` (the 17 LLM tools), `tests/*.cpp`, `data/` (harvested tables), `third_party/` |
| `brain/data/` | data | versioned game tables `<name>_<ver>.json` (item/block/recipes/advancements/loot/…) + `id_registry.v1.json` + `landmarks.json`. **18 files ship to the OMEN — this dir is the deploy root marker** |
| `mod/` | code (Java) | the Fabric client mod: `src/main`+`src/client`, `native/` (the JNI bridge C++), `gradle/` |
| `mod/native/` | code (C++) | `libphyriager_bridge.dll` source (`src/phyriager_grifo.cpp`) + its own CMake (Ninja+MinGW) |
| `framework/` | code (C++) | **vendored** Phyriad pillars (hal/schema/ipc/catalog/holons/search/… — a byte-copy fork, `docs/FORK_MAP.md`); the brain links these |
| `tools/` | code (Python) | the scripting layer — **the sprawl** (§3); 20+ flat files of mixed concerns + `vision_ui/`, `mindview/`, `harvest/`, `tests/` |
| `docs/` | docs | `planning/` (`<TOPIC>_MASTER_PLAN` / `_IMPLEMENTATION_STRATEGIES` / `_RISK_REGISTER`), `reference/`, `research/`, `origins/` |
| `role/` | docs | `PHYRIAGER_ROLE.md` (the LLM's constitution), `OPERATOR_RUNBOOK.md` (**stub — unfinished**) |
| `scripts/` | scripts | `.bat` launchers (run_vigilante) |
| `state/`, `telemetry/`, `supervisor/`, `logs/`, `build/`, `native/` | **runtime / stale** | all gitignored. `state/`+`telemetry/` = runtime data; `logs/ms_*` = dev captures; `build/` + top-level `native/` = **stale/empty, cleanup candidates** |

**Convention already in force** (keep + extend): docs use `<TOPIC>_<KIND>.md`; data uses
`<name>_<version>.json`; `.gitignore` splits source (tracked) from runtime+binaries (ignored:
`build*/`, `telemetry/`, `state/`, `supervisor/`, `*.exe/.dll/.a/.obj`, `__pycache__/`).

## §2 — Live deployment on the OMEN (`%APPDATA%\.minecraft\`)

A **runtime SUBSET** of the repo — self-locating via the `brain\data` marker (no env var). Built on
`.33`, shipped over the SMB bridge (`\\192.168.100.63\PhyriagerShare`).

| OMEN path | From repo | Notes |
|---|---|---|
| `brain\phyriager_brain.exe` + `brain\data\` (18) | `build-ninja/brain/` + `brain/data/` | the brain; `brain.out.log`/`brain.err.log` are runtime |
| `mod\native\build\libphyriager_bridge.dll` | `mod/native/build/` | the JNI bridge |
| `mods\phyriager-1.0.0.jar` | `mod/build/libs/` | + `fabric-api`, `tl_skin_cape` (deps) |
| `tools\vision_ui\{bridge.py,index.html}` | `tools/vision_ui/` | the Dashboard server (:8877) |
| `tools\{llm_router,phyriager_paths,screen_*,telemetry_report}.py` | `tools/` | router + supervisor tools deployed; harvest/extract are build-time-only, NOT deployed |
| `state\`, `telemetry\`, `config\`, `saves\`, `logs\` | — | runtime (MC + agent) |
| `*.v4bak` (brain/jar) | — | rollback backups from the v5 deploy; cleanup once v5 is trusted |

**Runtime processes** (session-1 scheduled tasks, see [[phyriager-live-topology]]): `PhyriagerBrain`
(`brain\phyriager_brain.exe`), `PhyriagerView` (`python tools\vision_ui\bridge.py`). MC itself is
launched by TLauncher (`java.exe` → the game `javaw.exe`); its full launch command is captured at
`C:\PhyriagerShare\mc_launch_cmd.txt` (enables a `PhyriagerClient` restart task).

## §3 — Where routines / actions live TODAY (the thing being standardized)

There is **no single typed, labeled routine home**. Actions live in three disjoint places, all as
CODE requiring a rebuild to extend (this is the gap `COCKPIT` §3.2 + `ROUTINE_AUTOMATA` address):

| Kind | Home today | Registration | Add one = |
|---|---|---|---|
| primitive tool (move_to, break_block…) | `brain/src/tools/*.cpp` + `ToolCatalog.cpp` | `ToolRegistry` (name) | write C++ + rebuild |
| coroutine (mlg, respawn, melee…) | `brain/src/MotionScript.cpp` `build_p0_catalog` | `MotionCatalog` (id) | edit C++ + rebuild |
| composite goal (get iron_pickaxe) | `brain/` WorldGraph + `brain/data` tables | goal id | data/table-driven |
| operator/meta (goal, pause, say) | `OperatorInbox` JSONL | file op | file line |

The `tools/` Python is likewise flat (no sub-typing): data-harvest (`extract_*`, `harvest/`), the view
(`vision_ui/`, `mindview/`), the router (`llm_router.py`), supervisor (`supervisor_daemon`,
`strategic_digest`, `telemetry_report`, `screen_*`), auth (`bot_auth`), shared (`phyriager_paths`).

→ The standardization proposal (a typed/labeled declarative routine format + one home) lives in the
session thread and, once agreed, becomes `ROUTINE_AUTOMATA` P0 + a `docs/reference/ROUTINE_CATALOG.md`.

<!-- Made with my soul - Swately <3 -->
