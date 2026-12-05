// Firmware slot of a Kindred Gold ROM (see kg_slot.h)
#include "kg_slot.h"

#include <string.h>

#define KG_MEMBER 22u

static uint32_t rd32(const uint8_t *p)
{
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

uint32_t kg_crc32(const void *data, uint32_t size)
{
    const uint8_t *p = data;
    uint32_t c = 0xFFFFFFFFu;
    while (size--) {
        c ^= *p++;
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
    }
    return ~c;
}

const char *kg_error_text(int err)
{
    switch (err) {
    case KG_OK: return "OK";
    case KG_ERR_READ: return "the file cannot be read";
    case KG_ERR_NOT_KINDRED: return "not a Kindred Gold ROM";
    case KG_ERR_NO_PATH: return "not a Kindred Gold ROM (no a/0/2/8)";
    case KG_ERR_NOT_NARC: return "not a Kindred Gold ROM (a/0/2/8)";
    case KG_ERR_NO_SLOT: return "this Kindred Gold version has no Wi-Fi slot";
    case KG_ERR_FW_SIZE: return "firmware file of an unexpected size";
    case KG_ERR_FW_FORMAT: return "firmware file not recognised";
    case KG_ERR_WRITE: return "write error on the SD card";
    case KG_ERR_VERIFY: return "read back differs";
    }
    return "unknown error";
}

static int readAt(FILE *f, uint32_t off, void *buf, uint32_t size)
{
    if (fseek(f, (long)off, SEEK_SET) != 0)
        return 0;
    return fread(buf, 1, size, f) == size;
}

// id of the entry called name in the directory dirId (0xF000 + n), or -1; *isDir tells what it is
static int fntLookup(FILE *f, uint32_t fnt, uint32_t fntSize, uint16_t dirId, const char *name, int *isDir)
{
    uint8_t e[8], len;
    char n[128];
    uint32_t i = dirId & 0xFFF;
    if ((i + 1) * 8 > fntSize || !readAt(f, fnt + i * 8, e, 8))
        return -1;
    uint32_t sub = fnt + rd32(e);
    uint16_t fileId = rd16(e + 4);
    for (int guard = 0; guard < 4096; guard++) {
        if (sub >= fnt + fntSize || !readAt(f, sub, &len, 1) || len == 0)
            return -1;
        uint32_t l = len & 0x7F;
        if (!readAt(f, sub + 1, n, l))
            return -1;
        n[l] = 0;
        if (len & 0x80) {
            uint8_t id[2];
            if (!readAt(f, sub + 1 + l, id, 2))
                return -1;
            if (!strcmp(n, name)) {
                *isDir = 1;
                return rd16(id);
            }
            sub += 1 + l + 2;
        } else {
            if (!strcmp(n, name)) {
                *isDir = 0;
                return fileId;
            }
            fileId++;
            sub += 1 + l;
        }
    }
    return -1;
}

int kg_slot_find(FILE *rom, kg_slot_info *out)
{
    uint8_t h[0x50];
    memset(out, 0, sizeof(*out));
    if (!readAt(rom, 0, h, sizeof(h)))
        return KG_ERR_READ;
    if (memcmp(h + 0x0C, "IPKE", 4))
        return KG_ERR_NOT_KINDRED;
    uint32_t fnt = rd32(h + 0x40), fntSize = rd32(h + 0x44), fat = rd32(h + 0x48), fatSize = rd32(h + 0x4C);

    // a/0/2/8
    static const char *const path[4] = { "a", "0", "2", "8" };
    int id = 0xF000, isDir = 1;
    for (int k = 0; k < 4; k++) {
        if (!isDir)
            return KG_ERR_NO_PATH;
        id = fntLookup(rom, fnt, fntSize, (uint16_t)id, path[k], &isDir);
        if (id < 0)
            return KG_ERR_NO_PATH;
    }
    if (isDir || (uint32_t)(id + 1) * 8 > fatSize)
        return KG_ERR_NO_PATH;
    uint8_t fe[8];
    if (!readAt(rom, fat + id * 8, fe, 8))
        return KG_ERR_READ;
    uint32_t narc = rd32(fe), narcEnd = rd32(fe + 4);

    // NARC: header, BTAF (member table), BTNF, GMIF (data)
    uint8_t nh[0x1C];
    if (narcEnd <= narc + sizeof(nh) || !readAt(rom, narc, nh, sizeof(nh)))
        return KG_ERR_NOT_NARC;
    if (memcmp(nh, "NARC", 4) || (memcmp(nh + 0x10, "BTAF", 4) && memcmp(nh + 0x10, "FATB", 4)))
        return KG_ERR_NOT_NARC;
    uint32_t btafSize = rd32(nh + 0x14), count = rd16(nh + 0x18);
    if (count <= KG_MEMBER)
        return KG_ERR_NO_SLOT;
    uint8_t me[8], ch[8];
    if (!readAt(rom, narc + 0x1C + KG_MEMBER * 8, me, 8))
        return KG_ERR_READ;
    uint32_t btnf = narc + 0x10 + btafSize;
    if (!readAt(rom, btnf, ch, 8))
        return KG_ERR_READ;
    uint32_t gmif = btnf + rd32(ch + 4);
    if (!readAt(rom, gmif, ch, 8) || (memcmp(ch, "GMIF", 4) && memcmp(ch, "IMGF", 4)))
        return KG_ERR_NOT_NARC;
    uint32_t start = gmif + 8 + rd32(me), end = gmif + 8 + rd32(me + 4);
    if (end - start != KG_SLOT_SIZE || end > narcEnd)
        return KG_ERR_NO_SLOT;

    uint8_t sh[0x10];
    if (!readAt(rom, start, sh, sizeof(sh)))
        return KG_ERR_READ;
    if (memcmp(sh, "KGFW", 4) || rd16(sh + 0x0C) != KG_SLOT_FORMAT)
        return KG_ERR_NO_SLOT;
    out->offset = start;
    out->size = rd32(sh + 4);
    out->crc = rd32(sh + 8);
    out->source = rd16(sh + 0x0E);
    if (out->size > KG_SLOT_MAX_FILE) {
        out->crcOk = 0;
        return KG_OK;
    }
    // check the file in place (or that an empty slot is clean), in pieces
    static uint8_t buf[0x2000];
    uint32_t c = 0xFFFFFFFFu, left = out->size, pos = start + 0x10;
    while (left) {
        uint32_t n = left < sizeof(buf) ? left : sizeof(buf);
        if (!readAt(rom, pos, buf, n))
            return KG_ERR_READ;
        for (uint32_t i = 0; i < n; i++) {
            c ^= buf[i];
            for (int k = 0; k < 8; k++)
                c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1)));
        }
        left -= n;
        pos += n;
    }
    out->crcOk = out->size ? (~c == out->crc) : (out->crc == 0);
    return KG_OK;
}

int kg_fw_check(const uint8_t *f, uint32_t size, kg_fw_info *out)
{
    memset(out, 0, sizeof(*out));
    if (size < 0x100 || size > KG_SLOT_MAX_FILE)
        return KG_ERR_FW_SIZE;
    // part count at 0xA2, part table at 0xA4 (start, length, ..., 0x20 each)
    out->parts = f[0xA2];
    for (uint32_t p = 0; p < out->parts && p < 4; p++) {
        if (0xA4 + p * 0x20 + 8 > size)
            break;
        uint32_t start = rd32(f + 0xA4 + p * 0x20), len = rd32(f + 0xA8 + p * 0x20);
        if (len < 0x40 || start > size || len > size - start)
            continue;
        const uint8_t *q = f + start;
        uint32_t nsub = q[0], nchip = q[1], coff = q[2] | (q[3] << 8);
        if (nchip && coff + 8 <= len) {
            out->chip[p][0] = rd32(q + coff);
            out->chip[p][1] = rd32(q + coff + 4);
        }
        int have = 0;
        for (uint32_t s = 0; s < nsub && s < 8 && 4 + s * 16 + 16 <= len; s++) {
            const uint8_t *e = q + 4 + s * 16;
            uint32_t idn = rd32(e + 8) & 0xFF, so = rd32(e), sl = rd32(e + 4);
            if (idn < 6 && sl && so <= len && sl <= len - so)
                have |= 1 << idn;
        }
        if ((have & 0x36) == 0x36) // 1 main, 2 database, 4 stub code, 5 stub data
            out->complete++;
    }
    return out->complete ? KG_OK : KG_ERR_FW_FORMAT;
}

int kg_slot_write(FILE *rom, const kg_slot_info *slot, const uint8_t *fw, uint32_t size, uint16_t source)
{
    if (size > KG_SLOT_MAX_FILE)
        return KG_ERR_FW_SIZE;
    uint8_t h[0x10];
    memcpy(h, "KGFW", 4);
    wr32(h + 4, size);
    wr32(h + 8, size ? kg_crc32(fw, size) : 0);
    h[0x0C] = KG_SLOT_FORMAT;
    h[0x0D] = 0;
    h[0x0E] = (uint8_t)source;
    h[0x0F] = (uint8_t)(source >> 8);
    static uint8_t zero[0x1000];
    // the file first, then the header: an interrupted write leaves a slot whose CRC does not match (never used)
    if (fseek(rom, (long)slot->offset + 0x10, SEEK_SET) != 0 || fwrite(fw, 1, size, rom) != size)
        return KG_ERR_WRITE;
    for (uint32_t left = KG_SLOT_MAX_FILE - size; left;) {
        uint32_t n = left < sizeof(zero) ? left : sizeof(zero);
        if (fwrite(zero, 1, n, rom) != n)
            return KG_ERR_WRITE;
        left -= n;
    }
    if (fflush(rom) != 0)
        return KG_ERR_WRITE;
    if (fseek(rom, (long)slot->offset, SEEK_SET) != 0 || fwrite(h, 1, sizeof(h), rom) != sizeof(h) || fflush(rom) != 0)
        return KG_ERR_WRITE;
    // read back: the whole slot as a new reader would see it
    kg_slot_info back;
    int r = kg_slot_find(rom, &back);
    if (r != KG_OK)
        return r;
    if (back.offset != slot->offset || back.size != size || back.source != source || !back.crcOk)
        return KG_ERR_VERIFY;
    static uint8_t buf[0x1000];
    for (uint32_t pos = 0; pos < size;) {
        uint32_t n = size - pos < sizeof(buf) ? size - pos : sizeof(buf);
        if (!readAt(rom, slot->offset + 0x10 + pos, buf, n) || memcmp(buf, fw + pos, n))
            return KG_ERR_VERIFY;
        pos += n;
    }
    return KG_OK;
}
