// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle of the dictionary segmentation (DESIGN 538, [27]): ICU 78's
// BreakIterator (Homebrew icu4c), whose dictionaries the library's are made
// from, asked where the words and the lines of a text break. Each line of
// the input is a locale and a text, tab-separated; each line of the output
// is the locale, the text, and the boundaries of its words and of its
// lines as byte offsets of the UTF-8 (comma-separated). Run by
// tools/dictionary_tables.py --icu-oracle=<the built program>:
//
//     clang++ -std=c++17 -O1 -I/opt/homebrew/opt/icu4c/include tools/segment_oracle.cpp \
//         -L/opt/homebrew/opt/icu4c/lib -licuuc -licudata -o /tmp/segment_oracle
#include <unicode/brkiter.h>
#include <unicode/locid.h>
#include <unicode/unistr.h>
#include <unicode/uversion.h>

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace icu;

namespace {
    // the UTF-16 offsets of a break iterator as UTF-8 byte offsets
    std::string boundaries(BreakIterator& it, const UnicodeString& s) {
        std::string out;
        std::vector<int32_t> utf8_at(s.length() + 1, 0);
        int32_t bytes = 0;
        for (int32_t i = 0; i < s.length();) {
            utf8_at[i] = bytes;
            UChar32 c = s.char32At(i);
            int32_t units = U16_LENGTH(c);
            bytes += c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4;
            for (int32_t k = 1; k < units; ++k) {
                utf8_at[i + k] = bytes;
            }
            i += units;
        }
        utf8_at[s.length()] = bytes;
        it.setText(s);
        for (int32_t b = it.next(); b != BreakIterator::DONE; b = it.next()) {
            if (!out.empty()) {
                out += ',';
            }
            out += std::to_string(utf8_at[b]);
        }
        return out;
    }
}

int main() {
    std::string line;
    std::printf("#ICU %s\n", U_ICU_VERSION);
    while (std::getline(std::cin, line)) {
        size_t tab = line.find('\t');
        if (tab == std::string::npos) {
            continue;
        }
        std::string tag = line.substr(0, tab), text = line.substr(tab + 1);
        UErrorCode e = U_ZERO_ERROR;
        Locale where = Locale::forLanguageTag(tag, e);
        std::unique_ptr<BreakIterator> words(BreakIterator::createWordInstance(where, e));
        std::unique_ptr<BreakIterator> lines(BreakIterator::createLineInstance(where, e));
        if (U_FAILURE(e)) {
            std::fprintf(stderr, "%s: %s\n", tag.c_str(), u_errorName(e));
            return 1;
        }
        UnicodeString s = UnicodeString::fromUTF8(text);
        std::printf("%s\t%s\t%s\t%s\n", tag.c_str(), text.c_str(), boundaries(*words, s).c_str(),
                    boundaries(*lines, s).c_str());
    }
    return 0;
}
