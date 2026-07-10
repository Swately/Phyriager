// tools/vision_ui/gen_offsets.cpp
// One-shot ABI dumper for the VISION_UI bridge (S1). Includes the pinned
// perception/frame POD (voyager/ShmChannels.hpp) and prints offsetof/sizeof of
// EVERY field the bridge reads, as a Python dict literal. Its stdout is pasted
// verbatim into bridge.py as OFFSETS_V<version> (the variable name tracks kChannelVersion,
// so a v4 header prints `OFFSETS_V4 = {`) — the Python side NEVER hand-derives an offset
// (VISION_UI_MASTER_PLAN §2 "Python SHM layout risk"). Regenerate + re-embed on any
// perception/frame ABI bump; keep the prior-version profile too if the bridge stays bi-version.
//
// Build (ad hoc; NOT wired into CMake) — ShmChannels.hpp pulls ipc/schema/hal headers, so the
// framework include dirs are REQUIRED (brain/include alone fails on <phyriad/ipc/ShmRegion.hpp>):
//   PATH: prepend C:\mingw64\bin
//   g++ -std=c++23 -DWIN32_LEAN_AND_MEAN -DNOMINMAX -I G:\Phyriager\brain\include \
//       -I G:\Phyriager\framework\ipc\include -I G:\Phyriager\framework\schema\include \
//       -I G:\Phyriager\framework\hal\include -I G:\Phyriager\framework\transport\include \
//       -I G:\Phyriager\framework\topology\include -I G:\Phyriager\framework\catalog\include \
//       -I G:\Phyriager\framework\architecture\include gen_offsets.cpp -o gen_offsets.exe
//   ./gen_offsets.exe
//
#include <voyager/ShmChannels.hpp>

#include <cstddef>
#include <cstdio>

using namespace phyriad::voyager::shm;
using P = RawPerception;

// offsetof on a nested standard-layout member (Ent/Inv/VisRay/... are POD).
#define OFF(T, m)  static_cast<unsigned long>(offsetof(T, m))
#define SZ(T)      static_cast<unsigned long>(sizeof(T))

int main() {
    std::printf("OFFSETS_V%u = {\n", (unsigned)kChannelVersion);

    // ── identity / gates ────────────────────────────────────────────────────
    std::printf("    'magic': 0x%08X, 'version': %u,\n",
                (unsigned)kPerceptionMagic, (unsigned)kChannelVersion);
    std::printf("    'perception_name': %s,\n", "'phyriager.perception.v1'");

    // ── ChannelHeader (seqlock) ─────────────────────────────────────────────
    std::printf("    'header': {'size': %lu, 'magic': %lu, 'version': %lu, 'seq': %lu, 'agent_pid': %lu},\n",
        SZ(ChannelHeader), OFF(ChannelHeader, magic), OFF(ChannelHeader, version),
        OFF(ChannelHeader, seq), OFF(ChannelHeader, agent_pid));

    // ── RawPerception scalars ───────────────────────────────────────────────
    std::printf("    'perception_size': %lu,\n", SZ(P));
    std::printf("    'p': {\n");
    std::printf("        'game_tick': %lu, 'px': %lu, 'py': %lu, 'pz': %lu,\n",
        OFF(P, game_tick), OFF(P, px), OFF(P, py), OFF(P, pz));
    std::printf("        'yaw': %lu, 'pitch': %lu, 'health': %lu,\n",
        OFF(P, yaw), OFF(P, pitch), OFF(P, health));
    std::printf("        'food': %lu, 'on_ground': %lu, 'in_water': %lu, 'biome': %lu, 'biome_len': 24,\n",
        OFF(P, food), OFF(P, on_ground), OFF(P, in_water), OFF(P, biome));
    std::printf("        'vitals': %lu,\n", OFF(P, vitals));
    std::printf("        'entity_count': %lu, 'entities': %lu, 'ent_stride': %lu, 'ent_max': %d,\n",
        OFF(P, entity_count), OFF(P, entities), SZ(P::Ent), P::kMaxEnt);
    std::printf("        'inv_count': %lu, 'inv': %lu, 'inv_stride': %lu, 'inv_max': %d,\n",
        OFF(P, inv_count), OFF(P, inv), SZ(P::Inv), P::kMaxInv);
    std::printf("        'vision': %lu, 'vis_stride': %lu, 'vis_rays': %d,\n",
        OFF(P, vision), SZ(P::VisRay), P::kVisRays);
    std::printf("        'snd_count': %lu, 'sounds': %lu, 'snd_stride': %lu, 'snd_max': %d,\n",
        OFF(P, snd_count), OFF(P, sounds), SZ(P::Snd), P::kMaxSnd);
    std::printf("        'gear': %lu, 'gear_stride': %lu, 'gear_slots': %d,\n",
        OFF(P, gear), SZ(P::GearSlot), P::kGearSlots);
    std::printf("        'interact_count': %lu, 'interactables': %lu, 'inter_stride': %lu, 'inter_max': %d,\n",
        OFF(P, interact_count), OFF(P, interactables), SZ(P::Interact), P::kMaxInteract);
    std::printf("        'is_container_open': %lu, 'container': %lu, 'cont_stride': %lu, 'cont_max': %d,\n",
        OFF(P, is_container_open), OFF(P, container), SZ(P::ContainerSlot), P::kMaxContainer);
    std::printf("    },\n");

    // ── vision fan constants (mirror the mod's castVision fan) ──────────────
    std::printf("    'fan': {'cols': %d, 'rows': %d, 'half_h_deg': %.1f, 'half_v_deg': %.1f, "
                "'ray_max': %.1f, 'discern': %.1f},\n",
        P::kVisCols, P::kVisRows, (double)P::kVisHalfH, (double)P::kVisHalfV,
        (double)P::kRayMax, (double)P::kVisDiscernDist);

    // ── nested-struct field offsets ─────────────────────────────────────────
    std::printf("    'ent': {'dx': %lu, 'dy': %lu, 'dz': %lu, 'cat': %lu, 'flags': %lu},\n",
        OFF(P::Ent, dx), OFF(P::Ent, dy), OFF(P::Ent, dz), OFF(P::Ent, cat), OFF(P::Ent, flags));
    std::printf("    'inv_f': {'item_cat': %lu, 'count': %lu, 'item_id': %lu},\n",
        OFF(P::Inv, item_cat), OFF(P::Inv, count), OFF(P::Inv, item_id));
    std::printf("    'vis': {'dist': %lu, 'cat': %lu, 'block_id': %lu},\n",
        OFF(P::VisRay, dist), OFF(P::VisRay, cat), OFF(P::VisRay, block_id));
    std::printf("    'snd': {'dx': %lu, 'dz': %lu, 'text': %lu, 'text_len': 24},\n",
        OFF(P::Snd, dx), OFF(P::Snd, dz), OFF(P::Snd, text));
    std::printf("    'gear_f': {'item_id': %lu, 'durability_pct': %lu, 'slot_kind': %lu},\n",
        OFF(P::GearSlot, item_id), OFF(P::GearSlot, durability_pct), OFF(P::GearSlot, slot_kind));
    std::printf("    'inter': {'dx': %lu, 'dy': %lu, 'dz': %lu, 'kind': %lu, 'state': %lu},\n",
        OFF(P::Interact, dx), OFF(P::Interact, dy), OFF(P::Interact, dz),
        OFF(P::Interact, kind), OFF(P::Interact, state));
    std::printf("    'cont': {'item_id': %lu, 'count': %lu},\n",
        OFF(P::ContainerSlot, item_id), OFF(P::ContainerSlot, count));

    // ── RawVitals field offsets (all relative to the vitals base above) ─────
    std::printf("    'vit': {\n");
    std::printf("        'air': %lu, 'armor': %lu, 'xp_level': %lu, 'on_fire': %lu, 'sprinting': %lu,\n",
        OFF(RawVitals, air), OFF(RawVitals, armor), OFF(RawVitals, xp_level),
        OFF(RawVitals, on_fire), OFF(RawVitals, sprinting));
    std::printf("        'sneaking': %lu, 'held_cat': %lu, 'held_durability': %lu, 'hotbar_slot': %lu,\n",
        OFF(RawVitals, sneaking), OFF(RawVitals, held_cat),
        OFF(RawVitals, held_durability), OFF(RawVitals, hotbar_slot));
    std::printf("        'time_of_day': %lu, 'is_day': %lu, 'light_level': %lu, 'can_see_sky': %lu,\n",
        OFF(RawVitals, time_of_day), OFF(RawVitals, is_day),
        OFF(RawVitals, light_level), OFF(RawVitals, can_see_sky));
    std::printf("        'weather': %lu, 'caps': %lu\n",
        OFF(RawVitals, weather), OFF(RawVitals, caps));
    std::printf("    },\n");

    // ── FrameHeader / FramePayload (frame.v1, for /frame.png) ───────────────
    std::printf("    'frame': {\n");
    std::printf("        'name': 'phyriager.frame.v1', 'magic': 0x%08X, 'version': %u,\n",
        (unsigned)kFrameMagic, (unsigned)kFrameVersion);
    std::printf("        'header_size': %lu, 'h_magic': %lu, 'h_version': %lu, 'h_seq': %lu, 'h_pid': %lu,\n",
        SZ(FrameHeader), OFF(FrameHeader, magic), OFF(FrameHeader, version),
        OFF(FrameHeader, seq), OFF(FrameHeader, agent_pid));
    std::printf("        'h_w': %lu, 'h_h': %lu, 'h_channels': %lu, 'h_game_tick': %lu,\n",
        OFF(FrameHeader, w), OFF(FrameHeader, h), OFF(FrameHeader, channels), OFF(FrameHeader, game_tick));
    std::printf("        'h_stamp_ns': %lu, 'h_flip_v': %lu,\n",
        OFF(FrameHeader, stamp_ns), OFF(FrameHeader, flip_v));
    std::printf("        'payload_size': %lu, 'w': %u, 'h': %u, 'channels': %u\n",
        SZ(FramePayload), (unsigned)frame::kW, (unsigned)frame::kH, (unsigned)frame::kC);
    std::printf("    },\n");

    // ── LocalMapHeader / LocalMapPayload (localmap.v1, for /localmap.bin) ───
    std::printf("    'localmap': {\n");
    std::printf("        'name': 'phyriager.localmap.v1', 'magic': 0x%08X, 'version': %u,\n",
        (unsigned)kLocalMapMagic, (unsigned)kLocalMapVersion);
    std::printf("        'header_size': %lu, 'h_magic': %lu, 'h_version': %lu, 'h_seq': %lu, 'h_pid': %lu,\n",
        SZ(LocalMapHeader), OFF(LocalMapHeader, magic), OFF(LocalMapHeader, version),
        OFF(LocalMapHeader, seq), OFF(LocalMapHeader, agent_pid));
    std::printf("        'payload_size': %lu,\n", SZ(LocalMapPayload));
    std::printf("        'origin_x': %lu, 'origin_y': %lu, 'origin_z': %lu,\n",
        OFF(LocalMapPayload, origin_x), OFF(LocalMapPayload, origin_y), OFF(LocalMapPayload, origin_z));
    std::printf("        'eye_yaw': %lu, 'eye_pitch': %lu, 'active_r': %lu, 'game_tick': %lu,\n",
        OFF(LocalMapPayload, eye_yaw), OFF(LocalMapPayload, eye_pitch),
        OFF(LocalMapPayload, active_r), OFF(LocalMapPayload, game_tick));
    std::printf("        'cell': %lu, 'light': %lu, 'side': %d, 'cells': %lu\n",
        OFF(LocalMapPayload, cell), OFF(LocalMapPayload, light),
        localmap::kSide, (unsigned long)localmap::kCells);
    std::printf("    },\n");

    std::printf("}\n");
    return 0;
}
// Made with my soul - Swately <3
