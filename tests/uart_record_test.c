/* Host model: COM1 remains absent; count critical sections while observing all
 * three destinations of the actual x86 writer. Never execute hardware I/O. */
#include <stdio.h>
#include <string.h>
#include "../uart.c"

percpu_t percpu_table[PERCPU_MAX_CPUS];
unsigned host_cpu;
static char log_bytes[2048], early_bytes[2048];
static unsigned log_count, early_count;
void klog_putc(char c) { log_bytes[log_count++] = c; }
void earlycon_putc(char c) { early_bytes[early_count++] = c; }
int smp_halting(void) { return 0; }

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "UART record: FAIL at %d: %s\n", __LINE__, #c); return 1; } } while (0)

int main(void) {
    char record[321];
    const unsigned sizes[] = {191, 192, 193, 320};
    percpu_table[1].cpu_id = 1;
    for (unsigned i = 0; i < sizeof sizes / sizeof sizes[0]; i++) {
        unsigned n = sizes[i];
        memset(record, 'a' + (int)i, n - 1);
        record[n - 1] = '\n';
        record[n] = 0;
        unsigned start = log_count, ticket = uart_lock.next;
        CHECK(uart_print_record(record, n) == 0);
        CHECK(uart_lock.next == ticket + 1);
        CHECK(log_count == start + n && early_count == log_count && tx_head == log_count);
        CHECK(memcmp(log_bytes + start, record, n) == 0);
        CHECK(memcmp(early_bytes + start, record, n) == 0);
        CHECK(memcmp(tx_ring + start, record, n) == 0);
    }
    unsigned start = log_count, ticket = uart_lock.next;
    uart_print("prior");
    CHECK(log_count == start);
    host_cpu = 1;
    uart_print("other CPU\n");
    CHECK(log_count == start + 10);
    host_cpu = 0;
    CHECK(uart_print_record("driver\n", 7) == 0);
    CHECK(uart_lock.next == ticket + 3);
    CHECK(log_count == start + 22);
    CHECK(memcmp(log_bytes + start, "other CPU\npriordriver\n", 22) == 0);
    CHECK(memcmp(log_bytes, early_bytes, log_count) == 0);
    CHECK(memcmp(log_bytes, tx_ring, log_count) == 0);
    CHECK(uart_print_record(NULL, 1) < 0);
    CHECK(uart_print_record(record, 0) < 0);
    CHECK(uart_print_record(record, 321) < 0);
    CHECK(uart_print_record("missing LF", 10) < 0);
    CHECK(log_count == start + 22);
    puts("UART records: bounded, ordered and emitted under a single lock (all sinks)");
    return 0;
}
