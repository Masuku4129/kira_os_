#ifndef WATCHDOG_H
#define WATCHDOG_H

#include <stdint.h>

void watchdog_init(void);
void watchdog_feed(void);
void watchdog_check(void);
void watchdog_trigger_panic(const char* reason);

/* Pause credit can shift the effective heartbeat forward, but not beyond
   the sample that detected the pause. A newer heartbeat is never changed. */
static inline uint64_t watchdog_pause_credit(uint64_t last, uint64_t now, uint64_t paused) {
    if (last >= now) return last;
    uint64_t available = now - last;
    return last + (paused < available ? paused : available);
}

static inline int watchdog_deadline_past(uint64_t now, uint64_t last, uint64_t timeout) {
    return now > last && now - last > timeout;
}

#endif
