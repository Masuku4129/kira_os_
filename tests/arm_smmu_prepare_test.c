#include "drivers/iommu/arm_smmu.h"
#include <stdio.h>
#include <string.h>

#define PAGE 4096u
#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)

static _Alignas(PAGE) uint8_t registers_page[2u * PAGE];
static _Alignas(PAGE) uint8_t dma_pool[12u * PAGE];
static unsigned read_barrier_calls, write_barrier_calls;
static unsigned alloc_calls, free_calls, clean_calls, map_calls;
static unsigned fail_alloc_at, misalign_alloc_at, high_alloc_at;
static size_t freed_pages, pool_used;
static uint64_t next_physical;
static struct kira_smmu *model;
static unsigned ack_control, stall_cmd, error_cmd, seen_sync, wrong_cmd;
static unsigned seen_cfgi, test_sid, stall_sync_after_cfgi;
static int deny_seen;
static _Alignas(PAGE) uint64_t page_tables[KIRA_SMMU_STAGE1_TABLE_PAGES][PAGE / 8];

static void test_sync_controller(void *context)
{
    (void)context;
    ++read_barrier_calls;
    if (!ack_control) return;
    uint32_t *ack = (uint32_t *)(registers_page + 0x24);
    const uint32_t *control = (const uint32_t *)(registers_page + 0x20);
    const uint32_t *prod = (const uint32_t *)(registers_page + 0x98);
    uint32_t *cons = (uint32_t *)(registers_page + 0x9c);
    *ack = *control;
    if (!model || !(*ack & 8u) || (*cons & 0x1ffu) == (*prod & 0x1ffu) || stall_cmd) return;
    const uint64_t *entry = (uint64_t *)model->cmdq + 2u * (*cons & 0xffu);
    if (error_cmd) { *cons |= 1u << 24; return; }
    if (entry[0] == (3ull | (uint64_t)test_sid << 32) && entry[1] == 1) {
        const uint64_t *ste = (const uint64_t *)model->stream_table + 8u * test_sid;
        deny_seen = (int)ste[0];
        seen_cfgi++;
    } else if ((entry[0] == 4u && entry[1] == 31u) ||
               (entry[0] == (0x11ull | (uint64_t)test_sid << 48) && entry[1] == 0)) {
        seen_cfgi++;
    } else if (entry[0] == 0x2046u && entry[1] == 0) {
        if (stall_sync_after_cfgi && seen_cfgi >= stall_sync_after_cfgi) return;
        seen_sync++;
    } else { wrong_cmd++; return; }
    *cons = (*cons + 1u) & 0x1ffu;
}

static void test_write_barrier(void *context) { (void)context; ++write_barrier_calls; }

static volatile void *test_map_mmio(void *context, uint64_t physical, size_t length)
{
    (void)context;
    ++map_calls;
    if (physical != 0x100000u || length != 2u * PAGE)
        return 0;
    return registers_page;
}

static void *test_alloc_dma_pages(void *context, size_t pages, uint64_t *physical)
{
    size_t offset;
    (void)context;
    ++alloc_calls;
    if (alloc_calls == fail_alloc_at)
        return 0;
    offset = pool_used;
    if (offset + pages * PAGE > sizeof(dma_pool))
        return 0;
    pool_used += pages * PAGE;
    *physical = next_physical + offset;
    if (alloc_calls == high_alloc_at)
        *physical |= UINT64_C(1) << 52;
    if (alloc_calls == misalign_alloc_at)
        ++*physical;
    return dma_pool + offset;
}

static void test_free_dma_pages(void *context, void *virtual_address,
                      uint64_t physical, size_t pages)
{
    (void)context;
    (void)physical;
    (void)virtual_address;
    ++free_calls;
    freed_pages += pages;
}

static void test_clean_cache(void *context, const void *address, size_t length)
{
    (void)context;
    (void)address;
    (void)length;
    ++clean_calls;
}

/* Every reset starts a new synthetic controller and allocator; it is not
   the production disable path, which deliberately retains resources. */
static void reset_test_platform(struct kira_smmu *smmu)
{
    memset(smmu, 0, sizeof(*smmu));
    memset(registers_page, 0, sizeof(registers_page));
    memset(dma_pool, 0xa5, sizeof(dma_pool));
    alloc_calls = free_calls = clean_calls = map_calls = 0;
    fail_alloc_at = misalign_alloc_at = high_alloc_at = 0;
    model = 0;
    ack_control = stall_cmd = error_cmd = seen_sync = wrong_cmd = 0;
    seen_cfgi = test_sid = stall_sync_after_cfgi = 0;
    deny_seen = -1;
    freed_pages = pool_used = 0;
    next_physical = 0x201000u;
    *(uint32_t *)(registers_page + 0x0000u) = 1u;
    *(uint32_t *)(registers_page + 0x0004u) = (8u << 21) | (8u << 16) | 8u;
}

static struct kira_smmu_platform platform(void)
{
    struct kira_smmu_platform p;
    memset(&p, 0, sizeof(p));
    p.map_mmio = test_map_mmio;
    p.alloc_dma_pages = test_alloc_dma_pages;
    p.free_dma_pages = test_free_dma_pages;
    p.clean_cache = test_clean_cache;
    p.read_barrier = test_sync_controller;
    p.write_barrier = test_write_barrier;
    return p;
}

int main(void)
{
    struct kira_smmu smmu;
    struct kira_smmu_platform p;

    /* Mandatory cleanup callback is validated before MMIO mapping. */
    reset_test_platform(&smmu);
    p = platform();
    p.free_dma_pages = 0;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_INVALID);
    CHECK(map_calls == 0 && alloc_calls == 0);

    /* Physical register base must be page aligned. */
    reset_test_platform(&smmu);
    p = platform();
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100001u, &p) == KIRA_SMMU_INVALID);
    CHECK(map_calls == 0);

    /* Unsupported identification is rejected before allocating DMA memory. */
    reset_test_platform(&smmu);
    *(uint32_t *)(registers_page + 0x0000u) = 0;
    p = platform();
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_UNSUPPORTED);
    CHECK(map_calls == 1 && alloc_calls == 0);

    /* Successful prepare allocates one 16 KiB stream table and two queues. */
    reset_test_platform(&smmu);
    p = platform();
    *(uint32_t *)(registers_page + 0x0020u) = 0x0du;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(*(uint32_t *)(registers_page + 0x0020u) == 0u);
    CHECK(alloc_calls == 3 && free_calls == 0);
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_BUSY);
    CHECK(alloc_calls == 3 && free_calls == 0 && map_calls == 1);
    CHECK(smmu.stream_table == dma_pool + 3u * PAGE);
    CHECK(smmu.stream_table_physical == next_physical + 3u * PAGE);
    CHECK(smmu.cmdq == dma_pool + 7u * PAGE);
    CHECK(smmu.evtq == dma_pool + 9u * PAGE);
    CHECK(smmu.evtq_physical == next_physical + 9u * PAGE);
    CHECK(smmu.evtq_allocation_pages == 3u);
    CHECK(smmu.queue_entries == 256u && smmu.enabled == 0);
    CHECK(smmu.stream_id_limit == 256u);
    CHECK(*(uint32_t *)(registers_page + 0x0088u) == 8u);
    CHECK((smmu.stream_table_physical & 0x3fffu) == 0);
    CHECK(*(uint64_t *)(registers_page + 0x0080u) ==
          smmu.stream_table_physical);
    CHECK(clean_calls == 3);

    /* The hardware queue base registers encode LOG2SIZE=8, not a valid bit. */
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_TIMEOUT);
    CHECK(*(uint64_t *)(registers_page + 0x0090u) ==
          ((smmu.cmdq_physical & 0x000fffffffffffe0ull) | 8ull));
    CHECK(*(uint64_t *)(registers_page + 0x00a0u) ==
          ((smmu.evtq_physical & 0x000fffffffffffe0ull) | 8ull));
    CHECK(*(uint32_t *)(registers_page + 0x10a8u) == 0u);
    CHECK(*(uint32_t *)(registers_page + 0x10acu) == 0u);

    /* Control-register ACK alone is not a command-completion ACK. */
    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = stall_cmd = 1;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_TIMEOUT);
    CHECK(!smmu.enabled && smmu.cmdq_failed && seen_sync == 0 && free_calls == 0);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_HARDWARE_ERROR);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK && !smmu.cmdq_failed);
    stall_cmd = 0;
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK && smmu.enabled && seen_sync == 1);
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_BUSY);
    CHECK(smmu.enabled && alloc_calls == 3 && free_calls == 0 && map_calls == 1);
    {
        const struct kira_smmu_platform other = platform();
        uint8_t state_before[sizeof smmu], regs_before[sizeof registers_page];
        const unsigned sync_before = seen_sync, clean_before = clean_calls;
        const unsigned read_before = read_barrier_calls, write_before = write_barrier_calls;
        memcpy(state_before, &smmu, sizeof smmu);
        memcpy(regs_before, registers_page, sizeof registers_page);
        CHECK(smmu.owner_platform == &p);
        CHECK(kira_smmu_v3_enable(&smmu, &other) == KIRA_SMMU_INVALID);
        CHECK(kira_smmu_v3_sync(&smmu, &other) == KIRA_SMMU_INVALID);
        CHECK(kira_smmu_v3_set_deny(&smmu, &other, 13, 1) == KIRA_SMMU_INVALID);
        CHECK(kira_smmu_v3_disable(&smmu, &other) == KIRA_SMMU_INVALID);
        CHECK(!memcmp(state_before, &smmu, sizeof smmu));
        CHECK(!memcmp(regs_before, registers_page, sizeof registers_page));
        CHECK(seen_sync == sync_before && clean_calls == clean_before);
        CHECK(read_barrier_calls == read_before && write_barrier_calls == write_before);
        CHECK(alloc_calls == 3 && free_calls == 0 && map_calls == 1);
    }
    for (unsigned i = 0; i < 520; i++)
        CHECK(kira_smmu_v3_sync(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(seen_sync == 521 && wrong_cmd == 0 && smmu.cmdq_producer == 9);
    error_cmd = 1;
    CHECK(kira_smmu_v3_sync(&smmu, &p) == KIRA_SMMU_HARDWARE_ERROR && smmu.cmdq_failed);
    CHECK(kira_smmu_v3_sync(&smmu, &p) == KIRA_SMMU_HARDWARE_ERROR && free_calls == 0);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK && !smmu.enabled);
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_BUSY);
    CHECK(!smmu.enabled && alloc_calls == 3 && free_calls == 0 && map_calls == 1);
    puts("arm_smmu: command ACK, ring wrap, stalled/error refusal and confirmed disable (PASS)");

    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = 1; test_sid = 255;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 256, 1) == KIRA_SMMU_INVALID);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 2) == KIRA_SMMU_INVALID);
    const uint64_t *deny = (const uint64_t *)smmu.stream_table + 8u * test_sid;
    smmu.cmdq_lock = 1;
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 1) == KIRA_SMMU_BUSY && deny[0] == 0);
    smmu.cmdq_lock = 0;
    for (unsigned i = 1; i < 253; ++i) CHECK(kira_smmu_v3_sync(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 1) == KIRA_SMMU_OK);
    CHECK(deny[0] == 1 && deny_seen == 1 && seen_cfgi == 2 && seen_sync == 255);
    CHECK(smmu.cmdq_producer == 257 && wrong_cmd == 0);
    for (unsigned i = 1; i < 8; ++i) CHECK(deny[i] == 0);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 0) == KIRA_SMMU_OK);
    CHECK(deny[0] == 0 && deny_seen == 0 && seen_cfgi == 3 && seen_sync == 256);
    /* If only configuration invalidation was consumed, the fence did not finish. */
    stall_sync_after_cfgi = 1;
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 1) == KIRA_SMMU_TIMEOUT);
    CHECK(deny[0] == 0 && smmu.cmdq_failed && seen_cfgi == 4 && seen_sync == 256);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 1) == KIRA_SMMU_HARDWARE_ERROR);
    CHECK(free_calls == 0);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK);
    stall_sync_after_cfgi = 0;
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    stall_sync_after_cfgi = seen_cfgi + 2u;  /* complete pre-publication fence only */
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 1) == KIRA_SMMU_TIMEOUT);
    CHECK(deny[0] == 1 && smmu.cmdq_failed);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 0) == KIRA_SMMU_HARDWARE_ERROR);
    CHECK(deny[0] == 1 && free_calls == 0);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK);
    stall_sync_after_cfgi = 0;
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 255, 0) == KIRA_SMMU_OK);
    CHECK(deny[0] == 0);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK);
    puts("arm_smmu: deny-only STE publish/revoke, ring boundary and incomplete fence (PASS)");

    /* Withhold the stop ACK while the simulated controller is still active. */
    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = 1;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    const uint32_t producer_before_stop = smmu.cmdq_producer;
    const void *stream_before_stop = smmu.stream_table;
    const void *cmd_before_stop = smmu.cmdq;
    const void *event_before_stop = smmu.evtq;
    ack_control = 0;
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_TIMEOUT);
    CHECK(smmu.enabled && smmu.cmdq_failed);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_HARDWARE_ERROR);
    CHECK(kira_smmu_v3_sync(&smmu, &p) == KIRA_SMMU_HARDWARE_ERROR);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 0, 1) == KIRA_SMMU_HARDWARE_ERROR);
    CHECK(smmu.cmdq_producer == producer_before_stop && seen_sync == 1 && seen_cfgi == 0);
    CHECK(smmu.stream_table == stream_before_stop && smmu.cmdq == cmd_before_stop &&
          smmu.evtq == event_before_stop && alloc_calls == 3 && free_calls == 0);
    ack_control = 1;
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK && !smmu.enabled && !smmu.cmdq_failed);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_sync(&smmu, &p) == KIRA_SMMU_OK && seen_sync == 3);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK && free_calls == 0);
    puts("arm_smmu: missing stop ACK blocks commands and retains control allocations (PASS)");

    /* Hardware with a narrower SID field must not expose unreachable STEs. */
    reset_test_platform(&smmu);
    *(uint32_t *)(registers_page + 0x0004u) = (8u << 21) | (8u << 16) | 4u;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(smmu.stream_id_limit == 16u);
    CHECK(*(uint32_t *)(registers_page + 0x0088u) == 4u);

    /* Reject hardware that cannot implement this fixed 256-entry CMDQ. */
    reset_test_platform(&smmu);
    *(uint32_t *)(registers_page + 0x0004u) = (7u << 21) | (8u << 16) | 8u;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_UNSUPPORTED);
    CHECK(alloc_calls == 0);

    /* Preset hardware tables/queues are read-only and must not be overwritten. */
    reset_test_platform(&smmu);
    *(uint32_t *)(registers_page + 0x0004u) |= (1u << 30);
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_UNSUPPORTED);
    CHECK(alloc_calls == 0);
    reset_test_platform(&smmu);
    *(uint32_t *)(registers_page + 0x0004u) |= (1u << 29);
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_UNSUPPORTED);
    CHECK(alloc_calls == 0);

    /* Failure allocating CMDQ must release the already allocated stream table. */
    reset_test_platform(&smmu);
    p = platform();
    fail_alloc_at = 2;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_MEMORY_FAILED);
    CHECK(!smmu.owner_platform);
    CHECK(alloc_calls == 2 && free_calls == 1 && freed_pages == 7u);
    CHECK(smmu.stream_table == 0 && smmu.stream_table_physical == 0);

    /* Failure allocating EVTQ must release CMDQ and the stream table. */
    reset_test_platform(&smmu);
    p = platform();
    fail_alloc_at = 3;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_MEMORY_FAILED);
    CHECK(!smmu.owner_platform);
    CHECK(alloc_calls == 3 && free_calls == 2 && freed_pages == 8u);
    CHECK(smmu.cmdq == 0 && smmu.stream_table == 0);

    /* An unaligned DMA address is rejected and the allocation is returned. */
    reset_test_platform(&smmu);
    p = platform();
    misalign_alloc_at = 1;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_MEMORY_FAILED);
    CHECK(!smmu.owner_platform);
    CHECK(alloc_calls == 1 && free_calls == 1 && freed_pages == 7u);
    CHECK(smmu.stream_table == 0);

    /* No masked/truncated address may be published for any control buffer. */
    const size_t expected_freed_pages[] = {7u, 8u, 11u};
    for (unsigned allocation = 1; allocation <= 3; ++allocation) {
        reset_test_platform(&smmu);
        p = platform();
        high_alloc_at = allocation;
        CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_MEMORY_FAILED);
        CHECK(!smmu.owner_platform && !smmu.stream_table && !smmu.cmdq && !smmu.evtq);
        CHECK(alloc_calls == allocation && free_calls == allocation);
        CHECK(freed_pages == expected_freed_pages[allocation - 1]);
        CHECK(*(uint64_t *)(registers_page + 0x80) == 0);
        CHECK(*(uint64_t *)(registers_page + 0x90) == 0);
        CHECK(*(uint64_t *)(registers_page + 0xa0) == 0);
    }

    /* Exactly ending at the register address limit is representable. */
    reset_test_platform(&smmu);
    p = platform();
    next_physical = (UINT64_C(1) << 52) - 11u * PAGE;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(smmu.evtq_physical + 2u * PAGE == (UINT64_C(1) << 52));

    /* Alignment must not round an otherwise representable address past the limit. */
    reset_test_platform(&smmu);
    p = platform();
    next_physical = (UINT64_C(1) << 52) - 9u * PAGE;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_MEMORY_FAILED);
    CHECK(!smmu.owner_platform && alloc_calls == 3 && free_calls == 3 && freed_pages == 11u);

    /* A failed fence cannot transfer an owned StreamID to another requester. */
    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = 1; test_sid = 13;
    unsigned first_requester = 0, second_requester = 0;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_claim_deny(&smmu, &p, 13, &first_requester) == KIRA_SMMU_OK);
    unsigned commands_before = smmu.cmdq_producer;
    CHECK(kira_smmu_v3_claim_deny(&smmu, &p, 13, &second_requester) == KIRA_SMMU_BUSY);
    CHECK(kira_smmu_v3_claim_deny(&smmu, &p, 14, &first_requester) == KIRA_SMMU_BUSY);
    CHECK(kira_smmu_v3_revoke_deny(&smmu, &p, 13, &second_requester) == KIRA_SMMU_BUSY);
    CHECK(kira_smmu_v3_set_deny(&smmu, &p, 13, 0) == KIRA_SMMU_BUSY);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_BUSY);
    CHECK(smmu.cmdq_producer == commands_before && free_calls == 0 && deny_seen == 1);

    stall_sync_after_cfgi = seen_cfgi + 1u;
    CHECK(kira_smmu_v3_revoke_deny(&smmu, &p, 13, &first_requester) == KIRA_SMMU_TIMEOUT);
    CHECK(smmu.stream_owner[13] == &first_requester && deny_seen == 0);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_BUSY && free_calls == 0);
    stall_sync_after_cfgi = 0;
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_claim_deny(&smmu, &p, 13, &second_requester) == KIRA_SMMU_BUSY);
    CHECK(kira_smmu_v3_revoke_deny(&smmu, &p, 13, &first_requester) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_claim_deny(&smmu, &p, 13, &second_requester) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_revoke_deny(&smmu, &p, 13, &second_requester) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_OK && free_calls == 3);
    puts("arm_smmu: requester ownership survives timeout until fenced revoke (PASS)");

    /* Release transfers ownership only after the hardware confirms a stop. */
    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = 1;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    struct kira_smmu_platform unrelated = p;
    CHECK(kira_smmu_v3_release(&smmu, &unrelated) == KIRA_SMMU_INVALID);
    ack_control = 0;
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_TIMEOUT);
    CHECK(smmu.owner_platform == &p && smmu.cmdq_failed && free_calls == 0);
    CHECK(*(uint64_t *)(registers_page + 0x80) != 0);
    CHECK(*(uint64_t *)(registers_page + 0x90) != 0);
    CHECK(*(uint64_t *)(registers_page + 0xa0) != 0);
    ack_control = 1;
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(free_calls == 3 && freed_pages == 11u && !smmu.owner_platform);
    CHECK(*(uint64_t *)(registers_page + 0x80) == 0);
    CHECK(*(uint64_t *)(registers_page + 0x90) == 0);
    CHECK(*(uint64_t *)(registers_page + 0xa0) == 0);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_INVALID && free_calls == 3);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_INVALID);
    pool_used = 0; /* The model can hand out the released pages again. */
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_OK && free_calls == 6);

    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = 1; test_sid = 13;
    *(uint32_t *)registers_page = (1u << 1) | (2u << 2);
    *(uint32_t *)(registers_page + 0x14) = (1u << 4) | 4u;
    struct kira_smmu_page_domain page_domain = {0};
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_attach_page(&smmu, &p, &page_domain, 13, page_tables,
                                  0x400000, 0x601000, 0x401000) == KIRA_SMMU_INVALID);
    CHECK(!page_domain.smmu);
    CHECK(kira_smmu_v3_attach_page(&smmu, &p, &page_domain, 13, page_tables,
                                  0x400000, 0x601000, 1ull << 44) == KIRA_SMMU_INVALID);
    CHECK(kira_smmu_v3_attach_page(&smmu, &p, &page_domain, 13, page_tables,
                                  0x400000, 0x601000, 0x800000) == KIRA_SMMU_OK);
    CHECK(page_domain.smmu == &smmu && smmu.stream_owner[13] == &page_domain);
    CHECK(((page_tables[0][0] >> 32) & 7u) == 4u);
    CHECK(page_tables[0][1] == 0x401000 && page_tables[1][0] == 0x402003);
    CHECK(page_tables[2][0] == 0x403003 && page_tables[3][3] == 0x404003);
    CHECK((page_tables[4][1] & 0x0000fffffffff000ull) == 0x800000);
    CHECK(!page_tables[4][0] && !page_tables[4][2]);
    CHECK(kira_smmu_v3_revoke_deny(&smmu, &p, 13, &page_domain) == KIRA_SMMU_BUSY);
    stall_sync_after_cfgi = seen_cfgi + 2u;  /* configuration completes, ASID fence stalls */
    CHECK(kira_smmu_v3_revoke_page(&page_domain, &p) == KIRA_SMMU_TIMEOUT);
    CHECK(page_domain.smmu == &smmu && kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_BUSY);
    CHECK(kira_smmu_v3_disable(&smmu, &p) == KIRA_SMMU_OK);
    stall_sync_after_cfgi = 0;
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_revoke_page(&page_domain, &p) == KIRA_SMMU_OK && !page_domain.smmu);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_OK && free_calls == 3);
    puts("arm_smmu: one-page translation and ownership through ASID-fence timeout (PASS)");

    reset_test_platform(&smmu);
    p = platform(); model = &smmu; ack_control = 1; test_sid = 13;
    *(uint32_t *)registers_page = (1u << 1) | (2u << 2);
    *(uint32_t *)(registers_page + 0x14) = (1u << 4) | 4u;
    CHECK(kira_smmu_v3_prepare(&smmu, 0x100000u, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_enable(&smmu, &p) == KIRA_SMMU_OK);
    struct kira_smmu_mapping mappings[] = {
        {0x601000, 0x800000, 0},
        {0x603000, 0x900000, KIRA_SMMU_PAGE_WRITE},
    };
    const unsigned before_map = smmu.cmdq_producer;
    CHECK(kira_smmu_v3_attach_pages(&smmu, &p, &page_domain, 13, page_tables,
                                   0x400000, (const void *)page_tables, 1) == KIRA_SMMU_INVALID);
    mappings[1].physical = mappings[0].physical;
    CHECK(kira_smmu_v3_attach_pages(&smmu, &p, &page_domain, 13, page_tables,
                                   0x400000, mappings, 2) == KIRA_SMMU_INVALID);
    mappings[1].physical = smmu.cmdq_physical;
    CHECK(kira_smmu_v3_attach_pages(&smmu, &p, &page_domain, 13, page_tables,
                                   0x400000, mappings, 2) == KIRA_SMMU_INVALID);
    mappings[1].physical = 0x900000;
    mappings[1].iova = 0x800000;
    CHECK(kira_smmu_v3_attach_pages(&smmu, &p, &page_domain, 13, page_tables,
                                   0x400000, mappings, 2) == KIRA_SMMU_INVALID);
    mappings[1].iova = mappings[0].iova;
    CHECK(kira_smmu_v3_attach_pages(&smmu, &p, &page_domain, 13, page_tables,
                                   0x400000, mappings, 2) == KIRA_SMMU_INVALID);
    mappings[1].iova = 0x603000;
    CHECK(!page_domain.smmu && smmu.cmdq_producer == before_map);
    CHECK(kira_smmu_v3_attach_pages(&smmu, &p, &page_domain, 13, page_tables,
                                   0x400000, mappings, 2) == KIRA_SMMU_OK);
    CHECK((page_tables[4][1] & (1u << 7)) && !(page_tables[4][3] & (1u << 7)));
    CHECK(!page_tables[4][0] && !page_tables[4][2] && !page_tables[4][4]);
    CHECK(kira_smmu_v3_revoke_page(&page_domain, &p) == KIRA_SMMU_OK);
    CHECK(kira_smmu_v3_release(&smmu, &p) == KIRA_SMMU_OK);
    puts("arm_smmu: sparse DMA window, mixed rights, alias rejection (PASS)");

    puts("ARM SMMUv3 prepare: validation, stream table setup and allocation unwind passed");
    return 0;
}
