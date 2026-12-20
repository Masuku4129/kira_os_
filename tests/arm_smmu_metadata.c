/* Host-only adapter for the unchanged QEMU-exported firmware declaration. */
#include <stdio.h>
#include <stdlib.h>
#include "fdt.h"

#define DTB_LIMIT (2u * 1024u * 1024u)

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    char* end;
    const unsigned long rid = strtoul(argv[2], &end, 10);
    if (!argv[2][0] || *end || rid == 0 || rid > UINT16_MAX) return 2;
    FILE* file = fopen(argv[1], "rb");
    if (!file) { perror("open QEMU DTB"); return 1; }
    uint8_t* fdt = malloc(DTB_LIMIT + 1);
    if (!fdt) { fclose(file); return 1; }
    const size_t size = fread(fdt, 1, DTB_LIMIT + 1, file);
    const int read_ok = !ferror(file);
    fclose(file);
    int ok = 0;
    if (read_ok && size >= 40 && size <= DTB_LIMIT &&
        fdt_tree_valid(fdt, (uint32_t)size) && fdt_total_size(fdt) == size) {
        const int host = fdt_pci_single_ecam_host(fdt);
        int provider = -1;
        uint32_t sid = UINT32_MAX;
        uint64_t base, bytes;
        if (host >= 0 && fdt_pci_smmuv3_route(fdt, host, (uint16_t)rid, &provider, &sid) == 0 &&
            sid == rid && fdt_smmuv3_registers(fdt, provider, &base, &bytes) == 0) {
            printf("ARM SMMU metadata only: RID %#lx -> SID %#x, host node %d, provider node %d\n",
                   rid, (unsigned)sid, host, provider);
            ok = 1;
        }
    }
    free(fdt);
    if (!ok) fputs("ARM SMMU metadata: missing/invalid DTB or unexpected route\n", stderr);
    return !ok;
}
