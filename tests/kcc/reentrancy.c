#define _POSIX_C_SOURCE 200809L
#include "kcc.h"
#include <errno.h>
#include <pthread.h>
#include <semaphore.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { ARENA_SIZE = 4 << 20 };
typedef union { uint64_t align; unsigned char bytes[ARENA_SIZE]; } Arena;
static Arena outer_arena, other_arena, retry_arena;
static const char good_src[] = "int main(void) { return 7; }\n";
static const char bad_src[] = "int = ;\n";
typedef struct { sem_t entered, release; KResult result; int rc; } Worker;

static int wait_bounded(sem_t *sem) {
    struct timespec deadline;
    if (clock_gettime(CLOCK_REALTIME, &deadline) != 0) return -1;
    deadline.tv_sec += 5;
    int rc;
    do { rc = sem_timedwait(sem, &deadline); } while (rc != 0 && errno == EINTR);
    return rc;
}

static const char *read_plain(void *data, const char *path, size_t *len) {
    (void)path;
    const char *src = data ? bad_src : good_src;
    *len = strlen(src);
    return src;
}

static const char *read_probe(void *data, const char *path, size_t *len) {
    int *calls = data;
    ++*calls;
    return read_plain(NULL, path, len);
}

static const char *read_blocked(void *data, const char *path, size_t *len) {
    Worker *w = data;
    if (sem_post(&w->entered) != 0 || wait_bounded(&w->release) != 0) return NULL;
    return read_plain(NULL, path, len);
}

static void *compile_outer(void *data) {
    Worker *w = data;
    KCfg cfg = {read_blocked, w, NULL, 0, NULL, 0, "x86_64", NULL};
    KOptions options = {0};
    options.obj = 1;
    w->rc = kcc_compile_opts(&cfg, &options, outer_arena.bytes, ARENA_SIZE, "outer.c", 2, &w->result);
    return NULL;
}

static int elf_type(const KResult *r, unsigned type) {
    return r->elf && r->elflen >= 64 && memcmp(r->elf, "\177ELF\2\1", 6) == 0 &&
           r->elf[16] == type && r->elf[17] == 0;
}

int main(void) {
    alarm(20);
    Worker w = {0};
    pthread_t thread;
    if (sem_init(&w.entered, 0, 0) != 0) return 2;
    if (sem_init(&w.release, 0, 0) != 0) {
        sem_destroy(&w.entered);
        return 2;
    }
    if (pthread_create(&thread, NULL, compile_outer, &w) != 0) {
        sem_destroy(&w.release);
        sem_destroy(&w.entered);
        return 2;
    }
    int probe_calls = 0;
    KCfg cfg = {read_probe, &probe_calls, NULL, 0, NULL, 0, "x86_64", NULL};
    KOptions defaults = {0};
    KResult other = {.err = good_src, .warn = good_src, .ir = good_src, .elf = other_arena.bytes, .elflen = 1};
    other_arena.bytes[0] = 0xA5;
    int overlap_ok = 0;
    if (wait_bounded(&w.entered) == 0) {
        int rc = kcc_compile_opts(&cfg, &defaults, other_arena.bytes, ARENA_SIZE, "other.c", 2, &other);
        overlap_ok = rc == KCC_BUSY && other.err && strstr(other.err, "active compilation") &&
                     !probe_calls && !other.ir && !other.warn && !other.elf && !other.elflen &&
                     other_arena.bytes[0] == 0xA5;
        if (!overlap_ok) fprintf(stderr, "concurrent call did not return a clean BUSY result: rc=%d\n", rc);
    } else {
        fputs("timed out waiting for the active compile to enter its reader\n", stderr);
    }
    if (sem_post(&w.release) != 0 || pthread_join(thread, NULL) != 0) return 2;
    sem_destroy(&w.release);
    sem_destroy(&w.entered);
    if (!overlap_ok) return 1;
    if (w.rc != KCC_OK || !elf_type(&w.result, 1)) {
        fputs("active compilation did not preserve its object-mode options\n", stderr);
        return 1;
    }

    int bad = 1;
    cfg.read = read_plain;
    cfg.ud = &bad;
    if (kcc_compile_opts(&cfg, NULL, other_arena.bytes, ARENA_SIZE, "bad.c", 0, &other) != KCC_ERROR ||
        !other.err || !strstr(other.err, "bad.c")) {
        fputs("expected compile error after the active compilation released its guard\n", stderr);
        return 1;
    }
    cfg.ud = NULL;
    KResult retry;
    if (kcc_compile(&cfg, retry_arena.bytes, ARENA_SIZE, "retry.c", 2, &retry) != KCC_OK || !elf_type(&retry, 2)) {
        fputs("valid retry after the compile error did not produce ET_EXEC\n", stderr);
        return 1;
    }
    alarm(0);
    puts("KCC compile guard: concurrent BUSY, options preserved, success/error release: PASS");
    return 0;
}
