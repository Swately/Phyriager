#!/usr/bin/env python3
# tools/gen_seenmap_fixture.py
# SEENMAP P0 fixture generator (SEENMAP_IMPLEMENTATION_STRATEGIES §S4 — the polyglot
# mandate). Turns human-authored ASCII-art layers into a synthetic `LocalMapPayload`
# binary that voyager_seenmap_test.cpp consumes, so the merge/honesty scenarios are
# reviewable DRAWINGS instead of opaque C++ loops.
#
# ── OUTPUT FORMAT (must match brain/include/voyager/ShmChannels.hpp:502 EXACTLY) ──────
# The .bin is the raw little-endian byte image of `struct alignas(8) LocalMapPayload`:
#   offset  0 : origin_x, origin_y, origin_z   3 x int32   (world coord of local (0,0,0))
#   offset 12 : eye_yaw, eye_pitch             2 x float32
#   offset 20 : active_r                       uint32      (radius filled; 0 = paused)
#   offset 24 : game_tick                      uint64      (8-aligned -> no pad before cell)
#   offset 32 : cell[kCells]                   kCells x uint8   (0=UNKNOWN; else cat|kWalkable)
#   offset 32+kCells : light[kCells]           kCells x uint8   (0..15)
#   tail : padded with zeros to a multiple of 8  -> sizeof(LocalMapPayload) = 235336
# Cell byte: 0 = UNKNOWN; else low 7 bits = block::* category, high bit 0x80 = kWalkable
# (the agent can STAND there). Cell index for a LOCAL offset (lx,ly,lz):
#   ((ly*kSide + lz)*kSide + lx)          with kSide=49, agent at local (24,24,24).
#
# ── ASCII SCENE ──────────────────────────────────────────────────────────────────────
# A scene is a dict {ly: [row_lz0, row_lz1, ...]} of Y-layers; each row is a string of
# up to kSide chars indexed by lx. Row index = lz (0 = north edge), col index = lx.
# Characters (CHAR_TO_CELL) — one glyph, one gated observation:
#   '?' or ' '  UNKNOWN          (cell 0x00 — never seen; the store must leave it UNKNOWN)
#   '.'         walkable AIR     (0x80 : block::AIR | kWalkable — a stand cell)
#   '#'         SOLID            (0x01 : block::SOLID, not walkable)
#   's'         STONE            (0x0A)
#   '~'         WATER            (0x04)
#   '!'         LAVA             (0x05)
#   'o'         ORE              (0x06)
#   'T'         LOG              (0x02)
# Unlisted glyphs raise (fail loud — no silent mis-encode).
#
# Run: `python tools/gen_seenmap_fixture.py [out_dir]`  (default brain/tests/fixtures/seenmap)
# emits seen_room.bin + seen_pillar.bin (the two fixtures the C++ test loads) and runs the
# ASCII -> payload -> ASCII round-trip self-check (§S4).
#
# Made with my soul - Swately <3
import os
import struct
import sys

# ── constants mirrored from ShmChannels.hpp (localmap namespace + block cats) ──────────
K_RMAX = 24
K_SIDE = 2 * K_RMAX + 1          # 49
K_CELLS = K_SIDE * K_SIDE * K_SIDE   # 117649
K_WALKABLE = 0x80
PAYLOAD_HEADER = 32              # bytes before cell[]
PAYLOAD_SIZEOF = 235336         # sizeof(LocalMapPayload) incl. alignas(8) tail pad

# block::* coarse categories (ShmChannels.hpp:29-41)
BLK_AIR, BLK_SOLID, BLK_LOG, BLK_LEAVES, BLK_WATER = 0, 1, 2, 3, 4
BLK_LAVA, BLK_ORE, BLK_SAND, BLK_PLANT, BLK_OTHER, BLK_STONE = 5, 6, 7, 8, 9, 10

CHAR_TO_CELL = {
    '?': 0x00, ' ': 0x00,                      # UNKNOWN
    '.': K_WALKABLE | BLK_AIR,                 # walkable air  (0x80)
    '#': BLK_SOLID,                            # 0x01
    's': BLK_STONE,                            # 0x0A
    '~': BLK_WATER,                            # 0x04
    '!': BLK_LAVA,                             # 0x05
    'o': BLK_ORE,                              # 0x06
    'T': BLK_LOG,                              # 0x02
}
CELL_TO_CHAR = {v: k for k, v in CHAR_TO_CELL.items() if k not in (' ',)}  # for round-trip


def cell_index(lx, ly, lz):
    """Local (lx,ly,lz) -> flat index, matching ShmChannels indexing exactly."""
    return (ly * K_SIDE + lz) * K_SIDE + lx


def layers_to_cells(layers):
    """dict{ly:[rows]} -> (cells bytearray[K_CELLS], light bytearray[K_CELLS]).

    Every drawn non-UNKNOWN cell is lit to 15 (day); UNKNOWN cells stay 0/0."""
    cells = bytearray(K_CELLS)      # all UNKNOWN(0) by default
    light = bytearray(K_CELLS)
    for ly, rows in layers.items():
        if not (0 <= ly < K_SIDE):
            raise ValueError(f"ly {ly} out of [0,{K_SIDE})")
        for lz, row in enumerate(rows):
            if lz >= K_SIDE:
                raise ValueError(f"lz {lz} out of [0,{K_SIDE})")
            for lx, ch in enumerate(row):
                if lx >= K_SIDE:
                    raise ValueError(f"lx {lx} out of [0,{K_SIDE})")
                if ch not in CHAR_TO_CELL:
                    raise ValueError(f"unknown glyph {ch!r} at ly={ly} lz={lz} lx={lx}")
                b = CHAR_TO_CELL[ch]
                idx = cell_index(lx, ly, lz)
                cells[idx] = b
                if b != 0:
                    light[idx] = 15
    return cells, light


def build_payload(layers, origin, active_r, game_tick, eye=(0.0, 0.0)):
    """Assemble the exact LocalMapPayload byte image from ASCII layers."""
    cells, light = layers_to_cells(layers)
    head = struct.pack('<iiiffIQ', origin[0], origin[1], origin[2],
                       eye[0], eye[1], active_r, game_tick)
    assert len(head) == PAYLOAD_HEADER, len(head)
    buf = bytearray(head)
    buf += cells
    buf += light
    # pad tail to sizeof(LocalMapPayload) (alignas(8))
    if len(buf) < PAYLOAD_SIZEOF:
        buf += bytes(PAYLOAD_SIZEOF - len(buf))
    assert len(buf) == PAYLOAD_SIZEOF, f"payload {len(buf)} != {PAYLOAD_SIZEOF}"
    return bytes(buf)


def payload_to_layers(payload, ly_list):
    """Inverse (for the round-trip self-check): decode chosen Y-layers back to ASCII rows."""
    out = {}
    for ly in ly_list:
        rows = []
        for lz in range(K_SIDE):
            row = []
            for lx in range(K_SIDE):
                b = payload[PAYLOAD_HEADER + cell_index(lx, ly, lz)]
                row.append(CELL_TO_CHAR.get(b, '?') if b != 0 else '?')
            rows.append(''.join(row))
        out[ly] = rows
    return out


# ── the two built-in scenes (agent at local (24,24,24); origin = agent_world − kRMax) ──
def scene_room():
    """A 5x5 stand patch (walkable air) at the agent plane over a SOLID floor; the rest
    UNKNOWN. Anchors the merge honesty + 'never-seen stays UNKNOWN' assertions."""
    def patch(ly, glyph):
        rows = {}
        layer = []
        for lz in range(K_SIDE):
            if 22 <= lz <= 26:
                s = list('?' * K_SIDE)
                for lx in range(22, 27):
                    s[lx] = glyph
                layer.append(''.join(s))
            else:
                layer.append('?' * K_SIDE)
        return layer
    return {
        24: patch(24, '.'),   # walkable air the agent stands in
        23: patch(23, '#'),   # SOLID floor just below
    }


def scene_pillar():
    """A STONE pillar through the agent column with an ORE block and a LAVA block at
    known cells; anchors the coarse-category + fine-id spot checks."""
    layers = {}
    for ly in range(20, 29):
        layer = ['?' * K_SIDE for _ in range(K_SIDE)]
        row = list('?' * K_SIDE)
        row[24] = 's'          # stone pillar at (lx=24)
        if ly == 22:
            row[25] = 'o'      # an ore block beside the pillar
        if ly == 26:
            row[23] = '!'      # a lava block on the other side
        layer[24] = ''.join(row)   # at lz=24
        layers[ly] = layer
    return layers


def scene_corridor():
    """SEENMAP P1 (S5) — the 'remembered terrain around a pocket'. A straight walkable AIR corridor
    at the agent plane (ly=24) running along +x from lx=24..30 over a SOLID floor (ly=23). Everything
    else UNKNOWN. Ingested as MEMORY; a degenerate live snapshot (only the agent cell walkable) is then
    synthesized against it → the union restores the corridor so the frozen A* finds a route out (the
    walk-in-place fix). Agent stands at local (24,24,24) = corridor mouth."""
    layers = {}
    floor = list('?' * K_SIDE)
    walk  = list('?' * K_SIDE)
    for lx in range(24, 31):        # lx 24..30 inclusive = 7 cells
        walk[lx]  = '.'             # walkable AIR corridor at the agent plane
        floor[lx] = '#'             # SOLID floor one below
    layer24 = ['?' * K_SIDE for _ in range(K_SIDE)]; layer24[24] = ''.join(walk)   # corridor at lz=24
    layer23 = ['?' * K_SIDE for _ in range(K_SIDE)]; layer23[24] = ''.join(floor)  # floor at lz=24
    layers[24] = layer24
    layers[23] = layer23
    return layers


BUILTIN = {
    'seen_room':     dict(scene=scene_room,     origin=(76, 46, 176), active_r=12, game_tick=5000),
    'seen_pillar':   dict(scene=scene_pillar,   origin=(-40, -6, 300), active_r=12, game_tick=9000),
    'seen_corridor': dict(scene=scene_corridor, origin=(100, 60, 100), active_r=12, game_tick=5000),
}


def _roundtrip_check(name, spec, payload):
    """ASCII -> payload -> ASCII must be identical over the drawn layers (§S4)."""
    layers = spec['scene']()
    decoded = payload_to_layers(payload, list(layers.keys()))
    for ly, rows in layers.items():
        for lz, row in enumerate(rows):
            # compare only the drawn width (decoded rows are full kSide; pad the source)
            src = row.ljust(K_SIDE, '?')
            src = ''.join(c if c != ' ' else '?' for c in src)
            if src != decoded[ly][lz]:
                raise AssertionError(f"{name}: round-trip mismatch ly={ly} lz={lz}")
    return True


def main(argv):
    default_dir = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
                               'brain', 'tests', 'fixtures', 'seenmap')
    out_dir = argv[1] if len(argv) > 1 else default_dir
    os.makedirs(out_dir, exist_ok=True)
    print(f"sizeof(LocalMapPayload) target = {PAYLOAD_SIZEOF} B; kCells={K_CELLS}; out={out_dir}")
    for name, spec in BUILTIN.items():
        layers = spec['scene']()
        payload = build_payload(layers, spec['origin'], spec['active_r'], spec['game_tick'])
        _roundtrip_check(name, spec, payload)
        seen = sum(1 for b in payload[PAYLOAD_HEADER:PAYLOAD_HEADER + K_CELLS] if b != 0)
        path = os.path.join(out_dir, name + '.bin')
        with open(path, 'wb') as f:
            f.write(payload)
        print(f"  wrote {path}  ({len(payload)} B, seen_cells={seen}, "
              f"origin={spec['origin']}, active_r={spec['active_r']}, game_tick={spec['game_tick']})")
    print("round-trip self-check: OK")
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
# Made with my soul - Swately <3
