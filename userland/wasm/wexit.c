#include "kw.h"

/* A normal application-level failure, not a VM trap. */
int kmain(void) {
    kw_say("wexit: completed, returning status 7\n");
    return 7;
}
