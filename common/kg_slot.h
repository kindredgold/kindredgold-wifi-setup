// Shared by the DSi and 3DS setups: finds the reserved firmware slot in a Kindred Gold ROM, checks a firmware file,
// writes it in place (the size of the ROM never changes) and reads it back. Plain C and stdio only.
//
// Slot, format 1: member 22 of a/0/2/8, always KG_SLOT_SIZE bytes.
//   +0x00 'KGFW'  +0x04 size of the file (0: empty)  +0x08 CRC32 of the file (zlib)  +0x0C u16 format (1)
//   +0x0E u16 source (KG_SRC_*)  +0x10 the file, zeros after
#ifndef KG_SLOT_H
#define KG_SLOT_H

#include <stdint.h>
#include <stdio.h>

#define KG_SLOT_SIZE     0x20000u
#define KG_SLOT_MAX_FILE (KG_SLOT_SIZE - 0x10u)
#define KG_SLOT_FORMAT   1u

#define KG_SRC_NONE      0u
#define KG_SRC_DSI_NAND  1u
#define KG_SRC_3DS_NWM   2u
#define KG_SRC_TEST      3u

enum {
    KG_OK = 0,
    KG_ERR_READ = 1,       // the file cannot be read (too short, read error)
    KG_ERR_NOT_KINDRED,    // not a HeartGold based ROM (game code IPKE)
    KG_ERR_NO_PATH,        // no a/0/2/8 in its file system
    KG_ERR_NOT_NARC,       // a/0/2/8 is not a NARC
    KG_ERR_NO_SLOT,        // no member 22 of the slot size, or no 'KGFW' format 1 there
    KG_ERR_FW_SIZE,        // firmware file too small or too large for the slot
    KG_ERR_FW_FORMAT,      // firmware file without a complete part (stub, main firmware, database)
    KG_ERR_WRITE,          // write error
    KG_ERR_VERIFY,         // read back differs
};

typedef struct {
    uint32_t offset;   // absolute offset of the slot in the ROM file
    uint32_t size;     // size of the file in the slot (0: empty)
    uint32_t crc;      // CRC32 stored in the slot
    uint16_t source;   // KG_SRC_*
    int crcOk;         // 1: the stored file matches its CRC, or the slot is empty and clean
} kg_slot_info;

typedef struct {
    unsigned parts;          // parts in the file
    unsigned complete;       // parts with stub data, stub code, main firmware and database
    uint32_t chip[4][2];     // chip id and ROM version of the first chip of each part (0 when unreadable)
} kg_fw_info;

uint32_t kg_crc32(const void *data, uint32_t size);
const char *kg_error_text(int err);

// reads the slot of an open ROM (opened "rb" or "r+b")
int kg_slot_find(FILE *rom, kg_slot_info *out);

// checks a firmware file in the format of the DSi file 00000002.app
int kg_fw_check(const uint8_t *fw, uint32_t size, kg_fw_info *out);

// writes fw into the slot found by kg_slot_find (ROM opened "r+b"), then reads the whole slot back and compares
int kg_slot_write(FILE *rom, const kg_slot_info *slot, const uint8_t *fw, uint32_t size, uint16_t source);

#endif
