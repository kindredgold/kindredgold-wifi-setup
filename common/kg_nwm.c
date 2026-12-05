// 3DS: NWM code to firmware file (see kg_nwm.h)
#include "kg_nwm.h"

#include <string.h>

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

uint32_t kg_blz_size(const uint8_t *in, uint32_t inSize)
{
    if (inSize < 8)
        return 0;
    uint32_t bounds = rd32(in + inSize - 8), extra = rd32(in + inSize - 4);
    uint32_t head = bounds >> 24, top = bounds & 0xFFFFFF;
    if (head < 8 || head > top || top > inSize || extra > 0x01000000u)
        return 0;
    return inSize + extra;
}

int kg_blz_decompress(const uint8_t *in, uint32_t inSize, uint8_t *out, uint32_t outSize)
{
    if (kg_blz_size(in, inSize) != outSize)
        return 0;
    uint32_t bounds = rd32(in + inSize - 8);
    uint32_t index = inSize - (bounds >> 24), stop = inSize - (bounds & 0xFFFFFF), pos = outSize;
    memset(out, 0, outSize);
    memcpy(out, in, inSize);
    while (index > stop) {
        uint8_t control = in[--index];
        for (int i = 0; i < 8 && index > stop; i++, control <<= 1) {
            if (control & 0x80) {
                if (index - stop < 2)
                    return 0;
                index -= 2;
                uint32_t seg = in[index] | (in[index + 1] << 8);
                uint32_t len = ((seg >> 12) & 15) + 3, off = (seg & 0x0FFF) + 2;
                if (pos < len)
                    return 0;
                for (uint32_t j = 0; j < len; j++) {
                    if (pos + off >= outSize)
                        return 0;
                    out[pos - 1] = out[pos + off];
                    pos--;
                }
            } else {
                if (pos < 1)
                    return 0;
                out[--pos] = in[--index];
            }
        }
    }
    return 1;
}

// the code is loaded at 0x00100000; each part is referred to by a pair of aligned pointers (start, end) or (end, start)
#define NWM_BASE 0x00100000u

static unsigned FindPart(const uint8_t *code, uint32_t size, uint32_t partSize, uint32_t *where)
{
    uint32_t top = NWM_BASE + size, first = 0;
    unsigned hits = 0;
    for (uint32_t o = 0; o + 8 < size; o += 4) {
        uint32_t a = rd32(code + o), b = rd32(code + o + 4);
        for (int k = 0; k < 2; k++) {
            uint32_t s = k ? b : a, e = k ? a : b;
            if (s >= NWM_BASE && s < e && e <= top && e - s == partSize) {
                // distinct places only (the same place seen again counts once); 2 means "more than one"
                if (hits == 0) {
                    first = s - NWM_BASE;
                    hits = 1;
                } else if (s - NWM_BASE != first) {
                    hits = 2;
                }
            }
        }
    }
    *where = first;
    return hits;
}

uint32_t kg_nwm_convert(const uint8_t *code, uint32_t codeSize, uint8_t *out, unsigned found[4])
{
    // stub data, stub code, database, main firmware type 1
    static const uint32_t size[4] = { 56, 790, 488, 0x1B1B };
    static const uint32_t id[4] = { 5, 4, 2, 1 };
    static const uint32_t dst[4] = { 0x524C00, 0x527000, 0x53FE18, 0x524C00 };
    uint32_t at[4];
    int ok = 1;
    for (int i = 0; i < 4; i++) {
        found[i] = FindPart(code, codeSize, size[i], &at[i]);
        if (found[i] != 1)
            ok = 0;
    }
    if (!ok)
        return 0;
    // layout: header 0x100 (version 2 at 0xA0, 1 part at 0xA2, part table at 0xA4), then the part:
    // [0] sub-entry count, [1] chip count, [2..3] chip list offset, sub-entries (source, length, id, destination) in the
    // order main, database, stub code, stub data, chip list (0D000001, 2300006F), then the data, each padded to 4
    static const int order[4] = { 3, 2, 1, 0 };
    memset(out, 0, KG_NWM_OUT_MAX);
    uint8_t *body = out + 0x100;
    uint32_t coff = 4 + 16 * 4, len = (coff + 8 + 15) & ~15u;
    body[0] = 4;
    body[1] = 1;
    body[2] = coff & 0xFF;
    body[3] = coff >> 8;
    wr32(body + coff, 0x0D000001u);
    wr32(body + coff + 4, 0x2300006Fu);
    for (int k = 0; k < 4; k++) {
        int i = order[k];
        if (0x100 + len + size[i] + 3 > KG_NWM_OUT_MAX)
            return 0;
        memcpy(body + len, code + at[i], size[i]);
        wr32(body + 4 + 16 * k, len);
        wr32(body + 4 + 16 * k + 4, size[i]);
        wr32(body + 4 + 16 * k + 8, id[i]);
        wr32(body + 4 + 16 * k + 12, dst[i]);
        len += (size[i] + 3) & ~3u;
    }
    out[0xA0] = 2;
    out[0xA2] = 1;
    wr32(out + 0xA4, 0x100);
    wr32(out + 0xA8, len);
    return 0x100 + len;
}
