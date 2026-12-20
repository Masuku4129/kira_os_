# KIRA Terminal for Android (independent application)

New Android app identity `org.kiraos.terminal`, label **KIRA Terminal**. It lives alongside older `dev.kira.terminal`; it does not replace that app, its signer, or its private disk. The original source for the older APK was not verified. Local terminal, process, and disk mechanics are adapted from project's own drafts #266, #268 and #269, not from decompiling older APKs. No Internet permission, remote command bridge or guest Android components.

One future APK contains the tested ARM64 TCG backend and a private copy of the exact combined KIRA image. The guest has two **separate** executables, `/bin/forge` and `/data/kcc/dozor`. Neither is an Android service or Activity. Provide a freshly built combined guest containing compiled-in Forge, with Dozor staged before the final disk manifest. A pristine, older disk does not fulfill this contract.

From a trusted combined-guest CI artifact, stage only exact bytes using the stock `tools/kfstool` from the project:
```sh
python3 android/kira-terminal/stage-guest.py --root COMBINED_ARTIFACT \
  --commit TESTED_COMBINED_SHA --kfstool /path/to/kfstool \
  --forge-sha256 TESTED_FORGE_SHA256 --dozor-sha256 TESTED_DOZOR_SHA256 --out NEW_ASSET_GUEST_DIR
```
Hashes must come from the verified same-run guest artifacts, not be recomputed as approval of arbitrary archives. This checks two real ELF files inside the exact disk; membership cannot replace QEMU evidence for both programs independently. The launcher's signed APK assets will contain only the manifest, kernel and guest disk under `assets/guest/`. The immutable kernel and first-copy guest disk are hash checked. Existing writable disks must not be overwritten. Mismatching retained kernel fails closed; migration is not implemented.

Use the stock runner convention `nativeLibraryDir/libkira_runner.so --kernel ... --disk ... --memory-mib 1024 --smp 2` via direct process pipes. Verify Bionic AArch64 dependency closure, 16 KiB native segments, offline `-nic none`, correct signer and final alignment before publication. Test Android 4/16 KiB installed app, real offline boot, independent guest app launches, rotation, persisted disk and terminating/reaping before lease release. No successful compile alone establishes this. No packaging is allowed in this draft; there is no verified installed native runner or authorized release signer here.

Compile-only: Gradle 8.9, AGP 8.7.3, JDK 17, API 35, build-tools 35.0.0:
`gradle -p android/kira-terminal :compileDebugJavaWithJavac`. No package task is executed by its test workflow.
