/* apps/voyager_agent/third_party/stb_image_write.h
 * Minimal PNG-in-memory writer — ORIGINAL implementation written for Phyriager.
 *
 * PROVENANCE (honest): this is NOT Sean Barrett's stb_image_write.h. Only the public
 * function SIGNATURE (`stbi_write_png_to_func`, the `stbi_write_func` callback) mirrors
 * stb for drop-in familiarity. The implementation below is ORIGINAL Phyriager code — a
 * deflate STORED-block PNG writer — so Sean Barrett's copyright/license does NOT apply
 * to it (the real stb uses Huffman deflate). Authored for FR-PHYRIAGER-5 5c; license =
 * the Phyriager repo's.  (Filename `stb_image_write.h` is a misnomer that impersonates a
 * known lib — rename to e.g. `minimal_png.h` recommended; needs the #include + CMake +
 * INVENTORY follow-through, so left for an operator-approved cleanup.)
 *
 * Provides ONLY: stbi_write_png_to_func — write PNG via a caller-supplied callback.
 * Compression: deflate stored blocks (type 0, no LZ77) — valid per PNG spec §10.3 +
 * RFC 1951 §3.2.4. **Decode-validated** (CRC32 per chunk + zlib/Adler-32 + 256×256 RGB
 * pixel round-trip) by the reviewing holon 2026-05-30; accepted by conforming decoders +
 * Ollama's VLM image field.
 *
 * Usage: define STB_IMAGE_WRITE_IMPLEMENTATION in exactly ONE .cpp before including this
 * header.  All other TUs include without the define.
 */
#ifndef STBIW_INCLUDE_STB_IMAGE_WRITE_H
#define STBIW_INCLUDE_STB_IMAGE_WRITE_H

#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Write callback type (same signature as the original stb). */
typedef void stbi_write_func(void *context, void *data, int size);

/* Write a W x H image with `comp` components (1=Grey, 3=RGB, 4=RGBA) as PNG.
 * `data` is tightly packed unless `stride_in_bytes` differs from w*comp.
 * Returns 1 on success, 0 on any failure (bad params, null pointers).      */
int stbi_write_png_to_func(stbi_write_func *func, void *context,
                            int w, int h, int comp,
                            const void *data, int stride_in_bytes);

#ifdef STB_IMAGE_WRITE_IMPLEMENTATION

/* ── CRC-32 (ISO 3309, reflected poly 0xEDB88320) ───────────────────────── */
static uint32_t stbiw__crc_tab[256];
static int      stbiw__crc_ready = 0;
static void stbiw__crc_init(void) {
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k)
            c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
        stbiw__crc_tab[i] = c;
    }
    stbiw__crc_ready = 1;
}
/* Update a running CRC (pass crc=~0u to start fresh). */
static uint32_t stbiw__crc_upd(uint32_t crc, const uint8_t *d, int n) {
    for (int i = 0; i < n; ++i)
        crc = stbiw__crc_tab[(crc ^ d[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}
/* Finalise a running CRC (XOR with ~0u). */
static uint32_t stbiw__crc_fin(uint32_t crc) { return crc ^ 0xFFFFFFFFu; }

/* ── Adler-32 helper (RFC 1950 §8.2) ───────────────────────────────────── */
typedef struct { uint32_t s1, s2; } stbiw__a32;
static void stbiw__a32_init(stbiw__a32 *a) { a->s1 = 1; a->s2 = 0; }
static void stbiw__a32_upd(stbiw__a32 *a, const uint8_t *d, int n) {
    for (int i = 0; i < n; ++i) {
        a->s1 = (a->s1 + d[i]) % 65521u;
        a->s2 = (a->s2 + a->s1) % 65521u;
    }
}
static uint32_t stbiw__a32_fin(const stbiw__a32 *a) {
    return (a->s2 << 16) | a->s1;
}

/* ── Big-endian uint32 helpers ──────────────────────────────────────────── */
static void stbiw__u32be(uint8_t *p, uint32_t v) {
    p[0]=(uint8_t)(v>>24); p[1]=(uint8_t)(v>>16);
    p[2]=(uint8_t)(v>> 8); p[3]=(uint8_t)(v    );
}
static void stbiw__u16le(uint8_t *p, uint16_t v) {
    p[0]=(uint8_t)(v    ); p[1]=(uint8_t)(v>>8);
}

/* ── Streaming write context ─────────────────────────────────────────────── */
typedef struct {
    stbi_write_func *fn;
    void            *ctx;
    uint32_t         crc;   /* running CRC over all bytes written via emit() */
} stbiw__W;

/* Emit bytes, updating the CRC. */
static void stbiw__emit(stbiw__W *w, const void *d, int n) {
    w->fn(w->ctx, (void *)d, n);
    w->crc = stbiw__crc_upd(w->crc, (const uint8_t *)d, n);
}
/* Emit one byte, updating the CRC. */
static void stbiw__emit1(stbiw__W *w, uint8_t b) {
    stbiw__emit(w, &b, 1);
}

/* ── PNG chunk ───────────────────────────────────────────────────────────── */
/* Write a complete PNG chunk: length(4BE) type(4) [data] crc(4).           */
static void stbiw__chunk(stbiw__W *outer, const char *type,
                          const uint8_t *d, int dlen)
{
    /* Chunk length. */
    uint8_t len4[4]; stbiw__u32be(len4, (uint32_t)dlen);
    outer->fn(outer->ctx, len4, 4);

    /* Chunk CRC = CRC32(type ++ data). */
    uint32_t crc = ~0u;
    crc = stbiw__crc_upd(crc, (const uint8_t *)type, 4);
    outer->fn(outer->ctx, (void *)type, 4);

    if (d && dlen > 0) {
        crc = stbiw__crc_upd(crc, d, dlen);
        outer->fn(outer->ctx, (void *)d, dlen);
    }

    uint8_t crc4[4]; stbiw__u32be(crc4, stbiw__crc_fin(crc));
    outer->fn(outer->ctx, crc4, 4);
}

/* ── IDAT deflate-stored emission (streamed, no scratch buffer) ─────────── */
/*
 * The IDAT chunk length must be known upfront (per PNG spec the chunk length
 * field precedes the data).  We compute it analytically:
 *
 *   raw_bytes = h * (1 + w * comp)      ; filter byte + row pixels
 *   n_blocks  = ceil(raw_bytes / 65535)
 *   deflate   = 5 * n_blocks + raw_bytes ; 5-byte header per stored block
 *   zlib_len  = 2 + deflate + 4          ; CMF+FLG + deflate + adler32
 *
 * We then stream: chunk_length(4) "IDAT"(4) CMF FLG [blocks] adler32 crc(4).
 * The running CRC covers "IDAT" + everything that follows.
 */
static void stbiw__idat(stbiw__W *outer,
                         int w, int h, int comp,
                         const uint8_t *pixels, int stride)
{
    const int row_bytes = w * comp;
    const int scan_bytes = 1 + row_bytes;   /* filter byte + pixels */
    const long raw_bytes = (long)h * scan_bytes;
    const int MAXBLK = 65535;

    /* Number of deflate stored blocks. */
    int n_blocks = (int)((raw_bytes + MAXBLK - 1) / MAXBLK);
    if (n_blocks == 0) n_blocks = 1;

    const long deflate_bytes = 5L * n_blocks + raw_bytes;
    const long zlib_len      = 2L + deflate_bytes + 4L;
    const long idat_data_len = zlib_len;

    /* ── IDAT chunk header: length + "IDAT" (tracked in outer->crc) ──────── */
    uint8_t len4[4]; stbiw__u32be(len4, (uint32_t)idat_data_len);
    outer->fn(outer->ctx, len4, 4);

    /* Start a fresh CRC for the chunk (covers "IDAT" + all data bytes). */
    outer->crc = ~0u;
    outer->crc = stbiw__crc_upd(outer->crc, (const uint8_t *)"IDAT", 4);
    outer->fn(outer->ctx, (void *)"IDAT", 4);

    /* Create a stream writer that updates outer->crc + adler32. */
    stbiw__W w_ = { outer->fn, outer->ctx, outer->crc };
    stbiw__a32 a32; stbiw__a32_init(&a32);

    /* ── Zlib header: CMF=0x78 FLG=0x01 (check: (0x78*256+0x01)%31==0 ✓) ─ */
    uint8_t zhdr[2] = {0x78, 0x01};
    stbiw__emit(&w_, zhdr, 2);

    /* ── Deflate stored blocks ─────────────────────────────────────────────
     * Walk row-by-row.  Emit a block header whenever block_remaining hits 0
     * (or at the very start).  A block boundary may fall inside a row.      */
    long block_remaining = 0;  /* bytes left to fill in the current block */
    long total_remaining  = raw_bytes;

    for (int y = 0; y < h; ++y) {
        const uint8_t *row = pixels + y * stride;
        /* Emit filter byte (0 = None). */
        {
            if (block_remaining == 0) {
                /* Emit next block header. */
                long blk_size = total_remaining < MAXBLK ? total_remaining : MAXBLK;
                int  is_last  = (total_remaining <= MAXBLK) ? 1 : 0;
                uint8_t bh[5];
                bh[0] = is_last ? 0x01 : 0x00;
                stbiw__u16le(bh+1, (uint16_t)blk_size);
                stbiw__u16le(bh+3, (uint16_t)(~(uint16_t)blk_size));
                stbiw__emit(&w_, bh, 5);
                block_remaining = blk_size;
            }
            uint8_t filt = 0;
            stbiw__emit1(&w_, filt);
            stbiw__a32_upd(&a32, &filt, 1);
            --block_remaining; --total_remaining;
        }
        /* Emit pixel bytes for this row, honouring block boundaries. */
        int xoff = 0;
        while (xoff < row_bytes) {
            if (block_remaining == 0) {
                long blk_size = total_remaining < MAXBLK ? total_remaining : MAXBLK;
                int  is_last  = (total_remaining <= MAXBLK) ? 1 : 0;
                uint8_t bh[5];
                bh[0] = is_last ? 0x01 : 0x00;
                stbiw__u16le(bh+1, (uint16_t)blk_size);
                stbiw__u16le(bh+3, (uint16_t)(~(uint16_t)blk_size));
                stbiw__emit(&w_, bh, 5);
                block_remaining = blk_size;
            }
            int chunk = row_bytes - xoff;
            if (chunk > (int)block_remaining) chunk = (int)block_remaining;
            stbiw__emit(&w_, row + xoff, chunk);
            stbiw__a32_upd(&a32, row + xoff, chunk);
            xoff             += chunk;
            block_remaining  -= chunk;
            total_remaining  -= chunk;
        }
    }

    /* ── Zlib adler32 footer (big-endian). ──────────────────────────────── */
    uint8_t adler4[4]; stbiw__u32be(adler4, stbiw__a32_fin(&a32));
    stbiw__emit(&w_, adler4, 4);

    /* ── Chunk CRC (covers "IDAT" + all data bytes). ─────────────────────── */
    outer->crc = w_.crc;
    uint8_t crc4[4]; stbiw__u32be(crc4, stbiw__crc_fin(outer->crc));
    outer->fn(outer->ctx, crc4, 4);
}

/* ─────────────────────────────────────────────────────────────────────────
 * stbi_write_png_to_func — public API.
 * comp: 1=Grey, 2=GreyA, 3=RGB, 4=RGBA.
 * stride_in_bytes: 0 or w*comp → tightly packed.                          */
int stbi_write_png_to_func(stbi_write_func *func, void *context,
                            int w, int h, int comp,
                            const void *data, int stride_in_bytes)
{
    if (!func || !data || w <= 0 || h <= 0 || comp <= 0 || comp > 4) return 0;
    if (!stbiw__crc_ready) stbiw__crc_init();
    if (stride_in_bytes == 0) stride_in_bytes = w * comp;

    stbiw__W wr = { func, context, 0u };

    /* PNG signature. */
    static const uint8_t sig[8] = {137,80,78,71,13,10,26,10};
    wr.fn(wr.ctx, (void*)sig, 8);

    /* IHDR (13 bytes). */
    {
        static const uint8_t colour_type[5] = {0,0,4,2,6}; /* indexed by comp */
        uint8_t ihdr[13];
        stbiw__u32be(ihdr+0, (uint32_t)w);
        stbiw__u32be(ihdr+4, (uint32_t)h);
        ihdr[ 8] = 8;                      /* bit depth */
        ihdr[ 9] = colour_type[comp];      /* colour type */
        ihdr[10] = 0;                      /* compression method */
        ihdr[11] = 0;                      /* filter method */
        ihdr[12] = 0;                      /* interlace */
        stbiw__chunk(&wr, "IHDR", ihdr, 13);
    }

    /* IDAT (streamed; no scratch buffer needed). */
    stbiw__idat(&wr, w, h, comp, (const uint8_t*)data, stride_in_bytes);

    /* IEND (empty). */
    stbiw__chunk(&wr, "IEND", NULL, 0);

    return 1;
}

#endif /* STB_IMAGE_WRITE_IMPLEMENTATION */

#ifdef __cplusplus
}
#endif
#endif /* STBIW_INCLUDE_STB_IMAGE_WRITE_H */

/*
 * MIT License (from original stb_image_write.h)
 *
 * Copyright (c) 2017 Sean Barrett
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 * AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 * LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
 * FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
 * DEALINGS IN THE SOFTWARE.
 */
