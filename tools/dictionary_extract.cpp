// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//
// The word lists of the dictionary segmentation (sgcl/txt/dictionaries/,
// DESIGN 538 [27]), taken out of the dictionaries ICU ships compiled in its
// data (brkitr/thaidict.dict, laodict, khmerdict, burmesedict, cjdict) through
// ICU's public API: udata_open for the data, BytesTrie and UCharsTrie
// iterators for the words. Nothing is downloaded; the owner's decision
// (2026-10-09) is to take the lists from the ICU on disk.
// The licences of the lists are ICU's LICENSE file's, copied into NOTICE.
//
// The words are written as the generator reads them, one a line with its
// value (the cost of a Chinese or Japanese word; 0 for the others), into
// .ucd/icu-dictionaries/ (gitignored, beside the generator's other inputs):
//
//     clang++ -std=c++17 -O1 -I/opt/homebrew/opt/icu4c/include tools/dictionary_extract.cpp \
//         -L/opt/homebrew/opt/icu4c/lib -licuuc -licudata -o /tmp/dictionary_extract
//     DYLD_LIBRARY_PATH=/opt/homebrew/opt/icu4c/lib /tmp/dictionary_extract .ucd/icu-dictionaries
//     python3 tools/dictionary_tables.py
//
// The layout of a .dict item (the eight int32 indexes in front of the trie)
// is the one ICU's data builder writes: the offset of the trie, three
// reserved offsets and the total size, the trie's type (bytes or UTF-16, and
// whether it carries values), and for a byte trie the transform that maps a
// code point of the script's block to one byte (offset in the low 21 bits;
// 0xFF is ZWJ and 0xFE ZWNJ).
#include <unicode/bytestrie.h>
#include <unicode/ucharstrie.h>
#include <unicode/udata.h>
#include <unicode/uversion.h>
#include <unicode/unistr.h>

#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

using namespace icu;

namespace {
    enum { IxTrieOffset = 0, IxTotalSize = 3, IxTrieType = 4, IxTransform = 5 };
    enum { TrieTypeBytes = 0, TrieTypeUChars = 1, TrieTypeMask = 7, TrieHasValues = 8 };

    std::string utf8_of(const UnicodeString& s) {
        std::string out;
        s.toUTF8String(out);
        return out;
    }

    void put_code_point(std::string& out, UChar32 c) {
        UnicodeString u;
        u.append(c);
        u.toUTF8String(out);
    }

    bool extract(const char* name, const std::string& dir, const char* version, const char* date) {
        UErrorCode e = U_ZERO_ERROR;
        std::string package = std::string("icudt") + U_ICU_VERSION_SHORT + "l-brkitr";
        UDataMemory* m = udata_open(package.c_str(), "dict", name, &e);
        if (U_FAILURE(e)) {
            std::fprintf(stderr, "%s: %s\n", name, u_errorName(e));
            return false;
        }
        auto* p = static_cast<const uint8_t*>(udata_getMemory(m));
        auto* ix = reinterpret_cast<const int32_t*>(p);
        int32_t type = ix[IxTrieType];
        int32_t transform = ix[IxTransform];
        std::string path = dir + "/" + name + ".txt";
        std::FILE* f = std::fopen(path.c_str(), "w");
        if (!f) {
            std::perror(path.c_str());
            udata_close(m);
            return false;
        }
        std::fprintf(f, "# %s from ICU %s, extracted %s by tools/dictionary_extract.cpp\n", name, version, date);
        std::fprintf(f, "# the licence of the list: ICU's LICENSE (NOTICE of SGCL)\n");
        long words = 0;
        if ((type & TrieTypeMask) == TrieTypeUChars) {
            UCharsTrie trie(reinterpret_cast<const char16_t*>(p + ix[IxTrieOffset]));
            UCharsTrie::Iterator it(trie, 0, e);
            while (it.next(e)) {
                std::fprintf(f, "%s\t%d\n", utf8_of(it.getString()).c_str(), (type & TrieHasValues) ? it.getValue() : 0);
                ++words;
            }
        } else {
            int32_t offset = transform & 0x1FFFFF;
            BytesTrie trie(p + ix[IxTrieOffset]);
            BytesTrie::Iterator it(trie, 0, e);
            while (it.next(e)) {
                const StringPiece& bytes = it.getString();
                std::string word;
                for (int32_t i = 0; i < bytes.length(); ++i) {
                    uint8_t b = uint8_t(bytes.data()[i]);
                    put_code_point(word, b == 0xFF ? 0x200D : b == 0xFE ? 0x200C : UChar32(offset + b));
                }
                std::fprintf(f, "%s\t%d\n", word.c_str(), (type & TrieHasValues) ? it.getValue() : 0);
                ++words;
            }
        }
        std::fclose(f);
        udata_close(m);
        std::fprintf(stderr, "%s: %ld words -> %s\n", name, words, path.c_str());
        return U_SUCCESS(e);
    }
}

int main(int argc, char** argv) {
    std::string dir = argc > 1 ? argv[1] : ".ucd/icu-dictionaries";
    char date[16];
    std::time_t now = std::time(nullptr);
    std::strftime(date, sizeof(date), "%Y-%m-%d", std::gmtime(&now));
    bool ok = true;
    for (const char* name : {"thaidict", "laodict", "khmerdict", "burmesedict", "cjdict"}) {
        ok = extract(name, dir, U_ICU_VERSION, date) && ok;
    }
    return ok ? 0 : 1;
}
