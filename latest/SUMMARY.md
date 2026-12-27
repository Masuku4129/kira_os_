# Прогон cbfaef3 (main)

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

- host/runner-self-test: passed (3.27122 s; exit 0)
- host/wasi-empty: passed (6.881744 s; exit 0)
- host/wasi-writable: passed (5.878282 s; exit 0)
- host/wasi-fresh: passed (5.030724 s; exit 0)
- host/wasi-monotonic: passed (5.284634 s; exit 0)
- host/wasi-seek: passed (5.582939 s; exit 0)
- host/kvr-snapshot: passed (0.51793 s; exit 0)
- host/dma-kdrv-release: passed (1.271518 s; exit 0)
- host/smmu-controller-model: passed (1.320913 s; exit 0)
- host/host-regression: passed (307.889571 s; exit 0)
- arm64/memory-lifecycle: passed (43.603603 s; exit 0)
- arm64/kvr-instances: passed (151.144685 s; exit 0)
- arm64/kvr-deadline: passed (15.390845 s; exit 0)
- arm64/kvr-gui-close: passed (7.628552 s; exit 0)
- arm64/kvr-data: passed (21.705257 s; exit 0)
- arm64/wasm-bulk: passed (0.815531 s; exit 0)
- arm64/wasi-empty: passed (0.866588 s; exit 0)
- arm64/wasi-writable: passed (0.865781 s; exit 0)
- arm64/wasi-fresh: passed (1.015809 s; exit 0)
- arm64/wasi-monotonic: passed (0.865725 s; exit 0)
- arm64/wasi-seek: passed (0.865727 s; exit 0)
- arm64/boot-profile: passed (2.2181 s; exit 0)
- arm64/display-mode: passed (23.301562 s; exit 0)
- arm64/virtio-gpu: passed (4.171662 s; exit 0)
- arm64/arm64-platform: passed (295.418081 s; exit 0)
- arm64/smmu-controller: passed (0.364904 s; exit 0)
- arm64/kvr-native-exit: passed (1.015956 s; exit 0)
- arm64/smmu-paused-pci-metadata: passed (0.314628 s; exit 0)
- arm64/smmu-same-vm-deny-metadata: passed (1.867106 s; exit 0)
- arm64/wasm-growth: passed (0.817009 s; exit 0)
- arm64/wasm-runtime-cap: passed (0.815899 s; exit 0)
- arm64/kvr-native-peer-exit: passed (8.778601 s; exit 0)
- x86/memory-lifecycle: passed (45.802992 s; exit 0)
- x86/kvr-instances: passed (157.254051 s; exit 0)
- x86/kvr-deadline: passed (17.845364 s; exit 0)
- x86/kvr-gui-close: passed (8.379557 s; exit 0)
- x86/kvr-data: passed (24.209387 s; exit 0)
- x86/wasm-bulk: passed (3.169443 s; exit 0)
- x86/wasi-empty: passed (3.22 s; exit 0)
- x86/wasi-writable: passed (3.270313 s; exit 0)
- x86/wasi-fresh: passed (3.36954 s; exit 0)
- x86/wasi-monotonic: passed (3.219838 s; exit 0)
- x86/wasi-seek: passed (3.220698 s; exit 0)
- x86/boot-profile: passed (3.872448 s; exit 0)
- x86/display-mode: passed (25.70701 s; exit 0)
- x86/virtio-gpu: passed (4.522153 s; exit 0)
- x86/kvr-native-exit: passed (3.32138 s; exit 0)
- x86/wasm-growth: passed (3.169049 s; exit 0)
- x86/wasm-runtime-cap: passed (3.170176 s; exit 0)
- x86/kvr-native-peer-exit: passed (11.136321 s; exit 0)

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
