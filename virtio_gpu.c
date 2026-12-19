/* virtio-gpu (2D): экран через PCI на любой архитектуре - QEMU virt на ARM64 (Limbo ARM, телефоны), а на x86-64
   там, где нет кадрового буфера от загрузчика. Ядро держит изображение в своей памяти (ресурс 2D с подложкой
   из страниц ОЗУ), после каждого кадра сообщает устройству изменённый прямоугольник: перенос и показ.
   Обмен - синхронный, по одной команде (очередь управления), как у остальных драйверов virtio. */
#include "virtio.h"
#include "virtio_gpu.h"
#include "virtio_gpu_wire.h"
#include "fb.h"
#include "uart.h"
#include "spinlock.h"

#define VIRTIO_GPU_DEVICE 0x1050           /* 0x1040 + 16 */

static virtio_dev_t dev;
static virtq_t ctrl;
static uint8_t* cmd;  static uint64_t cmd_phys;    /* одна страница: команда */
static uint8_t* resp; static uint64_t resp_phys;   /* и ответ (сведения об экранах - 408 байт) */
static uint32_t W, H;
static spinlock_t lk = SPINLOCK_INIT;
static int up;

static uint32_t send(uint32_t len, uint32_t rlen) {
    virtq_buf_t b[2] = { { cmd_phys, len, 0 }, { resp_phys, rlen, 1 } };
    ((vgpu_hdr_t*)resp)->type = 0;
    if (virtq_run(&ctrl, b, 2) != 0) return 0;
    return ((vgpu_hdr_t*)resp)->type;
}

/* DMA-буферы намеренно остаются зарезервированными: эта ветка не выполняет
   управляемый отзыв отображений и не перепривязывает framebuffer. */
static void gpu_disable(void) {
    if (virtio_fail(&dev) != 0)
        uart_print("[KIRA GPU] VirtIO reset not acknowledged; buffers remain reserved.\n");
}

/* Изменённая область кадра - устройству: перенос из подложки и показ. Вызывается после сборки кадра. */
static void gpu_flush(int x, int y, int w, int h) {
    if (w <= 0 || h <= 0) return;
    uint64_t f = spin_lock_irqsave(&lk);
    if (!up) { spin_unlock_irqrestore(&lk, f); return; }
    vgpu_transfer_t* t = (vgpu_transfer_t*)cmd;
    vgpu_transfer_2d(t, 1, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h,
                     ((uint64_t)y * W + (uint64_t)x) * 4);
    uint32_t r = send(sizeof *t, sizeof(vgpu_hdr_t));
    if (r == VGPU_OK_NODATA) {
        vgpu_flush_t* fl = (vgpu_flush_t*)cmd;
        vgpu_flush_2d(fl, 1, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
        r = send(sizeof *fl, sizeof(vgpu_hdr_t));
    }
    if (r != VGPU_OK_NODATA) up = 0;   /* stop submissions before releasing the queue lock */
    spin_unlock_irqrestore(&lk, f);
    if (r != VGPU_OK_NODATA) {
        gpu_disable();
        uart_print("[KIRA GPU] virtio-gpu stopped answering: the screen is frozen, the system keeps running.\n");
    }
}

int virtio_gpu_probe(void) {
    const pci_dev_t* p = pci_find(VIRTIO_VENDOR, VIRTIO_GPU_DEVICE);
    if (!p) return -1;
    if (virtio_attach(&dev, p) || virtio_begin(&dev, 0)) {
        uart_print("[KIRA GPU] virtio-gpu found but did not start.\n");
        return -2;
    }
    if (virtio_queue_setup(&dev, &ctrl, 0, 64)) {
        gpu_disable();
        uart_print("[KIRA GPU] virtio-gpu control queue did not start.\n");
        return -2;
    }
    virtio_driver_ok(&dev);
    cmd = (uint8_t*)virtio_dma_alloc(4096, &cmd_phys);
    resp = (uint8_t*)virtio_dma_alloc(4096, &resp_phys);
    if (!cmd || !resp) { gpu_disable(); return -3; }

    vgpu_info_t* di = (vgpu_info_t*)resp;
    vgpu_get_display_info((vgpu_hdr_t*)cmd);
    if (send(sizeof(vgpu_hdr_t), sizeof *di) != VGPU_OK_DISPLAY_INFO) { gpu_disable(); return -4; }
    W = di->mode[0].r.w; H = di->mode[0].r.h;
    if (!di->mode[0].enabled || W < 320 || H < 200) { W = 1024; H = 768; }   /* экран не задан хозяином - обычный */
    if (W > 4096) W = 4096;
    if (H > 4096) H = 4096;
    W &= ~1u;

    uint64_t fb_phys;
    uint8_t* fbm = (uint8_t*)virtio_dma_alloc(W * H * 4, &fb_phys);   /* подложка: непрерывная, видна устройству */
    if (!fbm) { gpu_disable(); return -5; }

    vgpu_create_t* c = (vgpu_create_t*)cmd;
    vgpu_create_2d(c, 1, W, H);
    int ok = send(sizeof *c, sizeof(vgpu_hdr_t)) == VGPU_OK_NODATA;
    if (ok) {
        vgpu_attach_t* a = (vgpu_attach_t*)cmd;
        vgpu_attach_backing(a, 1, fb_phys, W * H * 4);
        ok = send(sizeof *a, sizeof(vgpu_hdr_t)) == VGPU_OK_NODATA;
    }
    if (ok) {
        vgpu_scanout_t* s = (vgpu_scanout_t*)cmd;
        vgpu_set_scanout(s, 1, 0, W, H);
        ok = send(sizeof *s, sizeof(vgpu_hdr_t)) == VGPU_OK_NODATA;
    }
    if (!ok) { uart_print("[KIRA GPU] virtio-gpu refused the 2D resource.\n"); gpu_disable(); return -6; }
    if (fb_attach_linear(fb_phys, fbm, W, H, W * 4, gpu_flush) != 0) { gpu_disable(); return -7; }
    up = 1;    /* probe runs before the display thread starts */
    uart_print("[KIRA GPU] virtio-gpu: "); uart_print_dec(W); uart_print("x"); uart_print_dec(H);
    uart_print(" 2D scanout, frames are sent to the host after each composed frame.\n");
    return 0;
}
