#ifndef KIRA_KVR_DATA_SNAPSHOT_H
#define KIRA_KVR_DATA_SNAPSHOT_H

#include <stddef.h>
#include <stdint.h>

enum { KVR_DATA_MAX = 16384, KVR_DATA_PATH_MAX = 128 };
/* Typed launch policy: one named file on the system's native /data volume. */
static inline int kvr_data_path_ok(const char* path) {
    const char prefix[] = "/data/";
    if (!path) return 0;
    for (unsigned i = 0; i < sizeof prefix - 1; ++i) if (path[i] != prefix[i]) return 0;
    unsigned component = 0;
    for (unsigned i = sizeof prefix - 1; i < KVR_DATA_PATH_MAX; ++i) {
        const unsigned char c = (unsigned char)path[i];
        if (!c) return component != 0;
        if (c == '/') {
            if (!component) return 0;
            component = 0;
            continue;
        }
        const int alnum = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        if (!alnum && (!component || (c != '-' && c != '_' && c != '.'))) return 0;
        ++component;
    }
    return 0;
}

enum { KVR_DATA_OK = 0, KVR_DATA_INVALID = -1, KVR_DATA_NOMEM = -2,
       KVR_DATA_READ_ERROR = -3, KVR_DATA_TOO_LARGE = -4 };

typedef struct {
    uint8_t* bytes; /* Non-null denotes a live snapshot, including an empty file. */
    size_t size;
} kvr_data_snapshot_t;

typedef void* (*kvr_data_alloc_fn)(size_t);
typedef void (*kvr_data_free_fn)(void*);
typedef int64_t (*kvr_data_read_fn)(void*, void*, size_t);

/* A single bounded read of an operator-selected regular file. The callback
   returns freshly read bytes (including 0 at EOF) or a negative I/O result.
   It must not write beyond the passed capacity. Only success changes out. */
static inline int kvr_data_capture(kvr_data_snapshot_t* out, kvr_data_alloc_fn alloc,
                                  kvr_data_free_fn release, kvr_data_read_fn read, void* context) {
    if (!out || out->bytes || !alloc || !release || !read) return KVR_DATA_INVALID;
    uint8_t* bytes = (uint8_t*)alloc(KVR_DATA_MAX + 1u);
    if (!bytes) return KVR_DATA_NOMEM;
    int64_t n = read(context, bytes, KVR_DATA_MAX + 1u);
    if (n < 0 || n > KVR_DATA_MAX) {
        release(bytes);
        return n < 0 ? KVR_DATA_READ_ERROR : KVR_DATA_TOO_LARGE;
    }
    out->bytes = bytes;
    out->size = (size_t)n;
    return KVR_DATA_OK;
}

/* Requires external serialization once published to a live process. */
static inline int kvr_data_move(kvr_data_snapshot_t* to, kvr_data_snapshot_t* from) {
    if (!to || !from || to == from || to->bytes || !from->bytes) return KVR_DATA_INVALID;
    *to = *from;
    from->bytes = NULL;
    from->size = 0;
    return KVR_DATA_OK;
}

static inline uint8_t* kvr_data_take(kvr_data_snapshot_t* snapshot) {
    uint8_t* bytes = snapshot->bytes;
    snapshot->bytes = NULL;
    snapshot->size = 0;
    return bytes;
}

/* Return a borrowed span, valid only while the owner cannot close. */
static inline int64_t kvr_data_span(const kvr_data_snapshot_t* snapshot,
                                   uint64_t off, size_t want, const uint8_t** bytes) {
    *bytes = NULL;
    if (!snapshot->bytes) return KVR_DATA_INVALID;
    if (off >= snapshot->size || !want) return 0;
    const size_t remaining = snapshot->size - (size_t)off;
    *bytes = snapshot->bytes + (size_t)off;
    return (int64_t)(want < remaining ? want : remaining);
}
#endif
