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
#define MODE_BYTES (1280u * 800u * 4u)
typedef struct { uint8_t* buf; uint64_t pa; uint32_t cap, w, h; int created, attached; } gpu_slot_t;
static gpu_slot_t slots[2];
static unsigned active_slot;
static uint64_t mode_fence;
static int mode_disabled;
static spinlock_t lk = SPINLOCK_INIT;
static int up;

static uint32_t send(uint32_t len, uint32_t rlen) {
    virtq_buf_t b[2] = { { cmd_phys, len, 0 }, { resp_phys, rlen, 1 } };
    ((vgpu_hdr_t*)resp)->type = 0;
    if (virtq_run(&ctrl, b, 2) != 0) return 0;
    return ((vgpu_hdr_t*)resp)->type;
}

/* Neither reset failure nor live mode failure releases device-owned buffers.
   The current built-in driver does not revoke DMA mappings at runtime. */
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
    vgpu_transfer_2d(t, active_slot + 1, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h,
                     ((uint64_t)y * W + (uint64_t)x) * 4);
    uint32_t r = send(sizeof *t, sizeof(vgpu_hdr_t));
    if (r == VGPU_OK_NODATA) {
        vgpu_flush_t* fl = (vgpu_flush_t*)cmd;
        vgpu_flush_2d(fl, active_slot + 1, (uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h);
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
    cmd = (uint8_t*)virtio_dma_alloc(4096, &cmd_phys);
    resp = (uint8_t*)virtio_dma_alloc(4096, &resp_phys);
    if (!cmd || !resp || virtio_dma_grant(&dev, cmd_phys, 4096) ||
        virtio_dma_grant(&dev, resp_phys, 4096) || virtio_driver_ok(&dev)) {
        gpu_disable();
        return -3;
    }

    vgpu_info_t* di = (vgpu_info_t*)resp;
    vgpu_get_display_info((vgpu_hdr_t*)cmd);
    if (send(sizeof(vgpu_hdr_t), sizeof *di) != VGPU_OK_DISPLAY_INFO) { gpu_disable(); return -4; }
    W = di->mode[0].r.w; H = di->mode[0].r.h;
    if (!di->mode[0].enabled || W < 320 || H < 200) { W = 1024; H = 768; }   /* экран не задан хозяином - обычный */
    if (W > 4096) W = 4096;
    if (H > 4096) H = 4096;
    W &= ~1u;

    uint64_t fb_phys;
    uint32_t cap = W * H * 4;
    if (cap < MODE_BYTES) cap = MODE_BYTES;
    uint8_t* fbm = (uint8_t*)virtio_dma_alloc(cap, &fb_phys);
    if (!fbm && cap != W * H * 4) {
        cap = W * H * 4;
        fbm = (uint8_t*)virtio_dma_alloc(cap, &fb_phys);
    }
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
    slots[0] = (gpu_slot_t){ fbm, fb_phys, cap, W, H, 1, 1 };
    up = 1;    /* probe runs before the display thread starts */
    uart_print("[KIRA GPU] virtio-gpu: "); uart_print_dec(W); uart_print("x"); uart_print_dec(H);
    uart_print(" 2D scanout, frames are sent to the host after each composed frame.\n");
    return 0;
}


/* No command page is reused after an unconfirmed reply. Only the matching
   fenced response distinguishes an explicit rejection from an unknown state. */
static int mode_send(uint32_t len) {
    vgpu_hdr_t* request = (vgpu_hdr_t*)cmd;
    vgpu_hdr_t* reply = (vgpu_hdr_t*)resp;
    request->flags = 1;   /* VIRTIO_GPU_FLAG_FENCE */
    request->fence = ++mode_fence;
    reply->flags = 0; reply->fence = 0;
    uint32_t type = send(len, sizeof *reply);
    if (!type || !(reply->flags & 1) || reply->fence != mode_fence) return -2;
    if (type == VGPU_OK_NODATA) return 0;
    return type >= 0x1200 && type <= 0x1205 ? -1 : -2;
}

typedef struct { vgpu_hdr_t h; uint32_t res, pad; } mode_resource_t;
static int resource_cmd(uint32_t opcode, uint32_t id) {
    mode_resource_t* r = (mode_resource_t*)cmd;
    vgpu_zero(r, sizeof *r);
    r->h.type = opcode; r->res = id;
    return mode_send(sizeof *r);
}

int virtio_gpu_mode_available(void) {
    uint64_t f = spin_lock_irqsave(&lk);
    int available = up && !mode_disabled && slots[0].cap >= MODE_BYTES;
    spin_unlock_irqrestore(&lk, f);
    return available;
}

static int switch_locked(uint32_t w, uint32_t h, uint64_t* pa, void** pixels) {
    if (!up || mode_disabled || slots[0].cap < MODE_BYTES) return -1;
    unsigned next = active_slot ^ 1u;
    gpu_slot_t* slot = &slots[next];
    const uint32_t id = next + 1u;
    if (w == W && h == H) {
        *pa = slots[active_slot].pa;
        *pixels = slots[active_slot].buf;
        return 0;
    }
    if (!(slot->attached && slot->w == w && slot->h == h) &&
        !((w == 1024 && h == 768) || (w == 1280 && h == 800))) return -1;
    uint32_t bytes = w * h * 4;
    if (!slot->buf) {
        slot->buf = virtio_dma_alloc(MODE_BYTES, &slot->pa);
        if (!slot->buf) return -1;
        slot->cap = MODE_BYTES;
    }
    if (bytes > slot->cap) return -1;
    int rc;
    if (!(slot->attached && slot->w == w && slot->h == h)) {
        if (slot->attached) {
            rc = resource_cmd(0x0107u, id);     /* RESOURCE_DETACH_BACKING on inactive slot */
            if (rc) return rc;
            slot->attached = 0;
        }
        if (slot->created) {
            rc = resource_cmd(0x0102u, id);     /* RESOURCE_UNREF on inactive slot */
            if (rc) return rc;
            slot->created = 0;
        }
        vgpu_create_2d((vgpu_create_t*)cmd, id, w, h);
        rc = mode_send(sizeof(vgpu_create_t));
        if (rc) return rc;
        slot->created = 1;
        vgpu_attach_backing((vgpu_attach_t*)cmd, id, slot->pa, bytes);
        rc = mode_send(sizeof(vgpu_attach_t));
        if (rc) return rc;
        slot->attached = 1; slot->w = w; slot->h = h;
        vgpu_zero(slot->buf, bytes);
    }
    vgpu_transfer_2d((vgpu_transfer_t*)cmd, id, 0, 0, w, h, 0);
    rc = mode_send(sizeof(vgpu_transfer_t));
    if (rc) return rc;
    vgpu_set_scanout((vgpu_scanout_t*)cmd, id, 0, w, h);
    rc = mode_send(sizeof(vgpu_scanout_t));
    if (rc) return rc;   /* an explicit rejection leaves the old scanout */
    active_slot = next; W = w; H = h;
    *pa = slot->pa; *pixels = slot->buf;
    return 0;
}

int virtio_gpu_set_mode(unsigned w, unsigned h, uint64_t* pa, void** pixels) {
    if (!pa || !pixels) return -1;
    uint64_t f = spin_lock_irqsave(&lk);
    int rc = switch_locked(w, h, pa, pixels);
    if (rc == -2) { up = 0; mode_disabled = 1; }
    spin_unlock_irqrestore(&lk, f);
    if (rc == -2) {
        gpu_disable();
        uart_print("[KIRA GPU] Live mode not acknowledged; buffers remain reserved.\n");
    }
    return rc;
}
