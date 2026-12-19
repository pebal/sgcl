// The object files whose line programs tests_stacktrace reads beside
// llvm-dwarfdump's (ELF for x86-64 and aarch64, DWARF 4 and 5, compressed
// with zlib and zstd; Mach-O for arm64): functions of two files, loops
#include <tests/stacktrace/cases/elf_sample.h>

int sample_sum(const int* p, int n) {
    int s = 0;
    for (int i = 0; i < n; ++i) {
        s += sample_twice(p[i]);
    }
    return s;
}

static int sample_hidden(int a) {
    if (a > 3) {
        return a - 3;
    }
    return a + 7;
}

int sample_call(int a) {
    return sample_hidden(a) + sample_sum(&a, 1);
}
