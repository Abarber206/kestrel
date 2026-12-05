/* Kestrel OS - picture files
 * Uncompressed 24- and 32-bit BMP files, the kind Sketch saves. */
#include "kernel.h"

bool bmp_decode(const void *data, uint32_t size, surface_t *out, const char **why)
{
    const uint8_t *b = data;
    out->px = NULL;
    if (size < 54 || b[0] != 'B' || b[1] != 'M') {
        *why = "not a BMP picture";
        return false;
    }
    uint32_t off = *(const uint32_t *)(b + 10);
    int32_t w = *(const int32_t *)(b + 18);
    int32_t h = *(const int32_t *)(b + 22);
    uint16_t bpp = *(const uint16_t *)(b + 28);
    uint32_t comp = *(const uint32_t *)(b + 30);
    if ((bpp != 24 && bpp != 32) || (comp != 0 && comp != 3) || w <= 0 || h == 0 || w > 4096 || h > 4096 || h < -4096) {
        *why = "only uncompressed 24- or 32-bit BMP pictures are supported";
        return false;
    }
    bool topdown = h < 0;
    if (topdown) h = -h;
    uint32_t row = ((uint32_t)w * (bpp / 8) + 3) & ~3u;
    if (off > size || row * (uint32_t)h > size - off) {
        *why = "the file is cut short";
        return false;
    }
    *out = gfx_alloc(w, h);
    if (!out->px) {
        *why = "not enough memory";
        return false;
    }
    for (int y = 0; y < h; y++) {
        const uint8_t *src = b + off + (uint32_t)(topdown ? y : h - 1 - y) * row;
        uint32_t *dst = out->px + y * out->stride;
        for (int x = 0; x < w; x++) {
            const uint8_t *p = src + x * (bpp / 8);
            dst[x] = (uint32_t)p[2] << 16 | (uint32_t)p[1] << 8 | p[0];
        }
    }
    return true;
}
