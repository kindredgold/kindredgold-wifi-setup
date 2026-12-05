// Read-only reader for the DSi NAND (eMMC): reads the Wi-Fi firmware file of the console
// (title 0003000F-484E4341, content/*.app).
//
// - Only read commands can be sent: every command goes through Send(), which refuses any command word that is not in
//   kAllowed (CMD0, CMD1, CMD2, CMD3, CMD7, CMD16, CMD17 single block read) and any data transfer that is not a read.
//   No CMD6: the bus stays 1 bit. nand_ro_check.sh checks this at build time.
// - Only port 1 of the SD/MMC controller (the eMMC) is used, never the SD card (port 0).
// - The registers of the controller that are written are saved first and restored at the end; its interrupts are
//   masked meanwhile.
// - Nothing starts while the controller is in use (kgNandIdle).
// - Every wait is bounded.
// No libnds or BIOS call. Register layout and init sequence after libnds (BlocksDS, Zlib, source/arm7/tmio.twl.c,
// storage/*.twl.c, by profi200 and edo9300) and GBATEK.
#include <stdint.h>

typedef uint8_t kg_u8;
typedef uint16_t kg_u16;
typedef uint32_t kg_u32;

// ---------------------------------------------------------------------------------------------------------------------
// SD/MMC controller (TMIO, 0x04004800), offsets as in libnds tmio.h
#define T16(o) (*(volatile kg_u16 *)(0x04004800u + (o)))
#define T32(o) (*(volatile kg_u32 *)(0x04004800u + (o)))
#define T_CMD        0x000
#define T_PORTSEL    0x002
#define T_ARG        0x004
#define T_STOP       0x008
#define T_BLKCNT     0x00A
#define T_RESP       0x00C
#define T_STATUS     0x01C
#define T_STATUSMASK 0x020
#define T_CLK        0x024
#define T_BLKLEN     0x026
#define T_OPTION     0x028
#define T_DMAEXT     0x0D8
#define T_FIFO32CNT  0x100
#define T_BLKLEN32   0x104
#define T_BLKCNT32   0x108
#define T_FIFO32     0x10C

#define ST_RESP_END  (1u << 0)
#define ST_DATA_END  (1u << 2)
#define ST_CMD_BUSY  (1u << 30)
#define ST_ERR       0x807F0000u // illegal access, timeouts, CRC, stop bit, FIFO over/underflow, command index
#define F32_EN       (1u << 1)
#define F32_FULL     (1u << 8)
#define F32_CLEAR    (1u << 10)
#define CLK_EN       (1u << 8)
#define CLK_DIV2     0u          // about 16.8 MHz
#define CLK_DIV128   (1u << 5)   // about 262 kHz, for the identification
#define OPT_1BIT     0xC0B8u     // bus width 1, default timings

// command words (response type in bits 8-10, data enable bit 11, data read bit 12)
#define CMD0_GO_IDLE   0x0300u
#define CMD1_OP_COND   0x0701u
#define CMD2_ALL_CID   0x0602u
#define CMD3_SET_RCA   0x0403u
#define CMD7_SELECT    0x0507u
#define CMD16_BLKLEN   0x0410u
#define CMD17_READ     0x1C11u
static const kg_u16 kAllowed[] = { CMD0_GO_IDLE, CMD1_OP_COND, CMD2_ALL_CID, CMD3_SET_RCA, CMD7_SELECT, CMD16_BLKLEN,
                                   CMD17_READ };

// AES engine (ARM7), key slot 3 = NAND key of the console, set by the system
#define AES_CNT    (*(volatile kg_u32 *)0x04004400u)
#define AES_BLKCNT (*(volatile kg_u32 *)0x04004404u)
#define AES_WR     (*(volatile kg_u32 *)0x04004408u)
#define AES_RD     (*(volatile kg_u32 *)0x0400440Cu)
#define AES_IV     ((volatile kg_u8 *)0x04004420u)
#define AES_SLOT3_KEYY_W3 (*(volatile kg_u32 *)0x040044FCu) // key slot 3 (0x040044D0), key Y (+0x20), word 3
#define AES_CTR_SLOT3 ((2u << 28) | (1u << 24) | (3u << 26) | (1u << 10) | (1u << 11)) // CTR, apply key, slot 3, flush

#define KG_NAND_OK 0
#define KG_NAND_IN_PROGRESS 0x100u

// result: step where the read stopped (see kgNandStep)
struct KgNandDiag {
    kg_u32 step, status, ocr, cid0, part, fileSize, apps, refused;
};

static kg_u32 sSector[128];   // one sector, word aligned
static kg_u8 sIv[16];
static kg_u32 sHc;            // 1: sector addressing
static struct KgNandDiag *sDiag;

static void Delay(kg_u32 n)
{
    for (volatile kg_u32 i = 0; i < n; i++)
        ;
}

// elapsed time in screen lines (263 per frame)
kg_u32 kgNandLines;
static kg_u32 sLastLine;
static void Tick(void)
{
    kg_u32 v = *(volatile kg_u16 *)0x04000006u & 0x1FF;
    kgNandLines += (v + 263 - sLastLine) % 263;
    sLastLine = v;
}

// 1 when the controller is free: no NDMA channel enabled, no command busy, no status bit left for another driver
kg_u32 kgNandBusyStatus;
kg_u32 kgNandIdle(void)
{
    for (kg_u32 ch = 0; ch < 4; ch++)
        if (*(volatile kg_u32 *)(0x0400411Cu + 0x1C * ch) & 0x80000000u) {
            kgNandBusyStatus = 0xD0000000u | ch;
            return 0;
        }
    kg_u32 s = T32(T_STATUS);
    if (s & (ST_ERR | ST_CMD_BUSY | ST_RESP_END | ST_DATA_END | (1u << 24) | (1u << 25))) {
        kgNandBusyStatus = s;
        return 0;
    }
    return 1;
}

static kg_u16 rd16(const kg_u8 *p) { return p[0] | (p[1] << 8); }
static kg_u32 rd32(const kg_u8 *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((kg_u32)p[3] << 24); }

// ---------------------------------------------------------------------------------------------------------------------
// the only function that starts a command on the controller
static kg_u32 Send(kg_u16 cmd, kg_u32 arg, kg_u32 *data, kg_u32 resp[4])
{
    kg_u32 ok = 0;
    for (kg_u32 i = 0; i < sizeof(kAllowed) / sizeof(kAllowed[0]); i++)
        if (kAllowed[i] == cmd)
            ok = 1;
    if (!ok || ((cmd & (1u << 11)) && !(cmd & (1u << 12))) || ((cmd & (1u << 11)) && !data)) {
        sDiag->refused = cmd ? cmd : 0xFFFF; // never sent
        return 0xFFFFFFFFu;
    }
    kg_u32 t = 0;
    while (T32(T_STATUS) & ST_CMD_BUSY)
        if (++t > 2000000)
            return 0xFFFFFFFEu;
    T16(T_PORTSEL) = (T16(T_PORTSEL) & ~3u) | 1u; // the eMMC, never the SD card
    T32(T_STATUS) = ST_CMD_BUSY;
    T16(T_BLKCNT) = 1;
    T16(T_BLKCNT32) = 1;
    T16(T_STOP) = 0;
    T32(T_ARG) = arg;
    T16(T_FIFO32CNT) = F32_CLEAR | F32_EN;
    T16(T_CMD) = cmd;

    kg_u32 acc = 0;
    t = 0;
    while (!(acc & (ST_RESP_END | ST_ERR))) {
        kg_u32 s = T32(T_STATUS);
        acc |= s;
        T32(T_STATUS) = ~s | ST_CMD_BUSY;
        if (++t > 2000000)
            return acc | 0x80000000u;
    }
    if (resp)
        for (kg_u32 i = 0; i < 4; i++)
            resp[i] = T32(T_RESP + 4 * i);
    if (cmd & (1u << 11)) {
        t = 0;
        while (!(acc & ST_ERR) && !(T16(T_FIFO32CNT) & F32_FULL)) {
            kg_u32 s = T32(T_STATUS);
            acc |= s;
            T32(T_STATUS) = ~s | ST_CMD_BUSY;
            if (++t > 4000000)
                return acc | 0x80000000u;
        }
        if (!(acc & ST_ERR))
            for (kg_u32 i = 0; i < 128; i++)
                data[i] = T32(T_FIFO32);
        t = 0;
        while (!(acc & (ST_DATA_END | ST_ERR))) {
            kg_u32 s = T32(T_STATUS);
            acc |= s;
            T32(T_STATUS) = ~s | ST_CMD_BUSY;
            if (++t > 2000000)
                return acc | 0x80000000u;
        }
    }
    return acc & ST_ERR;
}

// ---------------------------------------------------------------------------------------------------------------------
// SHA-1 of the CID (counter of the NAND encryption)
static kg_u32 rol(kg_u32 x, int n) { return (x << n) | (x >> (32 - n)); }

static void Sha1Cid(const kg_u8 cid[16], kg_u8 out[20])
{
    static kg_u32 w[80];
    static kg_u8 blk[64];
    kg_u32 h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    for (int i = 0; i < 64; i++)
        blk[i] = 0;
    for (int i = 0; i < 16; i++)
        blk[i] = cid[i];
    blk[16] = 0x80;
    blk[63] = 16 * 8; // message length in bits
    for (int i = 0; i < 16; i++)
        w[i] = ((kg_u32)blk[4 * i] << 24) | (blk[4 * i + 1] << 16) | (blk[4 * i + 2] << 8) | blk[4 * i + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    kg_u32 a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        kg_u32 f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        kg_u32 t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
    for (int i = 0; i < 5; i++) {
        out[4 * i] = h[i] >> 24;
        out[4 * i + 1] = h[i] >> 16;
        out[4 * i + 2] = h[i] >> 8;
        out[4 * i + 3] = h[i];
    }
}

// one sector: read, then decrypt in place (AES-CTR, counter = SHA-1 of the CID + sector * 32, little endian)
static kg_u32 ReadSector(kg_u32 lba)
{
    Tick();
    kg_u32 r = Send(CMD17_READ, sHc ? lba : lba * 512, sSector, 0);
    if (r)
        return r;
    AES_CNT = AES_CTR_SLOT3;
    AES_BLKCNT = 32u << 16;
    kg_u32 add = lba * 32, carry = 0;
    for (int i = 0; i < 16; i++) {
        kg_u32 s = sIv[i] + (add & 0xFF) + carry;
        AES_IV[i] = (kg_u8)s;
        carry = s >> 8;
        add >>= 8;
    }
    AES_CNT |= 1u << 31;
    for (kg_u32 chunk = 0; chunk < 8; chunk++) {
        for (kg_u32 j = 0; j < 16; j++)
            AES_WR = sSector[chunk * 16 + j];
        kg_u32 t = 0;
        while (((AES_CNT >> 5) & 0x1F) < 16)
            if (++t > 1000000)
                return 0x80000001u;
        for (kg_u32 j = 0; j < 16; j++)
            sSector[chunk * 16 + j] = AES_RD;
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------------------------------
// The read is a state machine: each call of kgNandStep takes the controller, does units of work (about one sector each)
// within a time budget, and restores the controller.
enum {
    S_START, S_OPCOND, S_IDENT, S_MBR, S_BOOT, S_DIR, S_FILE, S_END
};

static struct {
    kg_u8 *out;
    kg_u32 max;
    struct KgNandDiag *diag;
    kg_u32 state, result, tries, clk;
    kg_u32 level, dir, c, sec, apps, foundC, foundSize; // directory walk
    kg_u32 fc, fsec, done, size;                        // the file
} n;

// FAT16, read only
static kg_u32 sFat, sRoot, sRootSecs, sData, sSpc;

static kg_u32 NextCluster(kg_u32 c)
{
    if (ReadSector(sFat + (c * 2) / 512))
        return 0xFFFFFFFFu;
    return rd16((const kg_u8 *)sSector + (c * 2) % 512);
}

static const char *const kPath[5] = { "TITLE      ", "0003000F   ", "484E4341   ", "CONTENT    ", "????????APP" };

#define U_MORE  0x100u // unit done, go on
#define U_YIELD 0x101u // wait for the next call (eMMC not ready yet)

// one directory sector: levels 0-3 look for the next folder, level 4 for the last .app of content
static kg_u32 DirUnit(void)
{
    kg_u32 lba;
    if (n.dir == 0) {
        if (n.sec >= sRootSecs)
            goto end;
        lba = sRoot + n.sec;
    } else {
        if (n.sec == sSpc) {
            n.c = NextCluster(n.c);
            n.sec = 0;
        }
        if (n.c < 2 || n.c >= 0xFFF8)
            goto end;
        lba = sData + (n.c - 2) * sSpc + n.sec;
    }
    n.sec++;
    kg_u32 r = ReadSector(lba);
    if (r) {
        n.diag->status = r;
        return 10 + n.level;
    }
    const char *name = kPath[n.level];
    kg_u32 wantDir = n.level < 4;
    for (kg_u32 e = 0; e < 16; e++) {
        const kg_u8 *d = (const kg_u8 *)sSector + e * 32;
        if (d[0] == 0)
            goto end;
        if (d[0] == 0xE5 || d[11] == 0x0F || (d[11] & 0x08))
            continue;
        if (!!(d[11] & 0x10) != !!wantDir)
            continue;
        kg_u32 match = 1;
        for (int i = 0; i < 11; i++)
            if (name[i] != '?' && name[i] != d[i])
                match = 0;
        if (!match)
            continue;
        if (wantDir) {
            n.dir = n.c = rd16(d + 26);
            n.sec = 0;
            n.level++;
            return U_MORE;
        }
        n.apps++;
        n.foundC = rd16(d + 26);
        n.foundSize = rd32(d + 28);
    }
    if (++n.tries > 4096)
        goto end;
    return U_MORE;
end:
    if (n.level < 4 || !n.apps)
        return n.level < 4 ? 10 + n.level : 14;
    n.diag->apps = n.apps;
    n.diag->fileSize = n.size = n.foundSize;
    if (n.size > n.max || n.size < 0x100)
        return 15;
    n.fc = n.foundC;
    n.fsec = n.done = 0;
    n.state = S_FILE;
    return U_MORE;
}

static kg_u32 Unit(void)
{
    kg_u32 r, resp[4];
    struct KgNandDiag *diag = n.diag;
    const kg_u8 *s = (const kg_u8 *)sSector;
    switch (n.state) {
    case S_START:
        n.clk = CLK_EN | CLK_DIV128;
        T16(T_CLK) = n.clk;
        Delay(1000);
        if ((r = Send(CMD0_GO_IDLE, 0, 0, 0)))
            return diag->status = r, 2;
        n.state = S_OPCOND;
        n.tries = 0;
        return U_MORE;
    case S_OPCOND:
        if ((r = Send(CMD1_OP_COND, 0x40100000u, 0, resp)))
            return diag->status = r, 3;
        diag->ocr = resp[0];
        if (!(resp[0] & 0x80000000u))
            return ++n.tries > 200 ? 3 : U_YIELD;
        sHc = (resp[0] & 0x40000000u) ? 1 : 0;
        n.state = S_IDENT;
        return U_MORE;
    case S_IDENT: {
        if ((r = Send(CMD2_ALL_CID, 0, 0, resp)))
            return diag->status = r, 4;
        kg_u8 cid[16], sha[20];
        for (int i = 0; i < 16; i++)
            cid[i] = resp[i / 4] >> (8 * (i % 4));
        diag->cid0 = resp[0];
        Sha1Cid(cid, sha);
        for (int i = 0; i < 16; i++)
            sIv[i] = sha[i];
        if ((r = Send(CMD3_SET_RCA, 1u << 16, 0, resp)))
            return diag->status = r, 5;
        if ((r = Send(CMD7_SELECT, 1u << 16, 0, resp)))
            return diag->status = r, 6;
        n.clk = CLK_EN | CLK_DIV2;
        T16(T_CLK) = n.clk;
        if ((r = Send(CMD16_BLKLEN, 512, 0, resp)))
            return diag->status = r, 7;
        AES_SLOT3_KEYY_W3 = 0xE1A00005u; // the NAND key of slot 3 is derived again
        n.state = S_MBR;
        return U_MORE;
    }
    case S_MBR: // MBR, first partition (FAT16)
        if ((r = ReadSector(0)))
            return diag->status = r, 8;
        if (s[510] != 0x55 || s[511] != 0xAA)
            return diag->status = 0x55AA, 8;
        diag->part = rd32(s + 0x1BE + 8);
        n.state = S_BOOT;
        return U_MORE;
    case S_BOOT:
        if ((r = ReadSector(diag->part)))
            return diag->status = r, 9;
        if (rd16(s + 0x0B) != 512 || !s[0x0D] || !s[0x10] || !rd16(s + 0x16))
            return diag->status = 0xB007, 9;
        sSpc = s[0x0D];
        sFat = diag->part + rd16(s + 0x0E);
        sRoot = sFat + s[0x10] * rd16(s + 0x16);
        sRootSecs = (rd16(s + 0x11) * 32 + 511) / 512;
        sData = sRoot + sRootSecs;
        n.level = n.dir = n.c = n.sec = n.apps = n.tries = 0;
        n.state = S_DIR;
        return U_MORE;
    case S_DIR:
        return DirUnit();
    case S_FILE: {
        if (n.done >= n.size)
            return KG_NAND_OK;
        if (n.fsec == sSpc) {
            n.fc = NextCluster(n.fc);
            n.fsec = 0;
        }
        if (n.fc < 2 || n.fc >= 0xFFF8)
            return diag->status = n.fc, 16;
        if ((r = ReadSector(sData + (n.fc - 2) * sSpc + n.fsec)))
            return diag->status = r, 16;
        n.fsec++;
        kg_u32 k = n.size - n.done < 512 ? n.size - n.done : 512;
        for (kg_u32 i = 0; i < k; i++)
            n.out[n.done + i] = s[i];
        n.done += k;
        return n.done >= n.size ? KG_NAND_OK : U_MORE;
    }
    }
    return 18;
}

// starts a read of the Wi-Fi firmware file into out (at most max bytes); then call kgNandStep until it ends
void kgNandBegin(kg_u8 *out, kg_u32 max, struct KgNandDiag *diag)
{
    for (kg_u32 i = 0; i < sizeof(*diag) / 4; i++)
        ((kg_u32 *)diag)[i] = 0;
    for (kg_u32 i = 0; i < sizeof(n) / 4; i++)
        ((kg_u32 *)&n)[i] = 0;
    n.out = out;
    n.max = max;
    n.diag = diag;
    n.state = S_START;
    sDiag = diag;
}

// bytes of the file read so far
kg_u32 kgNandDone(void)
{
    return n.done;
}

// goes forward for about budget screen lines (at least one unit). Returns KG_NAND_IN_PROGRESS (call again later),
// 1 (controller in use: call again later), KG_NAND_OK (the file is in out) or the step where it stopped:
// 2 CMD0, 3 CMD1 / not ready, 4 CMD2, 5 CMD3, 6 CMD7, 7 CMD16, 8 MBR, 9 FAT16 boot sector, 10 title, 11 0003000F,
// 12 484E4341, 13 content, 14 no .app, 15 file too big, 16 read of the file, 17 refused command
kg_u32 kgNandStep(kg_u32 budget)
{
    struct KgNandDiag *diag = n.diag;
    if (n.state == S_END)
        return diag->step;
    if (!kgNandIdle()) {
        diag->status = kgNandBusyStatus;
        return 1;
    }
    kgNandLines = 0;
    sLastLine = *(volatile kg_u16 *)0x04000006u & 0x1FF;

    kg_u16 portsel = T16(T_PORTSEL), clk = T16(T_CLK), blklen = T16(T_BLKLEN), option = T16(T_OPTION);
    kg_u16 blkcnt = T16(T_BLKCNT), stop = T16(T_STOP), dmaext = T16(T_DMAEXT), f32cnt = T16(T_FIFO32CNT);
    kg_u16 blklen32 = T16(T_BLKLEN32), blkcnt32 = T16(T_BLKCNT32);
    kg_u32 mask = T32(T_STATUSMASK), arg = T32(T_ARG);

    T32(T_STATUSMASK) = 0xFFFFFFFFu;
    T16(T_DMAEXT) = dmaext | (1u << 1); // needed by the 32-bit FIFO
    T16(T_PORTSEL) = (portsel & ~3u) | 1u;
    T16(T_OPTION) = OPT_1BIT;
    T16(T_BLKLEN) = 512;
    T16(T_BLKLEN32) = 512;
    if (n.clk)
        T16(T_CLK) = n.clk;

    kg_u32 r;
    do {
        r = Unit();
        Tick();
    } while (r == U_MORE && kgNandLines < budget);
    if (diag->refused)
        r = 17;

    T16(T_CLK) = clk;
    T16(T_OPTION) = option;
    T16(T_BLKLEN) = blklen;
    T16(T_BLKLEN32) = blklen32;
    T16(T_BLKCNT) = blkcnt;
    T16(T_BLKCNT32) = blkcnt32;
    T16(T_STOP) = stop;
    T32(T_ARG) = arg;
    T16(T_FIFO32CNT) = f32cnt | F32_CLEAR;
    T16(T_DMAEXT) = dmaext;
    T16(T_PORTSEL) = portsel;
    T32(T_STATUS) = ST_CMD_BUSY;
    T32(T_STATUSMASK) = mask;
    Tick();

    if (r == U_MORE || r == U_YIELD)
        return KG_NAND_IN_PROGRESS;
    n.state = S_END;
    return diag->step = r;
}

// the whole read at once: 1 if the controller is busy, else the result of kgNandStep
kg_u32 kgNandReadWifiFw(kg_u8 *out, kg_u32 max, struct KgNandDiag *diag)
{
    kgNandBegin(out, max, diag);
    kg_u32 r;
    while ((r = kgNandStep(0xFFFFFFFFu)) == KG_NAND_IN_PROGRESS)
        Delay(40000);
    return diag->step = r;
}
