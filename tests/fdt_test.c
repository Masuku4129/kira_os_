// Хост-тест разбора дерева устройств: дерево как у QEMU virt (память, 4 ядра, PL011, GIC, таймер), пути, reg с
// разными #address-cells, совместимость по списку строк, испорченные блобы не принимаются.
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include "fdt.h"
#include "bootinfo.h"
#include "../arch/aarch64/smmu_inventory_diag.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL line %d: %s\n", __LINE__, #c); fails++; } } while (0)

static uint8_t sb[4096], st[1024], blob[8192];
static unsigned sn, tn;
static void be(uint8_t* p, uint32_t v) { p[0] = v >> 24; p[1] = v >> 16; p[2] = v >> 8; p[3] = v; }
static void w32(uint32_t v) { be(sb + sn, v); sn += 4; }
static void begin(const char* name) { w32(1); unsigned l = strlen(name) + 1; memcpy(sb + sn, name, l); sn += (l + 3) & ~3u; }
static void end(void) { w32(2); }
static uint32_t stroff(const char* n) {
    for (unsigned i = 0; i < tn; i += strlen((char*)st + i) + 1) if (!strcmp((char*)st + i, n)) return i;
    unsigned o = tn; strcpy((char*)st + tn, n); tn += strlen(n) + 1; return o;
}
static void prop(const char* name, const void* v, unsigned len) {
    w32(3); w32(len); w32(stroff(name));
    memcpy(sb + sn, v, len); sn += (len + 3) & ~3u;
}
static void pstr(const char* name, const char* s, unsigned len) { prop(name, s, len); }
static void pcells(const char* name, const uint32_t* c, unsigned n) { uint8_t b[64]; for (unsigned i = 0; i < n; i++) be(b + 4 * i, c[i]); prop(name, b, 4 * n); }
static void p1(const char* name, uint32_t v) { pcells(name, &v, 1); }

static unsigned build(void) {
    sn = tn = 0;
    begin("");
      p1("#address-cells", 2); p1("#size-cells", 2); pstr("compatible", "linux,dummy-virt", 17);
      begin("memory@40000000"); pstr("device_type", "memory", 7);
        { uint32_t r[] = { 0, 0x40000000, 0, 0x40000000 }; pcells("reg", r, 4); } end();
      begin("memory@70000000"); pstr("device_type", "memory", 7);
        { uint32_t r[] = { 0, 0x70000000, 0, 0x20000000 }; pcells("reg", r, 4); } end();
      begin("memory@a0000000"); pstr("device_type", "memory", 7); pstr("status", "disabled", 9);
        { uint32_t r[] = { 0, 0xA0000000, 0, 0x10000000 }; pcells("reg", r, 4); } end();
      begin("cpus"); p1("#address-cells", 1); p1("#size-cells", 0);
        for (int i = 0; i < 4; i++) { char n[16]; sprintf(n, "cpu@%d", i); begin(n); pstr("device_type", "cpu", 4);
          pstr("compatible", "arm,cortex-a72", 15); p1("reg", (uint32_t)i); end(); }
        begin("cpu-map"); end();
      end();
      begin("pl011@9000000"); pstr("compatible", "arm,pl011\0arm,primecell", 24);
        { uint32_t r[] = { 0, 0x09000000, 0, 0x1000 }; pcells("reg", r, 4); } end();
      begin("intc@8000000"); pstr("compatible", "arm,cortex-a15-gic", 19);
        { uint32_t r[] = { 0, 0x08000000, 0, 0x10000, 0, 0x08010000, 0, 0x10000 }; pcells("reg", r, 8); } end();
      begin("timer"); pstr("compatible", "arm,armv8-timer\0arm,armv7-timer", 32);
        { uint32_t r[] = { 1, 13, 0xf04, 1, 14, 0xf04, 1, 11, 0xf04, 1, 10, 0xf04 }; pcells("interrupts", r, 12); } end();
      begin("framebuffer@0"); pstr("compatible", "simple-framebuffer", 19); pstr("status", "disabled", 9);
        { uint32_t r[] = { 0, 0x1000, 0, 0x1000 }; pcells("reg", r, 4); } end();
      begin("framebuffer@3c000000"); pstr("compatible", "simple-framebuffer", 19); pstr("status", "okay", 5);
        { uint32_t r[] = { 0, 0x3c000000, 0, 800 * 600 * 4 }; pcells("reg", r, 4); }
        p1("width", 800); p1("height", 600); p1("stride", 3200); pstr("format", "a8r8g8b8", 9); end();
      begin("smmuv3@9050000"); pstr("compatible", "arm,smmu-v3", sizeof "arm,smmu-v3");
        { uint32_t r[] = { 0, 0x09050000, 0, 0x20000 }; pcells("reg", r, 4); }
        p1("#iommu-cells", 1); p1("phandle", 17); end();
      begin("smmu-multi@9060000"); pstr("compatible", "arm,smmu-v3", sizeof "arm,smmu-v3");
        { uint32_t r[] = { 0, 0x09060000, 0, 0x20000, 0, 0x09100000, 0, 0x20000 }; pcells("reg", r, 8); }
        end();
      begin("soc"); p1("#address-cells", 2); p1("#size-cells", 2);
        begin("smmu-bus@10000"); pstr("compatible", "arm,smmu-v3", sizeof "arm,smmu-v3");
          { uint32_t r[] = { 0, 0x10000, 0, 0x20000 }; pcells("reg", r, 4); } end();
      end();
      begin("pcie@10000000"); pstr("compatible", "pci-host-ecam-generic", sizeof "pci-host-ecam-generic");
        { uint32_t r[] = { 0, 0x10000000, 0, 0x100000 }; pcells("reg", r, 4); }
        { uint32_t m[] = { 0x100, 17, 0x300, 16, 0x200, 17, 0x400, 16 }; pcells("iommu-map", m, 8); }
        p1("linux,pci-domain", 0); p1("iommu-map-mask", 0xFFFFFFFFu);
      end();
      begin("pcie-disabled@20000000");
        pstr("compatible", "pci-host-ecam-generic", sizeof "pci-host-ecam-generic");
        pstr("status", "fail", 5);
      end();
      begin("pci-bus-test");
        begin("pcie-nested@30000000");
          pstr("compatible", "pci-host-ecam-generic", sizeof "pci-host-ecam-generic");
          pstr("status", "fail", 5);
        end();
      end();
      begin("chosen"); pstr("stdout-path", "/pl011@9000000", 15); pstr("bootargs", "console=ttyAMA0", 16); end();
    end();
    w32(9);
    unsigned off_struct = 40 + 32, off_str = off_struct + sn, total = (off_str + tn + 3u) & ~3u;
    memset(blob, 0, sizeof blob);
    be(blob, FDT_MAGIC); be(blob + 4, total); be(blob + 8, off_struct); be(blob + 12, off_str); be(blob + 16, 40);
    be(blob + 20, 17); be(blob + 24, 16); be(blob + 28, 0); be(blob + 32, tn); be(blob + 36, sn);
    /* One firmware-reserved physical range, followed by the mandatory (0,0) terminator. */
    be(blob + 40, 0); be(blob + 44, 0x1000); be(blob + 48, 0); be(blob + 52, 0x2000);
    be(blob + 56, 0); be(blob + 60, 0); be(blob + 64, 0); be(blob + 68, 0);
    memcpy(blob + off_struct, sb, sn); memcpy(blob + off_str, st, tn);
    return total;
}

int main(void) {
    CHECK(smmu_diag_kind(0x06, 0x00, 0x80) == SMMU_DIAG_HOST_BRIDGE);
    CHECK(smmu_diag_kind(0x06, 0x04, 0x01) == SMMU_DIAG_BRIDGE_CLASS);
    CHECK(smmu_diag_kind(0x06, 0x07, 0x02) == SMMU_DIAG_BRIDGE_CLASS);
    CHECK(smmu_diag_kind(0x01, 0x00, 0x00) == SMMU_DIAG_NON_BRIDGE);
    CHECK(smmu_diag_kind(0x06, 0x00, 0x01) == SMMU_DIAG_AMBIGUOUS);
    CHECK(smmu_diag_kind(0x01, 0x00, 0x01) == SMMU_DIAG_AMBIGUOUS);
    CHECK(smmu_diag_kind(0x06, 0x04, 0x7f) == SMMU_DIAG_AMBIGUOUS);
    CHECK(smmu_diag_kind(0x00, 0x00, 0x00) == SMMU_DIAG_AMBIGUOUS);
    CHECK(smmu_diag_kind(0xff, 0xff, 0x00) == SMMU_DIAG_AMBIGUOUS);

    unsigned total = build();
    CHECK(fdt_valid(blob, sizeof blob) && fdt_tree_valid(blob, sizeof blob) && fdt_total_size(blob) == total);

    /* The adapter's available argument is a real bound: never read a partial DTB header. */
    {
        /* Match each allocation to its advertised bound. ASan must catch a regression
           that reads a full header when available is zero. */
        uint8_t zero_bytes[1] = {0};
        uint8_t four_bytes[4] = {0xd0, 0x0d, 0xfe, 0xed};
        uint8_t thirty_nine_bytes[39] = {0xd0, 0x0d, 0xfe, 0xed};
        uint8_t handoff[4096];
        uint32_t handoff_size = 123;
        CHECK(kbi_from_fdt(zero_bytes, 0, 0x800000, 0x100000, 0x200000,
                           handoff, sizeof handoff, &handoff_size) != 0 && handoff_size == 0);
        handoff_size = 123;
        CHECK(kbi_from_fdt(four_bytes, 4, 0x800000, 0x100000, 0x200000,
                           handoff, sizeof handoff, &handoff_size) != 0 && handoff_size == 0);
        handoff_size = 123;
        CHECK(kbi_from_fdt(thirty_nine_bytes, 39, 0x800000, 0x100000, 0x200000,
                           handoff, sizeof handoff, &handoff_size) != 0 && handoff_size == 0);
    }
    int root = fdt_root(blob);
    CHECK(root >= 0 && fdt_compatible(blob, root, "linux,dummy-virt"));

    int uart = fdt_find_compatible(blob, -1, "arm,pl011");
    uint64_t a, s;
    CHECK(uart >= 0 && fdt_reg(blob, uart, 0, &a, &s) == 0 && a == 0x09000000 && s == 0x1000);
    CHECK(fdt_compatible(blob, uart, "arm,primecell") && !fdt_compatible(blob, uart, "arm,pl01"));
    int gic = fdt_find_compatible(blob, -1, "arm,cortex-a15-gic");
    CHECK(gic >= 0 && fdt_reg(blob, gic, 1, &a, &s) == 0 && a == 0x08010000 && s == 0x10000);
    CHECK(fdt_reg(blob, gic, 2, &a, &s) != 0);                    /* третьей пары нет */
    int mem = fdt_find_path(blob, "/memory");
    CHECK(mem >= 0 && fdt_reg(blob, mem, 0, &a, &s) == 0 && a == 0x40000000 && s == 0x40000000);
    int cpus = fdt_find_path(blob, "/cpus");
    CHECK(cpus >= 0 && fdt_count_type(blob, cpus, "cpu") == 4);  /* cpu-map не ядро */
    int pci = fdt_find_path(blob, "/pcie");
    CHECK(fdt_pci_single_ecam_host(blob) == pci);
    uint8_t* segment = (uint8_t*)fdt_prop(blob, pci, "linux,pci-domain", 0);
    CHECK(segment != 0);
    if (segment) {
        be(segment, 1);
        CHECK(fdt_pci_single_ecam_host(blob) < 0);
        be(segment, 0);
    }
    int second = fdt_find_path(blob, "/pcie-disabled");
    int nested = fdt_find_path(blob, "/pci-bus-test/pcie-nested");
    uint8_t* state2 = (uint8_t*)fdt_prop(blob, second, "status", 0);
    uint8_t* state3 = (uint8_t*)fdt_prop(blob, nested, "status", 0);
    CHECK(state2 && state3);
    if (state2 && state3) {
        memcpy(state2, "okay", 5);
        CHECK(fdt_pci_single_ecam_host(blob) < 0);
        memcpy(state2, "fail", 5);
        memcpy(state3, "okay", 5);
        CHECK(fdt_pci_single_ecam_host(blob) < 0);
        memcpy(state3, "fail", 5);
    }
    CHECK(fdt_pci_single_ecam_host(blob) == pci);
    int smmu = fdt_find_path(blob, "/smmuv3");
    /* The pure builder publishes a whole bounded snapshot, never a partial one. */
    fdt_smmu_owner_t rows[2];
    fdt_smmu_inventory_t inv = { .rows = rows, .capacity = 2 };
    fdt_smmu_owner_t owner = { .host = pci, .provider = smmu, .rid = 0x10F, .sid = 0x30F,
                               .aperture_base = 0x09050000, .aperture_size = 0x20000 };
    unsigned count = 17;
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == 0);
    CHECK(!fdt_smmu_inventory_rows(&inv, &count) && count == 0);
    owner.rid = 0x200; owner.sid = 0x400;
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == 0);
    fdt_smmu_inventory_finish(&inv);
    CHECK(fdt_smmu_inventory_rows(&inv, &count) == rows && count == 2);
    CHECK(rows[0].host == pci && rows[0].provider == smmu && rows[0].rid == 0x10F &&
          rows[0].aperture_size == 0x20000 && rows[1].sid == 0x400);
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == -1);
    inv = (fdt_smmu_inventory_t){ .rows = rows, .capacity = 1 };
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == 0);
    owner.rid = 0x201; owner.sid = 0x401;
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == -1);
    fdt_smmu_inventory_finish(&inv);
    CHECK(!fdt_smmu_inventory_rows(&inv, &count) && count == 0);
    inv = (fdt_smmu_inventory_t){ .rows = rows, .capacity = 2 };
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == 0);
    owner.rid = 0x202;                 /* different requester, same stream */
    CHECK(fdt_smmu_inventory_add(&inv, &owner) == -1);
    fdt_smmu_inventory_finish(&inv);
    CHECK(!fdt_smmu_inventory_rows(&inv, &count) && count == 0);
    int provider = -1;
    uint32_t sid = 0;
    CHECK(fdt_pci_smmuv3_route(blob, pci, 0x10F, &provider, &sid) == 0 && provider == smmu && sid == 0x30F);
    CHECK(fdt_pci_smmuv3_route(blob, pci, 0x200, &provider, &sid) == 0 && provider == smmu && sid == 0x400);
    CHECK(fdt_pci_smmuv3_route(blob, pci, 0x110, &provider, &sid) == 1 && sid == 0x400);
    CHECK(fdt_smmuv3_registers(blob, smmu, &a, &s) == 0 && a == 0x09050000 && s == 0x20000);
    CHECK(fdt_smmuv3_registers(blob, fdt_find_path(blob, "/smmu-multi"), &a, &s) != 0);
    CHECK(fdt_smmuv3_registers(blob, fdt_find_path(blob, "/soc/smmu-bus"), &a, &s) != 0);
    CHECK(a == 0x09050000 && s == 0x20000);  /* Outputs do not change on failure. */
    uint8_t* aperture = (uint8_t*)fdt_prop(blob, smmu, "reg", 0);
    CHECK(aperture != 0);
    if (aperture) {
        be(aperture + 12, 0x1000);
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x200, &provider, &sid) == -1 && sid == 0x400);
        be(aperture + 12, 0x20000);
        be(aperture + 4, 0x09050001);
        CHECK(fdt_smmuv3_registers(blob, smmu, &a, &s) != 0);
        be(aperture, 0xFFFFFFFFu);
        be(aperture + 4, 0xFFFF0000u);
        CHECK(fdt_smmuv3_registers(blob, smmu, &a, &s) != 0);
        be(aperture, 0);
        be(aperture + 4, 0x0FFE0000u); /* SMMU end == ECAM start: disjoint. */
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x200, &provider, &sid) == 0 && sid == 0x400);
        be(aperture + 4, 0x0FFE1000u); /* Only the last page overlaps ECAM. */
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x200, &provider, &sid) == -1 && provider == smmu && sid == 0x400);
        be(aperture + 4, 0x09050000);
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x200, &provider, &sid) == 0 && sid == 0x400);
    }
    uint8_t* map = (uint8_t*)fdt_prop(blob, pci, "iommu-map", 0);
    uint8_t* mask = (uint8_t*)fdt_prop(blob, pci, "iommu-map-mask", 0);
    if (map && mask) {
        be(map + 24, 0x30F);  /* two requester ranges cannot claim a single stream */
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x100, &provider, &sid) == -1 && sid == 0x400);
        be(map + 24, 0x400);
        be(mask, 0xFFF8);     /* an aliased requester group is deliberately unsupported */
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x100, &provider, &sid) == -1);
        be(mask, 0xFFFFFFFFu);
        be(map + 28, 0);
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x100, &provider, &sid) == -1);
        be(map + 28, 16);
        be(map + 20, 999);
        CHECK(fdt_pci_smmuv3_route(blob, pci, 0x100, &provider, &sid) == -1);
        be(map + 20, 17);
    } else CHECK(0);
    int cpu2 = fdt_find_path(blob, "/cpus/cpu@2");
    uint32_t r32 = 0;
    CHECK(cpu2 >= 0 && fdt_prop_u32(blob, cpu2, "reg", &r32) == 0 && r32 == 2);
    CHECK(fdt_reg(blob, cpu2, 0, &a, &s) == 0 && a == 2 && s == 0);   /* #address-cells 1, #size-cells 0 */
    CHECK(fdt_parent(blob, cpu2) == cpus && fdt_parent(blob, cpus) == root && fdt_parent(blob, root) == -1);
    int tmr = fdt_find_compatible(blob, -1, "arm,armv8-timer");
    uint32_t len = 0;
    const uint8_t* irq = (const uint8_t*)fdt_prop(blob, tmr, "interrupts", &len);
    CHECK(irq && len == 48 && fdt_u32(irq + 12 + 4) == 14);          /* второй: физический таймер EL1 - PPI 14 */
    int ch = fdt_find_path(blob, "/chosen");
    const char* so = (const char*)fdt_prop(blob, ch, "stdout-path", &len);
    CHECK(so && !strcmp(so, "/pl011@9000000"));
    CHECK(fdt_find_path(blob, "/nope") < 0 && fdt_find_compatible(blob, -1, "x,y") < 0);
    CHECK(fdt_find_compatible(blob, uart, "arm,pl011") < 0);          /* второго такого нет */

    fdt_fb_t fb;
    CHECK(fdt_simplefb(blob, &fb) == 0 && fb.base == 0x3c000000 && fb.width == 800 && fb.height == 600 &&
          fb.stride == 3200 && !strcmp(fb.format, "a8r8g8b8"));          /* выключенный узел пропущен */
    uint64_t reserve_base = 0, reserve_size = 0;
    CHECK(fdt_reserve_count(blob, sizeof blob) == 1);
    CHECK(fdt_reserve(blob, sizeof blob, 0, &reserve_base, &reserve_size) == 0 &&
          reserve_base == 0x1000 && reserve_size == 0x2000);
    CHECK(fdt_reserve(blob, sizeof blob, 1, &reserve_base, &reserve_size) != 0);

    /* reg ranges with wrapped 64-bit physical ends are rejected. */
    {
        uint8_t* reg = (uint8_t*)fdt_prop(blob, mem, "reg", &len);
        CHECK(reg && len == 16);
        be(reg, 0xFFFFFFFFu); be(reg + 4, 0xFFFFF000u);
        be(reg + 8, 0); be(reg + 12, 0x2000);
        CHECK(fdt_reg(blob, mem, 0, &a, &s) != 0);
        total = build();
        mem = fdt_find_path(blob, "/memory");
    }

    /* Property-name offsets must terminate inside the strings block. */
    {
        uint32_t so = fdt_u32(blob + 8), sto = fdt_u32(blob + 12), ts = fdt_u32(blob + 32);
        be(blob + so + 16, ts - 1); blob[sto + ts - 1] = 'X';
        CHECK(fdt_valid(blob, sizeof blob));
        CHECK(fdt_prop(blob, fdt_root(blob), "#address-cells", &len) == 0);
        total = build();
    }

    /* испорченные блобы */
    uint8_t bad[8192];
    memcpy(bad, blob, sizeof bad); be(bad, 0x12345678); CHECK(!fdt_valid(bad, sizeof bad));
    { uint8_t tiny[4] = {0xd0, 0x0d, 0xfe, 0xed}; CHECK(!fdt_valid(tiny, sizeof tiny)); }   /* короче заголовка: не читать за границей */
    memcpy(bad, blob, sizeof bad); be(bad + 4, 100000); CHECK(!fdt_valid(bad, sizeof bad));
    memcpy(bad, blob, sizeof bad); be(bad + 36, total); CHECK(!fdt_valid(bad, sizeof bad));
    memcpy(bad, blob, sizeof bad); be(bad + 12, fdt_u32(bad + 8)); CHECK(!fdt_valid(bad, sizeof bad)); /* strings alias structure */
    memcpy(bad, blob, sizeof bad); be(bad + 16, fdt_u32(bad + 8)); CHECK(!fdt_valid(bad, sizeof bad)); /* reserve map aliases structure */
    memcpy(bad, blob, sizeof bad); be(bad + 60, 1); be(bad + 68, 0x1000); CHECK(!fdt_valid(bad, sizeof bad)); /* missing reserve terminator */
    memcpy(bad, blob, sizeof bad);
    be(bad + fdt_u32(bad + 8) + fdt_u32(bad + 36) - 4, 4); /* replace FDT_END with NOP */
    CHECK(fdt_valid(bad, sizeof bad) && !fdt_tree_valid(bad, sizeof bad));
    memcpy(bad, blob, sizeof bad); be(bad + fdt_u32(bad + 8) + 12, 0x7FFFFFFF);  /* длина первого свойства за пределами */
    CHECK(fdt_valid(bad, sizeof bad) && !fdt_tree_valid(bad, sizeof bad) && fdt_prop(bad, fdt_root(bad), "#address-cells", &len) == 0);
    /* обход с испорченными данными не уходит за блок */
    int depth = 0, n = fdt_root(bad), steps = 0;
    while (n >= 0 && steps < 1000) { n = fdt_next_node(bad, n, &depth); steps++; }
    CHECK(steps < 1000);

    /* The ARM loader adapter coalesces overlapping RAM, skips disabled banks,
       and publishes framebuffer plus bootargs through the common BootInfo ABI. */
    {
        uint8_t handoff[KIRA_BOOTINFO_MAX_SIZE < 4096 ? KIRA_BOOTINFO_MAX_SIZE : 4096];
        uint32_t handoff_size = 0;
        CHECK(kbi_from_fdt(blob, total, 0x800000, 0x100000, 0x200000,
                           handoff, sizeof handoff, &handoff_size) == 0);
        const kbi_header_t* h = (const kbi_header_t*)handoff;
        CHECK(kbi_validate(handoff, handoff_size) == 0);
        CHECK(h->arch == KBI_ARCH_AARCH64 && h->boot_mode == KBI_BOOT_DEVICE_TREE);
        CHECK((h->flags & (KBI_F_FDT | KBI_F_FRAMEBUFFER | KBI_F_CMDLINE)) ==
              (KBI_F_FDT | KBI_F_FRAMEBUFFER | KBI_F_CMDLINE));
        CHECK(h->mmap_count == 1);
        const kbi_mmap_entry_t* mm = kbi_mmap(handoff);
        CHECK(mm && mm[0].base == 0x40000000 && mm[0].length == 0x50000000);
        CHECK(h->fb_phys == 0x3c000000 && h->fb_width == 800 && h->fb_height == 600);
        CHECK(h->cmdline_len == 16 &&
              !strcmp((const char*)handoff + h->cmdline_off, "console=ttyAMA0"));
        CHECK(kbi_from_fdt(blob, total, 0x800001, 0x100000, 0x200000,
                           handoff, sizeof handoff, &handoff_size) != 0);
    }

    printf(fails ? "FDT TESTS FAILED\n" : "fdt: QEMU-virt-like tree, paths, reg cells, compatible lists, cpu count, corrupted blobs passed\n");
    return fails != 0;
}
