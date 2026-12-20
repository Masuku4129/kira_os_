# Forge inside KIRA OS: local preflight and staging

Master plan C2/K/N. This is a separate native guest app at `/bin/forge`, not an Android application, privileged installer, or deployment service.

1. Run `run forge` once for instructions (the built-in launcher creates its private data directory).
2. Copy one local native ELF64 candidate to `/data/forge/candidate.elf` using the operator's normal KIRA `cp` command.
3. Run `run forge inspect SHA256` with the exact lowercase SHA-256 from a source the operator already trusts. It compares all bytes and inspects basic native ELF header fields without staging or running anything.
4. To explicitly approve private staging, run `run forge stage SHA256`. Forge first checks the same pin and header, then writes and reads back `/data/forge/staged.elf`. A mismatched pin is rejected before that write.

The SHA pin is not a publisher signature, and matching header fields are not proof the ELF is fully loadable or safe. The only existing capability used is `CAP_FS` scoped to its private directory. Forge does not publish an active app, execute staged bytes, change other apps or the kernel, or expose a background/network endpoint. It has no guest install or active-app rollback yet: those require a separate app trust policy, immutable generation promotion and real unprivileged smoke-exit acknowledgement. The offline #264 tool is unrelated to the guest launch authority.

QEMU test `ci/forge_guest_vm.py` runs the built-in Forge on disposable x86-64/ARM64 disks. It checks read-only inspection, explicit stage, rejection of an incorrect operator pin, PID-matched exits and cleanup, and post-run byte equality without launching the candidate. Host compile and QEMU are distinct from phone/APK evidence.
