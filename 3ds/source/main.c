// Kindred Gold Wi-Fi setup for 3DS (.3dsx, Homebrew Launcher).
// 1. Reads the code of the NWM module of this console (title 0004013000002D02, ExeFS ".code", read only) the way DSP1
//    (zoogie, MIT) reads a code file, or takes the copy kept on the SD card by an earlier run.
// 2. Decompresses it and takes out the Wi-Fi firmware of the chip (kg_nwm.c).
// 3. Keeps a copy on the SD card (sdmc:/_nds/kindredgold/wifi_fw_3ds.bin), read back and compared.
// 4. Writes it into the reserved slot of a Kindred Gold ROM, in place (the size of the ROM does not change), and reads it
//    back.
// Nothing is written to the NAND. On the SD card, only the copy and the slot of the chosen ROM are written.
#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "kg_nwm.h"
#include "kg_slot.h"

#define COPY_DIR  "sdmc:/_nds/kindredgold"
#define COPY_PATH COPY_DIR "/wifi_fw_3ds.bin"
#define MAX_ROMS  24

static uint8_t gFw[KG_NWM_OUT_MAX];
static uint32_t gFwSize;

typedef struct {
    char path[256];
    kg_slot_info slot;
} Rom;
static Rom gRoms[MAX_ROMS];
static int gRomCount;

static u32 WaitKey(u32 mask)
{
    while (aptMainLoop()) {
        gspWaitForVBlank();
        hidScanInput();
        u32 k = hidKeysDown() & mask;
        if (k)
            return k;
    }
    return KEY_START;
}

static void Quit(void)
{
    gfxExit();
    exit(0);
}

static void Stop(void)
{
    printf("\nPress START to quit.\n");
    WaitKey(KEY_START);
    Quit();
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

// the ExeFS ".code" of a title on the NAND, read only
static Result OpenCode(Handle *out, u64 tid)
{
    u32 archivePath[4] = { (u32)tid, (u32)(tid >> 32), MEDIATYPE_NAND, 0 };
    static const u32 filePath[5] = { 0, 0, 2, 0x646F632E, 0x00000065 }; // ExeFS, ".code"
    return FSUSER_OpenFileDirectly(out, (FS_ArchiveID)0x2345678A, (FS_Path){ PATH_BINARY, sizeof(archivePath), archivePath },
                                   (FS_Path){ PATH_BINARY, sizeof(filePath), filePath }, FS_OPEN_READ, 0);
}

static int ReadConsole(void)
{
    static const u64 tids[2] = { 0x0004013000002D02ULL, 0x0004013020002D02ULL }; // NWM (the second: New 3DS variant, if any)
    Handle h = 0;
    Result res = -1;
    for (int i = 0; i < 2 && R_FAILED(res); i++)
        res = OpenCode(&h, tids[i]);
    if (R_FAILED(res)) {
        printf("NWM module not readable (%08lX).\n", res);
        return 0;
    }
    u64 size = 0;
    u32 got = 0;
    FSFILE_GetSize(h, &size);
    u8 *packed = size && size < 0x200000 ? malloc((size_t)size) : NULL;
    if (packed)
        FSFILE_Read(h, &got, 0, packed, (u32)size);
    FSFILE_Close(h);
    if (!packed || got != size) {
        printf("NWM module: read error.\n");
        free(packed);
        return 0;
    }
    u32 full = kg_blz_size(packed, got);
    u8 *code = full ? malloc(full) : NULL;
    int ok = code && kg_blz_decompress(packed, got, code, full);
    free(packed);
    if (!ok) {
        printf("NWM module: not compressed as expected.\n");
        free(code);
        return 0;
    }
    unsigned found[4];
    gFwSize = kg_nwm_convert(code, full, gFw, found);
    free(code);
    if (!gFwSize) {
        printf("Wi-Fi firmware not found in NWM\n(places %u %u %u %u).\n", found[0], found[1], found[2], found[3]);
        return 0;
    }
    return 1;
}

static int ReadCopy(void)
{
    FILE *f = fopen(COPY_PATH, "rb");
    if (!f)
        return 0;
    gFwSize = (u32)fread(gFw, 1, sizeof(gFw), f);
    fclose(f);
    return gFwSize > 0;
}

static int SaveCopy(void)
{
    mkdir("sdmc:/_nds", 0777);
    mkdir(COPY_DIR, 0777);
    FILE *f = fopen(COPY_PATH, "wb");
    if (!f)
        return 0;
    int ok = fwrite(gFw, 1, gFwSize, f) == gFwSize;
    ok = (fclose(f) == 0) && ok;
    if (!ok)
        return 0;
    static u8 back[KG_NWM_OUT_MAX];
    f = fopen(COPY_PATH, "rb");
    if (!f)
        return 0;
    ok = fread(back, 1, sizeof(back), f) == gFwSize && !memcmp(back, gFw, gFwSize);
    fclose(f);
    return ok;
}

static int SkipDir(const char *name)
{
    static const char *const skip[] = { "_nds", "Nintendo 3DS", "DCIM", "luma", "3ds", "gm9", "private", "cias" };
    for (unsigned i = 0; i < sizeof(skip) / sizeof(skip[0]); i++)
        if (!strcasecmp(name, skip[i]))
            return 1;
    return name[0] == '.';
}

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
        struct stat st;
        if (stat(path, &st) != 0)
            continue;
        if (S_ISDIR(st.st_mode)) {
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
    printf("\x1b[9;1H\x1b[J");
    for (int i = 0; i < gRomCount; i++) {
        const Rom *r = &gRoms[i];
        printf("%c %.46s\n", i == sel ? '>' : ' ', strrchr(r->path, '/') + 1);
        printf("   %s%s\n", SourceText(r->slot.source), r->slot.size && !r->slot.crcOk ? " (damaged)" : "");
    }
}

int main(void)
{
    gfxInitDefault();
    consoleInit(GFX_TOP, NULL);
    printf("KINDRED GOLD WI-FI SETUP (3DS)\n\n");

    // firmware
    struct stat st;
    int fromCopy = 0;
    if (stat(COPY_PATH, &st) == 0) {
        printf("A copy from an earlier run is on the SD card.\nA: read the console again   Y: use the copy\n");
        fromCopy = WaitKey(KEY_A | KEY_Y) == KEY_Y;
        printf("\x1b[3;1H\x1b[J");
    }
    if (fromCopy ? !ReadCopy() : !ReadConsole()) {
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
    FindRoms("sdmc:/", 0);
    if (!gRomCount) {
        printf("No Kindred Gold ROM with a Wi-Fi slot found\non the SD card.\n");
        Stop();
    }
    int sel = 0;
    for (;;) {
        printf("\x1b[7;1H\x1b[JUP/DOWN, A: write   START: quit\n");
        ShowRoms(sel);
        u32 k = WaitKey(KEY_UP | KEY_DOWN | KEY_A | KEY_START);
        if (k & KEY_START)
            Quit();
        if (k & KEY_UP)
            sel = sel ? sel - 1 : gRomCount - 1;
        if (k & KEY_DOWN)
            sel = (sel + 1) % gRomCount;
        if (!(k & KEY_A))
            continue;
        Rom *rom = &gRoms[sel];
        const char *name = strrchr(rom->path, '/') + 1;
        printf("\x1b[7;1H\x1b[J%.48s\n\nWrite the Wi-Fi firmware into this ROM?\n\nA: yes   B: no\n", name);
        if (WaitKey(KEY_A | KEY_B) & KEY_B)
            continue;
        printf("\x1b[7;1H\x1b[J%.48s\n\nWriting, do not turn off...\n", name);
        FILE *f = fopen(rom->path, "r+b");
        r = f ? kg_slot_find(f, &rom->slot) : KG_ERR_READ;
        if (r == KG_OK)
            r = kg_slot_write(f, &rom->slot, gFw, gFwSize, KG_SRC_3DS_NWM);
        if (f && fclose(f) != 0 && r == KG_OK)
            r = KG_ERR_WRITE;
        if (r == KG_OK) {
            f = fopen(rom->path, "rb");
            r = f ? kg_slot_find(f, &rom->slot) : KG_ERR_READ;
            if (f)
                fclose(f);
        }
        printf("\x1b[7;1H\x1b[J%.48s\n\n%s\n\nA: another ROM   START: quit\n", name,
               r == KG_OK && rom->slot.crcOk ? "Done: Wi-Fi firmware installed." : kg_error_text(r));
        if (WaitKey(KEY_A | KEY_START) & KEY_START)
            Quit();
    }
}
