#ifndef FB_H
#define FB_H

#include <stdint.h>
#include "gfx2d.h"

typedef struct {
    uint64_t phys;          // физический адрес видеопамяти (LFB)
    uint32_t width, height, pitch_bytes, bpp;
    int write_combining;    // 1 - отображена как WC (быстро), 0 - WB/UC
    uint64_t back_phys;     // задний буфер
    uint32_t back_bytes;
} fb_info_t;

// Разбирает тег фреймбуфера Multiboot2, отображает видеопамять (PAT: write-combining),
// заводит задний буфер в обычной памяти. 0 - успех; отрицательное - экрана нет
// (текстовый режим, неподдерживаемый формат пикселя, нет памяти): ядро продолжает на UART.
int fb_init(unsigned long mbi_addr);
/* Готовый кадровый буфер 32 бита 0x00RRGGBB в ОЗУ (virtio-gpu, ramfb): front - его адрес для ядра. flush - сообщить
   устройству изменённую область (0 - не нужно); зовётся один раз за кадр с охватом всех изменений (fb_frame_done). */
int fb_attach_linear(uint64_t phys, void* front, uint32_t w, uint32_t h, uint32_t pitch, void (*flush)(int x, int y, int w, int h));

/* Display-thread transaction for native 32-bit linear output. The pending
   slot owns only its CPU back buffer; the driver owns the scanout pages. */
typedef struct { fb_info_t info; void* front; } fb_mode_plan_t;
int fb_mode_prepare(fb_mode_plan_t* plan, uint32_t w, uint32_t h);
void fb_mode_swap(fb_mode_plan_t* plan, uint64_t phys, void* front_pixels);
void fb_mode_discard(fb_mode_plan_t* plan);
/* Boot only, before window/screen users exist. Releases CPU-owned storage only. */
void fb_abandon_boot_framebuffer(void);

void fb_frame_done(void);
int fb_available(void);
const fb_info_t* fb_get_info(void);

// Задний буфер: рисуют сюда, потом показывают fb_present*. Формат 0x00RRGGBB.
surface_t* fb_surface(void);
void fb_present(void);
void fb_present_rect(int x, int y, int w, int h);

#endif
