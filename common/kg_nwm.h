// 3DS: turns the code of the NWM module (title 0004013000002D02, ".code" of its ExeFS) into a firmware file in the
// layout of the DSi file.
#ifndef KG_NWM_H
#define KG_NWM_H

#include <stdint.h>

// size of the .code once decompressed (0 if the footer is not a valid backward LZ footer)
uint32_t kg_blz_size(const uint8_t *in, uint32_t inSize);

// backward LZ of the ExeFS .code; out holds kg_blz_size() bytes. 0 if it fails
int kg_blz_decompress(const uint8_t *in, uint32_t inSize, uint8_t *out, uint32_t outSize);

// finds the parts in the decompressed code and writes the firmware file (main firmware type 1, the one that runs in DSi
// mode). out must hold KG_NWM_OUT_MAX bytes. Returns the size written, 0 if a part is missing or found twice; found[i]
// gets the number of places found for each of the 4 parts (stub data, stub code, database, main type 1)
#define KG_NWM_OUT_MAX 0x4000u
uint32_t kg_nwm_convert(const uint8_t *code, uint32_t codeSize, uint8_t *out, unsigned found[4]);

#endif
