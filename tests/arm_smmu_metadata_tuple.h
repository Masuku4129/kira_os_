#ifndef KIRA_TEST_ARM_SMMU_METADATA_TUPLE_H
#define KIRA_TEST_ARM_SMMU_METADATA_TUPLE_H
#include "fdt.h"

#define METADATA_TEST_RID 0x18u

struct metadata_route {
    int host, provider;
    uint32_t sid, phandle;
    uint64_t base, bytes;
};

/* Call only with a bounded, validated DTB. No PCI or SMMU I/O. */
static inline int metadata_route_read(const void *fdt, uint16_t rid, struct metadata_route *r) {
    r->host = fdt_pci_single_ecam_host(fdt);
    return r->host < 0 ||
        fdt_pci_smmuv3_route(fdt, r->host, rid, &r->provider, &r->sid) != 0 ||
        r->sid != rid || fdt_prop_u32(fdt, r->provider, "phandle", &r->phandle) ||
        fdt_smmuv3_registers(fdt, r->provider, &r->base, &r->bytes);
}
#endif
