#include "drivers/iommu/arm_smmu.h"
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
static struct kira_smmu smmu;
void smoke_main(void) {
    static const struct kira_smmu_platform p = {.map_mmio=mapping, .alloc_dma_pages=alloc,
        .free_dma_pages=release, .write_barrier=barrier, .read_barrier=barrier};
    if (kira_smmu_v3_prepare(&smmu, 0x09050000u, &p)) { uart("SMMU prepare FAIL\n"); finish(); }
    if (kira_smmu_v3_enable(&smmu, &p)) { uart("SMMU enable or command completion FAIL\n"); finish(); }
    for (unsigned i=0; i<520; ++i) {
        if (kira_smmu_v3_sync(&smmu, &p)) { uart("SMMU repeated command completion FAIL\n"); finish(); }
    }
    /* There are no attached DMA endpoints: only inspect the owned table and
       require QEMU to acknowledge the configuration + sync transactions. */
    const uint32_t sid = 13;
    if (kira_smmu_v3_set_deny(&smmu, &p, sid, 1)) { uart("SMMU deny publication FAIL\n"); finish(); }
    const uint64_t *ste = (const uint64_t *)smmu.stream_table + 8u * sid;
    if (ste[0] != 1) { uart("SMMU deny encoding FAIL\n"); finish(); }
    for (unsigned i = 1; i < 8; ++i) if (ste[i]) { uart("SMMU deny reserved bits FAIL\n"); finish(); }
    if (kira_smmu_v3_set_deny(&smmu, &p, sid, 0) || ste[0]) { uart("SMMU deny revocation FAIL\n"); finish(); }
    uart("SMMUv3 QEMU: deny-only stream entry publish and revoke acknowledged PASS\n");
    if (kira_smmu_v3_disable(&smmu, &p)) { uart("SMMU disable FAIL\n"); finish(); }
    uart("SMMUv3 QEMU: 521 command acknowledgements and confirmed disable PASS\n");
    const uint32_t stopped_producer = smmu.cmdq_producer;
    const size_t owned_pages = used;
    if (smmu.enabled || releases ||
        kira_smmu_v3_sync(&smmu, &p) != KIRA_SMMU_INVALID ||
        kira_smmu_v3_set_deny(&smmu, &p, sid, 1) != KIRA_SMMU_INVALID ||
        smmu.cmdq_producer != stopped_producer || ste[0] || used != owned_pages || releases) {
        uart("SMMU disabled controller accepted work or changed page ownership FAIL\n"); finish();
    }
    if (kira_smmu_v3_enable(&smmu, &p) || ste[0] ||
        kira_smmu_v3_set_deny(&smmu, &p, sid, 1) || ste[0] != 1 ||
        kira_smmu_v3_set_deny(&smmu, &p, sid, 0) || ste[0] ||
        kira_smmu_v3_disable(&smmu, &p) || smmu.enabled ||
        used != owned_pages || releases) {
        uart("SMMU restart or second deny lifecycle FAIL\n"); finish();
    }
    uart("SMMUv3 QEMU: disabled queue stayed idle; restart preserved revoked entry PASS\n");
    finish();
}
