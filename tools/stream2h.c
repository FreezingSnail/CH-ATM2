// stream2h - wrap a compact FX stream (stream.bin) in a C header.
//
// Usage:  stream2h SYMBOL STREAM.BIN > HEADER.H
//
// Emits, on stdout:
//
//   /* generated — do not edit */
//   #define <SYMBOL>_LEN <n>u
//   static const uint8_t <SYMBOL>[<n>] = { 0x.., ... };
//
// `static const` (no linkage, .rodata) so many songs can share one
// translation unit: on CHGame a namespace-scope `const` array stays in flash.
// This tool is deliberately tiny and dependency-free (C11 + stdio); the build
// step `make songs` compiles it with the host compiler.
//
// Exit status: 0 on success, 1 on a usage/IO/validation error. The input must
// be a compact FX stream: at least 2 bytes and a 0xC0 (finite) or 0xC1 (loop)
// magic, the same check `atmfx::playFlash()` makes at runtime.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STREAM_MAGIC_FINITE 0xC0u
#define STREAM_MAGIC_LOOP 0xC1u
#define BYTES_PER_LINE 12

static int is_identifier(const char *s) {
    if (*s == '\0')
        return 0;
    for (const char *p = s; *p; ++p) {
        const int alpha = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || *p == '_';
        const int digit = *p >= '0' && *p <= '9';
        if (!alpha && !(digit && p != s))
            return 0;
    }
    return 1;
}

static unsigned char *read_file(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "stream2h: cannot open %s\n", path);
        return NULL;
    }
    size_t cap = 4096, len = 0;
    unsigned char *buf = malloc(cap);
    if (buf == NULL) {
        fclose(f);
        fprintf(stderr, "stream2h: out of memory\n");
        return NULL;
    }
    for (;;) {
        if (len == cap) {
            unsigned char *grown = realloc(buf, cap * 2);
            if (grown == NULL) {
                free(buf);
                fclose(f);
                fprintf(stderr, "stream2h: out of memory\n");
                return NULL;
            }
            buf = grown;
            cap *= 2;
        }
        const size_t n = fread(buf + len, 1, cap - len, f);
        len += n;
        if (n == 0)
            break;
    }
    if (ferror(f)) {
        free(buf);
        fclose(f);
        fprintf(stderr, "stream2h: read error on %s\n", path);
        return NULL;
    }
    fclose(f);
    *out_len = len;
    return buf;
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "usage: stream2h SYMBOL STREAM.BIN > HEADER.H\n");
        return 1;
    }
    const char *symbol = argv[1];
    if (!is_identifier(symbol)) {
        fprintf(stderr, "stream2h: '%s' is not a C identifier\n", symbol);
        return 1;
    }

    size_t len = 0;
    unsigned char *data = read_file(argv[2], &len);
    if (data == NULL)
        return 1;

    if (len < 2) {
        fprintf(stderr, "stream2h: %s: %zu byte(s); an FX stream needs at least 2\n", argv[2], len);
        free(data);
        return 1;
    }
    if (data[0] != STREAM_MAGIC_FINITE && data[0] != STREAM_MAGIC_LOOP) {
        fprintf(stderr, "stream2h: %s: first byte 0x%02X is not 0xC0 (finite) or 0xC1 (loop)\n",
                argv[2], data[0]);
        free(data);
        return 1;
    }

    printf("/* generated — do not edit */\n");
    printf("#define %s_LEN %zuu\n", symbol, len);
    printf("static const uint8_t %s[%zu] = {", symbol, len);
    for (size_t i = 0; i < len; ++i) {
        if (i % BYTES_PER_LINE == 0)
            printf("\n   ");
        printf(" 0x%02x,", data[i]);
    }
    printf("\n};\n");

    free(data);
    return 0;
}
