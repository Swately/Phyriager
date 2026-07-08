# FORK_MAP — what Phyriager forks from Phyriad, and where it lands

This is the deterministic inventory of the **selective fork**: the artifacts
Phyriager uses, their canonical source in `G:\phyriad`, and their home in this
project root. Only artifacts *we use* are forked; the canonical Phyriad tree stays
intact.

**Discipline:** every provenance/dependency line below is verified first-hand
against the source (CANON's verify-before-claim).

## Status — VENDORED 2026-07-08 (C++ side build-green)

Byte-identical copies taken (robocopy, PhyriadFG style): **10 pillars (219 files)**
+ **brain (100 `.cpp` / 51 `.hpp`)** + **mod (9 `.java` + 2 native `.cpp`)** + tools
+ 58 docs. The C++ side is **build-green**: top-level CMake configures, `ninja`
builds 78/78 (MinGW gcc 15.2), `voyager_localnav_test` passes, `voyager_agent.exe`
+ `phyriager_brain.exe` link and run. **Not yet gated:** the Java mod (needs
Gradle + Fabric loom + Minecraft) and the JNI native bridge (its own build) — a
separate gate, next.

---

## 1. The brain (C++ agent) — `brain/`

Source: `G:\phyriad\apps\voyager_agent\` (100 `.cpp`, 51 `.hpp`, tests, data,
`third_party/stb_image_write.h`, `tools/mindview`, docs).

| Source subtree                       | → Phyriager home        |
|--------------------------------------|-------------------------|
| `apps/voyager_agent/src/`            | `brain/src/`            |
| `apps/voyager_agent/include/`        | `brain/include/`        |
| `apps/voyager_agent/tests/`          | `brain/tests/`          |
| `apps/voyager_agent/data/`           | `brain/data/`           |
| `apps/voyager_agent/third_party/`    | `brain/third_party/`    |
| `apps/voyager_agent/tools/`          | `tools/`                |
| `apps/voyager_agent/docs/`           | `docs/`                 |
| `apps/voyager_agent/CMakeLists.txt`  | `brain/CMakeLists.txt` (rewired to vendored `framework/`) |

Two executables + a lib (from the CMakeLists, verified):
- `phyriad_voyager_agent_lib` (STATIC) — all tools + planner + DataTap backends +
  the holonic fleet + perception cortex + survival/loops modules.
- `voyager_agent` — standalone MockWorld runner.
- `phyriager_brain` — the external SHM-grifo brain (runs outside the game,
  hot-restarts without it; needs Ollama).

## 2. Vendored pillars — `framework/`

**Direct dependencies (verified first-hand in `apps/voyager_agent/CMakeLists.txt`
`target_link_libraries`):**

    phyriad_hal  phyriad_schema  phyriad_catalog  phyriad_architecture
    phyriad_holons  phyriad_ipc  phyriad_search

**Transitive closure — RESOLVED first-hand** (walked each pillar's
`target_link_libraries`): the 7 direct deps + `transport` (architecture→transport),
`topology` + `stigmergy` (holons→topology/transport/stigmergy; stigmergy→transport).
**10 pillars total**, all vendored to `framework/`:

    hal  schema  transport  topology  ipc  search  catalog  stigmergy  architecture  holons

`_meta` is not a pillar dir (no `framework/_meta`). **No `pool`/`gpu` needed:** the
holons `holons_pool` bridge is self-guarded by `if(EXISTS .../pool/CMakeLists.txt)`
and the `holons_gpu` bridge by `if(TARGET phyriad_gpu)` — both cleanly skip when the
pillars are absent, so `holons/CMakeLists.txt` needed no trim. The brain links only
bare `phyriad_holons`.

## 3. Minecraft mod — `mod/`  (source found: in-repo)

Java/Fabric mod (DataTap capture → SHM `frame.v1`; action sink). Source is
**`G:\phyriad\phyriager_mod\`** (top-level, sibling of `apps/` — not under
`apps/voyager_agent`, which is why the first check missed it). Vendored to `mod/`:
`src/{main,client}/java/...` (9 `.java`), `build.gradle` / `settings.gradle` /
`gradlew` + `gradle/wrapper`, `fabric.mod.json` + mixins JSON, resources, LICENSE,
README. `build/` and `.gradle/` excluded.

Note: `phyriager_mod` is **not listed in Phyriad's `INVENTORY.md`** (the inventory
generator scans the C++ tree, not the Java/Gradle subproject) — an observation about
the canonical repo, not fixed here.

## 4. Native bridge — `native/`  (source found: under the mod)

JNI `libphyriager_bridge.dll` source is **`G:\phyriad\phyriager_mod\native\src\`**:
`phyriager_grifo.cpp` + `voyager_jni.cpp`. It ships **inside the mod tree**, so it
is vendored to **`mod/native/`** (the top-level `native/` scaffold dir is reserved /
unused — the real bridge lives under `mod/`).

## 5. Runtime topology (from the handoff, for context — not forked)

- Minecraft → RTX 4090 (FPS-capped).
- LLMs → the free 1080 Ti at Ollama `:11435` (`qwen3` planner + `qwen2.5vl:3b` VLM).
- Dashboard → `tools/mindview/phyriager_mind.html` reads `phyriager_mind.json` (~2 Hz).

---

## Decisions (settled 2026-07-08)

1. **Mod + native source** — found in-repo (`phyriager_mod/`, native under it). Done.
2. **Vendoring style** — byte-identical copies (PhyriadFG style), then modify freely
   for Phyriager's specific problem. Done.
3. **git** — private local. Pending init at this point in the fork.

## Next (not yet done)

- Gate the Java mod build (Gradle + Fabric loom) + the JNI native bridge build.
- Rewire the mod's native build if it referenced repo-relative paths.
- Then begin the "modify freely for our problem" phase (the point of the fork).
