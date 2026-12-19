// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The oracle of sgcl/txt/transliterate.h: ICU's transliterator (utrans), asked
// the same questions. Only in this tool, never in the library; ICU is run,
// never read. ICU 78 carries CLDR 48's transforms where the library carries
// CLDR 46's, so an answer that differs is a difference of the data or of the
// code, and tools/translit_vectors.py, which asks it, names the cases. From
// the root of the tree, with Homebrew's icu4c@78:
//
//	clang++ -std=c++20 -O1 -I/opt/homebrew/opt/icu4c@78/include tools/translit_oracle.cpp \
//	    -L/opt/homebrew/opt/icu4c@78/lib -licuuc -licui18n -o /tmp/translit_oracle
//
// It reads questions from stdin, one a line: the transform's ID, a tab, the
// text (\n and \t and \\ escaped); it writes one answer a line, escaped the
// same way, or ERROR and ICU's code.
#include <unicode/ustring.h>
#include <unicode/utrans.h>

#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

static std::string unescape(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            char c = s[++i];
            out.push_back(c == 'n' ? '\n' : c == 't' ? '\t' : c);
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

static std::string escape(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (c == '\\') {
            out += "\\\\";
        } else if (c == '\n') {
            out += "\\n";
        } else if (c == '\t') {
            out += "\\t";
        } else {
            out.push_back(c);
        }
    }
    return out;
}

int main() {
    std::string line;
    while (std::getline(std::cin, line)) {
        size_t tab = line.find('\t');
        std::string id = line.substr(0, tab);
        std::string text = unescape(line.substr(tab + 1));
        UErrorCode err = U_ZERO_ERROR;
        std::vector<UChar> uid(id.size() + 1);
        int32_t n = 0;
        u_strFromUTF8(uid.data(), int32_t(uid.size()), &n, id.data(), int32_t(id.size()), &err);
        UTransliterator* t = utrans_openU(uid.data(), n, UTRANS_FORWARD, nullptr, 0, nullptr, &err);
        if (U_FAILURE(err)) {
            std::printf("ERROR %s\n", u_errorName(err));
            continue;
        }
        std::vector<UChar> buf(text.size() * 64 + 64);
        int32_t len = 0;
        u_strFromUTF8(buf.data(), int32_t(buf.size()), &len, text.data(), int32_t(text.size()), &err);
        int32_t limit = len;
        utrans_transUChars(t, buf.data(), &len, int32_t(buf.size()), 0, &limit, &err);
        std::string out(size_t(len) * 4 + 4, '\0');
        int32_t olen = 0;
        u_strToUTF8(out.data(), int32_t(out.size()), &olen, buf.data(), len, &err);
        out.resize(size_t(olen));
        utrans_close(t);
        if (U_FAILURE(err)) {
            std::printf("ERROR %s\n", u_errorName(err));
            continue;
        }
        std::printf("%s\n", escape(out).c_str());
    }
}
