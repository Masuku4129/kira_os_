/* Ordinary finite workload for the opt-in KVR execution budget. */
#include "kw.h"

int kmain(void) {
    kw_say("kvr-deadline: begin\n");
    kw_sleep(250); /* 2.5 s of guest waiting, not an infinite workload. */
    kw_say("kvr-deadline: done\n");
    return 0;
}
