//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::spell_out over any number, any locale's rules and any of its rule sets
// (the input is a locale's index, a rule set's index and eight bytes of a
// number). What must hold: the words are UTF-8 and not empty, and a whole
// number spelled from int64 and from a double that holds it exactly agree.
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/spell_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/spell/all.h>
#include <sgcl/txt/txt.h>

#include <cmath>
#include <cstdint>
#include <cstring>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    const char* const Locales[] = {"en", "pl", "de", "fr", "es", "it", "ru", "cs", "ja", "zh", "ar", "he", "nl", "pt",
                                   "sv", "fi", "tr", "uk", "ko", "hi", "da", "nb", "hu", "ro", "el", "ca", "vi", "id",
                                   "ga", "mt", "lt", "lv", "sk", "sl", "hr", "sr", "bg", "be", "is", "et"};
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 10) {
        return 0;
    }
    txt::locale l{string(Locales[data[0] % std::size(Locales)])};
    vector<string> sets = txt::spell_rule_sets(l);
    txt::spell_options o;
    if (!sets.empty()) {
        o.rule_set = sets[data[1] % sets.size()];
    }
    int64_t n;
    std::memcpy(&n, data + 2, 8);
    if (size > 10 && (data[10] & 1)) {
        n %= 10000000;   // the small numbers, where the rules have the most to say
    }
    string words = txt::spell_out(n, l, o);
    check(!words.empty());
    check(utf8::valid(words.as_string_view()));
    double x;
    std::memcpy(&x, data + 2, 8);
    string real = txt::spell_out(x, l, o);
    check(!real.empty() || std::isnan(x));
    check(utf8::valid(real.as_string_view()));
    if (n > -(int64_t(1) << 52) && n < (int64_t(1) << 52)) {
        check(txt::spell_out(double(n), l, o) == words);
    }
    return 0;
}
