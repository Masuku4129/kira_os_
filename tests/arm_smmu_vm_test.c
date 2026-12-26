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
