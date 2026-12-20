# Прогон 160a7d6 (main)

| Проверка | Результат |
|---|---|
| audit | success |
| host-tests | success |
| x86_64 build | success |
| x86_64 QEMU matrix | success |
| ARM64 build | success |
| ARM64 QEMU (full suite only) | missing |
| Mind quality | success |
| GUI regression | success |
| KCC compiler suite | success |
| Driver installer end-to-end | success |
| UEFI OVMF boot | success |

## Parallel acceptance cases

- host/runner-self-test: passed (3.477879 s; exit 0)
- host/wasi-empty: passed (6.483726 s; exit 0)
- host/wasi-writable: passed (5.279568 s; exit 0)
- host/wasi-fresh: passed (8.037027 s; exit 0)
- host/wasi-monotonic: passed (5.48078 s; exit 0)
- host/wasi-seek: passed (7.143684 s; exit 0)
- host/kvr-snapshot: passed (0.518004 s; exit 0)
- host/dma-kdrv-release: passed (1.368254 s; exit 0)
- host/smmu-controller-model: passed (1.172975 s; exit 0)
- host/host-regression: passed (364.277694 s; exit 0)
- arm64/memory-lifecycle: passed (43.141943 s; exit 0)
- arm64/kvr-instances: passed (58.667572 s; exit 0)
- arm64/kvr-deadline: passed (15.687273 s; exit 0)
- arm64/kvr-gui-close: passed (7.928412 s; exit 0)
- arm64/kvr-data: passed (22.000919 s; exit 0)
- arm64/wasm-bulk: passed (0.865168 s; exit 0)
- arm64/wasi-empty: passed (0.915542 s; exit 0)
- arm64/wasi-writable: passed (0.865449 s; exit 0)
- arm64/wasi-fresh: passed (1.065757 s; exit 0)
- arm64/wasi-monotonic: passed (0.865216 s; exit 0)
- arm64/wasi-seek: passed (0.865357 s; exit 0)
- arm64/boot-profile: passed (2.167592 s; exit 0)
- arm64/display-mode: passed (22.6995 s; exit 0)
- arm64/virtio-gpu: passed (3.719696 s; exit 0)
- arm64/arm64-platform: passed (293.497036 s; exit 0)
- arm64/smmu-controller: passed (0.26436 s; exit 0)
- arm64/kvr-native-exit: passed (1.015469 s; exit 0)
- arm64/smmu-paused-pci-metadata: passed (0.314442 s; exit 0)
- arm64/smmu-same-vm-deny-metadata: passed (0.665113 s; exit 0)
- arm64/wasm-growth: passed (0.815155 s; exit 0)
- arm64/wasm-runtime-cap: passed (0.815184 s; exit 0)
- arm64/kvr-native-peer-exit: passed (8.827941 s; exit 0)
- x86/memory-lifecycle: passed (44.900711 s; exit 0)
- x86/kvr-instances: passed (61.880969 s; exit 0)
- x86/kvr-deadline: passed (17.34168 s; exit 0)
- x86/kvr-gui-close: passed (8.02754 s; exit 0)
- x86/kvr-data: passed (23.854115 s; exit 0)
- x86/wasm-bulk: passed (2.567604 s; exit 0)
- x86/wasi-empty: passed (2.718415 s; exit 0)
- x86/wasi-writable: passed (2.668293 s; exit 0)
- x86/wasi-fresh: passed (2.819053 s; exit 0)
- x86/wasi-monotonic: passed (2.668815 s; exit 0)
- x86/wasi-seek: passed (2.618371 s; exit 0)
- x86/boot-profile: passed (3.420478 s; exit 0)
- x86/display-mode: passed (24.856108 s; exit 0)
- x86/virtio-gpu: passed (4.020863 s; exit 0)
- x86/kvr-native-exit: passed (2.717605 s; exit 0)
- x86/wasm-growth: passed (2.568189 s; exit 0)
- x86/wasm-runtime-cap: passed (2.620423 s; exit 0)
- x86/kvr-native-peer-exit: passed (10.583317 s; exit 0)

## QEMU result files

- native-peer-evidence: PASS
- native-peer-evidence: PASS
- arm64-cc: PASS
- arm64-console-headless: PASS
- arm64-console-ramfb: PASS
- arm64-crash: PASS
- arm64-dma-nc: PASS
- arm64-drv: PASS
- arm64-drvget: PASS
- arm64-drvman: PASS
- arm64-el2-8cpu: PASS
- arm64-explorer2: PASS
- arm64-fault: PASS
- arm64-gicv2: PASS
- arm64-gicv3: PASS
- arm64-gui: PASS
- arm64-isolation: PASS
- arm64-overflow: PASS
- arm64-power: PASS
- arm64-ramfb: PASS
- arm64-smmu-inventory: PASS
- arm64-usb: PASS
- apps-explorer2: PASS
- boot-virtio: PASS
- drv-io: PASS
- net-ipv6: PASS
- usb-uhci: PASS
- apps-view: PASS
- boot-ata: PASS
- drv-bsd-ne2k: PASS
- sound-sb16: PASS
- stress-spam: PASS
- boot-sata: PASS
- drv-bsd-pcn: PASS
- mind-levers: PASS
- net-virtio: PASS
- stress-spam-2: PASS
- apps-wasm: PASS
- boot-nvme: PASS
- drv-bsd-fxp: PASS
- mind-seed: PASS
- stress-spam-4: PASS
- boot-1cpu: PASS
- cc-native: PASS
- drv-bsd-dc: PASS
- stress-3d: PASS
- wasm-speed: PASS
- boot-8cpu: PASS
- drv-edu: PASS
- limbo-spam: PASS
- power-off: PASS
- drvget-rl: PASS
- limbo-mttcg: PASS
- power-reboot: PASS
- soak-8cpu: PASS
- boot-bios: PASS
- crash-isolation: PASS
- drvman-edu: PASS
- isolation: PASS
- net-e1000: PASS
- apps-drvman: PASS
- boot-grub: PASS
- net-e1000e: PASS
- smp: PASS
- sound-hda: PASS
- apps-edit: PASS
- drvman-quiet: PASS
- sound-ac97: PASS
- usb-xhci: PASS
- SKIP: drvget-bsd (OpenBSD recipe fixture generation failed (exit 1): ne_pci: license gate: dev/ic/dp8390.c: cannot identify a supported single-file license; refusing to label the recipe)
- SKIP: drvget-bsd-fxp (OpenBSD recipe fixture generation failed (exit 1): fxp_pci: license gate: driver sources have mixed licenses; recipe format supports one license only: BSD-2-Clause: dev/pci/if_fxp_pci.c, dev/ic/fxp.c, dev/ic/fxpreg.h, dev/ic/fxpvar.h; BSD-3-Clause: dev/microcode/fxp/rcvbundl.h)

QEMU result files: 69
