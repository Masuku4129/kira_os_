#ifndef KIRA_ARM_SMMU_H
#define KIRA_ARM_SMMU_H

#include <stddef.h>
#include <stdint.h>

struct kira_smmu_platform {
    void *context;
    volatile void *(*map_mmio)(void *context, uint64_t physical, size_t length);
    void *(*alloc_dma_pages)(void *context, size_t pages, uint64_t *physical);
    void (*free_dma_pages)(void *context, void *virtual_address,
                           uint64_t physical, size_t pages);
    void (*clean_cache)(void *context, const void *address, size_t length);
    void (*invalidate_cache)(void *context, const void *address, size_t length);
    void (*write_barrier)(void *context);
    void (*read_barrier)(void *context);
    void (*delay)(void *context);
};

struct kira_smmu {
    const struct kira_smmu_platform *owner_platform;
    volatile uint8_t *registers;
    uint64_t physical_base;
    uint32_t idr0;
    uint32_t idr1;
    uint32_t idr5;
    uint32_t queue_entries;
    /* Number of StreamIDs addressable by the configured linear table. */
    uint32_t stream_id_limit;
    uint8_t enabled;
    void *cmdq;
    uint64_t cmdq_physical;
    void *evtq;
    uint64_t evtq_physical;
    void *evtq_allocation;
    uint64_t evtq_allocation_physical;
    size_t evtq_allocation_pages;
    uint32_t cmdq_producer;
    uint32_t evtq_consumer;
    /* Controller-owned linear stream table shared by every domain. */
    void *stream_table;
    uint64_t stream_table_physical;
    /* Raw over-allocation retained so the aligned table can be freed safely. */
    void *stream_table_allocation;
    uint64_t stream_table_allocation_physical;
    size_t stream_table_allocation_pages;
    /* Serializes CMDQ publication through matching CMD_SYNC completion. */
    uint32_t cmdq_lock;
    uint8_t cmdq_failed; /* No further publication until disable is confirmed. */
    /* Protected by cmdq_lock. NULL means no requester owns this StreamID. */
    const void *stream_owner[256];
    uint8_t stream_translates[256];
};

enum kira_smmu_result {
    KIRA_SMMU_OK = 0,
    KIRA_SMMU_INVALID = -1,
    KIRA_SMMU_MAP_FAILED = -2,
    KIRA_SMMU_UNSUPPORTED = -3,
    KIRA_SMMU_MEMORY_FAILED = -4,
    KIRA_SMMU_TIMEOUT = -5,
    KIRA_SMMU_HARDWARE_ERROR = -6,
    KIRA_SMMU_BUSY = -7
};

/* Initial prepare requires zero-initialized storage and externally serialized
   lifecycle operations. Already-owned allocations, including after disable,
   cause BUSY without MMIO or allocation; use enable to restart. The exact
   platform descriptor must stay alive and immutable throughout ownership,
   including after disable. Other descriptors are not valid for this object. */
int kira_smmu_v3_prepare(struct kira_smmu *smmu, uint64_t physical_base,
                         const struct kira_smmu_platform *platform);
int kira_smmu_v3_enable(struct kira_smmu *smmu,
                        const struct kira_smmu_platform *platform);
/* Serialize enable/disable externally and keep DMA-capable devices quiesced.
   A successful sync confirms the controller consumed the SEV fence; neither
   an enabled queue nor a completed fence authorizes a device. */
int kira_smmu_v3_sync(struct kira_smmu *smmu,
                      const struct kira_smmu_platform *platform);
/* Publish or revoke an explicitly deny-only linear STE. Never enables a
   mapping, bypass, context descriptor or DMA admission. Callers must reserve
   the SID and serialize controller enable/disable externally. */
int kira_smmu_v3_set_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                          uint32_t sid, int valid);
/* Reserve and publish a deny-only STE for an exact requester token. The
   caller validates its PCI route beforehand and keeps the token alive until
   confirmed revoke. Any failed fence after reservation retains ownership.
   Serialize controller lifecycle externally, as for set_deny. */
int kira_smmu_v3_claim_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                           uint32_t sid, const void *requester);
int kira_smmu_v3_revoke_deny(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                            uint32_t sid, const void *requester);
/* Immutable 4 KiB mappings in one 2 MiB IOVA window. The five contiguous
   table pages and all data pages must be exclusively pinned by the caller.
   Supply distinct physical pages and strictly increasing IOVAs. Flags of
   zero mean read-only. Keep the mapping list stable until attach returns. From the first attach attempt keep them intact while domain->smmu
   is non-NULL, including on timeout. Caller validates the PCI route, ensures
   cache coherency and quiesces the device during attach, revoke and restart.
   These calls do not modify PCI Bus Master. Serialize lifecycle externally. */
#define KIRA_SMMU_STAGE1_TABLE_PAGES 5u
#define KIRA_SMMU_STAGE1_MAX_PAGES 512u
#define KIRA_SMMU_PAGE_WRITE 1u
struct kira_smmu_mapping {
    uint64_t iova, physical;
    uint32_t flags;
};
struct kira_smmu_page_domain {
    struct kira_smmu *smmu;
    uint32_t sid;
};
int kira_smmu_v3_attach_pages(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                               struct kira_smmu_page_domain *domain, uint32_t sid,
                               void *tables, uint64_t tables_pa,
                               const struct kira_smmu_mapping *mappings, size_t count);
int kira_smmu_v3_attach_page(struct kira_smmu *smmu, const struct kira_smmu_platform *platform,
                              struct kira_smmu_page_domain *domain, uint32_t sid,
                              void *tables, uint64_t tables_pa, uint64_t iova,
                              uint64_t data_pa);
int kira_smmu_v3_revoke_page(struct kira_smmu_page_domain *domain,
                              const struct kira_smmu_platform *platform);

/* The queue remains poisoned on timeout; retry until the stop is acknowledged.
   This operation never transfers ownership of controller allocations. */
int kira_smmu_v3_disable(struct kira_smmu *smmu,
                         const struct kira_smmu_platform *platform);

/* Release control memory after a confirmed stop. This controller currently
   has no DMA-domain attachment API. Keep devices quiesced and serialize
   against all controller operations. The platform owns the MMIO mapping. */
int kira_smmu_v3_release(struct kira_smmu *smmu,
                         const struct kira_smmu_platform *platform);

#endif
