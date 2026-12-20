/* Dozor 1.1.0-source: self-contained, unprivileged KIRA diagnostics. */
#define KIRA_ENTRY_USE_UMAIN_STATUS
#include "kira.h"
KIRA_ENTRY()

enum { PAGES = 64, PAGE_BYTES = 4096, WORDS = PAGES * PAGE_BYTES / sizeof(u32),
       SAMPLES = 20, SLEEP_TICKS = 2 };

static u32 pattern(u32 i, u32 invert)
{
    return (i * 0x9e3779b9u + 0x13579bdfu) ^ invert;
}

static int verify_memory(volatile u32 *words)
{
    for (unsigned pass = 0; pass < 2; ++pass) {
        u32 invert = pass ? (u32)-1 : 0;
        for (u32 i = 0; i < WORDS; ++i) words[i] = pattern(i, invert);
        for (u32 i = 0; i < WORDS; ++i) if (words[i] != pattern(i, invert)) return 0;
    }
    return 1;
}

static char *append(char *line, const char *src)
{
    while (*src) *line++ = *src++;
    return line;
}

static char *append_u64(char *line, u64 n)
{
    char reversed[20];
    unsigned used = 0;
    do {
        reversed[used++] = (char)('0' + n % 10);
        n /= 10;
    } while (n);
    while (used) *line++ = reversed[--used];
    return line;
}

int umain(void)
{
    volatile u32 *words = k_heap_grow(PAGES);
    if (!words) { k_puts("dozor: memory allocation failed\n"); return 1; }
    if (!verify_memory(words)) { k_puts("dozor: memory verification failed\n"); return 2; }

    u64 sorted[SAMPLES];
    u64 previous = k_ticks();
    for (unsigned i = 0; i < SAMPLES; ++i) {
        u64 start = k_ticks();
        k_sleep(SLEEP_TICKS);
        u64 end = k_ticks();
        if (start < previous || end <= start) {
            k_puts("dozor: monotonic sleep sample invalid\n");
            return 3;
        }
        previous = end;
        u64 sample = end - start;
        unsigned j = i;
        while (j && sorted[j - 1] > sample) { sorted[j] = sorted[j - 1]; --j; }
        sorted[j] = sample;
    }

    /* Nearest-rank percentiles. The ABI exposes only 10ms resolution. */
    char line[192];
    char *end = append(line, "dozor 1.1.0-source: memory=262144 bytes verified samples=20 sleep_ticks=2 p50_ticks=");
    end = append_u64(end, sorted[(SAMPLES * 50 + 99) / 100 - 1]);
    end = append(end, " p95_ticks=");
    end = append_u64(end, sorted[(SAMPLES * 95 + 99) / 100 - 1]);
    end = append(end, " tick_ms=10\n");
    k_write(line, (u64)(end - line));
    /* SYS_EXIT reclaims the private address space; SYS_HEAP has no shrink op. */
    return 0;
}
