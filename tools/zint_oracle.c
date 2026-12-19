/*------------------------------------------------------------------------------
 * SGCL: a C++20 application platform
 * Copyright (c) 2022-2026 Sebastian Nibisz
 * SPDX-License-Identifier: Apache-2.0
 *------------------------------------------------------------------------------
 * Built by hand against a libzint built outside the tree:
 *   cc -O2 -o zint_oracle tools/zint_oracle.c -I<zint>/backend -L<build> -lzint
 * and named to the tests by SGCL_ZINT_ORACLE.
 */
/* An independent generator for SGCL's reading tests (tests/codec/barcode_zint.cpp,
 * SGCL_ZINT_ORACLE): libzint (BSD-3-Clause), linked by the one who builds it,
 * through its public API. Prints the symbol's modules:
 *
 *   zint_oracle <symbology number> <input mode> <option_1> <option_2> <option_3> <data>
 *
 *   "<rows> <width>", then a line a row: its height in modules, a space, and
 *   its modules as 0 and 1. A refusal: "ERROR <text>" on stderr, exit 1.
 * Data with \xHH escapes for bytes.
 *
 *   zint_oracle - <symbology number> <input mode>
 *
 *   Many data, one a line of stdin (\xHH escapes too), each answered on a line
 *   of stdout: libzint's return code (0 made, below 5 a warning, 5 and more a
 *   refusal) and its text, "<code> <text>" (the GS1 cross-check of
 *   tests/codec/barcode_zint.cpp: thousands of element strings, one process).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zint.h"

static int unescape(const char* in, unsigned char* out) {
    int n = 0;
    for (const char* p = in; *p; ++p) {
        if (p[0] == '\\' && p[1] == 'x' && p[2] && p[3]) {
            char hex[3] = {p[2], p[3], 0};
            out[n++] = (unsigned char)strtol(hex, NULL, 16);
            p += 3;
        } else {
            out[n++] = (unsigned char)*p;
        }
    }
    return n;
}

static int batch(int symbology, int mode) {
    static char line[8192];
    static unsigned char data[8192];
    while (fgets(line, sizeof line, stdin)) {
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') {
            line[--n] = 0;
        }
        struct zint_symbol* s = ZBarcode_Create();
        s->symbology = symbology;
        s->input_mode = mode;
        const int r = ZBarcode_Encode(s, data, unescape(line, data));
        printf("%d %s\n", r, s->errtxt);
        ZBarcode_Delete(s);
    }
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 4 && strcmp(argv[1], "-") == 0) {
        return batch(atoi(argv[2]), atoi(argv[3]));
    }
    if (argc != 7) {
        fprintf(stderr, "usage: zint_oracle <symbology> <input_mode> <option_1> <option_2> <option_3> <data>\n");
        return 2;
    }
    struct zint_symbol* s = ZBarcode_Create();
    s->symbology = atoi(argv[1]);
    s->input_mode = atoi(argv[2]);
    s->option_1 = atoi(argv[3]);
    s->option_2 = atoi(argv[4]);
    s->option_3 = atoi(argv[5]);
    static unsigned char data[4096];
    const int n = unescape(argv[6], data);
    const int r = ZBarcode_Encode(s, data, n);
    if (r >= ZINT_ERROR) {
        fprintf(stderr, "ERROR %s\n", s->errtxt);
        ZBarcode_Delete(s);
        return 1;
    }
    printf("%d %d\n", s->rows, s->width);
    for (int y = 0; y < s->rows; ++y) {
        printf("%g ", s->row_height[y]);
        for (int x = 0; x < s->width; ++x) {
            putchar((s->encoded_data[y][x >> 3] >> (x & 7)) & 1 ? '1' : '0');
        }
        putchar('\n');
    }
    ZBarcode_Delete(s);
    return 0;
}
