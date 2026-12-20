/* Ordinary finite graphical app for the KVR cooperative close test. */
#include "kw.h"

#ifndef CLOSE_APP_B
#define MARK 0x0013cae5u
#define LABEL "A"
#else
#define MARK 0x00e52a91u
#define LABEL "B"
#endif

enum { W = 96, H = 64 };
static unsigned frame[W * H];

int kmain(void) {
    if (kw_gfx_create(W, H) != 0) return 4;
    for (unsigned i = 0; i < W * H; ++i) frame[i] = MARK;
    if (kw_gfx_present(frame) != 0) return 5;
    kw_say("kvr-gui: " LABEL " ready\n");
    for (unsigned n = 0; n < 1800; ++n) {
        unsigned event[4];
        while (kw_gfx_event(event) > 0) {
            if (event[0] == 5) { /* KEV_CLOSE is a cooperative request. */
                kw_say("kvr-gui: " LABEL " cooperative close\n");
                return 0;
            }
        }
        kw_sleep(5);
    }
    kw_say("kvr-gui: " LABEL " close wait expired\n");
    return 6;
}
