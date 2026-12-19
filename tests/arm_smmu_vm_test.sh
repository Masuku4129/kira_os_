#!/bin/bash
# Isolated SMMUv3 queue smoke test; the guest has no PCI devices or disks.
set -euo pipefail
cd "$(dirname "$0")/.."
out=$(realpath -m "${1:-smmu-vm-out}")
mkdir -p "$out"
clang --target=aarch64-unknown-none-elf -ffreestanding -fno-builtin -nostdlib \
    -mgeneral-regs-only -mstrict-align -O2 -Wall -Wextra -Werror -I. -fuse-ld=lld \
    -Wl,-T,tests/arm_smmu_vm.ld -o "$out/smmu-queue.elf" \
    tests/arm_smmu_vm_start.S tests/arm_smmu_vm_test.c drivers/iommu/arm_smmu.c
timeout 30s qemu-system-aarch64 -machine virt,iommu=smmuv3 -cpu cortex-a72 -m 256 -smp 1 \
    -display none -monitor none -nodefaults -serial stdio -nic none \
    -kernel "$out/smmu-queue.elf" | tee "$out/serial.log"
grep -Fxq 'SMMUv3 QEMU: 521 command acknowledgements and confirmed disable PASS' "$out/serial.log"
grep -Fxq 'SMMUv3 QEMU: deny-only stream entry publish and revoke acknowledged PASS' "$out/serial.log"
grep -Fxq 'SMMUv3 QEMU: disabled queue stayed idle; restart preserved revoked entry PASS' "$out/serial.log"
! grep -Fq 'FAIL' "$out/serial.log"
