#ifndef KIRA_WASM_DEADLINE_H
#define KIRA_WASM_DEADLINE_H

#define WASM_DEADLINE_MAX_MS 60000u
#define WASM_DEADLINE_TIMEOUT_CODE 124

/* Exact length: numbers only, 1..60000 ms. No sign, wrap or partial parse. */
static inline unsigned wasm_deadline_parse_ms(const char* s, unsigned length) {
    unsigned ms = 0;
    for (unsigned i = 0; i < length; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        const unsigned digit = (unsigned)(s[i] - '0');
        if (ms > (WASM_DEADLINE_MAX_MS - digit) / 10u) return 0;
        ms = ms * 10u + digit;
    }
    return ms;
}
#endif
