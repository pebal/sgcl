//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Cost of the word and line boundaries by dictionary (DESIGN 538, [27]), per
// byte: word_breaks or line_breaks walked to the end of a text of Thai or of
// Chinese and Japanese words, repeated to `kb` kilobytes.
//   dictionary <words|lines> <thai|chinese|japanese> [kb]
// Prints nanoseconds per byte and the number of segments. The reference is
// ICU 78's BreakIterator over the same text (a scratch C++ program against
// Homebrew icu4c, not in the repository).
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/txt.h>
#include <sgcl/txt/dictionaries/all.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
    using namespace sgcl;

    volatile size_t sink = 0;

    const char* sample(const char* which) {
        if (!std::strcmp(which, "thai")) {
            return "ภาษาไทยเป็นภาษาที่ไม่มีช่องว่างระหว่างคำการตัดคำจึงต้องใช้พจนานุกรม";
        }
        if (!std::strcmp(which, "chinese")) {
            return "我们是中国人，我们爱和平。中文的词语之间没有空格，所以分词需要词典。";
        }
        return "私は東京に住んでいます。日本語の単語の間には空白がないので、辞書が必要です。";
    }
}

int main(int argc, char** argv) {
    if (argc < 3 || !bench::has_variant(argv[1], {"words", "lines"})
        || !bench::has_variant(argv[2], {"thai", "chinese", "japanese"})) {
        std::fprintf(stderr, "usage: dictionary <words|lines> <thai|chinese|japanese> [kb]\n");
        return 2;
    }
    size_t kb = argc > 3 ? (size_t)std::atoi(argv[3]) : 64;
    std::string raw;
    while (raw.size() < kb * 1024) {
        raw += sample(argv[2]);
    }
    string text(raw.data(), raw.size());
    bool words = !std::strcmp(argv[1], "words");
    auto pass = [&] {
        return words ? txt::word_breaks(text).count() : txt::line_breaks(text).count();
    };
    for (int i = 0; i < 3; ++i) {
        sink += pass();
    }
    size_t segments = pass();
    size_t passes = 0;
    auto t0 = bench::Clock::now();
    double spent = 0;
    while (spent < 2.0) {
        sink += pass();
        ++passes;
        spent = bench::seconds_since(t0);
    }
    std::printf("dictionary %s %s kb=%zu ns/byte=%.3f segments=%zu\n", argv[1], argv[2], kb,
                spent / double(passes) / double(raw.size()) * 1e9, segments);
    return 0;
}
