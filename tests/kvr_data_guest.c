/* Ordinary read-only input through one operator-selected KVR snapshot. */
#include "kw.h"

KW_IMPORT("data_size") int data_size(void);
KW_IMPORT("data_read") int data_read(char* buf, unsigned len, unsigned off);
KW_IMPORT("data_close") int data_close(void);

static int matches(const char* x, const char* y, unsigned n) {
    for (unsigned i = 0; i < n; ++i) if (x[i] != y[i]) return 0;
    return 1;
}

int kmain(void) {
    char input[12] = {0};
    const int size = data_size();
    if (size == -100) {
        kw_say("kvr-data: no input selected\n");
        return 0;
    }
    if (size != 6 || data_read(input, 3, 0) != 3 ||
        data_read(input + 3, sizeof input - 3, 3) != 3 ||
        data_read(input, 1, 6) != 0) return 4;
    if (matches(input, "apples", 6)) {
        kw_say("kvr-data: A bytes=apples\n");
        kw_sleep(200);
        if (data_close() != 0 || data_size() != -100 ||
            data_read(input, 1, 0) != -100 || data_close() != -100) return 5;
        kw_say("kvr-data: A closed\n");
        return 0;
    }
    if (matches(input, "plums!", 6)) {
        kw_say("kvr-data: B bytes=plums!\n");
        kw_sleep(450);
        if (data_size() != 6 || data_read(input, sizeof input, 0) != 6 ||
            !matches(input, "plums!", 6)) return 6;
        kw_say("kvr-data: B still readable, exiting without close\n");
        return 0; /* Kernel must reclaim this still-open instance snapshot. */
    }
    return 7;
}
