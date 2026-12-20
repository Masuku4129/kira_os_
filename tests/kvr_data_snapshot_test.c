#include "include/kvr_data_snapshot.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned allocations, releases, reads;
static int no_memory;

static void* allocate(size_t n) {
    assert(n == KVR_DATA_MAX + 1u);
    if (no_memory) return NULL;
    void* bytes = malloc(n);
    assert(bytes != NULL);
    ++allocations;
    return bytes;
}
static void release(void* p) { assert(p); ++releases; free(p); }

typedef struct {
    const char* text;
    size_t size;
    int error;
} file_t;

static int64_t read_selected(void* context, void* bytes, size_t cap) {
    file_t* f = context;
    ++reads;
    if (f->error) return -1;
    size_t size = f->size < cap ? f->size : cap;
    if (size) {
        if (f->text) memcpy(bytes, f->text, size);
        else memset(bytes, '.', size);
    }
    return (int64_t)size;
}
static void expect_span(const kvr_data_snapshot_t* s, uint64_t off, size_t want,
                        const char* expected) {
    const uint8_t* out = NULL;
    const size_t n = strlen(expected);
    assert(kvr_data_span(s, off, want, &out) == (int64_t)n);
    if (!n) assert(out == NULL);
    else assert(memcmp(out, expected, n) == 0);
}

int main(void) {
    kvr_data_snapshot_t prep = {0}, a = {0}, b = {0};
    file_t first = {"hello", 5, 0}, second = {"world", 5, 0};
    const uint8_t* out;
    assert(kvr_data_span(&a, 0, 5, &out) == KVR_DATA_INVALID && out == NULL);
    assert(kvr_data_capture(&prep, allocate, release, read_selected, &first) == KVR_DATA_OK);
    assert(kvr_data_move(&a, &prep) == KVR_DATA_OK && prep.bytes == NULL);
    assert(kvr_data_capture(&prep, allocate, release, read_selected, &second) == KVR_DATA_OK);
    assert(kvr_data_move(&a, &prep) == KVR_DATA_INVALID);
    assert(kvr_data_move(&b, &prep) == KVR_DATA_OK && reads == 2);
    first.text = "other"; /* Mount/file changes cannot modify the captured bytes. */
    expect_span(&a, 0, 5, "hello");
    expect_span(&a, 2, 100, "llo");
    expect_span(&a, UINT64_MAX, 5, "");
    expect_span(&b, 0, 5, "world");
    assert(kvr_data_capture(&a, allocate, release, read_selected, &second) == KVR_DATA_INVALID);
    release(kvr_data_take(&a));
    assert(!kvr_data_take(&a));
    expect_span(&b, 0, 5, "world");
    release(kvr_data_take(&b));

    file_t empty = {NULL, 0, 0}, fault = {NULL, 0, 1};
    file_t large = {NULL, KVR_DATA_MAX + 1u, 0};
    assert(kvr_data_capture(&prep, allocate, release, read_selected, &empty) == KVR_DATA_OK);
    assert(prep.bytes && prep.size == 0);
    expect_span(&prep, 0, 16, "");
    release(kvr_data_take(&prep));
    assert(kvr_data_capture(&prep, allocate, release, read_selected, &large) == KVR_DATA_TOO_LARGE);
    assert(kvr_data_capture(&prep, allocate, release, read_selected, &fault) == KVR_DATA_READ_ERROR);
    assert(prep.bytes == NULL && prep.size == 0 && allocations == releases);
    no_memory = 1;
    assert(kvr_data_capture(&prep, allocate, release, read_selected, &fault) == KVR_DATA_NOMEM);
    assert(reads == 5 && allocations == 5 && releases == 5);
    puts("KVR snapshot host: isolated bytes, bounded read, ownership and unwind PASS");
    return 0;
}
