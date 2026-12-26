/* Host-only ordinary ELF ownership check. Link elf.c, caps.c, scale.c and percpu.c with
   -DKIRA_HOST_TEST -ffunction-sections -fdata-sections -Wl,--gc-sections. */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* This CPU model never enters a guest or changes hardware interrupt state. */
static inline void cpu_irq_off(void) {}
static inline void cpu_irq_on(void) {}
#include "../proc.c"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)
enum { NONE, NO_ROOT, MAP_REFUSAL, NO_STACK, NO_THREAD };
static int refusal, last_code, notify_calls, wake_calls;
static uint32_t wake_pid;
static void *snapshot_bytes, *admitted_stack;
static unsigned snapshot_frees, stack_allocs, stack_frees, alloc_pages, free_pages, destroy_calls;
static unsigned root_live, mapped;
static uint64_t test_pages[32];
static thread_t worker;
static jmp_buf escaped;

void* kmalloc(size_t n) { return malloc(n); }
void kfree(void* p) {
    if (p && p == snapshot_bytes) { snapshot_frees++; snapshot_bytes = NULL; }
    free(p);
}
void kernel_panic(const char* x) { fprintf(stderr, "panic: %s\n", x); abort(); }
void uart_print(const char* x) { (void)x; }
void uart_print_dec(uint64_t x) { (void)x; }
uint32_t pmm_get_total_memory_kb(void) { return 65536; }
uint64_t pmm_alloc_page(void) {
    void* page = calloc(1, 4096);
    CHECK(page);
    alloc_pages++;
    return (uint64_t)(uintptr_t)page;
}
int pmm_free_page(uint64_t page) { free((void*)(uintptr_t)page); free_pages++; return 0; }
uint64_t vmm_kernel_root(void) { return 1; }
uint64_t vmm_space_create(void) {
    CHECK(!root_live && !mapped);
    if (refusal == NO_ROOT) return 0;
    root_live = 1;
    return 2;
}
int vmm_space_map(uint64_t root, uint64_t va, uint64_t page, uint64_t flags) {
    (void)va; (void)flags;
    CHECK(root == 2 && root_live && mapped < 32);
    if (refusal == MAP_REFUSAL && mapped == 2) return -1;
    test_pages[mapped++] = page;
    return 0;
}
unsigned vmm_space_destroy(uint64_t root) {
    CHECK(root == 2 && root_live);
    const unsigned pages = mapped;
    while (mapped) pmm_free_page(test_pages[--mapped]);
    root_live = 0;
    destroy_calls++;
    return pages;
}
void vmm_switch(uint64_t root) { CHECK(root == vmm_kernel_root() && !worker.proc); }
void enter_user(uint64_t ip, uint64_t sp) { (void)ip; (void)sp; abort(); }

int sched_prepare_first_stack(sched_first_stack_t* prepared) {
    CHECK(prepared && !prepared->stack);
    if (refusal == NO_STACK) return 0;
    prepared->stack = malloc(16);
    CHECK(prepared->stack);
    stack_allocs++;
    return 1;
}
int sched_discard_first_stack(sched_first_stack_t* prepared) {
    if (!prepared->stack) return 0;
    free(prepared->stack);
    prepared->stack = NULL;
    stack_frees++;
    return 1;
}
sched_first_result_t sched_commit_first(sched_first_stack_t* prepared, const char* name, void (*entry)(void*),
                                        uint64_t root, void* owner, uint32_t pid) {
    sched_first_result_t result = { .remote_cpu = UINT32_MAX };
    CHECK(prepared->stack && !admitted_stack && !worker.proc);
    CHECK(!strcmp(name, "wasm") && entry && root == 2 && owner && pid);
    if (refusal == NO_THREAD) return result;
    admitted_stack = prepared->stack;
    prepared->stack = NULL;
    worker.proc = owner;
    worker.pid = pid;
    worker.cr3 = root;
    result.admitted = 1;
    return result;
}
void sched_notify_first(sched_first_result_t result) { CHECK(result.admitted); notify_calls++; }
const thread_t* sched_current(void) { return &worker; }
void sched_detach_space(void) { CHECK(worker.proc); worker.proc = NULL; worker.cr3 = 0; }
void sched_exit(void) { longjmp(escaped, 1); }
void sched_wake_proc_pid(void* owner, uint32_t pid) {
    CHECK(owner == worker.proc && pid == worker.pid);
    wake_calls++;
    wake_pid = pid;
}
/* The linked image/user runtime and device services are outside the host model. */
void gfx_proc_gone(uint32_t pid) { CHECK(pid == worker.pid); }
void net_proc_gone(uint32_t pid) { CHECK(pid == worker.pid); }
void audio_proc_gone(uint32_t pid) { CHECK(pid == worker.pid); }
void syscall_proc_gone(uint32_t pid) { CHECK(pid == worker.pid); }
void kdrv_proc_gone(uint32_t slot, uint32_t pid) { (void)slot; (void)pid; abort(); }
uint32_t htab_cap(const htab_t* t) { (void)t; return 0; }
kobj_t* htab_take(htab_t* t, int h) { (void)t; (void)h; abort(); }
void htab_free(htab_t* t) { (void)t; }
void kobj_release(kobj_t* o) { (void)o; abort(); }
void life_note(const char* kind, const char* name, int code) {
    CHECK((!strcmp(kind, "exit") || !strcmp(kind, "killed")) && !strcmp(name, "wasm"));
    last_code = code;
}

static void w64(uint8_t* p, uint64_t n) {
    for (unsigned i = 0; i < 8; i++) p[i] = (uint8_t)(n >> (8 * i));
}
static int launch(void) {
    /* Valid ordinary x86-64 ET_EXEC with one read-only executable load page.
       Only the normal loader parses/copies it; the host never enters it. */
    uint8_t image[121] = {0x7f, 'E', 'L', 'F', 2, 1, 1};
    image[16] = 2;
    image[18] = 62;
    image[54] = 56;
    image[56] = 1;
    w64(image + 24, USER_CODE_VA + 120);
    w64(image + 32, 64);
    image[64] = 1;
    image[68] = 5;
    w64(image + 80, USER_CODE_VA);
    w64(image + 96, sizeof image);
    w64(image + 104, sizeof image);
    image[120] = 0xc3;
    CHECK(!snapshot_bytes);
    snapshot_bytes = malloc(5);
    CHECK(snapshot_bytes);
    memcpy(snapshot_bytes, "data", 5);
    kvr_data_snapshot_t snapshot = { .bytes = snapshot_bytes, .size = 5 };
    int pid = proc_spawn_wasm_data(image, sizeof image, "/wasm/normal.wasm", &snapshot);
    CHECK(!snapshot.bytes && !snapshot.size);
    return pid;
}

static void disposed(unsigned expected_pages, unsigned expected_root, unsigned expected_stack) {
    proc_stat_t status;
    CHECK(!root_live && !mapped && !worker.proc && !snapshot_bytes);
    CHECK(!proc_stats(&status, 1) && !proc_alive_count());
    CHECK(alloc_pages == expected_pages && free_pages == expected_pages && destroy_calls == expected_root);
    CHECK(stack_allocs == expected_stack && stack_frees == expected_stack && snapshot_frees == 1);
}
static void reset(int mode) {
    refusal = mode;
    alloc_pages = free_pages = destroy_calls = stack_allocs = stack_frees = snapshot_frees = 0;
    notify_calls = wake_calls = 0;
    wake_pid = 0;
    last_code = -100;
}

int main(void) {
    proc_init(1, 65536);
    reset(NO_ROOT); CHECK(launch() == -1); disposed(0, 0, 0);
    reset(MAP_REFUSAL); CHECK(launch() == -1); disposed(3, 1, 0);
    reset(NO_STACK); CHECK(launch() == -1); disposed(18, 1, 0);
    reset(NO_THREAD); CHECK(launch() == -1); disposed(18, 1, 1);

    reset(NONE);
    int pid = launch();
    proc_stat_t status;
    CHECK(pid > 0 && notify_calls == 1 && stack_allocs == 1 && !stack_frees && !snapshot_frees);
    CHECK(proc_stats(&status, 1) == 1 && status.pid == (uint32_t)pid && status.threads == 1
        && !status.dying && !strcmp(status.name, "wasm"));
    if (!setjmp(escaped)) proc_thread_exit(7);
    CHECK(last_code == 7 && admitted_stack && !stack_frees);
    free(admitted_stack); admitted_stack = NULL; stack_frees++;  /* scheduler's reap, not proc teardown */
    disposed(18, 1, 1);

    reset(NONE);
    int next_pid = launch();
    CHECK(next_pid > pid && notify_calls == 1 && proc_kill((uint32_t)pid) == -1);
    CHECK(proc_kill((uint32_t)next_pid) == 0 && wake_calls == 1 && wake_pid == (uint32_t)next_pid);
    if (!setjmp(escaped)) proc_exit(9);
    CHECK(last_code == -1 && admitted_stack && !stack_frees);
    free(admitted_stack); admitted_stack = NULL; stack_frees++;
    disposed(18, 1, 1);
    reset(NONE);
    int cancel_pid = launch();
    CHECK(cancel_pid > next_pid && proc_cancel_wasm((uint32_t)next_pid) == -1);
    proc_t* cancel_target = worker.proc;
    cancel_target->name[0] = 'n';
    CHECK(proc_cancel_wasm((uint32_t)cancel_pid) == -1 && !wake_calls && !cancel_target->dying);
    cancel_target->name[0] = 'w';
    CHECK(proc_cancel_wasm((uint32_t)cancel_pid) == 0 && wake_calls == 1);
    CHECK(proc_cancel_wasm((uint32_t)cancel_pid) == -1 && wake_calls == 1);
    if (!setjmp(escaped)) proc_exit(9);
    CHECK(last_code == PROC_WASM_CANCELLED && admitted_stack && !stack_frees);
    free(admitted_stack); admitted_stack = NULL; stack_frees++;
    disposed(18, 1, 1);

    kfree(procs);
    puts("ELF first handoff: ordinary rollback, ownership, natural exit and trusted first reason PASS");
    return 0;
}
