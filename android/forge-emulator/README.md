# Forge emulator dependency experiment

This gate compiles official Termux QEMU from source for an Android AArch64 host, using its headless system recipe. It is not Forge, an APK, an Android app-context test, or a release. It does not consume any prior Forge runtime/APK.

Immutable inputs: Termux packages `153db634a66f44029fd9b41836619de04417af78`, QEMU 11.1.4 archive and SHA-256, and official Termux builder linux/amd64 OCI manifest. The build downloads signed Termux package dependencies from the normal moving repository (`-i`), so the entire dependency closure is not bit-reproducible or source-rebuilt. CI records recipe/patch digests, emitted package metadata, and the ELF interpreter, dependencies, dynamic search paths and segment alignment. Only evidence is uploaded. QEMU license text and top-level source provenance accompany the audit; bundling QEMU or its libraries later requires complete corresponding source/patch/build and applicable license notices.

Before integration in Forge: remove Termux app/prefix dependencies, reproduce and license the entire bundled native dependency closure, select portable firmware paths, validate 16 KiB compatibility on runner and libraries, and boot the exact guest in a real Android application UID. A working Termux build does not prove any of those.
