#include "kw.h"

#ifndef WGROW_LIMIT
#error WGROW_LIMIT must match the effective memory limit in pages
#endif

/* A normal app keeps data while growing its own linear memory. */
static volatile unsigned char saved;

static int fail(const char* message) {
    kw_say(message);
    return 1;
}

int kmain(void) {
    const unsigned long size = 65536;
    const unsigned long initial = __builtin_wasm_memory_size(0);
    if (initial != 4 || __builtin_wasm_memory_grow(0, 0) != initial)
        return fail("wgrow: initial size mismatch\n");

    saved = 0x55;
    if (__builtin_wasm_memory_grow(0, WGROW_LIMIT - initial) != initial ||
        __builtin_wasm_memory_size(0) != WGROW_LIMIT || saved != 0x55)
        return fail("wgrow: successful growth mismatch\n");

    volatile unsigned char* first = (volatile unsigned char*)(initial * size);
    volatile unsigned char* last = (volatile unsigned char*)(WGROW_LIMIT * size - 1);
    if (*first || *last)
        return fail("wgrow: new memory is not initially zero\n");
    *first = 0x2a;
    *last = 0x6d;

    if (__builtin_wasm_memory_grow(0, 1) != (unsigned long)-1 ||
        __builtin_wasm_memory_grow(0, 0) != WGROW_LIMIT ||
        __builtin_wasm_memory_size(0) != WGROW_LIMIT ||
        saved != 0x55 || *first != 0x2a || *last != 0x6d)
        return fail("wgrow: refused growth did not preserve state\n");

    kw_say("wgrow: successful growth, exact limit refusal and preserved data\n");
    return 0;
}
