// Homebrew sound needs the 3DS's own sound firmware as a file on the SD card. Every console has it inside its Home Menu:
// this copies it from there once, as the DSP1 app does (method: github.com/zoogie/DSP1, MIT). Only plain C up to __3DS__, for the PC test.
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include "dspfirm.h"

static uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

// Programs are packed from their end backwards, with the sizes in the last 8 bytes. 0 = not packed in a way that makes sense.
uint32_t dsp_unpacked_size(const uint8_t foot[8], uint32_t size)
{
    uint32_t more = le32(foot + 4), body = le32(foot) & 0xFFFFFF, head = foot[3];
    return size < 16 || body > size || head < 8 || head > body || more > 0x1000000 ? 0 : size + more;
}

// Unpacks within the same buffer, which holds `size` packed bytes and has room for `full`.
bool dsp_unpack(uint8_t *b, uint32_t size, uint32_t full)
{
    uint32_t in = size - b[size - 5], stop = size - (le32(b + size - 8) & 0xFFFFFF), out = full;
    while (in > stop) {
        uint8_t flags = b[--in];
        for (int i = 0; i < 8 && in > stop; i++, flags <<= 1) {
            if (flags & 0x80) {
                if (in < stop + 2)
                    return false;
                in -= 2;
                uint32_t v = b[in] | b[in + 1] << 8, n = (v >> 12) + 3, back = (v & 0xFFF) + 3;
                if (out < n || out - n < in || back > full - out)
                    return false;
                for (; n--; out--)
                    b[out - 1] = b[out - 1 + back];
            } else {
                if (out <= in - 1)
                    return false;
                b[--out] = b[--in];
            }
        }
    }
    return true;
}

static uint32_t ror(uint32_t v, int n) { return v >> n | v << (32 - n); }
void dsp_sha256(const uint8_t *p, uint32_t len, uint8_t out[32])
{
    static const uint32_t k[64] = {
        0x428A2F98, 0x71374491, 0xB5C0FBCF, 0xE9B5DBA5, 0x3956C25B, 0x59F111F1, 0x923F82A4, 0xAB1C5ED5,
        0xD807AA98, 0x12835B01, 0x243185BE, 0x550C7DC3, 0x72BE5D74, 0x80DEB1FE, 0x9BDC06A7, 0xC19BF174,
        0xE49B69C1, 0xEFBE4786, 0x0FC19DC6, 0x240CA1CC, 0x2DE92C6F, 0x4A7484AA, 0x5CB0A9DC, 0x76F988DA,
        0x983E5152, 0xA831C66D, 0xB00327C8, 0xBF597FC7, 0xC6E00BF3, 0xD5A79147, 0x06CA6351, 0x14292967,
        0x27B70A85, 0x2E1B2138, 0x4D2C6DFC, 0x53380D13, 0x650A7354, 0x766A0ABB, 0x81C2C92E, 0x92722C85,
        0xA2BFE8A1, 0xA81A664B, 0xC24B8B70, 0xC76C51A3, 0xD192E819, 0xD6990624, 0xF40E3585, 0x106AA070,
        0x19A4C116, 0x1E376C08, 0x2748774C, 0x34B0BCB5, 0x391C0CB3, 0x4ED8AA4A, 0x5B9CCA4F, 0x682E6FF3,
        0x748F82EE, 0x78A5636F, 0x84C87814, 0x8CC70208, 0x90BEFFFA, 0xA4506CEB, 0xBEF9A3F7, 0xC67178F2};
    uint32_t h[8] = {
        0x6A09E667, 0xBB67AE85, 0x3C6EF372, 0xA54FF53A, 0x510E527F, 0x9B05688C, 0x1F83D9AB, 0x5BE0CD19};
    uint32_t blocks = (len + 9 + 63) / 64;
    for (uint32_t n = 0; n < blocks; n++) {
        uint32_t w[64], v[8];
        for (uint32_t i = 0; i < 64; i++) {
            uint32_t at = n * 64 + i, c = at < len ? p[at] : at == len ? 0x80 : 0;
            if (n == blocks - 1 && i >= 59)
                c = i == 59 ? len >> 29 : len << 3 >> (63 - i) * 8 & 255;
            w[i / 4] = i % 4 ? w[i / 4] << 8 | c : c;
        }
        for (int i = 16; i < 64; i++)
            w[i] = w[i - 16] + w[i - 7] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
        memcpy(v, h, sizeof v);
        for (int i = 0; i < 64; i++) {
            uint32_t a = v[0], e = v[4];
            uint32_t t = v[7] + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & v[5]) ^ (~e & v[6])) + k[i] + w[i];
            uint32_t u = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & v[1]) ^ (a & v[2]) ^ (v[1] & v[2]));
            memmove(v + 1, v, 28);
            v[4] += t;
            v[0] = t + u;
        }
        for (int i = 0; i < 8; i++)
            h[i] += v[i];
    }
    for (int i = 0; i < 32; i++)
        out[i] = h[i / 4] >> (3 - i % 4) * 8;
}

// The firmware inside an unpacked program: "DSP1" at 100, its size, then up to ten parts with a SHA-256 each. Only a whole one counts.
const uint8_t *dsp_find(const uint8_t *b, uint32_t len, uint32_t *size)
{
    for (uint32_t i = 0x100; i + 0x200 <= len; i++) {
        if (b[i] != 'D' || memcmp(b + i, "DSP1", 4))
            continue;
        const uint8_t *f = b + i - 0x100;
        uint32_t all = le32(b + i + 4), parts = 0;
        if (all < 0x300 || all > len - (i - 0x100))
            continue;
        for (; parts < 10; parts++) {
            const uint8_t *part = f + 0x120 + parts * 0x30;
            uint32_t at = le32(part), n = le32(part + 8);
            uint8_t sum[32];
            if (!n)
                break;
            if (at > all || n > all - at)
                goto next;
            dsp_sha256(f + at, n, sum);
            if (memcmp(sum, part + 0x10, 32))
                goto next;
        }
        if (parts) {
            *size = all;
            return f;
        }
    next:;
    }
    return NULL;
}

#ifdef __3DS__
#include <3ds.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#define FIRM "sdmc:/3ds/dspfirm.cdc"

static bool from_home_menu(u32 title)
{
    static const u32 code[5] = {0, 0, 2, 0x646F632E, 0x65}; // ".code"
    u32 where[4] = {title, 0x00040030, MEDIATYPE_NAND, 0}, got = 0, n = 0;
    Handle h;
    if (R_FAILED(FSUSER_OpenFileDirectly(&h, ARCHIVE_SAVEDATA_AND_CONTENT, (FS_Path){PATH_BINARY, sizeof where, where},
                                         (FS_Path){PATH_BINARY, sizeof code, code}, FS_OPEN_READ, 0)))
        return false;
    u64 size = 0;
    u8 foot[8], *b = NULL;
    const u8 *firm = NULL;
    u32 full = 0;
    if (R_SUCCEEDED(FSFILE_GetSize(h, &size)) && size >= 16 && size < 0x1000000 && R_SUCCEEDED(FSFILE_Read(h, &got, size - 8, foot, 8)) && got == 8)
        full = dsp_unpacked_size(foot, size);
    if (full && (b = malloc(full)) && R_SUCCEEDED(FSFILE_Read(h, &got, 0, b, size)) && got == size && dsp_unpack(b, size, full))
        firm = dsp_find(b, full, &n);
    FSFILE_Close(h);
    bool ok = false;
    if (firm) { // under another name first, so a half-written file never counts
        FILE *f = fopen(FIRM ".new", "wb");
        if (f) {
            ok = fwrite(firm, 1, n, f) == n;
            ok = !fclose(f) && ok && !rename(FIRM ".new", FIRM);
            if (!ok)
                remove(FIRM ".new");
        }
    }
    free(b);
    return ok;
}

int dsp_firmware(void)
{
    static const u32 titles[] = {0x8F02, 0x9802, 0x8202, 0xA102, 0xA902, 0xB102}; // Americas, Europe, Japan, China, Korea, Taiwan
    struct stat st;
    if (!stat(FIRM, &st))
        return 0;
    for (u32 i = 0; i < sizeof titles / sizeof *titles; i++)
        if (from_home_menu(titles[i]))
            return 1;
    return -1;
}
#endif
