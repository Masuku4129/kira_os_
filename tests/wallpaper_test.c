#include <stdio.h>
#include "wallpaper.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "wallpaper: line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void) {
    const uint8_t sample[] = {
        'K','W','P','1', 2,0,0,0, 2,0,0,0,
        255,0,0, 0,255,0, 0,0,255, 255,255,255
    };
    uint32_t px[15];
    for (unsigned i = 0; i < 15; i++) px[i] = 0xDEADC0DEu;
    surface_t dst = { .px=px, .w=4, .h=3, .pitch=5 };
    CHECK(wallpaper_render(&dst, sample, sizeof sample - 1) != 0);
    CHECK(px[0] == 0xDEADC0DEu);
    CHECK(wallpaper_render(&dst, sample, sizeof sample) == 0);
    CHECK(px[0] == 0xFF0000u && px[3] == 0x00FF00u);
    CHECK(px[10] == 0x0000FFu && px[13] == 0xFFFFFFu);
    CHECK(px[4] == 0xDEADC0DEu && px[9] == 0xDEADC0DEu && px[14] == 0xDEADC0DEu);
    // Wide destination center-crops rows; it does not letterbox.
    surface_t wide = { .px=px, .w=4, .h=1, .pitch=5 };
    CHECK(wallpaper_render(&wide, sample, sizeof sample) == 0);
    CHECK(px[0] == 0x800080u && px[3] == 0x80FF80u);
    puts("wallpaper: RGB fit, center crop, guarded pitch and unchanged target after failed input passed");
}
