#ifndef KIRA_VIRTIO_GPU_WIRE_H
#define KIRA_VIRTIO_GPU_WIRE_H

#include <stdint.h>

/* VirtIO GPU 2D wire layout for KIRA's little-endian x86-64 and AArch64.
 * No transport, DMA mapping, queue ownership, or kernel dependencies here. */
enum {
    VGPU_GET_DISPLAY_INFO = 0x0100,
    VGPU_RESOURCE_CREATE_2D = 0x0101,
    VGPU_SET_SCANOUT = 0x0103,
    VGPU_RESOURCE_FLUSH = 0x0104,
    VGPU_TRANSFER_TO_HOST_2D = 0x0105,
    VGPU_RESOURCE_ATTACH_BACKING = 0x0106,
    VGPU_OK_NODATA = 0x1100,
    VGPU_OK_DISPLAY_INFO = 0x1101,
    VGPU_FORMAT_B8G8R8X8 = 2
};

typedef struct { uint32_t type, flags; uint64_t fence; uint32_t ctx, pad; } vgpu_hdr_t;
typedef struct { uint32_t x, y, w, h; } vgpu_rect_t;
typedef struct { vgpu_hdr_t h; struct { vgpu_rect_t r; uint32_t enabled, flags; } mode[16]; } vgpu_info_t;
typedef struct { vgpu_hdr_t h; uint32_t res, format, width, height; } vgpu_create_t;
typedef struct { vgpu_hdr_t h; uint32_t res, n; uint64_t addr; uint32_t len, pad; } vgpu_attach_t;
typedef struct { vgpu_hdr_t h; vgpu_rect_t r; uint32_t scanout, res; } vgpu_scanout_t;
typedef struct { vgpu_hdr_t h; vgpu_rect_t r; uint64_t off; uint32_t res, pad; } vgpu_transfer_t;
typedef struct { vgpu_hdr_t h; vgpu_rect_t r; uint32_t res, pad; } vgpu_flush_t;

static inline void vgpu_zero(void* p, unsigned n) {
    uint8_t* b = (uint8_t*)p;
    while (n--) *b++ = 0;
}
static inline void vgpu_rect(vgpu_rect_t* r, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    r->x = x; r->y = y; r->w = w; r->h = h;
}
static inline void vgpu_get_display_info(vgpu_hdr_t* p) {
    vgpu_zero(p, sizeof *p);
    p->type = VGPU_GET_DISPLAY_INFO;
}
static inline void vgpu_create_2d(vgpu_create_t* p, uint32_t res, uint32_t w, uint32_t h) {
    vgpu_zero(p, sizeof *p);
    p->h.type = VGPU_RESOURCE_CREATE_2D; p->res = res; p->format = VGPU_FORMAT_B8G8R8X8;
    p->width = w; p->height = h;
}
/* One backing segment, as used by the current built-in driver. */
static inline void vgpu_attach_backing(vgpu_attach_t* p, uint32_t res, uint64_t addr, uint32_t len) {
    vgpu_zero(p, sizeof *p);
    p->h.type = VGPU_RESOURCE_ATTACH_BACKING; p->res = res; p->n = 1; p->addr = addr; p->len = len;
}
static inline void vgpu_set_scanout(vgpu_scanout_t* p, uint32_t res, uint32_t index, uint32_t w, uint32_t h) {
    vgpu_zero(p, sizeof *p);
    p->h.type = VGPU_SET_SCANOUT; vgpu_rect(&p->r, 0, 0, w, h); p->scanout = index; p->res = res;
}
static inline void vgpu_transfer_2d(vgpu_transfer_t* p, uint32_t res,
                                   uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint64_t off) {
    vgpu_zero(p, sizeof *p);
    p->h.type = VGPU_TRANSFER_TO_HOST_2D; vgpu_rect(&p->r, x, y, w, h); p->off = off; p->res = res;
}
static inline void vgpu_flush_2d(vgpu_flush_t* p, uint32_t res,
                                uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    vgpu_zero(p, sizeof *p);
    p->h.type = VGPU_RESOURCE_FLUSH; vgpu_rect(&p->r, x, y, w, h); p->res = res;
}
#endif
