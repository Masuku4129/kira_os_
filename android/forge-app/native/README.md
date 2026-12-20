# Forge native exec adapter

This is **only** the direct executable adapter. It does not contain, build, or name a verified QEMU distribution or any QEMU dependencies. It cannot boot without a separately built and verified Android AArch64 Bionic `libkira_qemu.so` adjacent in the install's nativeLibraryDir. Both binaries must be packaged as executable app-installed native code, not copied into writable app storage. No Android execution, APK, or redistribution approval is claimed.

The unregistered library Activity supplies exact private `kira-arm64.img` and `kira-arm64.disk` in the canonical working directory, with 1024 MiB and two vCPUs. The packaging/bootstrap stage must supply an appropriately trusted `qemu-data` directory in that same private directory. The adapter checks fixed files/args and replaces its own PID with the known adjacent QEMU backend, preserves stdin/stdout/stderr, and uses an explicit local environment: no shell, user-supplied executable, network flags, or background child. The Java owner keeps the disk lease; the backend must not detach or leave a child behind.

Console settings match the tested dev.20 ARM64 console route: virt/GICv3/TCG, Cortex-A72, headless serial stdio, `kira.boot=console`, and non-legacy virtio-blk-pci. Commas in the raw disk path are doubled per [QEMU invocation documentation](https://www.qemu.org/docs/master/system/invocation.html). Actual Android loader/linker dependency resolution, effectiveness of the controlled data directory, device memory availability, serial startup and force-stop/relaunch remain release gates.

```sh
python3 android/forge-app/tests/forge_runner_test.py
bash android/forge-app/native/build_runner.sh "$ANDROID_HOME/ndk/27.2.12479018" /tmp/libkira_runner.so
```

The host test replaces the absent QEMU with a disposable child solely to verify exact argv, byte forwarding, exit and same-PID ownership. The build pins Linux NDK r27c and API 26, adds the recommended 16 KiB linker options, and requires every PT_LOAD to be aligned (at least 0x4000) and file/address congruent, in addition to checking AArch64, PIE and the Bionic interpreter. Neither test runs the Android emulator backend or produces an APK.
