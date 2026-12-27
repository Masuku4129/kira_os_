/*
 * ARM SMMUv3 command/event queue and global enable path.
 *
 * The implementation establishes the hardware queues and global control
 * state. It intentionally does not install stream-table entries or attach
 * devices: until a domain/context descriptor is explicitly programmed,
 * callers must keep DMA-capable devices quiesced.
 */

#include "arm_smmu.h"

#define SMMU_PAGE_SIZE       4096u
#define SMMU_QUEUE_ENTRIES   256u
#define SMMU_CMDQ_BYTES      (SMMU_QUEUE_ENTRIES * 16u)
#define SMMU_EVTQ_BYTES      (SMMU_QUEUE_ENTRIES * 32u)
#define SMMU_EVTQ_ALIGN      SMMU_EVTQ_BYTES
#define SMMU_EVTQ_ALLOC_PAGES ((SMMU_EVTQ_BYTES / SMMU_PAGE_SIZE) + (SMMU_EVTQ_ALIGN / SMMU_PAGE_SIZE) - 1u)
#define SMMU_REGISTER_MAP_SIZE (2u * SMMU_PAGE_SIZE)
#define SMMU_STRTAB_ENTRIES  256u
#define SMMU_STRTAB_BYTES    (SMMU_STRTAB_ENTRIES * 64u)
#define SMMU_STRTAB_PAGES    (SMMU_STRTAB_BYTES / SMMU_PAGE_SIZE)
#define SMMU_STRTAB_ALIGN    SMMU_STRTAB_BYTES
#define SMMU_STRTAB_ALLOC_PAGES (SMMU_STRTAB_PAGES + (SMMU_STRTAB_ALIGN / SMMU_PAGE_SIZE) - 1u)
#define SMMU_POLL_LIMIT      1000000u

#define SMMU_IDR0            0x0000u
#define SMMU_IDR1            0x0004u
#define SMMU_IDR1_SIDSIZE_MASK 0x3fu
#define SMMU_IDR5            0x0014u
#define SMMU_CR0             0x0020u
#define SMMU_CR0ACK          0x0024u
#define SMMU_CR1             0x0028u
#define SMMU_CR2             0x002cu
#define SMMU_GBPA            0x0044u
#define SMMU_IRQ_CTRL        0x0050u
#define SMMU_IRQ_CTRLACK     0x0054u
#define SMMU_GERROR          0x0060u
#define SMMU_GERRORN         0x0064u
#define SMMU_STRTAB_BASE     0x0080u
#define SMMU_STRTAB_BASE_CFG 0x0088u
#define SMMU_CMDQ_BASE       0x0090u
#define SMMU_CMDQ_PROD       0x0098u
#define SMMU_CMDQ_CONS       0x009cu
#define SMMU_EVTQ_BASE       0x00a0u
#define SMMU_EVTQ_PROD       0x10a8u
#define SMMU_EVTQ_CONS       0x10acu

#define SMMU_CR0_SMMUEN      (1u << 0)
#define SMMU_CR0_EVENTQEN    (1u << 2)
#define SMMU_CR0_CMDQEN      (1u << 3)
#define SMMU_CR0_PRIQEN      (1u << 4)
#define SMMU_CR0ACK_SMMUEN   (1u << 0)
#define SMMU_CR0ACK_EVENTQEN (1u << 2)
#define SMMU_CR0ACK_CMDQEN   (1u << 3)

/* Command queue controls, ARM SMMUv3. */
#define SMMU_CMDQ_CONS_ERR   (0x7fu << 24)
#define SMMU_CMDQ_GERROR     ((1u << 0) | (1u << 8))
#define SMMU_CMD_SYNC_SEV    (0x46ull | (2ull << 12))
#define SMMU_CMD_CFGI_STE    0x03ull
#define SMMU_CMD_CFGI_ALL    0x04ull
#define SMMU_CMD_TLBI_ASID   0x11ull
#define SMMU_CFGI_STE_LEAF   1ull
#define SMMU_STE_DENY_VALID  1ull /* V=1, Config=0b000 (no translation or bypass). */

#define SMMU_QUEUE_LOG2      8u
#define SMMU_CONTROL_ADDR_LIMIT (UINT64_C(1) << 52)
#define SMMU_QUEUE_BASE_ADDR_MASK 0x000fffffffffffe0ull
#define SMMU_STRTAB_BASE_ADDR_MASK 0x000fffffffffffc0ull
#define SMMU_IDR1_CMDQS_SHIFT 21u
#define SMMU_IDR1_EVENTQS_SHIFT 16u
#define SMMU_IDR1_QUEUE_SIZE_MASK 0x1fu
#define SMMU_IDR1_TABLES_PRESET (1u << 30)
#define SMMU_IDR1_QUEUES_PRESET (1u << 29)

static uint32_t smmu_read32(volatile uint8_t *base, uint32_t offset)
{
    return *(volatile uint32_t *)(base + offset);
}

static void smmu_write32(volatile uint8_t *base, uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(base + offset) = value;
}

static void smmu_write64(volatile uint8_t *base, uint32_t offset, uint64_t value)
{
    *(volatile uint64_t *)(base + offset) = value;
}

static int smmu_wait_mask(struct kira_smmu *smmu, uint32_t offset,
                          uint32_t mask, uint32_t expected,
                          const struct kira_smmu_platform *platform)
{
    uint32_t i;
    for (i = 0; i < SMMU_POLL_LIMIT; ++i) {
        if (platform->read_barrier)
            platform->read_barrier(platform->context);
        if ((smmu_read32(smmu->registers, offset) & mask) == expected)
            return KIRA_SMMU_OK;
        if (platform->delay)
            platform->delay(platform->context);
    }
    return KIRA_SMMU_TIMEOUT;
}

static void smmu_zero_memory(void *memory, size_t bytes)
{
    volatile uint8_t *p = (volatile uint8_t *)memory;
    size_t i;
    for (i = 0; i < bytes; ++i)
        p[i] = 0;
}

static int smmu_alloc_queue(
    const struct kira_smmu_platform *platform,
    size_t allocation_pages, size_t queue_bytes, size_t alignment,
    void **allocation, uint64_t *allocation_physical,
    size_t *allocated_pages, void **queue_virtual,
    uint64_t *queue_physical)
{
    uint64_t aligned_physical;
    size_t offset;

    *allocation = platform->alloc_dma_pages(platform->context,
                                             allocation_pages,
                                             allocation_physical);
    *allocated_pages = allocation_pages;
    if (!*allocation || !*allocation_physical ||
        (*allocation_physical & (SMMU_PAGE_SIZE - 1u)) != 0 ||
        *allocation_physical >
            UINT64_MAX - (allocation_pages * SMMU_PAGE_SIZE)) {
        if (*allocation)
            platform->free_dma_pages(platform->context, *allocation,
                                     *allocation_physical, allocation_pages);
        *allocation = 0;
        *allocation_physical = 0;
        *allocated_pages = 0;
        return KIRA_SMMU_MEMORY_FAILED;
    }

    aligned_physical = (*allocation_physical + alignment - 1u) &
                       ~((uint64_t)alignment - 1u);
    offset = (size_t)(aligned_physical - *allocation_physical);
    if (offset + queue_bytes > allocation_pages * SMMU_PAGE_SIZE ||
        aligned_physical > SMMU_CONTROL_ADDR_LIMIT - queue_bytes) {
        platform->free_dma_pages(platform->context, *allocation,
                                 *allocation_physical, allocation_pages);
        *allocation = 0;
        *allocation_physical = 0;
        *allocated_pages = 0;
        return KIRA_SMMU_MEMORY_FAILED;
    }

    *queue_virtual = (uint8_t *)*allocation + offset;
    *queue_physical = aligned_physical;
    smmu_zero_memory(*queue_virtual, queue_bytes);
    if (platform->clean_cache)
        platform->clean_cache(platform->context, *queue_virtual, queue_bytes);
    return KIRA_SMMU_OK;
}

int kira_smmu_v3_prepare(struct kira_smmu *smmu, uint64_t physical_base,
                         const struct kira_smmu_platform *platform)
{
    int rc;

    if (!smmu || !platform || !platform->map_mmio ||
        !platform->alloc_dma_pages || !platform->free_dma_pages ||
        !physical_base || (physical_base & 0xfffu))
        return KIRA_SMMU_INVALID;

    /* A prepared controller retains its allocations across disable. */
    if (smmu->stream_table_allocation || smmu->cmdq || smmu->evtq_allocation)
        return KIRA_SMMU_BUSY;

    smmu->registers = (volatile uint8_t *)
        platform->map_mmio(platform->context, physical_base, SMMU_REGISTER_MAP_SIZE);
    if (!smmu->registers)
        return KIRA_SMMU_MAP_FAILED;

    smmu->physical_base = physical_base;
    smmu->idr0 = smmu_read32(smmu->registers, SMMU_IDR0);
    smmu->idr1 = smmu_read32(smmu->registers, SMMU_IDR1);
    smmu->idr5 = smmu_read32(smmu->registers, SMMU_IDR5);
    {
        uint32_t sid_bits = smmu->idr1 & SMMU_IDR1_SIDSIZE_MASK;
        uint32_t cmdq_bits = (smmu->idr1 >> SMMU_IDR1_CMDQS_SHIFT) &
                             SMMU_IDR1_QUEUE_SIZE_MASK;
        uint32_t evtq_bits = (smmu->idr1 >> SMMU_IDR1_EVENTQS_SHIFT) &
                             SMMU_IDR1_QUEUE_SIZE_MASK;
        smmu->stream_id_limit = sid_bits >= 8u ? SMMU_STRTAB_ENTRIES :
                                (1u << sid_bits);
        /* This implementation uses 256-entry queues and programs their bases. */
        if ((smmu->idr1 & (SMMU_IDR1_TABLES_PRESET | SMMU_IDR1_QUEUES_PRESET)) ||
            cmdq_bits < SMMU_QUEUE_LOG2 || evtq_bits < SMMU_QUEUE_LOG2)
            return KIRA_SMMU_UNSUPPORTED;
    }

    /* SMMUv3 identifies itself through the architecture ID registers. */
    if ((smmu->idr0 & 0x3u) == 0)
        return KIRA_SMMU_UNSUPPORTED;

    /*
     * STRTAB_BASE/CFG are only writable while SMMUEN and its acknowledgement
     * are clear. Quiesce the controller before allocating/publishing tables.
     */
    smmu_write32(smmu->registers, SMMU_CR0, 0);
    rc = smmu_wait_mask(smmu, SMMU_CR0ACK,
                        SMMU_CR0ACK_SMMUEN | SMMU_CR0ACK_EVENTQEN |
                        SMMU_CR0ACK_CMDQEN, 0, platform);
    if (rc != KIRA_SMMU_OK)
        return rc;

    smmu->queue_entries = SMMU_QUEUE_ENTRIES;
    smmu->stream_table = 0;
    smmu->stream_table_physical = 0;
    smmu->stream_table_allocation = 0;
    smmu->stream_table_allocation_physical = 0;
    smmu->stream_table_allocation_pages = 0;
    smmu->cmdq_lock = 0;
    smmu->cmdq_failed = 0;
    for (uint32_t i = 0; i < SMMU_STRTAB_ENTRIES; ++i) {
        smmu->stream_owner[i] = 0;
        smmu->stream_translates[i] = 0;
    }
    /* Start from an unallocated queue state; every failure path can unwind. */
    smmu->cmdq = 0;
    smmu->cmdq_physical = 0;
    smmu->evtq = 0;
    smmu->evtq_physical = 0;
    smmu->evtq_allocation = 0;
    smmu->evtq_allocation_physical = 0;
    smmu->evtq_allocation_pages = 0;
    smmu->cmdq_producer = 0;
    smmu->evtq_consumer = 0;
    smmu->enabled = 0;

    /*
     * A linear table with LOG2SIZE=8 must be 16 KiB aligned. The DMA page
     * allocator guarantees only page alignment, so over-allocate and retain
     * the original allocation for the matching free operation.
     */
    smmu->stream_table_allocation =
        platform->alloc_dma_pages(platform->context, SMMU_STRTAB_ALLOC_PAGES,
                                  &smmu->stream_table_allocation_physical);
    smmu->stream_table_allocation_pages = SMMU_STRTAB_ALLOC_PAGES;
    if (!smmu->stream_table_allocation ||
        !smmu->stream_table_allocation_physical ||
        (smmu->stream_table_allocation_physical & (SMMU_PAGE_SIZE - 1u)) ||
        smmu->stream_table_allocation_physical >
            UINT64_MAX - (SMMU_STRTAB_ALLOC_PAGES * SMMU_PAGE_SIZE)) {
        if (smmu->stream_table_allocation)
            platform->free_dma_pages(platform->context,
                                     smmu->stream_table_allocation,
                                     smmu->stream_table_allocation_physical,
                                     SMMU_STRTAB_ALLOC_PAGES);
        smmu->stream_table_allocation = 0;
        smmu->stream_table_allocation_physical = 0;
        smmu->stream_table_allocation_pages = 0;
        return KIRA_SMMU_MEMORY_FAILED;
    }
    {
        uint64_t aligned_physical =
            (smmu->stream_table_allocation_physical + SMMU_STRTAB_ALIGN - 1u) &
            ~((uint64_t)SMMU_STRTAB_ALIGN - 1u);
        size_t offset = (size_t)(aligned_physical -
                                 smmu->stream_table_allocation_physical);
        if (offset + SMMU_STRTAB_BYTES >
                SMMU_STRTAB_ALLOC_PAGES * SMMU_PAGE_SIZE ||
            aligned_physical > SMMU_CONTROL_ADDR_LIMIT - SMMU_STRTAB_BYTES) {
            platform->free_dma_pages(platform->context,
                                     smmu->stream_table_allocation,
                                     smmu->stream_table_allocation_physical,
                                     SMMU_STRTAB_ALLOC_PAGES);
            smmu->stream_table_allocation = 0;
            smmu->stream_table_allocation_physical = 0;
            smmu->stream_table_allocation_pages = 0;
            return KIRA_SMMU_MEMORY_FAILED;
        }
        smmu->stream_table = (uint8_t *)smmu->stream_table_allocation + offset;
        smmu->stream_table_physical = aligned_physical;
    }
    smmu_zero_memory(smmu->stream_table, SMMU_STRTAB_BYTES);
    if (platform->clean_cache)
        platform->clean_cache(platform->context, smmu->stream_table,
                              SMMU_STRTAB_BYTES);

    {
        void *cmdq_allocation = 0;
        uint64_t cmdq_allocation_physical = 0;
        size_t cmdq_allocation_pages = 0;
        rc = smmu_alloc_queue(platform, 1u, SMMU_CMDQ_BYTES,
                              SMMU_PAGE_SIZE, &cmdq_allocation,
                              &cmdq_allocation_physical,
                              &cmdq_allocation_pages, &smmu->cmdq,
                              &smmu->cmdq_physical);
        if (rc == KIRA_SMMU_OK) {
            /* CMDQ alignment is one page, so the raw and visible bases match. */
            (void)cmdq_allocation_pages;
        }
    }
    if (rc != KIRA_SMMU_OK) {
        if (platform->free_dma_pages)
            platform->free_dma_pages(platform->context, smmu->stream_table_allocation,
                                     smmu->stream_table_allocation_physical,
                                     smmu->stream_table_allocation_pages);
        smmu->stream_table = 0;
        smmu->stream_table_physical = 0;
        smmu->stream_table_allocation = 0;
        smmu->stream_table_allocation_physical = 0;
        smmu->stream_table_allocation_pages = 0;
        return rc;
    }

    rc = smmu_alloc_queue(platform, SMMU_EVTQ_ALLOC_PAGES,
                          SMMU_EVTQ_BYTES, SMMU_EVTQ_ALIGN,
                          &smmu->evtq_allocation,
                          &smmu->evtq_allocation_physical,
                          &smmu->evtq_allocation_pages, &smmu->evtq,
                          &smmu->evtq_physical);
    if (rc != KIRA_SMMU_OK) {
        if (platform->free_dma_pages)
            platform->free_dma_pages(platform->context, smmu->cmdq,
                                     smmu->cmdq_physical, 1);
        smmu->cmdq = 0;
        smmu->cmdq_physical = 0;
        if (platform->free_dma_pages)
            platform->free_dma_pages(platform->context,
                                     smmu->stream_table_allocation,
                                     smmu->stream_table_allocation_physical,
                                     smmu->stream_table_allocation_pages);
        smmu->stream_table = 0;
        smmu->stream_table_physical = 0;
        smmu->stream_table_allocation = 0;
        smmu->stream_table_allocation_physical = 0;
        smmu->stream_table_allocation_pages = 0;
        return rc;
    }

    /* Configure the controller-global linear stream table before SMMUEN. */
    smmu_write32(smmu->registers, SMMU_STRTAB_BASE_CFG,
                 (smmu->idr1 & SMMU_IDR1_SIDSIZE_MASK) < 8u ?
                 (smmu->idr1 & SMMU_IDR1_SIDSIZE_MASK) : 8u);
    smmu_write64(smmu->registers, SMMU_STRTAB_BASE,
                 (smmu->stream_table_physical & SMMU_STRTAB_BASE_ADDR_MASK));
    if (platform->write_barrier)
        platform->write_barrier(platform->context);

    smmu->owner_platform = platform;
    return KIRA_SMMU_OK;
}

/* Caller holds cmdq_lock. Publish one ordered transaction, either a fence
 * alone or leaf configuration invalidation followed by the same fence.
 * The wrap bit participates in completion; consuming only the invalidation
 * is not completion. Error/timeout quarantines the queue until disable. */
static int smmu_cmd_transaction(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                                uint64_t cfg, uint64_t cfg_arg)
{
    volatile uint8_t *regs = smmu->registers;
    uint32_t n = smmu->queue_entries, before, cons, iter;
    uint64_t *entry;
    uint32_t mask = 2u * n - 1u;
    uint32_t count = cfg ? 2u : 1u;
    int rc = KIRA_SMMU_HARDWARE_ERROR;

    if (smmu->cmdq_failed) return rc;
    before = smmu->cmdq_producer;

    platform->read_barrier(platform->context);
    cons = smmu_read32(regs, SMMU_CMDQ_CONS);
    if ((cons & SMMU_CMDQ_CONS_ERR) ||
        ((smmu_read32(regs, SMMU_GERROR) ^ smmu_read32(regs, SMMU_GERRORN)) & SMMU_CMDQ_GERROR) ||
        (cons & mask) != before ||
        !(smmu_read32(regs, SMMU_CR0ACK) & SMMU_CR0ACK_CMDQEN))
        goto fail;

    if (cfg) {
        entry = (uint64_t *)smmu->cmdq + 2u * (before & (n - 1u));
        entry[0] = cfg;
        entry[1] = cfg_arg;
        if (platform->clean_cache)
            platform->clean_cache(platform->context, entry, 2u * sizeof *entry);
    }
    entry = (uint64_t *)smmu->cmdq + 2u * ((before + count - 1u) & (n - 1u));
    entry[0] = SMMU_CMD_SYNC_SEV;
    entry[1] = 0;
    if (platform->clean_cache)
        platform->clean_cache(platform->context, entry, 2u * sizeof *entry);
    platform->write_barrier(platform->context);
    smmu->cmdq_producer = (before + count) & mask;
    smmu_write32(regs, SMMU_CMDQ_PROD, smmu->cmdq_producer);

    uint32_t consumed = 0;
    for (iter = 0; iter < SMMU_POLL_LIMIT; ++iter) {
        platform->read_barrier(platform->context);
        cons = smmu_read32(regs, SMMU_CMDQ_CONS);
        if ((cons & SMMU_CMDQ_CONS_ERR) ||
            ((smmu_read32(regs, SMMU_GERROR) ^ smmu_read32(regs, SMMU_GERRORN)) & SMMU_CMDQ_GERROR) ||
            !(smmu_read32(regs, SMMU_CR0ACK) & SMMU_CR0ACK_CMDQEN))
            goto fail;
        uint32_t progress = ((cons & mask) - before) & mask;
        if (progress == count) return KIRA_SMMU_OK;
        if (progress < consumed || progress > count) goto fail;
        consumed = progress;
        if (platform->delay)
            platform->delay(platform->context);
    }
    rc = KIRA_SMMU_TIMEOUT;
fail:
    smmu->cmdq_failed = 1;
    return rc;
}

static int smmu_cmd_sync(struct kira_smmu *smmu, const struct kira_smmu_platform *platform)
{
    if (__atomic_exchange_n(&smmu->cmdq_lock, 1, __ATOMIC_ACQUIRE)) return KIRA_SMMU_BUSY;
    int rc = smmu_cmd_transaction(smmu, platform, 0, 0);
    __atomic_store_n(&smmu->cmdq_lock, 0, __ATOMIC_RELEASE);
    return rc;
}

static int smmu_usable_queue(const struct kira_smmu *smmu,
                             const struct kira_smmu_platform *platform)
{
    return smmu && smmu->enabled && smmu->registers && smmu->cmdq &&
        smmu->queue_entries == SMMU_QUEUE_ENTRIES && platform &&
        smmu->owner_platform == platform &&
        platform->read_barrier && platform->write_barrier;
}

int kira_smmu_v3_sync(struct kira_smmu *smmu, const struct kira_smmu_platform *platform)
{
    return smmu_usable_queue(smmu, platform) ? smmu_cmd_sync(smmu, platform) : KIRA_SMMU_INVALID;
}

static int smmu_set_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                         uint32_t sid, int valid, const void *requester)
{
    if (!smmu_usable_queue(smmu, platform) || !smmu->stream_table ||
        sid >= smmu->stream_id_limit || (valid != 0 && valid != 1))
        return KIRA_SMMU_INVALID;
    if (__atomic_exchange_n(&smmu->cmdq_lock, 1, __ATOMIC_ACQUIRE))
        return KIRA_SMMU_BUSY;

    int rc = KIRA_SMMU_HARDWARE_ERROR;
    if (smmu->cmdq_failed) goto done;
    const void *owner = smmu->stream_owner[sid];
    rc = KIRA_SMMU_BUSY;
    if (smmu->stream_translates[sid] || (owner && owner != requester)) goto done;
    rc = KIRA_SMMU_INVALID;
    if (requester && !valid && owner != requester) goto done;
    uint64_t *ste = (uint64_t *)smmu->stream_table + 8u * sid;
    uint64_t old = ste[0], wanted = valid ? SMMU_STE_DENY_VALID : 0;
    uint64_t cfg = SMMU_CMD_CFGI_STE | (uint64_t)sid << 32;
    rc = KIRA_SMMU_INVALID;
    if (old & ~SMMU_STE_DENY_VALID) goto done;
    for (unsigned i = 1; i < 8; ++i) if (ste[i]) goto done;

    if (requester && valid && !owner) {
        rc = KIRA_SMMU_BUSY;
        if (old) goto done;
        for (uint32_t i = 0; i < smmu->stream_id_limit; ++i)
            if (smmu->stream_owner[i] == requester) goto done;
        smmu->stream_owner[sid] = requester;
    }

    /* IHI 0070 G.b §§3.21.4 and 4.3.1: complete invalidation before
       publishing a valid entry, and fence again after the V-bit update. */
    if (wanted && !old) {
        rc = smmu_cmd_transaction(smmu, platform, cfg, SMMU_CFGI_STE_LEAF);
        if (rc != KIRA_SMMU_OK) goto done;
    }
    if (wanted != old) {
        __atomic_store_n(&ste[0], wanted, __ATOMIC_RELEASE);
        if (platform->clean_cache)
            platform->clean_cache(platform->context, ste, 8u * sizeof *ste);
        platform->write_barrier(platform->context);
    }
    rc = smmu_cmd_transaction(smmu, platform, cfg, SMMU_CFGI_STE_LEAF);
    if (!rc && requester && !valid) smmu->stream_owner[sid] = 0;
done:
    __atomic_store_n(&smmu->cmdq_lock, 0, __ATOMIC_RELEASE);
    return rc;
}

int kira_smmu_v3_set_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                          uint32_t sid, int valid)
{
    return smmu_set_deny(smmu, platform, sid, valid, 0);
}

int kira_smmu_v3_claim_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                           uint32_t sid, const void *requester)
{
    if (!requester) return KIRA_SMMU_INVALID;
    return smmu_set_deny(smmu, platform, sid, 1, requester);
}

int kira_smmu_v3_revoke_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                            uint32_t sid, const void *requester)
{
    if (!requester) return KIRA_SMMU_INVALID;
    return smmu_set_deny(smmu, platform, sid, 0, requester);
}

/* Invalidate cached configuration and drain translations before this ASID
   or any caller-owned page is reused. Keep both fences in the same lock. */
static int smmu_fence_page_domain(struct kira_smmu *smmu,
                                  const struct kira_smmu_platform *platform, uint32_t sid)
{
    int rc = smmu_cmd_transaction(smmu, platform, SMMU_CMD_CFGI_ALL, 31);
    if (!rc) rc = smmu_cmd_transaction(smmu, platform, SMMU_CMD_TLBI_ASID | (uint64_t)sid << 48, 0);
    return rc;
}

static void smmu_publish_page_tables(void *tables, uint64_t pa, uint32_t sid,
                                      const struct kira_smmu_mapping *mappings,
                                      size_t count, unsigned output_size)
{
    const unsigned shifts[] = {39, 30, 21};
    uint64_t *cd = tables;
    smmu_zero_memory(tables, KIRA_SMMU_STAGE1_TABLE_PAGES * SMMU_PAGE_SIZE);
    /* AArch64 context, T0SZ=16, 4 KiB granule, TTBR1 walks disabled,
       inner-shareable WB table walks, bounded by the controller OAS. */
    cd[0] = 16ull | (1ull << 8) | (1ull << 10) | (3ull << 12) |
            (1ull << 30) | (1ull << 31) | ((uint64_t)output_size << 32) | (1ull << 41) |
            (1ull << 45) | (1ull << 46) | (1ull << 47) | ((uint64_t)sid << 48);
    cd[1] = pa + SMMU_PAGE_SIZE;
    cd[3] = 0xff; /* MAIR AttrIdx 0: Normal WB. */
    for (unsigned level = 0; level < 3; ++level) {
        uint64_t *table = (uint64_t *)((uint8_t *)tables + (level + 1u) * SMMU_PAGE_SIZE);
        unsigned index = (unsigned)((mappings[0].iova >> shifts[level]) & 511u);
        table[index] = (pa + (level + 2u) * SMMU_PAGE_SIZE) | 3u;
    }
    uint64_t *leaf = (uint64_t *)((uint8_t *)tables + 4u * SMMU_PAGE_SIZE);
    for (size_t i = 0; i < count; ++i) {
        uint64_t attrs = 3u | (3u << 8) | (1u << 10) | (1u << 11) |
                         (1ull << 53) | (1ull << 54);
        if (!(mappings[i].flags & KIRA_SMMU_PAGE_WRITE)) attrs |= 1u << 7;
        leaf[(mappings[i].iova >> 12) & 511u] = mappings[i].physical | attrs;
    }
}

static int smmu_ranges_overlap(uint64_t a, size_t a_bytes, uint64_t b, size_t b_bytes)
{
    return a < b ? b - a < a_bytes : a - b < b_bytes;
}

static int smmu_overlaps_control(const struct kira_smmu *smmu, uint64_t address, size_t bytes)
{
    return smmu_ranges_overlap(address, bytes, smmu->cmdq_physical, SMMU_CMDQ_BYTES) ||
           smmu_ranges_overlap(address, bytes, smmu->evtq_allocation_physical,
                               smmu->evtq_allocation_pages * SMMU_PAGE_SIZE) ||
           smmu_ranges_overlap(address, bytes, smmu->stream_table_allocation_physical,
                               smmu->stream_table_allocation_pages * SMMU_PAGE_SIZE);
}

int kira_smmu_v3_attach_pages(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                               struct kira_smmu_page_domain *domain, uint32_t sid,
                               void *tables, uint64_t tables_pa,
                               const struct kira_smmu_mapping *mappings, size_t count)
{
    const uint64_t input_limit = 1ull << 48;
    const size_t table_bytes = KIRA_SMMU_STAGE1_TABLE_PAGES * SMMU_PAGE_SIZE;
    if (!smmu_usable_queue(smmu, platform) || !domain || !tables || !mappings ||
        !count || count > KIRA_SMMU_STAGE1_MAX_PAGES ||
        sid >= smmu->stream_id_limit || !tables_pa ||
        (((uintptr_t)tables | tables_pa) & (SMMU_PAGE_SIZE - 1u)))
        return KIRA_SMMU_INVALID;
    size_t mapping_bytes = count * sizeof(*mappings);
    if (smmu_ranges_overlap((uintptr_t)tables, table_bytes, (uintptr_t)mappings, mapping_bytes) ||
        smmu_ranges_overlap((uintptr_t)tables, table_bytes, (uintptr_t)domain, sizeof(*domain)) ||
        smmu_ranges_overlap((uintptr_t)tables, table_bytes, (uintptr_t)smmu, sizeof(*smmu)) ||
        smmu_ranges_overlap((uintptr_t)tables, table_bytes, (uintptr_t)platform, sizeof(*platform)) ||
        smmu_ranges_overlap((uintptr_t)mappings, mapping_bytes, (uintptr_t)domain, sizeof(*domain)) ||
        smmu_ranges_overlap((uintptr_t)mappings, mapping_bytes, (uintptr_t)smmu, sizeof(*smmu)))
        return KIRA_SMMU_INVALID;
    unsigned output_size = smmu->idr5 & 7u;
    if (!(smmu->idr0 & (1u << 1)) || ((smmu->idr0 >> 2) & 3u) < 2u ||
        !(smmu->idr5 & (1u << 4)) || output_size > 6u)
        return KIRA_SMMU_UNSUPPORTED;
    /* Use the non-LPAE2 descriptor layout even on a wider controller. */
    static const unsigned output_bits[] = {32, 36, 40, 42, 44, 48};
    if (output_size > 5u) output_size = 5u;
    uint64_t output_limit = 1ull << output_bits[output_size];
    if (tables_pa > output_limit - table_bytes ||
        smmu_overlaps_control(smmu, tables_pa, table_bytes))
        return KIRA_SMMU_INVALID;
    for (size_t i = 0; i < count; ++i) {
        const struct kira_smmu_mapping *m = &mappings[i];
        if (((m->iova | m->physical) & (SMMU_PAGE_SIZE - 1u)) ||
            m->iova >= input_limit || (m->iova >> 21) != (mappings[0].iova >> 21) ||
            (i && m->iova <= mappings[i - 1u].iova) || !m->physical ||
            m->physical >= output_limit || (m->flags & ~KIRA_SMMU_PAGE_WRITE) ||
            smmu_ranges_overlap(m->physical, SMMU_PAGE_SIZE, tables_pa, table_bytes) ||
            smmu_overlaps_control(smmu, m->physical, SMMU_PAGE_SIZE))
            return KIRA_SMMU_INVALID;
        for (size_t j = 0; j < i; ++j)
            if (mappings[j].physical == m->physical) return KIRA_SMMU_INVALID;
    }
    if (__atomic_exchange_n(&smmu->cmdq_lock, 1, __ATOMIC_ACQUIRE)) return KIRA_SMMU_BUSY;

    int rc = KIRA_SMMU_HARDWARE_ERROR;
    if (smmu->cmdq_failed) goto done;
    rc = KIRA_SMMU_BUSY;
    if (domain->smmu || smmu->stream_owner[sid]) goto done;
    uint64_t *ste = (uint64_t *)smmu->stream_table + 8u * sid;
    for (unsigned i = 0; i < 8; ++i) if (ste[i]) goto done;

    domain->smmu = smmu;
    domain->sid = sid;
    smmu->stream_owner[sid] = domain;
    smmu->stream_translates[sid] = 1;
    rc = smmu_fence_page_domain(smmu, platform, sid);
    if (rc) goto done;

    smmu_publish_page_tables(tables, tables_pa, sid, mappings, count, output_size);
    if (platform->clean_cache) platform->clean_cache(platform->context, tables, table_bytes);
    ste[1] = 2ull | (1ull << 2) | (1ull << 4) | (3ull << 6);
    if (platform->clean_cache) platform->clean_cache(platform->context, ste, 8u * sizeof *ste);
    platform->write_barrier(platform->context);
    __atomic_store_n(&ste[0], tables_pa | (5ull << 1) | 1u, __ATOMIC_RELEASE);
    if (platform->clean_cache) platform->clean_cache(platform->context, ste, 8u * sizeof *ste);
    platform->write_barrier(platform->context);
    rc = smmu_cmd_transaction(smmu, platform, SMMU_CMD_CFGI_STE | (uint64_t)sid << 32,
                              SMMU_CFGI_STE_LEAF);
done:
    __atomic_store_n(&smmu->cmdq_lock, 0, __ATOMIC_RELEASE);
    return rc;
}

int kira_smmu_v3_attach_page(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                              struct kira_smmu_page_domain *domain, uint32_t sid,
                              void *tables, uint64_t tables_pa, uint64_t iova, uint64_t data_pa)
{
    const struct kira_smmu_mapping mapping = {iova, data_pa, KIRA_SMMU_PAGE_WRITE};
    return kira_smmu_v3_attach_pages(smmu, platform, domain, sid, tables, tables_pa, &mapping, 1);
}

int kira_smmu_v3_revoke_page(struct kira_smmu_page_domain *domain,
                              const struct kira_smmu_platform *platform)
{
    if (!domain || !smmu_usable_queue(domain->smmu, platform)) return KIRA_SMMU_INVALID;
    struct kira_smmu *smmu = domain->smmu;
    uint32_t sid = domain->sid;
    if (sid >= smmu->stream_id_limit) return KIRA_SMMU_INVALID;
    if (__atomic_exchange_n(&smmu->cmdq_lock, 1, __ATOMIC_ACQUIRE)) return KIRA_SMMU_BUSY;

    int rc = KIRA_SMMU_INVALID;
    if (smmu->stream_owner[sid] != domain || !smmu->stream_translates[sid]) goto done;
    rc = KIRA_SMMU_HARDWARE_ERROR;
    if (smmu->cmdq_failed) goto done;
    uint64_t *ste = (uint64_t *)smmu->stream_table + 8u * sid;
    __atomic_store_n(&ste[0], 0, __ATOMIC_RELEASE);
    if (platform->clean_cache) platform->clean_cache(platform->context, ste, 8u * sizeof *ste);
    platform->write_barrier(platform->context);
    rc = smmu_fence_page_domain(smmu, platform, sid);
    if (rc) goto done;
    for (unsigned i = 1; i < 8; ++i) ste[i] = 0;
    if (platform->clean_cache) platform->clean_cache(platform->context, ste, 8u * sizeof *ste);
    platform->write_barrier(platform->context);
    smmu->stream_translates[sid] = 0;
    smmu->stream_owner[sid] = 0;
    domain->smmu = 0;
    domain->sid = 0;
done:
    __atomic_store_n(&smmu->cmdq_lock, 0, __ATOMIC_RELEASE);
    return rc;
}

int kira_smmu_v3_enable(struct kira_smmu *smmu,
                        const struct kira_smmu_platform *platform)
{
    uint64_t queue_base;
    uint32_t control;
    int rc;

    if (!smmu || !platform || smmu->owner_platform != platform || !smmu->registers ||
        !smmu->cmdq || !smmu->evtq || smmu->queue_entries != SMMU_QUEUE_ENTRIES ||
        !platform->read_barrier || !platform->write_barrier)
        return KIRA_SMMU_INVALID;

    if (smmu->cmdq_failed)
        return KIRA_SMMU_HARDWARE_ERROR;
    if (smmu->enabled)
        return KIRA_SMMU_OK;

    /* Disable the unit before changing queue base registers. */
    smmu_write32(smmu->registers, SMMU_CR0, 0);
    rc = smmu_wait_mask(smmu, SMMU_CR0ACK,
                        SMMU_CR0ACK_SMMUEN | SMMU_CR0ACK_EVENTQEN |
                        SMMU_CR0ACK_CMDQEN, 0, platform);
    if (rc != KIRA_SMMU_OK) {
        smmu->cmdq_failed = 1;
        return rc;
    }

    smmu->cmdq_producer = 0;
    queue_base = (smmu->cmdq_physical & SMMU_QUEUE_BASE_ADDR_MASK) |
                 SMMU_QUEUE_LOG2;
    smmu_write64(smmu->registers, SMMU_CMDQ_BASE, queue_base);
    smmu_write32(smmu->registers, SMMU_CMDQ_PROD, 0);
    smmu_write32(smmu->registers, SMMU_CMDQ_CONS, 0);

    queue_base = (smmu->evtq_physical & SMMU_QUEUE_BASE_ADDR_MASK) |
                 SMMU_QUEUE_LOG2;
    smmu_write64(smmu->registers, SMMU_EVTQ_BASE, queue_base);
    smmu_write32(smmu->registers, SMMU_EVTQ_PROD, 0);
    smmu_write32(smmu->registers, SMMU_EVTQ_CONS, 0);

    if (platform->clean_cache) {
        platform->clean_cache(platform->context, smmu->cmdq,
                              SMMU_CMDQ_BYTES);
        platform->clean_cache(platform->context, smmu->evtq,
                              SMMU_EVTQ_BYTES);
    }
    if (platform->write_barrier)
        platform->write_barrier(platform->context);

    control = SMMU_CR0_CMDQEN | SMMU_CR0_EVENTQEN | SMMU_CR0_SMMUEN;
    smmu_write32(smmu->registers, SMMU_CR0, control);

    rc = smmu_wait_mask(smmu, SMMU_CR0ACK,
                        SMMU_CR0ACK_CMDQEN | SMMU_CR0ACK_EVENTQEN |
                        SMMU_CR0ACK_SMMUEN,
                        SMMU_CR0ACK_CMDQEN | SMMU_CR0ACK_EVENTQEN |
                        SMMU_CR0ACK_SMMUEN, platform);
    if (rc == KIRA_SMMU_OK)
        rc = smmu_cmd_sync(smmu, platform);
    if (rc != KIRA_SMMU_OK) {
        smmu->cmdq_failed = 1;
        smmu_write32(smmu->registers, SMMU_CR0, 0);
        return rc;
    }

    smmu->enabled = 1;
    return KIRA_SMMU_OK;
}

int kira_smmu_v3_disable(struct kira_smmu *smmu,
                         const struct kira_smmu_platform *platform)
{
    int rc;

    if (!smmu || !platform || smmu->owner_platform != platform || !smmu->registers)
        return KIRA_SMMU_INVALID;

    smmu_write32(smmu->registers, SMMU_CR0, 0);
    rc = smmu_wait_mask(smmu, SMMU_CR0ACK,
                        SMMU_CR0ACK_SMMUEN | SMMU_CR0ACK_EVENTQEN |
                        SMMU_CR0ACK_CMDQEN, 0, platform);
    if (rc != KIRA_SMMU_OK) {
        /* A stop request alone does not establish that the controller is idle.
           Keep the control allocations owned and refuse further publication. */
        smmu->cmdq_failed = 1;
        return rc;
    }

    smmu->enabled = 0;
    smmu->cmdq_failed = 0;
    return KIRA_SMMU_OK;
}

int kira_smmu_v3_release(struct kira_smmu *smmu,
                         const struct kira_smmu_platform *platform)
{
    if (!platform || !platform->read_barrier || !platform->write_barrier)
        return KIRA_SMMU_INVALID;

    if (!smmu || smmu->owner_platform != platform) return KIRA_SMMU_INVALID;
    for (uint32_t sid = 0; sid < smmu->stream_id_limit; ++sid)
        if (smmu->stream_owner[sid]) return KIRA_SMMU_BUSY;

    int rc = kira_smmu_v3_disable(smmu, platform);
    if (rc != KIRA_SMMU_OK)
        return rc;

    smmu_write64(smmu->registers, SMMU_CMDQ_BASE, 0);
    smmu_write64(smmu->registers, SMMU_EVTQ_BASE, 0);
    smmu_write64(smmu->registers, SMMU_STRTAB_BASE, 0);
    platform->write_barrier(platform->context);

    platform->free_dma_pages(platform->context, smmu->evtq_allocation,
                             smmu->evtq_allocation_physical, smmu->evtq_allocation_pages);
    platform->free_dma_pages(platform->context, smmu->cmdq, smmu->cmdq_physical, 1);
    platform->free_dma_pages(platform->context, smmu->stream_table_allocation,
                             smmu->stream_table_allocation_physical,
                             smmu->stream_table_allocation_pages);
    smmu_zero_memory(smmu, sizeof(*smmu));
    return KIRA_SMMU_OK;
}
