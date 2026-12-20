# Forge Android launcher boundary (source only)

Master plan §C, §L, §M and §N. Package reserved for this launcher: `org.kiraos.forge`. This folder does **not** contain an installable APK, complete Android app, or native emulator. The guest applications and helpers remain inside KIRA OS.

## Build and evidence gate

- GitHub CI must build the ARM64 pair `kira-arm64.img` and `kira-arm64.disk` from the exact selected commit. Verify the artifact using `python3 ci/build_manifest.py verify --profile arm64-qemu --commit FULL_SHA --root ARTIFACT_DIRECTORY`; an existing unsigned APK or an unrelated disk is not an input.
- Require the real pinned, redistributable AArch64 Android native runner, its dependent libraries/license notices, and a tested Android transport. Do not silently use a desktop/Linux QEMU, stub, or previously signed APK. Whether the app can start a packaged executable automatically is unverified. JNI is viable only if the delivered runner actually exports an embedding API and its lifecycle is tested. The direct process adapter below defines the expected ABI; there is no JNI implementation.
- The APK job must stop before packaging when the guest/native inputs, verification, Android SDK/NDK, or signing are missing. A package that cannot start the guest is not a deliverable. Use a distinct signing identity for this package; do not imply in-place updates of previous products.
- With all inputs, test installed app start/exit/restart and rotation on ARM64 Android. Verify the expected KIRA boot banner, exact harmless local console reply, persistence in the private guest disk after force-stop/relaunch, and device-specific resource failures. QEMU on a Linux host and the Java checks below are separate evidence, not Android proof.

## Integration contract

A lifecycle owner outside the Activity keeps at most one running guest session and is detached from Activity recreation. It owns bounded serial read, serialized writes, independent bounded diagnostics, exit status, close/reap and cancellation. Stopping waits for clean guest exit until a deadline; an interrupted existing disk is not overwritten by an embedded seed on restart. Use a separately verified private working disk; import/export are external to this folder and never open untrusted files as executable code. No network permissions, shell bridges, remote terminal access, privilege escalation, file download or command auto-run. There is no request to modify the host as part of guest boot.

Expose only local text input after explicit submit and a bounded green-on-black transcript in the UI. Decode UTF-8 once with a persistent reader across reads and feed `SerialTranscript`; it bounds rendered UTF-16 data, handles CRLF/backspace, and emits one bounded UTF-8 guest line on submit. It does not interpret ANSI sequences or set terminal privileges. The future Activity must report actual runner failures, never simulate guest output. Runner resource choices should be explicit and conservative: proposed starting point 1 GiB / two vCPUs, no 4 GiB request without Android memory availability and a tested cap. Resource selections and persistence need device evidence.

## Compile-only Android project

This is an Android library, not an APK project. `GuestTerminalActivity` displays the live local transcript in green on black, accepts a deliberate line submission, and retains its `GuestTerminalSession` across Activity recreation. The session reads UTF-8 off the UI thread, bounds its write queue, and closes the transport on final Activity destruction. `LocalGuestTerminalActivity` supplies the direct-process opener described below. There is still no launcher entry or permission in the manifest.

Project toolchain: [AGP 8.7.3, API 35, Gradle 8.9, JDK 17](https://developer.android.com/build/releases/agp-8-7-0-release-notes). On an installed Android SDK:

```sh
gradle -p android/forge-app --no-daemon compileDebugJavaWithJavac
```

This verifies Android source compatibility only. It does not install, execute or produce a guest APK.

## Offline check

From repository root, using a local JDK:

```sh
classes=$(mktemp -d)
javac -source 11 -target 11 -Xlint:all,-options -Werror -d "$classes" \
  android/forge-app/src/main/java/org/kiraos/forge/SerialTranscript.java \
  android/forge-app/src/main/java/org/kiraos/forge/GuestTerminalSession.java \
  android/forge-app/tests/SerialTranscriptTest.java \
  android/forge-app/tests/GuestTerminalSessionTest.java
java -cp "$classes" org.kiraos.forge.SerialTranscriptTest
java -cp "$classes" org.kiraos.forge.GuestTerminalSessionTest
```

## Fixed local process adapter

The future packaging app supplies verified private boot inputs `filesDir/guest/kira-arm64.img` and `filesDir/guest/kira-arm64.disk`. The library opens only `nativeLibraryDir/libkira_runner.so --kernel FILE --disk FILE --memory-mib 1024 --smp 2` as a direct process with distinct pipes; no user input becomes an executable or host argument. The stderr tail is independently drained and bounded to 4096 bytes. No boot is simulated; a started process and an open pipe are not proof that KIRA booted.

The native executable must directly own its emulator lifetime (no detached descendants) and configure the known ARM headless route, as in dev.20 `ci/arm64_vm.py` / `ci/boot_profile_vm.py`: `virt,gic-version=3,accel=tcg`, Cortex-A72, headless serial stdio, no network, boot arguments `kira.boot=console`, and the passed raw disk as `virtio-blk-pci,drive=data,disable-legacy=on`. The native runner owns encoding argv paths, including QEMU drive syntax, without a shell. The Java layer does not implement these emulator switches. Disk lease `.kira-disk.lock` is held cooperatively in the canonical disk directory until the child exits, matching the independently developed disk-transfer contract. Stop requests process termination and escalates after a bounded wait; it does not claim a graceful guest filesystem shutdown.

The host direct-child test proves argv, exact serial bytes, separate bounded stderr, disk locking, real exit status and stop; it does not boot QEMU. Android native runner, Android execution and a deployable APK are **unverified**. No earlier package is an input.

## APK application module (packaging refused)

`:apk` declares a real `org.kiraos.forge` application with one local launcher, API 35,
ARM64 only, no networking permissions, and no placeholder/native code. It compiles
against the transport and byte-identical KiraFS bootstrap sources from #266
`1c27eadeb39ddb7c779d0387d96af26d3d8745e8`. It opens KIRA only after verifying the
bundled seed on first copy; existing writable disks are preserved and are not compared
to the seed hash. An existing kernel different from the pinned kernel is rejected without
touching its disk; an explicit upgrade/migration is not implemented.

The ARM64 guest input is the ordinary [GitHub CI artifact](https://github.com/Masuku4129/kira_os_/actions/runs/50638076289/artifacts/17370643190)
for exact main `160a7d67d82ddb842a3abd6619ce14b12307ff93`. From this folder,
`python3 verify-guest-artifact.py downloaded.zip` checks the archive SHA, exact three
members, every byte digest and size, and manifest commit/profile. `--out` optionally
writes into a new disposable staging folder; it refuses an existing target. GitHub CI
downloads from that exact artifact ID with read-only Actions credentials and verifies it.
No downloaded images are committed. The source compile is
`gradle -p android/forge-app :apk:compileDebugJavaWithJavac` from repository root.

Application assemble/package/install tasks are fail-closed in this branch, including
with the correct guest archive or a merely present runner file. No unsigned or debug
placeholder should be distributed. Before unlocking packaging, ship the real
Android ARM64 Bionic dependency closure, verify all native ELF load segments for 16 KiB
alignment, prove the runner executes from `nativeLibraryDir` without sockets/guest NICs
(or implement a separately verified JNI backend), and obtain an authorized stable signer.
Build Tools 35+: align before signing; verify final alignment with `zipalign -c -P 16 -v 4`
and check the certificate with `apksigner verify --verbose --print-certs`.
This draft creates and handles no keys, and does not change the app identity of older APKs.
A production upgrade must keep this application ID and its authorized signer, with an
increasing version code; it is not an upgrade of KIRA Terminal 0.4.0.

Installed acceptance is separate on ARM64 Android with both 4 KiB and 16 KiB page sizes:
record page size, APK SHA and signer, verify no app network grants and a displayless
offline guest; observe the real boot banner and normal console responses, one guest
after rotation, disk persistence across stop/restart, and no guest or disk lease
remaining after complete termination. Source compilation cannot stand in for these checks.
