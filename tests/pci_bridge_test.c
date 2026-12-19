#include "pci.h"
#include <stdio.h>
#include <string.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "PCI bridge: line %d: %s\n", __LINE__, #x); return 1; } } while (0)
#define FIRST 5u
#define LAST 9u
static _Alignas(4096) uint8_t ecam_image[(LAST - FIRST + 1u) << 20];

static uint8_t* config(unsigned bus, unsigned dev) {
    return ecam_image + ((bus - FIRST) << 20) + (dev << 15);
}

static void write32(uint8_t* p, unsigned off, uint32_t v) { memcpy(p + off, &v, sizeof(v)); }

static void device(unsigned bus, unsigned dev, uint16_t id, int bridge) {
    uint8_t* p = config(bus, dev);
    memset(p, 0, 4096);
    write32(p, 0, (uint32_t)id << 16 | 0x1234u);
    write32(p, 8, bridge ? 0x06040000u : 0x02000000u);
    p[0x0e] = (uint8_t)bridge;
}

static void bridge_window(unsigned bus, unsigned dev, unsigned primary, unsigned second, unsigned last) {
    write32(config(bus, dev), 0x18, (last << 16) | (second << 8) | primary);
}

int main(void) {
    memset(ecam_image, 0xff, sizeof(ecam_image));
    device(5, 0, 1, 1); bridge_window(5, 0, 5, 6, 8);
    device(6, 0, 2, 1); bridge_window(6, 0, 6, 7, 7);
    device(7, 0, 3, 0);
    device(5, 1, 4, 1); bridge_window(5, 1, 5, 9, 9);
    device(9, 0, 5, 0);
    pci_use_ecam(ecam_image, FIRST, LAST);
    CHECK(pci_init() == 5 && pci_find(0x1234, 3) && pci_find(0x1234, 5));

    bridge_window(6, 0, 6, 7, 0); /* firmware has not opened the child route */
    CHECK(pci_init() == 4 && !pci_find(0x1234, 3) && pci_find(0x1234, 5));

    bridge_window(6, 0, 6, 7, 7);
    bridge_window(5, 0, 5, 6, 6); /* parent only routes its immediate downstream bus */
    CHECK(pci_init() == 4 && !pci_find(0x1234, 3) && pci_find(0x1234, 2) && pci_find(0x1234, 5));

    bridge_window(5, 0, 5, 6, 8);
    CHECK(pci_init() == 5 && pci_find(0x1234, 3));
    puts("PCI bridge: ECAM nonzero root, nested windows, sibling preserved, rescan passed");
    return 0;
}
