#include "vfs.h"

#ifdef KIRA_HOST_TEST
typedef int vlock_t;
#define VL_INIT 0
static void vl_lock(vlock_t* l) { (void)l; }
static void vl_unlock(vlock_t* l) { (void)l; }
static int vl_trylock(vlock_t* l) { (void)l; return 1; }
#else
#include "kmutex.h"
typedef kmutex_t vlock_t;
#define VL_INIT KMUTEX_INIT
static void vl_lock(vlock_t* l) { kmutex_lock(l); }
static void vl_unlock(vlock_t* l) { kmutex_unlock(l); }
static int vl_trylock(vlock_t* l) { return kmutex_trylock(l); }
#endif

static struct { int used, read_only; fat_vol_t* vol; char desc[48]; } mnt[VFS_MAX];
static vlock_t lk[VFS_MAX] = { VL_INIT, VL_INIT, VL_INIT, VL_INIT };
static volatile uint32_t gen;

static int mount_fat(fat_vol_t* vol, const char* desc, int read_only) {
    if (!vol || !desc || !vol->mounted) return -1;
    for (int i = 0; i < VFS_MAX; i++) {
        vl_lock(&lk[i]);
        if (!mnt[i].used) {
            mnt[i].vol = vol; mnt[i].used = 1; mnt[i].read_only = read_only;
            int k = 0; while (desc[k] && k < 47) { mnt[i].desc[k] = desc[k]; k++; } mnt[i].desc[k] = 0;
            vl_unlock(&lk[i]);
            __atomic_add_fetch(&gen, 1, __ATOMIC_RELEASE);
            return i;
        }
        vl_unlock(&lk[i]);
    }
    return -1;
}
int vfs_mount_fat(fat_vol_t* vol, const char* desc) { return mount_fat(vol, desc, 0); }
int vfs_mount_fat_ro(fat_vol_t* vol, const char* desc) { return mount_fat(vol, desc, 1); }

static void forget_locked(int n) {
    mnt[n].used = 0; mnt[n].read_only = 0; mnt[n].vol = 0;
    __atomic_add_fetch(&gen, 1, __ATOMIC_RELEASE);
}

void vfs_unmount(int n) {
    if (n < 0 || n >= VFS_MAX) return;
    vl_lock(&lk[n]);                                  /* дождаться, пока операция с томом закончится */
    if (mnt[n].used) forget_locked(n);
    vl_unlock(&lk[n]);
}

int vfs_unmount_try_owned(int n, const fat_vol_t* vol) {
    if (n < 0 || n >= VFS_MAX) return 0;
    if (!vl_trylock(&lk[n])) return -1;
    int was_mounted = mnt[n].used && mnt[n].vol == vol;
    if (was_mounted) forget_locked(n);
    vl_unlock(&lk[n]);
    return was_mounted;
}

int vfs_owns_mount(int n, const fat_vol_t* vol) {
    if (n < 0 || n >= VFS_MAX) return 0;
    vl_lock(&lk[n]);
    int owns = mnt[n].used && mnt[n].vol == vol;
    vl_unlock(&lk[n]);
    return owns;
}

int vfs_unmount_sync(int n) {
    if (n < 0 || n >= VFS_MAX) return KFS_ERR_INVAL;
    vl_lock(&lk[n]);
    int r = !mnt[n].used ? KFS_ERR_NOFS : mnt[n].read_only ? KFS_OK : fat_flush(mnt[n].vol);
    if (r == KFS_OK) forget_locked(n);
    vl_unlock(&lk[n]);
    return r;
}

/* Запись на подключённый том разрешает только человек (команда remount). Возврат в «только чтение» сначала дописывает всё. */
int vfs_set_read_only(int n, int ro) {
    if (n < 0 || n >= VFS_MAX) return KFS_ERR_INVAL;
    vl_lock(&lk[n]);
    int r = KFS_OK;
    if (!mnt[n].used) r = KFS_ERR_NOFS;
    else {
        if (ro && !mnt[n].read_only) r = fat_flush(mnt[n].vol);
        if (r == KFS_OK) mnt[n].read_only = ro ? 1 : 0;
    }
    vl_unlock(&lk[n]);
    if (r == KFS_OK) __atomic_add_fetch(&gen, 1, __ATOMIC_RELEASE);
    return r;
}

int vfs_flush(int n) {
    if (n < 0 || n >= VFS_MAX) return KFS_ERR_INVAL;
    vl_lock(&lk[n]);
    int r = !mnt[n].used ? KFS_ERR_NOFS : mnt[n].read_only ? KFS_OK : fat_flush(mnt[n].vol);
    vl_unlock(&lk[n]);
    return r;
}

uint32_t vfs_generation(void) { return __atomic_load_n(&gen, __ATOMIC_ACQUIRE); }

_Static_assert(VFS_MAX <= 100, "USB mount names support at most two digits");
void vfs_mount_name(int n, char out[8]) {
    *out++ = 'u'; *out++ = 's'; *out++ = 'b';
    if (n >= 10) *out++ = (char)('0' + n / 10);
    *out++ = (char)('0' + n % 10);
    *out = 0;
}
static int is_digit(char c) { return c >= '0' && c <= '9'; }
int vfs_mount_index(const char* name, const char** end) {
    if (name[0] != 'u' || name[1] != 's' || name[2] != 'b' || !is_digit(name[3])) return -1;
    int n = name[3] - '0';
    name += 4;
    if (is_digit(*name)) {
        if (n == 0) return -1;
        n = n * 10 + (*name++ - '0');
        if (is_digit(*name)) return -1;
    }
    if (n >= VFS_MAX) return -1;
    *end = name;
    return n;
}

int vfs_mounts(vfs_info_t* out, int max) {
    int k = 0;
    for (int i = 0; i < VFS_MAX && k < max; i++) {
        vl_lock(&lk[i]);
        if (mnt[i].used) {
            vfs_info_t* o = &out[k++];
            vfs_mount_name(i, o->name);
            for (int j = 0; j < 12; j++) o->label[j] = mnt[i].vol->label[j];
            for (int j = 0; j < 48; j++) o->desc[j] = mnt[i].desc[j];
            fat_info(mnt[i].vol, &o->total_kb, &o->free_kb);
            o->fat_type = mnt[i].vol->type; o->read_only = mnt[i].read_only;
        }
        vl_unlock(&lk[i]);
    }
    return k;
}

int vfs_any(void) {
    if (kfs_mounted()) return 1;
    for (int i = 0; i < VFS_MAX; i++) if (mnt[i].used) return 1;
    return 0;
}

/* "/usbN" или "/usbN/..." -> номер тома и путь внутри; -1 - путь KiraFS. */
static int route(const char* p, const char** rest) {
    if (*p != '/') return -1;
    const char* end;
    int n = vfs_mount_index(p + 1, &end);
    if (n < 0 || (*end && *end != '/')) return -1;
    *rest = *end ? end : "/";
    return n;
}

#define ON_VOL(call_kfs, call_fat) do {                                              \
    const char* rest; int n = route(path, &rest);                                     \
    if (n < 0) return call_kfs;                                                       \
    vl_lock(&lk[n]);                                                                  \
    __typeof__(call_kfs) r = mnt[n].used ? call_fat : KFS_ERR_NOFS;                   \
    vl_unlock(&lk[n]);                                                                \
    return r;                                                                         \
} while (0)

int vfs_stat(const char* path, kfs_stat_t* st) {
    const char* rest; int n = route(path, &rest);
    if (n < 0 && path[0] == '/' && !path[1] && !kfs_mounted()) { st->type = KFS_DIR; st->size = 0; st->ino = 0; return 0; }
    ON_VOL(kfs_stat(path, st), fat_stat(mnt[n].vol, rest, st));
}
int64_t vfs_read(const char* path, uint64_t off, void* buf, size_t len) { ON_VOL(kfs_read(path, off, buf, len), fat_read(mnt[n].vol, rest, off, buf, len)); }
int vfs_write(const char* path, const void* data, size_t len) {
    const char* rest; int n = route(path, &rest);
    if (n < 0) return kfs_write(path, data, len);
    vl_lock(&lk[n]);
    int r = !mnt[n].used ? KFS_ERR_NOFS : mnt[n].read_only ? KFS_ERR_RO : fat_write(mnt[n].vol, rest, data, len);
    vl_unlock(&lk[n]);
    return r;
}
int vfs_mkdir(const char* path) {
    const char* rest; int n = route(path, &rest);
    if (n < 0) return kfs_mkdir(path);
    vl_lock(&lk[n]);
    int r = !mnt[n].used ? KFS_ERR_NOFS : mnt[n].read_only ? KFS_ERR_RO : fat_mkdir(mnt[n].vol, rest);
    vl_unlock(&lk[n]);
    return r;
}
int vfs_unlink(const char* path) {
    const char* rest; int n = route(path, &rest);
    if (n < 0) return kfs_unlink(path);
    if (rest[0] == '/' && !rest[1]) return KFS_ERR_INVAL;
    vl_lock(&lk[n]);
    int r = !mnt[n].used ? KFS_ERR_NOFS : mnt[n].read_only ? KFS_ERR_RO : fat_unlink(mnt[n].vol, rest);
    vl_unlock(&lk[n]);
    return r;
}

int vfs_list(const char* path, kfs_list_cb cb, void* ctx) {
    const char* rest; int n = route(path, &rest);
    if (n >= 0) {
        vl_lock(&lk[n]);
        int r = mnt[n].used ? fat_list(mnt[n].vol, rest, cb, ctx) : KFS_ERR_NOFS;
        vl_unlock(&lk[n]);
        return r;
    }
    int root = path[0] == '/' && !path[1];
    int r = kfs_mounted() ? kfs_list(path, cb, ctx) : (root ? 0 : KFS_ERR_NOFS);
    if (r || !root) return r;
    for (int i = 0; i < VFS_MAX; i++) {                                    /* тома - каталоги в корне */
        if (!mnt[i].used) continue;
        char name[8]; vfs_mount_name(i, name);
        kfs_stat_t st = { KFS_DIR, 0, 0 };
        if (cb(ctx, name, &st)) break;
    }
    return 0;
}
