# mod/ — the Minecraft (Fabric) side of Phyriager

The Fabric mod (Mojmap, **MC 26.2**) plus a native C++ bridge. Together they are the *tap*
between Minecraft and the external brain: the mod publishes gated perception and applies
the brain's command as real player input. **It owns no decision logic** — every judgement
lives in the brain (`../brain/`), which runs as a separate process.

The two sides talk over shared memory with a versioned ABI that refuses to attach on
drift, so the brain can be rebuilt and restarted without touching the running game.

## Requirements

- **JDK 25** (`fabric.mod.json` requires `java >=25`; the mixins declare `JAVA_25`)
- For the native bridge: **CMake**, **Ninja**, and a **C++23** compiler (MinGW-w64 g++ or MSVC)

## Build

Paths below are relative to this directory; nothing needs absolute paths any more.

**The mod jar** — the Gradle wrapper fetches its own Gradle:

```bash
JAVA_HOME=/path/to/jdk-25 ./gradlew build
# -> build/libs/phyriager-1.0.0.jar
```

**The native bridge** — `PHYRIAD_DIR` defaults to this repository, so a normal clone needs
no `-D` beyond the JDK (which supplies `jni.h`):

```bash
cmake -S native -B native/build -G Ninja \
  -DJAVA_HOME="/path/to/jdk-25" \
  -DCMAKE_CXX_COMPILER=g++
cmake --build native/build
# -> native/build/libphyriager_bridge.dll  (.so on POSIX)
```

Override the source root only when building against a tree elsewhere:
`-DPHYRIAD_DIR=/path/to/root`.

## Deploy

Copy the jar into your launcher instance's `mods/` folder alongside **Fabric API
0.156.0+26.2** (or newer for 26.2) and relaunch. The mod loads the bridge library from
its default build location; override with `-Dphyriager.bridge.dll=<path>`.

The brain and the LLM router are started separately — see the [root README](../README.md).

## Layout

| Path | What it is |
|---|---|
| `src/main/` | Perception gathering, command application, crafting, the JNI bridge binding |
| `src/client/` | Real player input (key presses), frame capture, the hearing mixin |
| `native/` | The C++ shared-memory adapter compiled into the bridge library |

## Status, honestly

The 26.2 port **compiles**; it has not been validated in a running game. Mixin targets
resolve at load time, not at compile time, so a green build is not evidence that the
hearing mixin still finds its target. See [`../docs/planning/SERVERBOT_MASTER_PLAN.md`](../docs/planning/SERVERBOT_MASTER_PLAN.md)
for what is verified and what is not.
