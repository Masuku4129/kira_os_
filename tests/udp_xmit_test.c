/* Exercise the native transport up to the driver boundary, without kernel IRQs. */
#define KIRA_HOST_TEST_NET_STACK
#include "../net.c"
#include <stdio.h>
#include <stdlib.h>

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "UDP TX line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static unsigned frames;
static unsigned fail_at;
static int fail_code;
static unsigned family;
static int nic_send(netdev_t* nd, const void* p, uint32_t len) {
    (void)nd;
    const uint8_t* frame = p;
    CHECK(len >= 42);
    CHECK(get16(frame + 12) == (family == 4 ? 0x0800 : 0x86dd));
    frames++;
    return frames == fail_at ? fail_code : 0;
}

uint64_t timer_get_ticks(void) { return 1; }
void sched_sleep_ticks(uint32_t ticks) { (void)ticks; CHECK(0 && "fixture must not block"); }

int main(void) {
    static netdev_t nic = {.send = nic_send};
    dev = &nic;
    my_ip = 0xc0000201;
    v6_on = 1;
    a6[0].a[0] = 0xfe; a6[0].a[1] = 0x80; a6[0].a[15] = 1;
    a6[0].state = A6_PREF; a6[0].ll = 1;
    static const uint8_t dst_v6[16] = {0xff, 0x02, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    const ipa_t dst[] = {ipa_v4(0xffffffff), ipa_v6(dst_v6)};
    uint8_t data[8 + 2000] = {0};
    us[0].lport = 1234;
    for (unsigned i = 0; i < 2; i++) {
        family = dst[i].fam;
        frames = fail_at = 0;
        CHECK(udp_xmit(0, &dst[i], 5678, data, 37) == 37);
        CHECK(udp_xmit(0, &dst[i], 5678, data, 0) == 0);
        fail_at = 3; fail_code = -3;
        CHECK(udp_xmit(0, &dst[i], 5678, data, 37) == -3);
        fail_at = 4; fail_code = 7; /* any nonzero enqueue status is not a payload length */
        CHECK(udp_xmit(0, &dst[i], 5678, data, 0) < 0);
        CHECK(frames == 4);
    }
    family = 4; frames = 0; fail_at = 2; fail_code = -1;
    CHECK(udp_xmit(0, &dst[0], 5678, data, 2000) < 0);
    CHECK(frames == 2);
    puts("UDP TX: IPv4/IPv6 success and driver failures, empty UDP, second fragment failure PASS");
    return 0;
}
