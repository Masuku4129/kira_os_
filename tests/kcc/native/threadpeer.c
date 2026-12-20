/* C2: native thread exit does not exit an otherwise live process. */
#include "kira.h"
KIRA_ENTRY()

static volatile u32 value;

static void worker(u64 input) {
    k_puts("native-peer: worker ready\n");
    k_sleep(200);
    __atomic_store_n(&value, (u32)input + 2, __ATOMIC_RELEASE);
    k_puts("native-peer: worker exits 11\n");
    k_thread_exit(11);
}

int umain(void) {
    u8 *stack = (u8 *)k_heap_grow(4);
    if (!stack || k_thread_create(worker, stack, 16384, 40) <= 0) return 1;
    k_sleep(800);
    if (__atomic_load_n(&value, __ATOMIC_ACQUIRE) != 42) return 2;
    k_puts("native-peer: main reads 42 and exits 7\n");
    k_thread_exit(7);
}
