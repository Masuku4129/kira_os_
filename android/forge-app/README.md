# Forge Android launcher boundary (source only)

Master plan §C, §L, §M and §N. Package reserved for this launcher: `org.kiraos.forge`. This folder does **not** contain an installable APK, complete Android app, or native emulator. The guest applications and helpers remain inside KIRA OS.

## Build and evidence gate

- GitHub CI must build the ARM64 pair `kira-arm64.img` and `kira-arm64.disk` from the exact selected commit. Verify the artifact using `python3 ci/build_manifest.py verify --profile arm64-qemu --commit FULL_SHA --root ARTIFACT_DIRECTORY`; an existing unsigned APK or an unrelated disk is not an input.
- Require the real pinned, redistributable AArch64 Android native runner, its dependent libraries/license notices, and a tested Android transport. Do not silently use a desktop/Linux QEMU, stub, or previously signed APK. Whether the app can start a packaged executable automatically is unverified. JNI is viable only if the delivered runner actually exports an embedding API and its lifecycle is tested. Decide the ABI with the native runner owner; neither transport is implemented here.
- The APK job must stop before packaging when the guest/native inputs, verification, Android SDK/NDK, or signing are missing. A package that cannot start the guest is not a deliverable. Use a distinct signing identity for this package; do not imply in-place updates of previous products.
- With all inputs, test installed app start/exit/restart and rotation on ARM64 Android. Verify the expected KIRA boot banner, exact harmless local console reply, persistence in the private guest disk after force-stop/relaunch, and device-specific resource failures. QEMU on a Linux host and the Java checks below are separate evidence, not Android proof.

## Integration contract

A lifecycle owner outside the Activity keeps at most one running guest session and is detached from Activity recreation. It owns bounded serial read, serialized writes, independent bounded diagnostics, exit status, close/reap and cancellation. Stopping waits for clean guest exit until a deadline; an interrupted existing disk is not overwritten by an embedded seed on restart. Use a separately verified private working disk; import/export are external to this folder and never open untrusted files as executable code. No network permissions, shell bridges, remote terminal access, privilege escalation, file download or command auto-run. There is no request to modify the host as part of guest boot.

Expose only local text input after explicit submit and a bounded green-on-black transcript in the UI. Decode UTF-8 once with a persistent reader across reads and feed `SerialTranscript`; it bounds rendered UTF-16 data, handles CRLF/backspace, and emits one bounded UTF-8 guest line on submit. It does not interpret ANSI sequences or set terminal privileges. The future Activity must report actual runner failures, never simulate guest output. Runner resource choices should be explicit and conservative: proposed starting point 1 GiB / two vCPUs, no 4 GiB request without Android memory availability and a tested cap. Resource selections and persistence need device evidence.

## Compile-only Android project

This is an Android library, not an APK project. `GuestTerminalActivity` displays the live local transcript in green on black, accepts a deliberate line submission, and retains its `GuestTerminalSession` across Activity recreation. The session reads UTF-8 off the UI thread, bounds its write queue, and closes the transport on final Activity destruction. The abstract opener must be implemented by the eventual packaging app using a verified native transport and private guest artifacts; there is no launcher entry or permission in the manifest.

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
