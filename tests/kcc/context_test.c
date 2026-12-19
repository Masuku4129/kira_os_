#include "../../kcc/kcc.h"
#include <stdio.h>
#include <string.h>

typedef struct { const char *main_src; const char *header_src; } MemFS;

static const char *read_mem(void *ud, const char *path, size_t *len) {
    MemFS *fs = ud;
    const char *s = NULL;
    if (!strcmp(path, "main.c")) s = fs->main_src;
    else if (!strcmp(path, "once.h")) s = fs->header_src;
    if (!s) return NULL;
    *len = strlen(s);
    return s;
}

static int compile(const char *target, const char *main_src, const char *header_src, const KOptions *options, int emit, void *arena, size_t arena_size, KResult *res) {
    MemFS fs = { main_src, header_src };
    KCfg cfg = { read_mem, &fs, NULL, 0, NULL, 0, target, NULL };
    return kcc_compile_opts(&cfg, options, arena, arena_size, "main.c", emit, res);
}

static int elf_matches(const KResult *res, unsigned type, unsigned machine) {
    if (!res->elf || res->elflen < 64 || memcmp(res->elf, "\177ELF\2\1", 6) != 0) return 0;
    const unsigned char *h = res->elf;
    return (h[16] | (unsigned)h[17] << 8) == type &&
           (h[18] | (unsigned)h[19] << 8) == machine;
}

int main(void) {
    enum { ET_REL = 1, ET_EXEC = 2, EM_X86_64 = 62, EM_AARCH64 = 183 };
    static unsigned char arena[16u * 1024u * 1024u];
    KResult first, second;
    const char *with_header =
        "#include \"once.h\"\n"
        "#include \"once.h\"\n"
        "int main(void) { return VALUE; }\n";
    const char *header = "#pragma once\n#define VALUE 17\n";
    const char *without_header =
        "#ifdef VALUE\n"
        "#error macro leaked between compilations\n"
        "#endif\n"
        "int main(void) { return __COUNTER__; }\n";

    if (compile("x86_64", with_header, header, NULL, 1, arena, sizeof arena, &first) != 0) {
        fprintf(stderr, "first compilation failed: %s\n", first.err ? first.err : "unknown");
        return 1;
    }
    if (!first.ir || !strstr(first.ir, "func main")) {
        fputs("first compilation produced no main IR\n", stderr);
        return 1;
    }
    if (compile("x86_64", without_header, header, NULL, 1, arena, sizeof arena, &second) != 0) {
        fprintf(stderr, "second compilation failed: %s\n", second.err ? second.err : "unknown");
        return 1;
    }
    if (!second.ir || !strstr(second.ir, "func main") || !strstr(second.ir, "const 0")) {
        fputs("second compilation retained stale preprocessor/parser/IR state\n", stderr);
        return 1;
    }
    KOptions object_options = {0}, default_options = {0};
    KResult object_result, arm_result, executable_result;
    object_options.obj = 1;
    if (compile("x86_64", without_header, header, &object_options, 2, arena, sizeof arena, &object_result) != 0 ||
        !elf_matches(&object_result, ET_REL, EM_X86_64)) {
        fputs("object-mode option was not applied to its compilation\n", stderr);
        return 1;
    }
    if (compile("aarch64", without_header, header, &default_options, 2, arena, sizeof arena, &arm_result) != 0 ||
        !elf_matches(&arm_result, ET_EXEC, EM_AARCH64)) {
        fputs("switch to ARM64 failed or x86-64 settings leaked\n", stderr);
        return 1;
    }
    if (compile("x86_64", without_header, header, &default_options, 2, arena, sizeof arena, &executable_result) != 0 ||
        !elf_matches(&executable_result, ET_EXEC, EM_X86_64)) {
        fputs("compiler options leaked between object and executable compilations\n", stderr);
        return 1;
    }
    puts("KCC compilation-context isolation: x86-64 ET_REL -> ARM64 ET_EXEC -> x86-64 ET_EXEC PASS");
    return 0;
}
