#ifndef KERNEL_H
#define KERNEL_H

#include <stdint.h>

void kernel_main(unsigned long magic, unsigned long addr);
void kernel_panic(const char* reason) __attribute__((noreturn));

#if defined(__x86_64__) && !defined(KIRA_HOST_TEST)
/* Existing panic sink with the diagnostic PC supplied by the caller. */
void kernel_panic_at(const char* reason, uintptr_t caller_pc) __attribute__((noreturn));
#endif

#endif
