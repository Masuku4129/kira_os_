#ifndef KIRA_WALLPAPER_H
#define KIRA_WALLPAPER_H
#include "gfx2d.h"
#include <stddef.h>

#define WALLPAPER_MAX_W 960u
#define WALLPAPER_MAX_H 540u
#define WALLPAPER_MAX_BYTES (12u + WALLPAPER_MAX_W * WALLPAPER_MAX_H * 3u)

static inline uint32_t wallpaper_u32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

/* KWP1 = magic, LE width/height, packed RGB8. Fill and center-crop a native surface. */
static inline int wallpaper_render(surface_t* dst, const uint8_t* data, size_t len) {
    if (!dst || !dst->px || dst->w < 1 || dst->h < 1 || dst->pitch < dst->w ||
        !data || len < 12 || len > WALLPAPER_MAX_BYTES ||
        data[0] != 'K' || data[1] != 'W' || data[2] != 'P' || data[3] != '1') return -1;
    const unsigned iw = wallpaper_u32(data + 4), ih = wallpaper_u32(data + 8);
    if (iw < 2 || iw > WALLPAPER_MAX_W || ih < 2 || ih > WALLPAPER_MAX_H ||
        len != 12u + (uint64_t)iw * ih * 3u) return -1;
    const uint8_t* rgb = data + 12;
    const uint64_t full_w = (uint64_t)iw << 16, full_h = (uint64_t)ih << 16;
    uint64_t crop_w = full_w, crop_h = full_h;
    if ((uint64_t)dst->w * ih >= (uint64_t)dst->h * iw) crop_h = (full_w * dst->h) / dst->w;
    else crop_w = (full_h * dst->w) / dst->h;
    const uint64_t ox = (full_w - crop_w) / 2, oy = (full_h - crop_h) / 2;
    const uint64_t dx = crop_w / dst->w, dy = crop_h / dst->h;
    for (int y = 0; y < dst->h; y++) {
        uint64_t fy = oy + dy * y + dy / 2;
        fy = fy < 32768 ? 0 : fy - 32768;
        unsigned y0 = (unsigned)(fy >> 16), ty = (fy >> 8) & 255u;
        if (y0 >= ih - 1) { y0 = ih - 2; ty = 256; }
        const uint8_t* r0 = rgb + (size_t)y0 * iw * 3u;
        const uint8_t* r1 = r0 + iw * 3u;
        for (int x = 0; x < dst->w; x++) {
            uint64_t fx = ox + dx * x + dx / 2;
            fx = fx < 32768 ? 0 : fx - 32768;
            unsigned x0 = (unsigned)(fx >> 16), tx = (fx >> 8) & 255u;
            if (x0 >= iw - 1) { x0 = iw - 2; tx = 256; }
            uint32_t color = 0;
            for (unsigned k = 0; k < 3; k++) {
                unsigned i = x0 * 3u + k;
                const unsigned top = r0[i] * (256 - tx) + r0[i + 3] * tx;
                const unsigned bot = r1[i] * (256 - tx) + r1[i + 3] * tx;
                color = (color << 8) | ((top * (256 - ty) + bot * ty + 32768u) >> 16);
            }
            dst->px[(size_t)y * dst->pitch + x] = color;
        }
    }
    return 0;
}
#endif
