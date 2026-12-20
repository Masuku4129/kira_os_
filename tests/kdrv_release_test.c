/* Exercise the real private cleanup routine with an allocator model.
 * No device is started or accessed; the model only reports revoke status.
 * The host link discards unrelated kernel entry points. */
#include <assert.h>
#include <stdio.h>
#include "../kdrv.c"

static const pci_dev_t device;
static unsigned owned, free_calls, revoke_calls;
static int revoke_result;

int iommu_unmap_all(const pci_dev_t* d) {
    assert(d == &device && !free_calls);
    ++revoke_calls;
    return revoke_result;
}

int pmm_free_contiguous(uint64_t pa, uint32_t pages) {
    static const uint64_t expected_pa[] = {0x1000, 0x3000, 0x6000};
    static const unsigned expected_pages[] = {2, 3, 1};
    assert(revoke_calls == 1 && revoke_result == IOMMU_OK);
    assert(free_calls < 3 && pa == expected_pa[free_calls]);
    assert(pages == expected_pages[free_calls] && pages <= owned);
    ++free_calls;
    owned -= pages;
    return 0;
}

void uart_print(const char* msg) { (void)msg; }
void uart_print_dec(uint64_t n) { (void)n; }

/* An ordinary cleanup fixture has no INTx route. Any PCI/IRQ call fails. */
uint16_t pci_read16(const pci_dev_t* d, uint16_t off) {
    (void)d; (void)off; assert(0); return 0;
}
void pci_write16(const pci_dev_t* d, uint16_t off, uint16_t v) {
    (void)d; (void)off; (void)v; assert(0);
}
int irqmode_pci_line(unsigned irq, int on) { (void)irq; (void)on; assert(0); return -1; }
void irq_unregister_handler(unsigned irq) { (void)irq; assert(0); }

static void check_release(int result, int pending, uint16_t readback, int confirmed) {
    bind_t b = {.dev = &device, .state = B_DEAD,
                .dma = {{0x1000, 2}, {0x3000, 3}}, .ndma = 2,
                .dma_pages = 5, .net_pa = 0x6000, .net_pages = 1,
                .dma_unconfirmed = pending, .stop_command = readback};
    owned = 6;
    free_calls = revoke_calls = 0;
    revoke_result = result;
    ndead = 1;
    release(&b);
    assert(ndead == 0 && revoke_calls == (pending || !confirmed ? 0u : 1u));
    if (result == IOMMU_OK && !pending && confirmed) {
        assert(b.state == B_FREE && owned == 0 && free_calls == 3);
        assert(!b.ndma && !b.dma_pages && !b.net_pages);
    } else {
        assert(b.state == B_QUARANTINED && owned == 6 && !free_calls);
        assert(b.ndma == 2 && b.dma_pages == 5 && b.net_pages == 1);
    }
}

int main(void) {
    check_release(IOMMU_OK, 0, PCI_CMD_INTX_OFF, 1);
    check_release(IOMMU_OK, 0, UINT16_MAX, 0);
    check_release(IOMMU_OK, 0, PCI_CMD_MASTER, 0);
    check_release(IOMMU_OK, 0, PCI_CMD_MEM | PCI_CMD_IO, 0);
    check_release(IOMMU_E_HW, 0, PCI_CMD_INTX_OFF, 1);
    check_release(IOMMU_OK, 1, PCI_CMD_INTX_OFF, 1);
    puts("kdrv release: exact payload return after revoke, no return on uncertainty (PASS)");
    return 0;
}
