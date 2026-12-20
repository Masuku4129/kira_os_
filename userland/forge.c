/* Forge guest preflight and local staging. Not a publisher or installer. */
#define KIRA_ENTRY_USE_UMAIN_STATUS
#include "kira.h"
#include "../immune.h"

#define MAX_CANDIDATE (256u * 1024u)
static const char candidate[] = "candidate.elf";
static const char staged[] = "staged.elf";
static unsigned char image[MAX_CANDIDATE];

static void say(const char* s) { k_write(s, k_strlen(s)); }
static int reject(const char* s) { say(s); return 1; }

static unsigned le16(const unsigned char* p) { return p[0] | ((unsigned)p[1] << 8); }

static int local_elf_header(const unsigned char* p, u64 n) {
#if defined(__aarch64__)
    const unsigned machine = 183;
#else
    const unsigned machine = 62;
#endif
    return n >= 64 && p[0] == 0x7f && p[1] == 'E' && p[2] == 'L' && p[3] == 'F'
        && p[4] == 2 && p[5] == 1 && p[6] == 1 && le16(p + 16) == 2 && le16(p + 18) == machine;
}

static int file_read(const char* name, unsigned char* buf, u64 n) {
    for (u64 off = 0; off < n;) {
        const u64 want = n - off < 4096 ? n - off : 4096;
        if (k_file_read(name, buf + off, want, off) != (i64)want) return 0;
        off += want;
    }
    return k_file_size(name) == (i64)n;
}

static int same_staged(u64 n) {
    unsigned char buf[4096];
    for (u64 off = 0; off < n;) {
        const u64 want = n - off < sizeof buf ? n - off : sizeof buf;
        if (k_file_read(staged, buf, want, off) != (i64)want) return 0;
        for (u64 i = 0; i < want; ++i) if (buf[i] != image[off + i]) return 0;
        off += want;
    }
    return k_file_size(staged) == (i64)n;
}

int umain(void) {
    char args[80] = {0};
    i64 narg = k_args(args, sizeof args);
    if (narg == 0) {
        say("forge: copy local ELF to /data/forge/candidate.elf\n");
        say("forge: run forge inspect SHA256 | run forge stage SHA256\n");
        say("forge: inspection and private staging only; nothing is installed\n");
        return 0;
    }
    const char* pin;
    int stage;
    if (narg == 70 && args[0] == 's' && args[1] == 't' && args[2] == 'a'
        && args[3] == 'g' && args[4] == 'e' && args[5] == ' ') { stage = 1; pin = args + 6; }
    else if (narg == 72 && args[0] == 'i' && args[1] == 'n' && args[2] == 's'
        && args[3] == 'p' && args[4] == 'e' && args[5] == 'c' && args[6] == 't' && args[7] == ' ') {
        stage = 0; pin = args + 8;
    } else return reject("forge: expected inspect or stage with one lowercase SHA256 pin\n");

    for (int i = 0; i < 64; ++i)
        if (!((pin[i] >= '0' && pin[i] <= '9') || (pin[i] >= 'a' && pin[i] <= 'f')))
            return reject("forge: expected inspect or stage with one lowercase SHA256 pin\n");

    i64 size = k_file_size(candidate);
    if (size < 64 || size > MAX_CANDIDATE || !file_read(candidate, image, (u64)size))
        return reject("forge: missing or unreadable bounded candidate\n");
    unsigned char hash[32];
    static const char hex[] = "0123456789abcdef";
    sha256(image, (u64)size, hash);
    for (int i = 0; i < 32; ++i)
        if (pin[2 * i] != hex[hash[i] >> 4] || pin[2 * i + 1] != hex[hash[i] & 15])
            return reject("forge: operator pin mismatch; not staged\n");
    if (!local_elf_header(image, (u64)size)) return reject("forge: not a native ELF64 executable header\n");

    if (!stage) {
        say("forge: ELF header and operator pin matched; not staged\n");
        return 0;
    }
    if (k_file_write(staged, image, (u64)size) < 0 || !same_staged((u64)size))
        return reject("forge: staged bytes could not be confirmed\n");
    say("forge: staged exact bytes privately; not installed\n");
    return 0;
}

KIRA_ENTRY()
