//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::transliterator::from_rules, the rules read both ways (DESIGN 1310):
//   transliterate <small|mixed|set_strings|set_nested|set_uses>
//   small:       a variable, a rule with contexts and one more (51 bytes)
//   mixed:       2 000 units of a variable's set, contexts, a segment, a
//                quantifier, a property, a cursor, a call and a backward
//                rule (221 780 bytes; tests/txt/transliterate.cpp's
//                CompileBytesARuleByte)
//   set_strings: one set of 16 000 strings ({qa}{qb}…, 95 KB)
//   set_nested:  one set of 16 000 sets of a code point ([\x{100}]…, 158 KB)
//   set_uses:    a variable's set of 4 096 code points in 3 000 rules and
//                1 000 filters (78 858 bytes)
// Compiles until 0.3 s have passed (one compile at least); prints
// nanoseconds per compile. No Go side: Go has no transform rules;
// ICU's utrans_openU compiles them, one way only.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/txt.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;

    std::string hex(size_t c) {
        char b[24];
        std::snprintf(b, sizeof b, "\\x{%zx}", c);
        return b;
    }

    std::string name_of(size_t k) {
        std::string s;
        do {
            s += char('a' + k % 26);
            k /= 26;
        } while (k);
        return s;
    }

    std::string rules_of(const char* what) {
        std::string r;
        if (!std::strcmp(what, "small")) {
            r = "$vowel = [aeiou];\n$vowel { s } $vowel > z;\nph > f;\n";
        } else if (!std::strcmp(what, "mixed")) {
            for (size_t k = 0; k < 2000; ++k) {
                char b[256];
                const unsigned c = 0x4E00 + unsigned(k % 20000);
                std::snprintf(b, sizeof b,
                              "$c%zu = [bcdfg\\u%04X];\n"
                              "$c%zu { a (b+) } [:Lu:] > $1 \\u%04X;\n"
                              "\\u%04X [^aeiou] > &Any-Upper(q) | y;\n"
                              "x\\u%04X < z;\n",
                              k, c, k, c, c, c);
                r += b;
            }
        } else if (!std::strcmp(what, "set_strings")) {
            r = "$v = [";
            for (size_t i = 0; i < 16000; ++i) {
                r += "{q" + name_of(i) + "}";
            }
            r += "]; $v > x;";
        } else if (!std::strcmp(what, "set_nested")) {
            r = "$v = [";
            for (size_t i = 0; i < 16000; ++i) {
                r += "[" + hex(0x100 + 2 * i) + "]";
            }
            r += "]; $v > x;";
        } else {
            r = "$big = [";
            for (size_t i = 0; i < 4096; ++i) {
                r += hex(0x100 + 2 * i);
            }
            r += "];";
            for (size_t i = 0; i < 4000; ++i) {
                r += i % 4 ? "[$big] > x;" : ":: [$big] Null;";
            }
        }
        return r;
    }
}

int main(int argc, char** argv) {
    const char* what = argc > 1 ? argv[1] : "small";
    if (!bench::has_variant(what, {"small", "mixed", "set_strings", "set_nested", "set_uses"})) {
        std::fprintf(stderr, "usage: transliterate <small|mixed|set_strings|set_nested|set_uses>\n");
        return 2;
    }
    const string rules(rules_of(what));
    size_t ok = 0;
    ok += txt::transliterator::from_rules(rules).has_value();   // warm: the property sets, the built-ins called
    size_t rounds = 0;
    double s = 0;
    auto t0 = bench::Clock::now();
    do {
        ok += txt::transliterator::from_rules(rules).has_value();
        ++rounds;
        s = bench::seconds_since(t0);
    } while (s < 0.3);
    if (ok != rounds + 1) {
        std::fprintf(stderr, "transliterate %s: rules refused\n", what);
        return 1;
    }
    std::printf("transliterate %s bytes=%zu ns/op=%.1f\n", what, rules.size(), s * 1e9 / double(rounds));
    return 0;
}
