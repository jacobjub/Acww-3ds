#pragma once
#include <stdint.h>
#include <stdbool.h>
int dsp_firmware(void); // makes /3ds/dspfirm.cdc from this console's Home Menu if it is missing: 0 = was there, 1 = made, -1 = could not
uint32_t dsp_unpacked_size(const uint8_t foot[8], uint32_t size);
bool dsp_unpack(uint8_t *b, uint32_t size, uint32_t full);
const uint8_t *dsp_find(const uint8_t *b, uint32_t len, uint32_t *size);
void dsp_sha256(const uint8_t *p, uint32_t len, uint8_t out[32]);
