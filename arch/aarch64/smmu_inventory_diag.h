#ifndef KIRA_ARM_SMMU_INVENTORY_DIAG_H
#define KIRA_ARM_SMMU_INVENTORY_DIAG_H
#include <stdint.h>

typedef enum {
    SMMU_DIAG_HOST_BRIDGE, SMMU_DIAG_BRIDGE_CLASS,
    SMMU_DIAG_NON_BRIDGE, SMMU_DIAG_AMBIGUOUS, SMMU_DIAG_KIND_COUNT
} smmu_diag_kind_t;

/* Describes cached enumeration fields, never device eligibility. */
static inline smmu_diag_kind_t smmu_diag_kind(uint8_t cls, uint8_t sub, uint8_t header) {
    const uint8_t type = header & 0x7f;  /* ignore multifunction bit */
    if (cls == 0x06) {
        if (sub == 0x00) return type == 0 ? SMMU_DIAG_HOST_BRIDGE : SMMU_DIAG_AMBIGUOUS;
        if (type <= 2) return SMMU_DIAG_BRIDGE_CLASS;
    } else if (type == 0 && ((cls >= 0x01 && cls <= 0x13) || cls == 0x40)) {
        return SMMU_DIAG_NON_BRIDGE;  /* recognized base class only */
    }
    return SMMU_DIAG_AMBIGUOUS;
}
#endif
