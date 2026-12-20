/* Forge native exec adapter only. The packaged QEMU backend is separate. */
#define _GNU_SOURCE
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int clean_path(const char *p) {
    if (*p != '/') return 0;
    for (; *p; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c < 32 || c == 127 || c == ':') return 0;
    }
    return 1;
}

static int join(char *out, size_t size, const char *dir, const char *leaf) {
    int n = snprintf(out, size, "%s/%s", dir, leaf);
    return n >= 0 && (size_t)n < size;
}

static int regular(const char *p, struct stat *st) {
    return lstat(p, st) == 0 && S_ISREG(st->st_mode) && st->st_size > 0;
}

static int drive_arg(char *out, size_t cap, const char *path) {
    static const char suffix[] = ",id=data,format=raw,if=none";
    size_t i = 5;
    if (cap < i + sizeof suffix) return 0;
    memcpy(out, "file=", i);
    for (; *path; ++path) {
        if (i + 2 + sizeof suffix > cap) return 0;
        if (*path == ',') out[i++] = ',';
        out[i++] = *path;
    }
    memcpy(out + i, suffix, sizeof suffix);
    return 1;
}

static int bad(const char *message, int code) {
    fprintf(stderr, "Forge runner: %s\n", message);
    return code;
}

int main(int argc, char **argv) {
    if (argc != 9 || strcmp(argv[1], "--kernel") || strcmp(argv[3], "--disk")
        || strcmp(argv[5], "--memory-mib") || strcmp(argv[6], "1024")
        || strcmp(argv[7], "--smp") || strcmp(argv[8], "2")) {
        return bad("expected fixed local ARM64 launch arguments", 64);
    }
    char work[PATH_MAX], kernel[PATH_MAX], disk[PATH_MAX], data[PATH_MAX];
    if (!getcwd(work, sizeof work) || !clean_path(work)
        || !join(kernel, sizeof kernel, work, "kira-arm64.img") || strcmp(argv[2], kernel)
        || !join(disk, sizeof disk, work, "kira-arm64.disk") || strcmp(argv[4], disk)
        || !join(data, sizeof data, work, "qemu-data")) {
        return bad("invalid private guest working paths", 64);
    }
    struct stat ks, ds, rs;
    if (!regular(kernel, &ks) || access(kernel, R_OK) || !regular(disk, &ds)
        || access(disk, R_OK | W_OK) || (ks.st_dev == ds.st_dev && ks.st_ino == ds.st_ino)
        || lstat(data, &rs) || !S_ISDIR(rs.st_mode)) {
        return bad("missing or unusable private kernel, disk, or data directory", 66);
    }

    char self[PATH_MAX], backend[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n <= 0 || (size_t)n == sizeof self - 1) return bad("cannot locate packaged runner", 69);
    self[n] = 0;
    if (!clean_path(self)) return bad("invalid packaged runner location", 69);
    char *slash = strrchr(self, '/');
    if (!slash || strcmp(slash + 1, "libkira_runner.so")) return bad("unexpected runner name", 69);
    *slash = 0;
    if (!join(backend, sizeof backend, self, "libkira_qemu.so") || !regular(backend, &rs)
        || access(backend, X_OK)) return bad("packaged QEMU backend unavailable", 69);

    char drive[2 * PATH_MAX + 64];
    if (!drive_arg(drive, sizeof drive, disk)) return bad("disk path too long", 64);
    char home[PATH_MAX + 8], tmp[PATH_MAX + 8], loader[PATH_MAX + 24];
    (void)snprintf(home, sizeof home, "HOME=%s", work);
    (void)snprintf(tmp, sizeof tmp, "TMPDIR=%s", work);
    (void)snprintf(loader, sizeof loader, "LD_LIBRARY_PATH=%s", self);
    char *const env[] = {"LANG=C", home, tmp, loader, NULL};
    char *const args[] = {
        backend, "-machine", "virt,gic-version=3,accel=tcg", "-cpu", "cortex-a72",
        "-kernel", kernel, "-append", "kira.boot=console", "-L", data, "-m", "1024", "-smp", "2",
        "-display", "none", "-monitor", "none", "-serial", "stdio", "-nic", "none",
        "-drive", drive, "-device", "virtio-blk-pci,drive=data,disable-legacy=on", NULL
    };
    execve(backend, args, env); /* replace this PID; preserve serial stdio ownership */
    fprintf(stderr, "Forge runner: packaged QEMU exec failed: %s\n", strerror(errno));
    return 69;
}
