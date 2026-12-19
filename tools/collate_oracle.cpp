// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle of the collator's script orders and of the CJK collations
// (DESIGN 538, [24] and [23]): ICU 78 (Homebrew icu4c) sorts lists the
// generator writes. Each line of the input is a locale (a BCP 47 tag, -u-co-
// included) and texts, tab-separated; each line of the output is the locale
// and the texts in ICU's order, with "<" or "=" between neighbours (ICU's
// compare at the collator's default strength). Built and run by
// tools/unicode_tables.py --icu-oracle:
//
//     clang++ -std=c++17 -O1 -I/opt/homebrew/opt/icu4c/include tools/collate_oracle.cpp \
//         -L/opt/homebrew/opt/icu4c/lib -licuuc -licui18n -licudata -o /tmp/collate_oracle
#include <unicode/coll.h>
#include <unicode/locid.h>
#include <unicode/unistr.h>
#include <unicode/uversion.h>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace icu;

int main() {
    std::string line;
    std::printf("#ICU %s\n", U_ICU_VERSION);
    while (std::getline(std::cin, line)) {
        if (line.empty()) {
            continue;
        }
        std::vector<std::string> fields;
        size_t at = 0;
        for (;;) {
            size_t tab = line.find('\t', at);
            fields.push_back(line.substr(at, tab == std::string::npos ? std::string::npos : tab - at));
            if (tab == std::string::npos) {
                break;
            }
            at = tab + 1;
        }
        UErrorCode e = U_ZERO_ERROR;
        std::unique_ptr<Collator> c(Collator::createInstance(Locale::forLanguageTag(fields[0], e), e));
        if (U_FAILURE(e)) {
            std::fprintf(stderr, "%s: %s\n", fields[0].c_str(), u_errorName(e));
            return 1;
        }
        // a language ICU has no collation of its own for is sorted by its
        // root: no answer about the language, said so and left out
        Locale valid = c->getLocale(ULOC_VALID_LOCALE, e);
        if (U_SUCCESS(e) && (std::string(valid.getName()).empty() || std::string(valid.getName()) == "root")) {
            std::printf("#root\t%s\n", fields[0].c_str());
            continue;
        }
        std::vector<UnicodeString> texts;
        for (size_t i = 1; i < fields.size(); ++i) {
            texts.push_back(UnicodeString::fromUTF8(fields[i]));
        }
        std::stable_sort(texts.begin(), texts.end(), [&](const UnicodeString& a, const UnicodeString& b) {
            UErrorCode e2 = U_ZERO_ERROR;
            return c->compare(a, b, e2) == UCOL_LESS;
        });
        std::string out = fields[0];
        for (size_t i = 0; i < texts.size(); ++i) {
            if (i) {
                UErrorCode e2 = U_ZERO_ERROR;
                out += c->compare(texts[i - 1], texts[i], e2) == UCOL_EQUAL ? "\t=" : "\t<";
            }
            out += '\t';
            texts[i].toUTF8String(out);
        }
        std::printf("%s\n", out.c_str());
    }
    return 0;
}
