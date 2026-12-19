#include "icons.h"
#include "gfxui.h"
#include "theme.h"

/* Координаты значка заданы в сетке 0..64 (центр 32): переводятся в 1/16 пикселя. */
typedef struct { surface_t* s; int cx, cy, size; uint32_t col; unsigned alpha; int w16; } pen_t;

static int X(const pen_t* p, int u) { return p->cx * 16 + (u - 32) * p->size * 16 / 64; }
static int Y(const pen_t* p, int v) { return p->cy * 16 + (v - 32) * p->size * 16 / 64; }

static void ln(const pen_t* p, int x0, int y0, int x1, int y1) { ui_seg(p->s, X(p, x0), Y(p, y0), X(p, x1), Y(p, y1), p->w16, p->col, p->alpha); }

static void poly(const pen_t* p, const int* pts, int n, int closed) {
    for (int i = 0; i + 1 < n; i++) ln(p, pts[2 * i], pts[2 * i + 1], pts[2 * i + 2], pts[2 * i + 3]);
    if (closed && n > 2) ln(p, pts[2 * n - 2], pts[2 * n - 1], pts[0], pts[1]);
}

/* Окружность из отрезков (32 шага по таблице синусов в 1/1024). */
static const int16_t sn[33] = { 0, 200, 392, 569, 724, 851, 946, 1004, 1024, 1004, 946, 851, 724, 569, 392, 200, 0,
                                -200, -392, -569, -724, -851, -946, -1004, -1024, -1004, -946, -851, -724, -569, -392, -200, 0 };
static int cs(int i) { return sn[(i + 8) % 32]; }
static void circle(const pen_t* p, int u, int v, int r) {
    for (int i = 0; i < 32; i++)
        ln(p, u + r * cs(i) / 1024, v + r * sn[i] / 1024, u + r * cs(i + 1) / 1024, v + r * sn[i + 1] / 1024);
}
static void dot(const pen_t* p, int u, int v, int r) {
    int rr = r * p->size / 64; if (rr < 1) rr = 1;
    ui_disc(p->s, X(p, u) / 16, Y(p, v) / 16, rr, p->col, p->alpha);
}

static void shape(const pen_t* p, int kind) {
    switch (kind) {
    case ICON_TERMINAL: {
        static const int box[] = { 6, 12, 58, 12, 58, 52, 6, 52 };
        poly(p, box, 4, 1);
        ln(p, 16, 24, 26, 32); ln(p, 26, 32, 16, 40);
        ln(p, 30, 42, 46, 42);
        break;
    }
    case ICON_FOLDER: {
        /* Spatial 01 folder.svg, rounded corners sampled on the native 64-unit grid. */
        static const int f[] = { 5, 16, 7, 12, 11, 11, 24, 11, 32, 19, 53, 19, 57, 20, 59, 24,
                                 59, 48, 57, 52, 53, 53, 11, 53, 7, 52, 5, 48 };
        poly(p, f, 14, 1);
        break;
    }
    case ICON_FILE: {
        /* Spatial 01 file.svg; keep the folded corner and the two text strokes. */
        static const int f[] = { 13, 8, 37, 8, 51, 21, 51, 56, 13, 56 };
        poly(p, f, 5, 1);
        ln(p, 37, 8, 37, 21); ln(p, 37, 21, 51, 21);
        ln(p, 24, 32, 40, 32); ln(p, 24, 43, 35, 43);
        break;
    }
    case ICON_AI: {
        circle(p, 32, 32, 26);
        /* буквы A и I линиями */
        ln(p, 17, 44, 24, 20); ln(p, 24, 20, 31, 44); ln(p, 20, 36, 28, 36);
        ln(p, 40, 20, 40, 44); ln(p, 36, 20, 44, 20); ln(p, 36, 44, 44, 44);
        break;
    }
    case ICON_BRAIN: {
        /* силуэт двух полушарий и «нейроны» внутри */
        static const int l[] = { 31, 10, 22, 8, 14, 12, 9, 20, 6, 30, 9, 40, 14, 48, 22, 54, 31, 54 };
        static const int r[] = { 33, 10, 42, 8, 50, 12, 55, 20, 58, 30, 55, 40, 50, 48, 42, 54, 33, 54 };
        poly(p, l, 9, 0); poly(p, r, 9, 0);
        ln(p, 32, 12, 32, 52);
        static const int nodes[] = { 18, 22, 24, 34, 16, 40, 44, 22, 40, 34, 48, 40, 26, 46, 38, 46 };
        ln(p, 18, 22, 24, 34); ln(p, 24, 34, 16, 40); ln(p, 24, 34, 26, 46);
        ln(p, 44, 22, 40, 34); ln(p, 40, 34, 48, 40); ln(p, 40, 34, 38, 46);
        for (int i = 0; i < 8; i++) dot(p, nodes[2 * i], nodes[2 * i + 1], 4);
        break;
    }
    case ICON_MONITOR: {
        ln(p, 8, 54, 56, 54);
        static const int b1[] = { 12, 54, 12, 38, 22, 38, 22, 54 };
        static const int b2[] = { 27, 54, 27, 24, 37, 24, 37, 54 };
        static const int b3[] = { 42, 54, 42, 12, 52, 12, 52, 54 };
        poly(p, b1, 4, 0); poly(p, b2, 4, 0); poly(p, b3, 4, 0);
        break;
    }
    case ICON_WAVE: {
        int prev_u = 6, prev_v = 32;
        for (int i = 1; i <= 16; i++) {
            int u = 6 + i * 52 / 16, v = 32 - 16 * sn[(i * 4) % 32] / 1024;
            ln(p, prev_u, prev_v, u, v);
            prev_u = u; prev_v = v;
        }
        dot(p, 6, 32, 3); dot(p, 58, 32, 3);
        break;
    }
    case ICON_BRUSH: {
        ln(p, 50, 8, 56, 14); ln(p, 50, 8, 24, 34); ln(p, 56, 14, 30, 40);
        static const int tip[] = { 24, 34, 30, 40, 22, 50, 10, 56, 14, 44 };
        poly(p, tip, 5, 1);
        break;
    }
    case ICON_CUBE: {
        static const int box[] = {32, 8, 54, 20, 54, 44, 32, 56, 10, 44, 10, 20};
        static const int seam[] = {10, 20, 32, 32, 54, 20};
        poly(p, box, 6, 1);
        poly(p, seam, 3, 0);
        ln(p, 32, 32, 32, 56);
        break;
    }
    case ICON_GEAR: {
        circle(p, 32, 32, 18);
        circle(p, 32, 32, 7);
        for (int i = 0; i < 32; i += 4) ln(p, 32 + 18 * cs(i) / 1024, 32 + 18 * sn[i] / 1024, 32 + 27 * cs(i) / 1024, 32 + 27 * sn[i] / 1024);
        break;
    }
    case ICON_HOME: {
        static const int h[] = { 8, 30, 32, 8, 56, 30 };
        poly(p, h, 3, 0);
        static const int b[] = { 14, 26, 14, 56, 50, 56, 50, 26 };
        poly(p, b, 4, 0);
        static const int d[] = { 27, 56, 27, 40, 37, 40, 37, 56 };
        poly(p, d, 4, 0);
        break;
    }
    case ICON_CHIP: {
        static const int body[] = {18, 16, 46, 16, 49, 19, 49, 45, 46, 48, 18, 48, 15, 45, 15, 19};
        static const int trace[] = {24, 34, 30, 34, 34, 27, 40, 27};
        poly(p, body, 8, 1);
        poly(p, trace, 4, 0);
        for (int i = 0; i < 2; i++) {
            int t = 25 + i * 14;
            ln(p, t, 16, t, 9); ln(p, t, 48, t, 55);
            ln(p, 15, t, 8, t); ln(p, 49, t, 56, t);
        }
        break;
    }
    case ICON_EDIT: {
        static const int page[] = {31, 55, 14, 55, 10, 51, 10, 13, 14, 9, 41, 9, 45, 13, 45, 23};
        static const int pencil[] = {33, 40, 50, 23, 57, 30, 40, 47, 30, 50};
        poly(p, page, 8, 0);
        ln(p, 19, 24, 34, 24);
        ln(p, 19, 33, 28, 33);
        poly(p, pencil, 5, 1);
        break;
    }
    case ICON_EYE: {                                     /* глаз: веки и зрачок */
        static const int up[] = { 4, 32, 14, 22, 32, 16, 50, 22, 60, 32 };
        static const int lo[] = { 4, 32, 14, 42, 32, 48, 50, 42, 60, 32 };
        poly(p, up, 5, 0); poly(p, lo, 5, 0);
        circle(p, 32, 32, 9); dot(p, 32, 32, 4);
        break;
    }
    case ICON_DOWNLOAD: {                                /* стрелка вниз в лоток */
        ln(p, 32, 6, 32, 38); ln(p, 18, 26, 32, 40); ln(p, 46, 26, 32, 40);
        static const int tray[] = { 8, 40, 8, 56, 56, 56, 56, 40 };
        poly(p, tray, 4, 0);
        break;
    }
    case ICON_SERVER: {                                  /* два блока с индикаторами */
        static const int a[] = { 8, 10, 56, 10, 56, 28, 8, 28 };
        static const int b[] = { 8, 36, 56, 36, 56, 54, 8, 54 };
        poly(p, a, 4, 1); poly(p, b, 4, 1);
        dot(p, 17, 19, 4); dot(p, 17, 45, 4);
        ln(p, 28, 19, 46, 19); ln(p, 28, 45, 46, 45);
        break;
    }
    case ICON_MIC: {                                     /* микрофон на стойке */
        static const int cap[] = { 24, 14, 26, 8, 38, 8, 40, 14, 40, 30, 38, 36, 26, 36, 24, 30 };
        poly(p, cap, 8, 1);
        static const int u[] = { 14, 26, 14, 34, 20, 44, 32, 48, 44, 44, 50, 34, 50, 26 };
        poly(p, u, 7, 0);
        ln(p, 32, 48, 32, 58); ln(p, 22, 58, 42, 58);
        break;
    }
    case ICON_NET: {                                     /* три узла сети */
        ln(p, 32, 16, 14, 46); ln(p, 32, 16, 50, 46); ln(p, 18, 50, 46, 50);
        circle(p, 32, 12, 6); circle(p, 12, 50, 6); circle(p, 52, 50, 6);
        break;
    }
    case ICON_BRACES: {                                  /* { } - исходный текст на C */
        static const int l[] = { 26, 8, 19, 10, 17, 17, 17, 26, 10, 32, 17, 38, 17, 47, 19, 54, 26, 56 };
        static const int r[] = { 38, 8, 45, 10, 47, 17, 47, 26, 54, 32, 47, 38, 47, 47, 45, 54, 38, 56 };
        poly(p, l, 9, 0); poly(p, r, 9, 0);
        break;
    }
    case ICON_WASM: {                                    /* квадрат с буквой W */
        static const int box[] = { 8, 8, 56, 8, 56, 56, 8, 56 };
        poly(p, box, 4, 1);
        static const int w[] = { 16, 20, 23, 46, 32, 28, 41, 46, 48, 20 };
        poly(p, w, 5, 0);
        break;
    }
    case ICON_DRVGET: {                                  /* микросхема и стрелка загрузки */
        static const int body[] = { 16, 24, 48, 24, 48, 52, 16, 52 };
        poly(p, body, 4, 1);
        static const int core[] = { 27, 33, 37, 33, 37, 43, 27, 43 };
        poly(p, core, 4, 1);
        ln(p, 16, 32, 8, 32); ln(p, 16, 44, 8, 44); ln(p, 48, 32, 56, 32); ln(p, 48, 44, 56, 44);
        ln(p, 24, 52, 24, 59); ln(p, 40, 52, 40, 59);
        ln(p, 32, 3, 32, 18); ln(p, 25, 11, 32, 18); ln(p, 39, 11, 32, 18);
        break;
    }
    case ICON_FLAME: {                                   /* пламя: нагрузка */
        static const int o[] = { 32, 4, 42, 18, 50, 32, 48, 46, 38, 57, 26, 57, 16, 46, 14, 32, 22, 22, 26, 30 };
        poly(p, o, 10, 1);
        static const int in[] = { 32, 32, 38, 41, 36, 50, 28, 50, 26, 41 };
        poly(p, in, 5, 1);
        break;
    }
    case ICON_NOTE: {                                    /* нота */
        circle(p, 20, 48, 8);
        ln(p, 28, 48, 28, 10);
        static const int fl[] = { 28, 10, 48, 16, 48, 28, 28, 22 };
        poly(p, fl, 4, 0);
        break;
    }
    case ICON_MORE: {                                    /* «ещё»: три точки */
        dot(p, 14, 32, 6); dot(p, 32, 32, 6); dot(p, 50, 32, 6);
        break;
    }
    default: break;
    }
}

void icon_draw(surface_t* s, int cx, int cy, int size, int kind, uint32_t color, int glow) {
    pen_t p = { s, cx, cy, size, color, 255, size >= 32 ? 22 : 16 };
    if (glow) {                                         /* свечение: та же фигура шире и прозрачнее */
        pen_t g = p; g.w16 = p.w16 * 3; g.alpha = 36;
        shape(&g, kind);
        g.w16 = p.w16 * 2; g.alpha = 60;
        shape(&g, kind);
    }
    shape(&p, kind);
}


void icon_draw_app(surface_t* s, int cx, int cy, int size, int kind, int active) {
    if (size < 10) return;
    if (size > 32) size = 32;
    if (kind <= 0 || kind >= ICON_LAST) kind = ICON_TERMINAL;
    pen_t p = {s, cx, cy, size, active ? TH_SPATIAL_FOCUS : TH_TEXT_DIM, 255,
               size >= 24 ? 16 : size >= 18 ? 14 : 12};
    shape(&p, kind);
}
