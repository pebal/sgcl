//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The built-in transforms of txt::transliterator on any text (DESIGN 615).
// The first byte picks a transform; the rest is the text. What must hold:
// valid UTF-8 out of any bytes in, twice alike, within the bound of 32 times
// the input and 1 MiB, never limit_exceeded (DESIGN 1060: the bound is
// above what any built-in makes of a code point); to_ascii's
// text of ASCII letters, digits and single hyphens between them; and the round trip of Cyrillic-Latin, whose rules are
// written to come back: Cyrillic letters of Russian (А-я, Ёё) made from the
// bytes, to Latin and back, are themselves.
// Built with libFuzzer: tests/fuzz/run.sh tests/txt/fuzz/transliterate_fuzz.cpp 300
// fuzz timeout: 20
// (the timeout: a MiB of Hangul by Hangul-Latin, the heaviest of the built-in
// transforms at 260 steps a code point, is 0.5 s in Release and some 20
// times that under the sanitizers; transformed once past 64 KB)
#include <sgcl/txt/txt.h>
#include <tests/fuzz/memory.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr const char* Ids[] = {
        "Any-Latin", "Any-Latin; Latin-ASCII", "Cyrillic-Latin", "Latin-Cyrillic", "Greek-Latin", "Latin-Greek",
        "Han-Latin", "Hangul-Latin", "Latin-Hangul", "Hiragana-Latin", "Latin-Katakana", "Devanagari-Latin",
        "Latin-Devanagari", "Arabic-Latin", "Hebrew-Latin", "Thai-Latin", "Latin-Thai", "Latin-ASCII",
        "Any-Accents", "Any-Publishing", "Fullwidth-Halfwidth", "NFD; [:Mn:] Remove; NFC",
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* bytes, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {
        return 0;
    }
    const uint8_t mode = bytes[0];
    std::string_view text(reinterpret_cast<const char*>(bytes + 1), size - 1);
    string in(text);
    const char* id = Ids[mode % std::size(Ids)];
    auto t = txt::transliterator::find(string(id));
    check(t.has_value());
    // a built-in transform never answers limit_exceeded (DESIGN 1060: the
    // growth bound of 32 times is above the 21 code points of one any of
    // them makes at a step, measured over all of Unicode)
    auto made = t->transform(in);
    check(made.has_value());
    const string out = *made;
    sgcl_fuzz::output(2 * out.size());
    check(utf8::valid(out.as_string_view()));
    check(out.size() <= 4 * (32 * in.size() + (size_t(1) << 20)) + 16);
    if (in.size() <= (size_t(1) << 16)) {
        check(t->transform(in) == out);   // the same twice (a short text: a long one costs the time)
    }
    if (mode & 0x80) {
        auto made_slug = txt::to_ascii(in);
        check(made_slug.has_value());
        const string slug = *made_slug;
        sgcl_fuzz::output(slug.size());
        auto v = slug.as_string_view();
        for (size_t i = 0; i < v.size(); ++i) {
            char c = v[i];
            bool word = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
            check(word || (c == '-' && i > 0 && i + 1 < v.size() && v[i - 1] != '-'));
        }
    }
    if ((mode & 0x40) && text.size() <= 4096) {
        // Russian letters from the bytes, there and back
        std::u32string letters;
        for (unsigned char b : text) {
            unsigned k = b % 66;
            letters.push_back(k < 64 ? char32_t(0x410 + k) : k == 64 ? char32_t(0x401) : char32_t(0x451));
        }
        std::string russian;
        char room[4];
        for (char32_t c : letters) {
            russian.append(room, utf8::encode(c, room));
        }
        auto there = txt::transliterator::find(string("Cyrillic-Latin")).value();
        string latin = there.transform(string(russian)).value();
        sgcl_fuzz::output(latin.size());
        check(there.inverse().transform(latin) == string(russian));
    }
    return 0;
}
