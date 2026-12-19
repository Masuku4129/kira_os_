#include <stdio.h>
#include "watchdog.h"

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "watchdog timing: %s\n", #x); return 1; } } while (0)

int main(void) {
    const uint64_t timeout = 2500;
    /* Normal resumed service: it fed while the other CPU was counting the pause. */
    CHECK(watchdog_pause_credit(950, 1000, 300) == 1000);
    CHECK(watchdog_pause_credit(1050, 1000, 300) == 1050);
    CHECK(watchdog_pause_credit(500, 1000, 300) == 800);
    CHECK(watchdog_pause_credit(UINT64_MAX - 20, UINT64_MAX - 10, 300) == UINT64_MAX - 10);
    CHECK(!watchdog_deadline_past(1000, 1050, timeout));
    CHECK(!watchdog_deadline_past(3500, 1000, timeout));
    CHECK(watchdog_deadline_past(3501, 1000, timeout));
    puts("watchdog: pause and concurrent feed preserve true timeout (PASS)");
    return 0;
}
