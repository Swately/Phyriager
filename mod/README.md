# phyriager_mod — the Minecraft (Fabric) side of Phyriager

The Fabric mod (Mojmap, MC 26.1.2) + native C++ bridge forming the **grifo** data tap between
Minecraft and the Phyriad brain (`apps/voyager_agent`): the mod is a THIN data tap (writes
perception / `localmap.v2`, reads the brain's commands); all reasoning lives in the brain.

**Self-contained in this repo (2026-06-02).** This replaces the former `F:/phyriager` working
copy — everything builds from here now; `F:/phyriager` can be retired.

## Build

**Native bridge dll** (needs MinGW g++ + JDK for jni.h):
```
cmake -S phyriager_mod/native -B phyriager_mod/native/build -G Ninja \
  -DPHYRIAD_DIR=G:/phyriad \
  -DJAVA_HOME="C:/Program Files/Eclipse Adoptium/jdk-25.0.3.9-hotspot" \
  -DCMAKE_CXX_COMPILER=g++
cmake --build phyriager_mod/native/build
# -> phyriager_mod/native/build/libphyriager_bridge.dll  (the path Voyager.java loads)
```

**Mod jar** (Fabric/loom):
```
cd phyriager_mod && JAVA_HOME="C:/Program Files/Eclipse Adoptium/jdk-25.0.3.9-hotspot" ./gradlew build
# -> phyriager_mod/build/libs/phyriager-1.0.0.jar
```

**Deploy:** copy the jar to the Prism instance's `.minecraft/mods/`, relaunch MC. (The brain —
`apps/voyager_agent` `phyriager_brain.exe` — + Ollama run separately.)

## Paths
- DLL: `G:/phyriad/phyriager_mod/native/build/libphyriager_bridge.dll` (override with
  `-Dphyriager.bridge.dll=...`).
- Game-knowledge data (block/item tables, fuels): `apps/voyager_agent/data/` — the brain's shared
  data; the mod reads it (and writes `fuels_<ver>.json` there on server start).

## Notes
- Build artifacts (`build/`, `native/build/`, `.gradle` loom cache, `run/`) are git-ignored.
- No §9 footers here (carried from the original separate-repo convention); the §9/INVENTORY
  policy for the mod is a pending reorg decision for the sole dev.
