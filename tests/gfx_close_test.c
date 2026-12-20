/* Exercise the production queue and slot lifecycle with an ordinary host display model. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../gfxsrv.c"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
static int wm_live[4], wm_focus = -1;
static int fail_copy;
static unsigned alloc_pages, free_pages;

const fb_info_t* fb_get_info(void) { return NULL; }
uint64_t pmm_alloc_contiguous(uint32_t pages) {
    void* p = calloc(pages, 4096);
    CHECK(p);
    alloc_pages += pages;
    return (uint64_t)(uintptr_t)p;
}
int pmm_free_contiguous(uint64_t pa, uint32_t pages) {
    free((void*)(uintptr_t)pa);
    free_pages += pages;
    return 0;
}
int vmm_map_page(uint64_t va, uint64_t pa, uint64_t flags) {
    (void)va; (void)pa; (void)flags;
    return 0;
}
int vmm_unmap_page(uint64_t va) { (void)va; return 0; }
void gfx_copy64(void* dst, const void* src, uint64_t words) { memcpy(dst, src, (size_t)words * 8); }
void uart_print(const char* s) { (void)s; }
int wm_create_user(const char* title, int x, int y, int w, int h, uint32_t* mem) {
    (void)title; (void)x; (void)y; (void)w; (void)h; (void)mem;
    for (unsigned i = 0; i < sizeof wm_live / sizeof wm_live[0]; i++) {
        if (!wm_live[i]) { wm_live[i] = 1; return (int)i; }
    }
    return -1;
}
void wm_destroy(int id) {
    CHECK(id >= 0 && id < (int)(sizeof wm_live / sizeof wm_live[0]) && wm_live[id]);
    wm_live[id] = 0;
    if (wm_focus == id) wm_focus = -1;
}
const char* dock_title(const char* name) { (void)name; return NULL; }
void wm_set_title(int id, const char* title) { (void)id; (void)title; }
void wm_set_frame_seq(int id, const volatile uint32_t* seq) { (void)id; (void)seq; }
void wm_raise(int id) { wm_focus = id; }
int wm_visible(int id) { return wm_live[id]; }
void wm_invalidate(int id) { (void)id; }
int wm_top(void) { return wm_focus; }
int input_pop(input_event_t* ev) { (void)ev; return 0; }
int user_range(uint64_t va, uint64_t len, int write) {
    return va && len == sizeof(gfx_event_t) && write;
}
int copy_to_user(uint64_t dst, const void* src, uint64_t len) {
    if (fail_copy) { fail_copy = 0; return -1; }
    memcpy((void*)(uintptr_t)dst, src, (size_t)len);
    return 0;
}

static app_t* open_window(uint32_t pid) {
    CHECK(gfx_sys_create(pid, "wasm", 96, 64) >= 0);
    gfx_server_run();
    app_t* a = find_pid(pid);
    CHECK(a && a->win >= 0);
    return a;
}
static int read_event(uint32_t pid, gfx_event_t* e) {
    return (int)gfx_sys_event(pid, (uint64_t)(uintptr_t)e);
}
static void expect_event(uint32_t pid, uint32_t kind, uint32_t value) {
    gfx_event_t e = {0};
    int result = read_event(pid, &e);
    if (result != 1 || e.type != kind || e.a != value)
        fprintf(stderr, "pid=%u expected event %u/%u, got result=%d event %u/%u\n",
                pid, kind, value, result, e.type, e.a);
    CHECK(result == 1 && e.type == kind && e.a == value);
    if (kind == GEV_CLOSE) CHECK(e.b == 0 && e.c == 0);
}

int main(void) {
    const uint32_t a_pid = 31, peer_pid = 32, fresh_pid = 33;
    app_t* a = open_window(a_pid);
    const int win = a->win;
    const int peer = open_window(peer_pid)->win;
    CHECK(win != peer);

    /* A normal empty queue late in its 32-bit sequence lifetime. All subsequent
       producers, consumers and lifecycle transitions go through gfxsrv. */
    uint64_t f = spin_lock_irqsave(&a->q_lock);
    CHECK(a->qh == a->qt);
    a->qh = a->qt = UINT32_MAX - 7;
    spin_unlock_irqrestore(&a->q_lock, f);
    for (unsigned i = 0; i < EVQ; i++) gfx_on_input(win, 3, (int)i, 5, 0);
    gfx_on_input(win, 3, 800, 5, 0);   /* ordinary event dropped at capacity */
    gfx_on_close(win);                 /* this one must not be dropped */
    gfx_on_close(win);
    gfx_on_input(peer, 1, 77, 5, 1);

    expect_event(a_pid, GEV_MOUSE_MOVE, 0);
    gfx_on_input(win, 3, 900, 5, 0);   /* accepted behind original close */
    gfx_on_close(win);                 /* cannot move the fence past event 900 */
    for (unsigned i = 1; i < EVQ; i++) expect_event(a_pid, GEV_MOUSE_MOVE, i);
    gfx_event_t e = { .type = 99 };
    fail_copy = 1;
    CHECK(read_event(a_pid, &e) == -1 && e.type == 99);
    expect_event(a_pid, GEV_CLOSE, 0);
    expect_event(a_pid, GEV_MOUSE_MOVE, 900);
    CHECK(read_event(a_pid, &e) == 0);  /* duplicates were coalesced */
    expect_event(peer_pid, GEV_MOUSE_BUTTON, 77);
    CHECK(read_event(peer_pid, &e) == 0);

    gfx_on_close(win);                 /* later click is a new request */
    expect_event(a_pid, GEV_CLOSE, 0);
    gfx_on_close(win);                 /* app exits ordinarily before polling again */
    gfx_proc_gone(a_pid);
    gfx_server_run();
    CHECK(read_event(a_pid, &e) == -1);
    app_t* fresh = open_window(fresh_pid);
    CHECK(fresh == a && fresh->win == win);
    CHECK(read_event(fresh_pid, &e) == 0 && read_event(peer_pid, &e) == 0);
    gfx_on_close(fresh->win);
    expect_event(fresh_pid, GEV_CLOSE, 0);
    gfx_proc_gone(fresh_pid);
    gfx_proc_gone(peer_pid);
    gfx_server_run();
    CHECK(alloc_pages > 0 && alloc_pages == free_pages);
    puts("gfx close: full FIFO, coalescing, copy retry, wrap and fresh window PASS");
    return 0;
}
