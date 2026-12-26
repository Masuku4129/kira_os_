/* Ordinary KVR acceptance module, installed only on a private CI disk. */
#include "kw.h"

static volatile unsigned long long scratch;

static void put_hex(char *out, unsigned long long n)
{
    static const char digits[] = "0123456789abcdef";
    for (int i = 15; i >= 0; --i) {
        out[i] = digits[n & 15u];
        n >>= 4;
    }
}

int kmain(void)
{
    const unsigned long long seed = (unsigned long long)kw_ticks();
    char begin[] = "kvr: begin=0000000000000000\n";


    scratch = seed ^ 0xD1B54A32D192ED03ull;
    put_hex(begin + 11, seed);
    kw_write(begin, sizeof begin - 1);
#if defined(KVR_CANCEL_WAIT)
    for (;;) kw_sleep(1000);
#elif defined(KVR_SELF_EXIT)
    char intent[] = "kvr: self-exit=0000000000000000 code=7\n";
    kw_sleep(300);
    put_hex(intent + 15, seed);
    kw_write(intent, sizeof intent - 1);
    kw_exit(7);
    return 125; /* CI treats any return from the exit import as failure. */
#else
    char done[] = "kvr: done=0000000000000000 state=0000000000000000\n";
    kw_sleep(1000);
    scratch += 0x9E3779B97F4A7C15ull;
    put_hex(done + 10, seed);
    put_hex(done + 33, scratch);
    kw_write(done, sizeof done - 1);
    return 0;
#endif
}
