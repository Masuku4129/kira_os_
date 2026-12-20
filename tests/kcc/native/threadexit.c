/* C2: native KIRA ABI, one initial thread, no capabilities. */
#include <kira.h>

int main(void) {
    char line[48] = "native-thread-exit: pid=";
    char digits[20];
    u64 pid = k_getpid();
    int n = 0;
    int pos = 24;
    do {
        digits[n++] = (char)('0' + pid % 10);
        pid /= 10;
    } while (pid);
    while (n > 0) line[pos++] = digits[--n];
    line[pos++] = '\n';
    k_write(line, (u64)pos);
    k_thread_exit(7);
}
