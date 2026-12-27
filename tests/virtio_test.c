// PCI (перечисление, мосты, BAR, capabilities) + virtio-blk драйвер против программной модели устройства.
// Модель проверяет порядок инициализации по спецификации virtio 1.0 и обрабатывает заявки по кольцам в памяти.
#include "virtio.h"
#include "blk.h"
#include "kfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n",__LINE__,#c); exit(1);} }while(0)

/* ---------- модель шины PCI ---------- */
typedef struct { int present, multi; uint8_t cfg[256]; uint64_t bar_size[6]; int bar_io[6], bar_64[6]; } fdev_t;
static fdev_t bus_dev[4][32][8];
static int refuse_master_enable, refuse_master_disable;
static int viol;                           /* нарушения спецификации драйвером */
static void put32(fdev_t* d, int off, uint32_t v) { memcpy(d->cfg + off, &v, 4); }
static void put16(fdev_t* d, int off, uint16_t v) { memcpy(d->cfg + off, &v, 2); }
static uint32_t get32(fdev_t* d, int off) { uint32_t v; memcpy(&v, d->cfg + off, 4); return v; }
static fdev_t* F(int b, int d, int f) { return &bus_dev[b][d][f]; }

static uint32_t cfg_read(uint8_t b, uint8_t d, uint8_t f, uint16_t off) {
    if (b > 3 || d > 31 || f > 7 || !bus_dev[b][d][f].present) return 0xFFFFFFFFu;
    return get32(&bus_dev[b][d][f], off & 0xFC);
}
static void cfg_write(uint8_t b, uint8_t d, uint8_t f, uint16_t off, uint32_t v) {
    if (b > 3 || d > 31 || f > 7 || !bus_dev[b][d][f].present) return;
    fdev_t* x = &bus_dev[b][d][f];
    off &= 0xFC;
    if (off == 4) {
        uint16_t old = (uint16_t)get32(x, 4);
        uint16_t cmd = (uint16_t)v;
        if (b == 1 && d == 0 && f == 0) {
            if (refuse_master_enable && !(old & PCI_CMD_MASTER)) cmd &= (uint16_t)~PCI_CMD_MASTER;
            if (refuse_master_disable && (old & PCI_CMD_MASTER)) cmd |= PCI_CMD_MASTER;
        }
        put16(x, 4, cmd);
        return;
    }                      /* команда; старшая часть (статус) - только чтение в модели */
    if (off >= 0x10 && off <= 0x24) {
        int i = (off - 0x10) / 4;
        if (x->bar_size[i] == 0) {
            /* вторая половина 64-битного BAR */
            if (i > 0 && x->bar_64[i - 1]) { uint64_t m = ~(x->bar_size[i - 1] - 1); put32(x, off, v & (uint32_t)(m >> 32)); }
            return;
        }
        uint64_t m = ~(x->bar_size[i] - 1);
        if (x->bar_io[i]) put32(x, off, (v & (uint32_t)m & ~3u) | 1);
        else put32(x, off, (v & (uint32_t)m & ~0xFu) | (x->bar_64[i] ? 0xC : 0));
        return;
    }
    if (off == 0x18 && (x->cfg[0x0E] & 0x7F) == 1) { put32(x, off, v); return; }    /* шины моста */
    put32(x, off, v);
}

/* ---------- модель virtio-blk ---------- */
#define DISK_SECT 4096
static uint8_t vdisk[DISK_SECT * 512];
static uint8_t mmio[0x4000];
typedef struct { int no_v1, reject_features, ro, size_max, drop, no_flush, legacy_only; } vopt_t;
static vopt_t opt;
/* Positive = number of status polls before ack; negative = no ack. */
static int reset_delay, reset_polls;

static struct {
    uint32_t dfsel, gfsel; uint32_t gf[2]; uint8_t status; uint16_t qsel, qsize, qen; uint64_t desc, avail, used;
    uint16_t last_avail; int kick_wait, nreq, nflush, nread, nwrite, max_len; int features_written, queue_programmed;
} dv;
#define DEVF(opt) ((opt.no_v1 ? 0 : (1ULL << 32)) | (opt.no_flush ? 0 : (1ULL << 9)) | (1ULL << 2) | (opt.size_max ? (1ULL << 1) : 0) | (opt.ro ? (1ULL << 5) : 0))

volatile void* host_map_bar(const pci_dev_t* d, int bar, uint64_t off, uint64_t len) {
    if (d->bar[bar].io || !d->bar[bar].base || bar != 4 || off + len > sizeof mmio) return 0;
    return mmio + off;
}
void uart_print(const char* s) { (void)s; }
void uart_print_dec(uint64_t v) { (void)v; }

static void process(void) {
    uint8_t* mem = (uint8_t*)(uintptr_t)dv.desc;
    volatile uint16_t* avail = (volatile uint16_t*)(uintptr_t)dv.avail;
    volatile uint16_t* used = (volatile uint16_t*)(uintptr_t)dv.used;
    while (dv.last_avail != avail[1]) {
        uint16_t head = avail[2 + (dv.last_avail & (dv.qsize - 1))];
        typedef struct { uint64_t addr; uint32_t len; uint16_t flags, next; } desc_t;
        desc_t* d = (desc_t*)mem; desc_t chain[8]; int n = 0; uint16_t cur = head;
        for (;;) { CHECK(n < 8 && cur < dv.qsize); chain[n] = d[cur]; n++; if (!(d[cur].flags & 1)) break; cur = d[cur].next; }
        dv.nreq++;
        CHECK(chain[0].len == 16 && !(chain[0].flags & 2));
        uint32_t type; uint64_t sector; memcpy(&type, (void*)(uintptr_t)chain[0].addr, 4); memcpy(&sector, (void*)(uintptr_t)(chain[0].addr + 8), 8);
        desc_t* st = &chain[n - 1];
        CHECK(st->len == 1 && (st->flags & 2));
        uint8_t* sp = (uint8_t*)(uintptr_t)st->addr; uint32_t written = 1;
        if (type == 4) { CHECK(n == 2); dv.nflush++; *sp = 0; }
        else if (type == 0 || type == 1) {
            CHECK(n == 3 && chain[1].len % 512 == 0 && chain[1].len > 0);
            CHECK(((chain[1].flags & 2) != 0) == (type == 0));            /* чтение: устройство пишет в буфер */
            if (opt.size_max) CHECK(chain[1].len <= (uint32_t)opt.size_max);
            if ((int)chain[1].len > dv.max_len) dv.max_len = (int)chain[1].len;
            uint64_t cnt = chain[1].len / 512;
            if (sector + cnt > DISK_SECT) *sp = 1;
            else if (type == 0) { memcpy((void*)(uintptr_t)chain[1].addr, vdisk + sector * 512, chain[1].len); *sp = 0; written += chain[1].len; dv.nread++; }
            else { if (opt.ro) *sp = 1; else { memcpy(vdisk + sector * 512, (void*)(uintptr_t)chain[1].addr, chain[1].len); *sp = 0; dv.nwrite++; } }
        } else *sp = 2;
        uint16_t ui = used[1];
        uint32_t* ring = (uint32_t*)(used + 2);
        ring[2 * (ui & (dv.qsize - 1))] = head; ring[2 * (ui & (dv.qsize - 1)) + 1] = written;
        __sync_synchronize();
        used[1] = (uint16_t)(ui + 1);
        dv.last_avail++;
    }
}

uint64_t host_mmio_read(const volatile void* a, int size) {
    uint64_t o = (const uint8_t*)a - mmio, v = 0;
    if (o < 0x38) {
        switch (o) {
        case 0: return dv.dfsel;
        case 4: { uint64_t f = DEVF(opt); return dv.dfsel == 0 ? (uint32_t)f : (uint32_t)(f >> 32); }
        case 8: return dv.gfsel;
        case 12: return dv.gf[dv.gfsel & 1];
        case 18: return 1;
        case 20:
            if (reset_polls > 0 && --reset_polls == 0) memset(&dv, 0, sizeof dv);
            return dv.status;
        case 22: return dv.qsel;
        case 24: return dv.qsel == 0 ? 256 : 0;                 /* устройство предлагает 256: драйвер обязан ограничить */
        case 28: return dv.qen;
        case 30: return 1;                                         /* смещение уведомления - 1 (проверка множителя) */
        }
        return 0;
    }
    memcpy(&v, mmio + o, size); return v;
}

void host_mmio_write(volatile void* a, int size, uint64_t v) {
    uint64_t o = (uint8_t*)a - mmio;
    if (o < 0x38) {
        switch (o) {
        case 0: dv.dfsel = (uint32_t)v; return;
        case 8: dv.gfsel = (uint32_t)v; return;
        case 12: dv.gf[dv.gfsel & 1] = (uint32_t)v; dv.features_written++; return;
        case 20: {
            uint8_t s = (uint8_t)v;
            if (s == 0) {
                if (reset_delay == 0) memset(&dv, 0, sizeof dv);
                reset_polls = reset_delay;
                return;
            }
            if (s & 0x80) { dv.status = s; return; }
            if (!(s & 1) || (dv.status & ~s)) viol++;                                   /* биты только добавляются, начиная с ACK */
            if ((s & 8) && !(dv.status & 8)) {
                if (!(s & 2) || dv.features_written < 2) viol++;                        /* признаки пишутся до FEATURES_OK */
                if (!(dv.gf[1] & 1)) viol++;                                            /* VERSION_1 обязателен */
                if (opt.reject_features) { dv.status = (uint8_t)(s & ~8); return; }
            }
            if ((s & 4) && !(dv.status & 4)) {
                if (!(s & 8) || !dv.queue_programmed || !(get32(F(1, 0, 0), 4) & PCI_CMD_MASTER)) viol++;
            }
            dv.status = s; return;
        }
        case 22: dv.qsel = (uint16_t)v; return;
        case 24: dv.qsize = (uint16_t)v; if (v > 256 || (v & (v - 1))) viol++; return;
        case 26: return;
        case 28: if (v == 1) { if ((get32(F(1, 0, 0), 4) & PCI_CMD_MASTER) || !dv.desc || !dv.avail || !dv.used || !dv.qsize || (dv.desc & 15) || (dv.avail & 1) || (dv.used & 3) || !(dv.status & 8) || (dv.status & 4)) viol++; dv.qen = 1; dv.queue_programmed = 1; } return;
        case 32: dv.desc = (dv.desc & ~0xFFFFFFFFull) | (uint32_t)v; return;
        case 36: dv.desc = (dv.desc & 0xFFFFFFFFull) | (v << 32); return;
        case 40: dv.avail = (dv.avail & ~0xFFFFFFFFull) | (uint32_t)v; return;
        case 44: dv.avail = (dv.avail & 0xFFFFFFFFull) | (v << 32); return;
        case 48: dv.used = (dv.used & ~0xFFFFFFFFull) | (uint32_t)v; return;
        case 52: dv.used = (dv.used & 0xFFFFFFFFull) | (v << 32); return;
        }
        viol++; return;
    }
    if (o == 0x1004) {                                                                  /* уведомление: смещение 1 * множитель 4 */
        if (!(dv.status & 4) || v != 0) viol++;
        dv.kick_wait = opt.drop ? -1 : 3; return;
    }
    if (o >= 0x1000 && o < 0x1100) { viol++; return; }                                  /* уведомление не по тому адресу */
    memcpy(mmio + o, &v, size);
}

void host_relax(void) {
    if (dv.kick_wait > 0 && --dv.kick_wait == 0) process();                           /* устройство отвечает не мгновенно */
}

/* ---------- сборка модели ---------- */
static void mkhdr(fdev_t* d, uint16_t ven, uint16_t dev, uint8_t cls, uint8_t sub, uint8_t hdr) {
    memset(d, 0, sizeof *d); d->present = 1;
    put16(d, 0, ven); put16(d, 2, dev); d->cfg[0x0B] = cls; d->cfg[0x0A] = sub; d->cfg[0x0E] = hdr;
}
static void vcap(fdev_t* d, int at, int next, int type, int bar, uint32_t off, uint32_t len, int clen) {
    d->cfg[at] = 9; d->cfg[at + 1] = (uint8_t)next; d->cfg[at + 2] = (uint8_t)clen; d->cfg[at + 3] = (uint8_t)type; d->cfg[at + 4] = (uint8_t)bar;
    put32(d, at + 8, off); put32(d, at + 12, len);
}
static uint8_t* vblk_cfg_space;

static void model_init(vopt_t o, uint16_t devid) {
    refuse_master_enable = refuse_master_disable = 0;
    opt = o; memset(&dv, 0, sizeof dv); memset(bus_dev, 0, sizeof bus_dev); memset(mmio, 0, sizeof mmio); viol = 0;
    mkhdr(F(0, 0, 0), 0x8086, 0x1237, 6, 0, 0);                                         /* хост-мост */
    mkhdr(F(0, 1, 0), 0x8086, 0x1111, 6, 4, 1); put32(F(0, 1, 0), 0x18, 0x00010100u);              /* мост на шину 1 */
    mkhdr(F(0, 2, 0), 0x8086, 0x7010, 1, 1, 0x80);                                       /* многофункциональное */
    F(0, 2, 0)->bar_size[4] = 32; F(0, 2, 0)->bar_io[4] = 1; put32(F(0, 2, 0), 0x20, 0xC041);
    mkhdr(F(0, 2, 1), 0x8086, 0x7011, 12, 3, 0);
    fdev_t* v = F(1, 0, 0);
    mkhdr(v, 0x1AF4, devid, 1, 0, 0);
    put16(v, 6, 0x10); v->cfg[0x34] = 0x40;
    v->bar_size[4] = 0x4000; v->bar_64[4] = 1; put32(v, 0x20, 0xFE000000u | 0xC); put32(v, 0x24, 0);
    if (!o.legacy_only) {
        vcap(v, 0x40, 0x54, 1, 4, 0x0000, 0x38, 16);
        vcap(v, 0x54, 0x68, 2, 4, 0x1000, 0x100, 20); put32(v, 0x54 + 16, 4);
        vcap(v, 0x68, 0x78, 3, 4, 0x2000, 4, 16);
        vcap(v, 0x78, 0, 4, 4, 0x3000, 0x20, 16);
    } else { v->cfg[0x40] = 9; v->cfg[0x41] = 0; v->cfg[0x43] = 5; }                      /* только PCI cfg access cap */
    (void)vblk_cfg_space;
    uint64_t cap = DISK_SECT; memcpy(mmio + 0x3000, &cap, 8);
    uint32_t smax = (uint32_t)o.size_max; memcpy(mmio + 0x3008, &smax, 4);
    static const pci_backend_t be = { cfg_read, cfg_write };
    pci_set_backend(&be);
}

static uint8_t buf[300 * 512], ref[300 * 512];
static void rnd(uint8_t* p, size_t n, unsigned seed) { for (size_t i = 0; i < n; i++) { seed = seed * 1103515245u + 12345u; p[i] = (uint8_t)(seed >> 16); } }

int main(void) {
    vopt_t o0; memset(&o0, 0, sizeof o0);
    /* ECAM aperture validation: reject empty, reversed, truncated and out-of-range windows. */
    {
        uint8_t first = 0, last = 0;
        CHECK(pci_ecam_bus_range(1ull << 20, 0, 0, 0, &first, &last) == 0 && first == 0 && last == 0);
        CHECK(pci_ecam_bus_range(4ull << 20, 0, 0, 0, &first, &last) == 0 && first == 0 && last == 3);
        CHECK(pci_ecam_bus_range(4ull << 20, 1, 5, 9, &first, &last) == -1);
        CHECK(pci_ecam_bus_range(4ull << 20, 1, 8, 5, &first, &last) == -1);
        CHECK(pci_ecam_bus_range(4ull << 20, 1, 5, 7, &first, &last) == 0 && first == 5 && last == 7);
        CHECK(pci_ecam_bus_range(4ull << 20, 1, 255, 256, &first, &last) == -1);
        CHECK(pci_ecam_bus_range((1ull << 20) - 1, 0, 0, 0, &first, &last) == -1);
        CHECK(pci_ecam_bus_range(4ull << 20, 0, 0, 0, 0, &last) == -1);
    }

    /* ECAM windows may begin at a nonzero bus. The root scan must start at bus-range[0],
       not hard-coded bus 0 (which ECAM correctly rejects as outside the window). */
    {
        static _Alignas(4096) uint8_t ecam_test[1u << 20];
        memset(ecam_test, 0xFF, sizeof ecam_test);
        uint8_t* cfg = ecam_test + (3u << 15);
        uint32_t id = 0x56781234u, cls = 0x02000001u;
        memcpy(cfg, &id, sizeof id);
        memcpy(cfg + 8, &cls, sizeof cls);
        cfg[0x0E] = 0;
        pci_use_ecam(ecam_test, 5, 5);
        CHECK(pci_init() == 1);
        const pci_dev_t* d = pci_find(0x1234, 0x5678);
        CHECK(d && d->bus == 5 && d->dev == 3 && d->fn == 0);
    }

    /* --- PCI --- */
    model_init(o0, 0x1042);
    int n = pci_init();
    CHECK(n == 5);
    const pci_dev_t* v = pci_find(0x1AF4, 0x1042);
    CHECK(v && v->bus == 1 && v->dev == 0 && v->bar[4].mem64 && v->bar[4].size == 0x4000 && v->bar[4].base == 0xFE000000u && v->bar[4].prefetch);
    const pci_dev_t* io = pci_find(0x8086, 0x7010);
    CHECK(io && io->bar[4].io && io->bar[4].size == 32 && io->bar[4].base == 0xC040);
    CHECK(pci_find(0x8086, 0x7011) && !pci_find(0x1234, 5));
    CHECK(pci_read16(v, 4) == 0);                                          /* зонд BAR вернул команду на место */
    uint8_t id; uint16_t c = pci_next_cap(v, 0, &id); int caps = 0;
    while (c && caps < 10) { CHECK(id == 9); caps++; c = pci_next_cap(v, c, &id); }
    CHECK(caps == 4);

    /* --- virtio-blk: нормальный путь --- */
    blk_dev_t* d = virtio_blk_probe();
    CHECK(d && d->sectors == DISK_SECT && viol == 0);
    CHECK(dv.status == 15 && (pci_read16(v, 4) & 0x406) == 0x406);          /* ACK|DRIVER|FEATURES_OK|DRIVER_OK; память+мастер+INTx отключён */
    CHECK(dv.qsize == 64);                                                 /* очередь ограничена драйвером */
    rnd(buf, sizeof buf, 1); memcpy(ref, buf, sizeof buf);
    static const uint32_t counts[] = { 1, 2, 127, 128, 129, 300 };
    uint64_t lba = 3;
    for (unsigned i = 0; i < 6; i++) {
        rnd(buf, counts[i] * 512, 10 + i); memcpy(ref, buf, counts[i] * 512);
        int w0 = dv.nwrite, r0 = dv.nread;
        CHECK(d->write(d, lba, counts[i], buf) == 0);
        CHECK(memcmp(vdisk + lba * 512, ref, counts[i] * 512) == 0);
        CHECK(dv.nwrite - w0 == (int)((counts[i] + 127) / 128));            /* кусками по 64 КБ */
        memset(buf, 0, sizeof buf);
        CHECK(d->read(d, lba, counts[i], buf) == 0 && memcmp(buf, ref, counts[i] * 512) == 0);
        CHECK(dv.nread - r0 == (int)((counts[i] + 127) / 128));
        lba += 301;
    }
    CHECK(dv.max_len == 128 * 512);
    CHECK(d->flush(d) == 0 && dv.nflush == 1);
    CHECK(d->read(d, DISK_SECT - 1, 2, buf) == -1 && d->write(d, DISK_SECT, 1, buf) == -1);
    CHECK(d->read(d, DISK_SECT - 1, 1, buf) == 0);                          /* последний сектор */
    CHECK(viol == 0);

    /* --- KiraFS поверх virtio --- */
    memset(vdisk, 0, sizeof vdisk);
    CHECK(kfs_format(d, 16) == 0);
    rnd(buf, 70000, 99);
    CHECK(kfs_write("/f", buf, 70000) == 0);
    CHECK(kfs_mount(d, 16) == 0);
    memset(ref, 0, sizeof ref);
    CHECK(kfs_read("/f", 69000, ref, 1000) == 1000 && memcmp(ref, buf + 69000, 1000) == 0);

    /* --- size_max ограничивает заявки --- */
    vopt_t o1 = o0; o1.size_max = 4096; model_init(o1, 0x1001);              /* «переходный» идентификатор */
    pci_init(); d = virtio_blk_probe(); CHECK(d && viol == 0);
    rnd(buf, 40 * 512, 5);
    CHECK(d->write(d, 100, 40, buf) == 0 && dv.max_len == 4096 && dv.nwrite == 5);
    memset(ref, 0, sizeof ref); CHECK(d->read(d, 100, 40, ref) == 0 && memcmp(ref, buf, 40 * 512) == 0);

    /* --- без flush: сброс - пустая операция, и заявка не уходит --- */
    vopt_t o2 = o0; o2.no_flush = 1; model_init(o2, 0x1042); pci_init(); d = virtio_blk_probe();
    CHECK(d && d->flush(d) == 0 && dv.nflush == 0);

    /* --- только чтение --- */
    vopt_t o3 = o0; o3.ro = 1; model_init(o3, 0x1042); pci_init(); d = virtio_blk_probe();
    CHECK(d && d->write(d, 0, 1, buf) == -6 && dv.nwrite == 0 && d->read(d, 0, 1, buf) == 0);

    /* --- отказы согласования --- */
    vopt_t o4 = o0; o4.no_v1 = 1; model_init(o4, 0x1042); pci_init();
    CHECK(virtio_blk_probe() == 0 && (dv.status == 0));                      /* FAILED и сброс */
    vopt_t o5 = o0; o5.reject_features = 1; model_init(o5, 0x1042); pci_init();
    CHECK(virtio_blk_probe() == 0 && dv.status == 0);
    vopt_t o6 = o0; o6.legacy_only = 1; model_init(o6, 0x1000); pci_init();
    CHECK(pci_find(0x1AF4, 0x1000) && virtio_blk_probe() == 0);

    /* --- устройство молчит: таймаут, отключение, дальше ошибки без зависания --- */
    vopt_t o7 = o0; o7.drop = 1; model_init(o7, 0x1042); pci_init(); d = virtio_blk_probe();
    CHECK(d);
    CHECK(d->read(d, 0, 1, buf) == -4);
    CHECK(d->read(d, 0, 1, buf) == -5 && d->write(d, 0, 1, buf) == -5);
    CHECK(dv.status == 0);                                                    /* устройство сброшено: в нашу память больше не пишет */
    CHECK(viol == 0);

    /* Stop reports completion only once the transport acknowledges reset. */
    virtio_dev_t stopped = { .common = mmio, .pci = pci_find(VIRTIO_VENDOR, 0x1042) };
    dv.status = VIRTIO_ST_ACK | VIRTIO_ST_DRIVER_OK;
    reset_delay = 4;
    CHECK(virtio_fail(&stopped) == 0 && dv.status == 0 && reset_polls == 0);
    dv.status = VIRTIO_ST_ACK | VIRTIO_ST_DRIVER_OK;
    reset_delay = -1;
    CHECK(virtio_fail(&stopped) < 0 && (dv.status & VIRTIO_ST_FAILED) && reset_polls == -1);
    reset_delay = 0;
    CHECK(virtio_fail(&stopped) == 0 && dv.status == 0);
    puts("virtio: reset acknowledges delayed stop and reports an unresponsive device (PASS)");

    model_init(o0, 0x1042);
    pci_init();
    const pci_dev_t* transport_pci = pci_find(VIRTIO_VENDOR, 0x1042);
    CHECK(transport_pci);
    put16(F(1, 0, 0), 4, PCI_CMD_MASTER); /* Firmware left DMA enabled. */
    virtio_dev_t transport;
    refuse_master_disable = 1;
    CHECK(virtio_attach(&transport, transport_pci) < 0 && !transport.common);
    refuse_master_disable = 0;
    CHECK(virtio_attach(&transport, transport_pci) == 0);
    CHECK(!(get32(F(1, 0, 0), 4) & PCI_CMD_MASTER));
    CHECK(virtio_begin(&transport, 0) == 0);
    CHECK(virtio_driver_ok(&transport) < 0 && !(get32(F(1, 0, 0), 4) & PCI_CMD_MASTER));
    virtq_t transport_queue;
    CHECK(virtio_queue_setup(&transport, &transport_queue, 0, 8) == 0);
    refuse_master_enable = 1;
    CHECK(virtio_driver_ok(&transport) < 0 && !(dv.status & VIRTIO_ST_DRIVER_OK));
    refuse_master_enable = 0;
    CHECK(virtio_driver_ok(&transport) == 0 && (get32(F(1, 0, 0), 4) & PCI_CMD_MASTER));

    refuse_master_disable = 1;
    CHECK(virtio_fail(&transport) < 0 && dv.status == 0); /* Reset alone is insufficient. */
    refuse_master_disable = 0;
    CHECK(virtio_fail(&transport) == 0 && !(get32(F(1, 0, 0), 4) & PCI_CMD_MASTER));

    CHECK(virtio_begin(&transport, 0) == 0);
    CHECK(virtio_queue_setup(&transport, &transport_queue, 0, 8) == 0);
    CHECK(virtio_driver_ok(&transport) == 0);
    reset_delay = -1;
    CHECK(virtio_fail(&transport) < 0 && !(get32(F(1, 0, 0), 4) & PCI_CMD_MASTER));
    reset_delay = 0;
    CHECK(virtio_fail(&transport) == 0 && !viol);
    puts("virtio: queue-before-master and independent reset/readback failure checks (PASS)");

    printf("virtio: PCI bus/bridge/BAR/capabilities, virtio 1.0 init order, rings, chunking, size_max, RO, flush, timeout, KiraFS over virtio passed\n");
    return 0;
}
