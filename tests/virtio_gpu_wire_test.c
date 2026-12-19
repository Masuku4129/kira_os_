/* Compile the same fixture with the host compiler and KCC inside KIRA. */
#include <stdio.h>
#include <string.h>
#include "virtio_gpu_wire.h"

#define CHECK(x) do { if (!(x)) { puts("virtio-gpu-wire: FAIL: " #x); return 1; } } while (0)
static uint32_t le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static int hdr_ok(const uint8_t* p, uint32_t type) {
    unsigned i;
    if (le32(p) != type) return 0;
    for (i = 4; i < 24; ++i) if (p[i] != 0) return 0;
    return 1;
}
static int rect_ok(const uint8_t* p, uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    return le32(p) == x && le32(p + 4) == y && le32(p + 8) == w && le32(p + 12) == h;
}
int main(void) {
    vgpu_hdr_t req;
    vgpu_create_t create;
    vgpu_attach_t attach;
    vgpu_scanout_t scanout;
    vgpu_transfer_t move;
    vgpu_flush_t flush;
    uint8_t* p;
    CHECK(sizeof(vgpu_hdr_t) == 24);
    CHECK(sizeof(vgpu_info_t) == 408);
    CHECK(sizeof(vgpu_create_t) == 40);
    CHECK(sizeof(vgpu_attach_t) == 48);
    CHECK(sizeof(vgpu_scanout_t) == 48);
    CHECK(sizeof(vgpu_transfer_t) == 56);
    CHECK(sizeof(vgpu_flush_t) == 48);
    memset(&req, 255, sizeof req);
    vgpu_get_display_info(&req);
    CHECK(hdr_ok((uint8_t*)&req, 0x0100));
    memset(&create, 255, sizeof create);
    vgpu_create_2d(&create, 7, 1280, 800);
    p = (uint8_t*)&create;
    CHECK(hdr_ok(p, 0x0101) && le32(p + 24) == 7 && le32(p + 28) == 2);
    CHECK(le32(p + 32) == 1280 && le32(p + 36) == 800);
    memset(&attach, 255, sizeof attach);
    vgpu_attach_backing(&attach, 7, 0x0000000110000000ULL, 4096000);
    p = (uint8_t*)&attach;
    CHECK(hdr_ok(p, 0x0106) && le32(p + 24) == 7 && le32(p + 28) == 1);
    CHECK(le32(p + 32) == 0x10000000 && le32(p + 36) == 1 && le32(p + 40) == 4096000 && le32(p + 44) == 0);
    memset(&scanout, 255, sizeof scanout);
    vgpu_set_scanout(&scanout, 7, 0, 1280, 800);
    p = (uint8_t*)&scanout;
    CHECK(hdr_ok(p, 0x0103) && rect_ok(p + 24, 0, 0, 1280, 800));
    CHECK(le32(p + 40) == 0 && le32(p + 44) == 7);
    memset(&move, 255, sizeof move);
    vgpu_transfer_2d(&move, 7, 16, 20, 32, 24, 102464);
    p = (uint8_t*)&move;
    CHECK(hdr_ok(p, 0x0105) && rect_ok(p + 24, 16, 20, 32, 24));
    CHECK(le32(p + 40) == 102464 && le32(p + 44) == 0 && le32(p + 48) == 7 && le32(p + 52) == 0);
    memset(&flush, 255, sizeof flush);
    vgpu_flush_2d(&flush, 7, 16, 20, 32, 24);
    p = (uint8_t*)&flush;
    CHECK(hdr_ok(p, 0x0104) && rect_ok(p + 24, 16, 20, 32, 24) && le32(p + 40) == 7 && le32(p + 44) == 0);
    puts("virtio-gpu-wire: PASS");
    return 0;
}
