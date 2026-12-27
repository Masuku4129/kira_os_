#include "drivers/iommu/arm_smmu.h"
#ifdef KIRA_SMMU_METADATA_LAB
#include "arm_smmu_metadata_tuple.h"
#endif
static _Alignas(16384) uint8_t arena[16u * 4096u];
static size_t used, releases;
static void *alloc(void *ctx, size_t pages, uint64_t *phys) {
    (void)ctx;
    if (pages > 16u - used) return 0;
    void *p = arena + used * 4096u;
    used += pages;
    *phys = (uintptr_t)p;
    return p;
}
static void release(void *ctx, void *va, uint64_t pa, size_t pages) {
    (void)ctx; (void)va; (void)pa; (void)pages; /* Arena stays reserved for the test. */
    ++releases;
}
static volatile void *mapping(void *ctx, uint64_t pa, size_t bytes) {
    (void)ctx;
    if (pa != 0x09050000u || bytes != 0x2000u) return 0;
    return (volatile void *)(uintptr_t)pa;
}
static void barrier(void *ctx) { (void)ctx; __asm__ volatile ("dsb sy" ::: "memory"); }
static void uart(const char *s) {
    volatile uint32_t *p = (volatile uint32_t *)(uintptr_t)0x09000000u;
    while (*s) { while (p[6] & (1u << 5)) {} *p = (unsigned char)*s++; }
}
static __attribute__((noreturn)) void finish(void) {
    register uint64_t x0 __asm__("x0") = 0x84000008u; /* PSCI SYSTEM_OFF */
    __asm__ volatile ("hvc #0" : "+r"(x0) : : "memory");
    for (;;) __asm__ volatile ("wfi");
}
#ifdef KIRA_SMMU_METADATA_LAB
/* QEMU virt bare-metal ELF: FDT at first RAM byte. The existing lab ELF
   starts above that location; stop if the fixture's layout does not fit. */
extern const uint8_t _start[];
static void uart_hex(uint64_t n) {
    char value[17] = {0};
    for (unsigned i = 0; i < 16; ++i) {
        value[15 - i] = "0123456789abcdef"[n & 15u];
        n >>= 4;
    }
    uart(value);
}
static uint32_t metadata_sid(void) {
    const uintptr_t ram = 0x40000000u;
    const uintptr_t image = (uintptr_t)_start;
    const void *fdt = (const void *)ram;
    struct metadata_route route;
    if (image <= ram || image - ram > 2u * 1024u * 1024u ||
        !fdt_tree_valid(fdt, (uint32_t)(image - ram)) ||
        metadata_route_read(fdt, METADATA_TEST_RID, &route) ||
        route.base != 0x09050000u || route.sid == 0) {
        uart("SMMU lab route declaration FAIL\n"); finish();
    }
    uart("SMMU route tuple: ");
    uart_hex(METADATA_TEST_RID); uart(" ");
    uart_hex(route.sid); uart(" ");
    uart_hex(route.phandle); uart(" ");
    uart_hex(route.base); uart(" ");
    uart_hex(route.bytes); uart("\n");
    return route.sid;
}
#endif
static struct kira_smmu smmu;
#ifdef KIRA_SMMU_DMA_LAB
/* Private sentinel pages double as IOVAs. If translation is bypassed, an
   attempted write lands in the fixture, never in unrelated guest memory. */
static _Alignas(4096) uint8_t tables[KIRA_SMMU_STAGE1_TABLE_PAGES * 4096u];
static _Alignas(4096) volatile uint8_t data_page[16384];
static _Alignas(16384) volatile uint8_t sentinel[16384];
static struct kira_smmu_page_domain domain;

static void dma_require(int ok, const char *why)
{
    if (!ok) { uart(why); finish(); }
}

static uint32_t fdt_word(const uint8_t *p)
{
    return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void edu_transfer(volatile uint64_t *edu, uint64_t source, uint64_t dest, int to_ram)
{
    edu[0x80 / 8] = source;
    edu[0x88 / 8] = dest;
    edu[0x90 / 8] = 8;
    barrier(0);
    edu[0x98 / 8] = to_ram ? 3u : 1u;
    /* Bound polling using the virtual counter; EDU completes asynchronously. */
    uint64_t start, now, rate;
    __asm__ volatile ("mrs %0, cntvct_el0" : "=r"(start));
    __asm__ volatile ("mrs %0, cntfrq_el0" : "=r"(rate));
    do {
        if (!(edu[0x98 / 8] & 1u)) { barrier(0); return; }
        __asm__ volatile ("mrs %0, cntvct_el0" : "=r"(now));
    } while (now - start < rate);
    dma_require(0, "SMMU EDU DMA timeout FAIL\n");
}

static unsigned edu_event_count(uint32_t sid)
{
    /* Inspect coherent guest RAM written by the emulated controller.
       Avoid relying on which MMIO page aliases the producer register. */
    barrier(0);
    const volatile uint32_t *events = smmu.evtq;
    unsigned count = 0;
    for (unsigned index = 0; index < smmu.queue_entries; ++index)
        if ((events[8u * index] & 0xffu) && events[8u * index + 1u] == sid)
            ++count;
    return count;
}

static void exercise_dma(uint32_t sid, const struct kira_smmu_platform *p)
{
    const void *fdt = (const void *)(uintptr_t)0x40000000u;
    int host = fdt_pci_single_ecam_host(fdt);
    uint64_t base = 0, bytes = 0;
    dma_require(host >= 0 && !fdt_reg(fdt, host, 0, &base, &bytes) &&
                bytes >= (1u << 20), "SMMU EDU ECAM FAIL\n");
    volatile uint8_t *cfg = (volatile uint8_t *)(uintptr_t)(base + ((uint64_t)METADATA_TEST_RID << 12));
    volatile uint16_t *pci_cmd = (volatile uint16_t *)(cfg + 4);
    volatile uint32_t *bar = (volatile uint32_t *)(cfg + 0x10);
    dma_require(*(volatile uint32_t *)cfg == 0x11e81234u && !(*pci_cmd & 4u),
                "SMMU EDU identity or initial PCI state FAIL\n");
    uint32_t ranges_len = 0;
    const uint8_t *ranges = fdt_prop(fdt, host, "ranges", &ranges_len);
    uint32_t mmio = 0;
    /* QEMU virt PCI ranges: three child, two parent and two size cells. */
    for (uint32_t i = 0; ranges && i + 28 <= ranges_len; i += 28) {
        const uint8_t *row = ranges + i;
        uint32_t pci = fdt_word(row + 8);
        if ((fdt_word(row) & 0x43000000u) == 0x02000000u &&
            !fdt_word(row + 4) && !fdt_word(row + 12) && pci == fdt_word(row + 16) &&
            pci && !(pci & 0xfffffu) && fdt_word(row + 24) >= (1u << 20)) {
            mmio = pci;
            break;
        }
    }
    dma_require(mmio != 0, "SMMU EDU memory aperture FAIL\n");
    *bar = mmio;
    *pci_cmd = 2u; /* Memory decoding first, Bus Master still off. */
    barrier(0);
    volatile uint64_t *edu = (volatile uint64_t *)(uintptr_t)mmio;
    dma_require((*(volatile uint32_t *)edu & 0xffffu) == 0xedu, "SMMU EDU BAR FAIL\n");

    uint64_t iova = (uintptr_t)sentinel;
    const struct kira_smmu_mapping mappings[] = {
        {iova, (uintptr_t)data_page, KIRA_SMMU_PAGE_WRITE},
        {iova + 4096u, (uintptr_t)(data_page + 4096u), 0},
    };
    dma_require(!kira_smmu_v3_attach_pages(&smmu, p, &domain, sid, tables, (uintptr_t)tables,
                                           mappings, sizeof mappings / sizeof mappings[0]),
                "SMMU attach mappings FAIL\n");
    for (unsigned i = 0; i < 8; ++i) {
        data_page[i] = (uint8_t)(i + 17u);
        data_page[i + 4096u] = (uint8_t)(i + 49u);
    }
    *pci_cmd = 6u;
    barrier(0);
    dma_require((*pci_cmd & 4u) != 0, "SMMU EDU Bus Master enable FAIL\n");
    edu_transfer(edu, iova, 0x40000, 0);
    edu_transfer(edu, 0x40000, iova + 8u, 1);
    for (unsigned i = 0; i < 8; ++i)
        dma_require(data_page[8u + i] == i + 17u && sentinel[i + 8u] == 0,
                    "SMMU translated DMA round trip FAIL\n");
    edu_transfer(edu, iova + 4096u, 0x40000, 0);
    edu_transfer(edu, 0x40000, iova + 24u, 1);
    for (unsigned i = 0; i < 8; ++i)
        dma_require(data_page[i + 24u] == i + 49u, "SMMU read-only page read FAIL\n");

    unsigned events = edu_event_count(sid);
    edu_transfer(edu, 0x40000, iova + 4104u, 1);
    dma_require(edu_event_count(sid) > events, "SMMU missing read-only write event FAIL\n");
    for (unsigned i = 0; i < 8; ++i)
        dma_require(!sentinel[i + 4104u] && !data_page[i + 4104u],
                    "SMMU read-only destination changed FAIL\n");

    events = edu_event_count(sid);
    edu_transfer(edu, 0x40000, iova + 8192u, 1);
    dma_require(edu_event_count(sid) > events, "SMMU missing unmapped-access event FAIL\n");
    for (unsigned i = 0; i < 8; ++i)
        dma_require(!sentinel[i + 8192u] && !data_page[i + 8192u],
                    "SMMU unmapped neighbor changed FAIL\n");

    *pci_cmd = 2u;
    barrier(0);
    dma_require(!(*pci_cmd & 4u) && !kira_smmu_v3_revoke_page(&domain, p) && !domain.smmu,
                "SMMU device stop or revoke FAIL\n");
    /* Defense-in-depth check with only the private EDU endpoint enabled. */
    *pci_cmd = 6u;
    barrier(0);
    events = edu_event_count(sid);
    edu_transfer(edu, 0x40000, iova + 16u, 1);
    dma_require(edu_event_count(sid) > events, "SMMU missing revoked-access event FAIL\n");
    *pci_cmd = 2u;
    barrier(0);
    dma_require(!(*pci_cmd & 4u), "SMMU EDU final stop FAIL\n");
    for (unsigned i = 0; i < 8; ++i)
        dma_require(!data_page[i + 16u] && !sentinel[i + 16u], "SMMU revoked mapping changed memory FAIL\n");
    /* Rebind the same function and IOVA to new backing while DMA is stopped. */
    dma_require(!kira_smmu_v3_attach_page(&smmu, p, &domain, sid, tables, (uintptr_t)tables,
                                          iova, (uintptr_t)(data_page + 12288u)),
                "SMMU EDU rebind FAIL\n");
    *pci_cmd = 6u;
    barrier(0);
    edu_transfer(edu, 0x40000, iova + 16u, 1);
    *pci_cmd = 2u;
    barrier(0);
    dma_require(!(*pci_cmd & 4u) && !kira_smmu_v3_revoke_page(&domain, p),
                "SMMU EDU second stop or revoke FAIL\n");
    for (unsigned i = 0; i < 8; ++i)
        dma_require(data_page[i + 12304u] == i + 49u && !data_page[i + 16u] && !sentinel[i + 16u],
                    "SMMU rebind used the old backing FAIL\n");
    uart("SMMUv3 QEMU: EDU read-only page and fresh backing after rebind PASS\n");
    uart("SMMUv3 QEMU: EDU translated transfer, confinement and revoke PASS\n");
}
#endif
void smoke_main(void) {
#ifdef KIRA_SMMU_METADATA_LAB
    const uint32_t sid = metadata_sid();
#else
    const uint32_t sid = 13;
#endif
    static const struct kira_smmu_platform p = {.map_mmio=mapping, .alloc_dma_pages=alloc,
        .free_dma_pages=release, .write_barrier=barrier, .read_barrier=barrier};
    if (kira_smmu_v3_prepare(&smmu, 0x09050000u, &p)) { uart("SMMU prepare FAIL\n"); finish(); }
    if (kira_smmu_v3_enable(&smmu, &p)) { uart("SMMU enable or command completion FAIL\n"); finish(); }
    for (unsigned i=0; i<520; ++i) {
        if (kira_smmu_v3_sync(&smmu, &p)) { uart("SMMU repeated command completion FAIL\n"); finish(); }
    }
    /* The metadata lab obtains sid from its verified PCI route. No PCI
       endpoint is started. Exercise ownership and hardware fences only. */
    uint8_t requester = 0, other = 0;
    if (kira_smmu_v3_claim_deny(&smmu, &p, sid, &requester)) { uart("SMMU deny publication FAIL\n"); finish(); }
    const uint64_t *ste = (const uint64_t *)smmu.stream_table + 8u * sid;
    if (kira_smmu_v3_claim_deny(&smmu, &p, sid, &other) != KIRA_SMMU_BUSY ||
        kira_smmu_v3_revoke_deny(&smmu, &p, sid, &other) != KIRA_SMMU_BUSY ||
        kira_smmu_v3_release(&smmu, &p) != KIRA_SMMU_BUSY) {
        uart("SMMU requester exclusion FAIL\n"); finish();
    }
    if (ste[0] != 1) { uart("SMMU deny encoding FAIL\n"); finish(); }
    for (unsigned i = 1; i < 8; ++i) if (ste[i]) { uart("SMMU deny reserved bits FAIL\n"); finish(); }
    if (kira_smmu_v3_revoke_deny(&smmu, &p, sid, &requester) || ste[0]) { uart("SMMU deny revocation FAIL\n"); finish(); }
    uart("SMMUv3 QEMU: deny-only stream entry publish and revoke acknowledged PASS\n");
    if (kira_smmu_v3_disable(&smmu, &p)) { uart("SMMU disable FAIL\n"); finish(); }
    uart("SMMUv3 QEMU: 521 command acknowledgements and confirmed disable PASS\n");
    const uint32_t stopped_producer = smmu.cmdq_producer;
    const size_t owned_pages = used;
    if (smmu.enabled || releases ||
        kira_smmu_v3_sync(&smmu, &p) != KIRA_SMMU_INVALID ||
        kira_smmu_v3_claim_deny(&smmu, &p, sid, &requester) != KIRA_SMMU_INVALID ||
        smmu.cmdq_producer != stopped_producer || ste[0] || used != owned_pages || releases) {
        uart("SMMU disabled controller accepted work or changed page ownership FAIL\n"); finish();
    }
    if (kira_smmu_v3_enable(&smmu, &p) || ste[0] ||
        kira_smmu_v3_claim_deny(&smmu, &p, sid, &requester) || ste[0] != 1 ||
        kira_smmu_v3_revoke_deny(&smmu, &p, sid, &requester) || ste[0] ||
        kira_smmu_v3_disable(&smmu, &p) || smmu.enabled ||
        used != owned_pages || releases) {
        uart("SMMU restart or second deny lifecycle FAIL\n"); finish();
    }
#ifdef KIRA_SMMU_DMA_LAB
    dma_require(!kira_smmu_v3_enable(&smmu, &p), "SMMU restart for EDU FAIL\n");
    exercise_dma(sid, &p);
    dma_require(!kira_smmu_v3_disable(&smmu, &p), "SMMU stop after EDU FAIL\n");
#endif
    if (kira_smmu_v3_enable(&smmu, &p) ||
        kira_smmu_v3_release(&smmu, &p) || releases != 3 ||
        smmu.owner_platform || kira_smmu_v3_sync(&smmu, &p) != KIRA_SMMU_INVALID) {
        uart("SMMU control memory release FAIL\n"); finish();
    }
    used = 0; /* Recycle the entire private arena only after all three frees. */
    if (kira_smmu_v3_prepare(&smmu, 0x09050000u, &p) ||
        kira_smmu_v3_enable(&smmu, &p) || kira_smmu_v3_sync(&smmu, &p) ||
        kira_smmu_v3_release(&smmu, &p) || releases != 6) {
        uart("SMMU reprepare after release FAIL\n"); finish();
    }
    uart("SMMUv3 QEMU: released control memory and reused arena PASS\n");
    uart("SMMUv3 QEMU: disabled queue stayed idle; restart preserved revoked entry PASS\n");
    finish();
}
