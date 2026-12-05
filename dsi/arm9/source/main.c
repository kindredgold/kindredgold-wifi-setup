// Kindred Gold Wi-Fi setup for DSi, ARM9.
// 1. Reads the Wi-Fi firmware file of this console from its NAND (read only, see arm7/source/nand_ro.c), or takes the
//    copy kept on the SD card by an earlier run.
// 2. Keeps a copy on the SD card (sd:/_nds/kindredgold/wifi_fw_dsi.bin), read back and compared.
// 3. Writes it into the reserved slot of a Kindred Gold ROM, in place (the size of the ROM does not change), and reads it
//    back.
// Nothing is written to the NAND. On the SD card, only the copy and the slot of the chosen ROM are written.
#include <dirent.h>
#include <fat.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <nds.h>

#include "kg_slot.h"

#define COPY_DIR  "sd:/_nds/kindredgold"
#define COPY_PATH COPY_DIR "/wifi_fw_dsi.bin"
#define MAX_ROMS  24

struct KgShared {
    u32 ack;
    u8 *buf;
    u32 max;
    u32 nd[8];
};
static struct KgShared sh __attribute__((aligned(32)));

static u8 *gFw;
static u32 gFwSize;

typedef struct {
    char path[256];
    kg_slot_info slot;
} Rom;
static Rom gRoms[MAX_ROMS];
static int gRomCount;

static u32 WaitKey(u32 mask)
{
    for (;;) {
        swiWaitForVBlank();
        scanKeys();
        u32 k = keysDown() & mask;
        if (k)
            return k;
    }
}

static void Stop(void)
{
    printf("\nPress START to quit.\n");
    WaitKey(KEY_START);
    exit(0);
}

static const char *SourceText(u16 source)
{
    switch (source) {
    case KG_SRC_NONE: return "no firmware";
    case KG_SRC_DSI_NAND: return "DSi firmware";
    case KG_SRC_3DS_NWM: return "3DS firmware";
    case KG_SRC_TEST: return "test build";
    }
    return "unknown";
}

static const char *NandText(u32 step)
{
    if (step >= 10 && step <= 14)
        return "Wi-Fi firmware not found in the NAND";
    if (step == 15)
        return "firmware file too big";
    if (step == 17)
        return "refused command (safety stop)";
    return "NAND not readable";
}

static int ReadNand(void)
{
    const u32 max = 0x40000;
    u8 *b = memalign(32, max);
    if (!b)
        return 0;
    memset(b, 0, max);
    DC_FlushRange(b, max);
    memset(&sh, 0, sizeof(sh));
    sh.buf = b;
    sh.max = max;
    DC_FlushRange(&sh, sizeof(sh));
    fifoSendValue32(FIFO_USER_04, (u32)&sh);
    for (int t = 0; t < 600; t++) {
        swiWaitForVBlank();
        DC_InvalidateRange(&sh, sizeof(sh));
        if (sh.ack == 31)
            break;
    }
    DC_InvalidateRange(b, max);
    if (sh.ack != 31) {
        printf("NAND: no answer from the ARM7\n");
        free(b);
        return 0;
    }
    if (sh.nd[0] != 0) {
        printf("NAND: %s (step %lu)\n", NandText(sh.nd[0]), sh.nd[0]);
        if (sh.nd[0] >= 10 && sh.nd[0] <= 12)
            printf("On a 3DS, use the 3DS version\nof this setup instead.\n");
        free(b);
        return 0;
    }
    gFw = b;
    gFwSize = sh.nd[5];
    return 1;
}

static int ReadCopy(void)
{
    FILE *f = fopen(COPY_PATH, "rb");
    if (!f)
        return 0;
    u8 *b = memalign(32, KG_SLOT_MAX_FILE);
    u32 n = b ? (u32)fread(b, 1, KG_SLOT_MAX_FILE, f) : 0;
    fclose(f);
    if (!b)
        return 0;
    gFw = b;
    gFwSize = n;
    return 1;
}

static int SaveCopy(void)
{
    mkdir("sd:/_nds", 0777);
    mkdir(COPY_DIR, 0777);
    FILE *f = fopen(COPY_PATH, "wb");
    if (!f)
        return 0;
    int ok = fwrite(gFw, 1, gFwSize, f) == gFwSize;
    ok = (fclose(f) == 0) && ok;
    if (!ok)
        return 0;
    f = fopen(COPY_PATH, "rb");
    if (!f)
        return 0;
    static u8 buf[0x1000];
    for (u32 pos = 0; pos < gFwSize && ok;) {
        u32 n = gFwSize - pos < sizeof(buf) ? gFwSize - pos : sizeof(buf);
        ok = fread(buf, 1, n, f) == n && !memcmp(buf, gFw + pos, n);
        pos += n;
    }
    fclose(f);
    return ok;
}

static int SkipDir(const char *name)
{
    static const char *const skip[] = { "_nds", "Nintendo 3DS", "DCIM", "luma", "3ds", "gm9", "private", "System Volume Information" };
    for (unsigned i = 0; i < sizeof(skip) / sizeof(skip[0]); i++)
        if (!strcasecmp(name, skip[i]))
            return 1;
    return name[0] == '.';
}

// .nds files with a Kindred Gold slot, at most three folders deep
static void FindRoms(const char *dir, int depth)
{
    DIR *d = opendir(dir);
    if (!d)
        return;
    struct dirent *e;
    while ((e = readdir(d)) && gRomCount < MAX_ROMS) {
        char path[256];
        if (snprintf(path, sizeof(path), "%s%s%s", dir, dir[strlen(dir) - 1] == '/' ? "" : "/", e->d_name) >= (int)sizeof(path))
            continue;
        if (e->d_type == DT_DIR) {
            if (depth < 3 && !SkipDir(e->d_name))
                FindRoms(path, depth + 1);
            continue;
        }
        size_t l = strlen(e->d_name);
        if (l < 4 || strcasecmp(e->d_name + l - 4, ".nds"))
            continue;
        FILE *f = fopen(path, "rb");
        if (!f)
            continue;
        kg_slot_info s;
        if (kg_slot_find(f, &s) == KG_OK) {
            strcpy(gRoms[gRomCount].path, path);
            gRoms[gRomCount].slot = s;
            gRomCount++;
        }
        fclose(f);
    }
    closedir(d);
}

static void ShowRoms(int sel)
{
    printf("\x1b[8;0H\x1b[J");
    for (int i = 0; i < gRomCount; i++) {
        const Rom *r = &gRoms[i];
        const char *name = strrchr(r->path, '/') + 1;
        printf("%c %.29s\n", i == sel ? '>' : ' ', name);
        printf("   %s%s\n", SourceText(r->slot.source), r->slot.size && !r->slot.crcOk ? " (damaged)" : "");
    }
}

int main(void)
{
    consoleDemoInit();
    printf("KINDRED GOLD WI-FI SETUP (DSi)\n\n");
    if (!isDSiMode()) {
        printf("Start this in DSi mode\n(TWiLight Menu++ on a DSi).\n");
        Stop();
    }
    if (!fatInitDefault()) {
        printf("SD card not readable.\n");
        Stop();
    }

    // firmware
    struct stat st;
    int haveCopy = stat(COPY_PATH, &st) == 0;
    int fromCopy = 0;
    if (haveCopy) {
        printf("A copy from an earlier run is\non the SD card.\nA: read the console again\nY: use the copy\n");
        fromCopy = WaitKey(KEY_A | KEY_Y) == KEY_Y;
        printf("\x1b[2;0H\x1b[J");
    }
    if (fromCopy ? !ReadCopy() : !ReadNand()) {
        if (fromCopy)
            printf("The copy cannot be read.\n");
        Stop();
    }
    kg_fw_info fi;
    int r = kg_fw_check(gFw, gFwSize, &fi);
    printf("Firmware: %lu bytes, %s\n", gFwSize, r == KG_OK ? "OK" : kg_error_text(r));
    if (r != KG_OK)
        Stop();
    if (!fromCopy)
        printf("Copy on the SD card: %s\n", SaveCopy() ? "OK" : "FAILED");

    // ROM
    printf("Looking for Kindred Gold...\n");
    FindRoms("sd:/", 0);
    if (!gRomCount) {
        printf("No Kindred Gold ROM with a\nWi-Fi slot found on the SD card.\n");
        Stop();
    }
    int sel = 0;
    for (;;) {
        printf("\x1b[6;0H\x1b[JUP/DOWN, A: write  START: quit\n");
        ShowRoms(sel);
        u32 k = WaitKey(KEY_UP | KEY_DOWN | KEY_A | KEY_START);
        if (k & KEY_START)
            exit(0);
        if (k & KEY_UP)
            sel = sel ? sel - 1 : gRomCount - 1;
        if (k & KEY_DOWN)
            sel = (sel + 1) % gRomCount;
        if (!(k & KEY_A))
            continue;
        Rom *rom = &gRoms[sel];
        const char *name = strrchr(rom->path, '/') + 1;
        printf("\x1b[6;0H\x1b[J%.31s\n\nWrite the Wi-Fi firmware\ninto this ROM?\n\nA: yes  B: no\n", name);
        if (WaitKey(KEY_A | KEY_B) & KEY_B)
            continue;
        printf("\x1b[6;0H\x1b[J%.31s\n\nWriting, do not turn off...\n", name);
        FILE *f = fopen(rom->path, "r+b");
        r = f ? kg_slot_find(f, &rom->slot) : KG_ERR_READ;
        if (r == KG_OK)
            r = kg_slot_write(f, &rom->slot, gFw, gFwSize, KG_SRC_DSI_NAND);
        if (f && fclose(f) != 0 && r == KG_OK)
            r = KG_ERR_WRITE;
        if (r == KG_OK) {
            f = fopen(rom->path, "rb");
            r = f ? kg_slot_find(f, &rom->slot) : KG_ERR_READ;
            if (f)
                fclose(f);
        }
        printf("\x1b[6;0H\x1b[J%.31s\n\n%s\n\nA: another ROM  START: quit\n", name,
               r == KG_OK && rom->slot.crcOk ? "Done: Wi-Fi firmware installed." : kg_error_text(r));
        if (WaitKey(KEY_A | KEY_START) & KEY_START)
            exit(0);
    }
}
