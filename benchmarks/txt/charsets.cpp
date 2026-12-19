//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Cost of the multi byte encodings of txt (DESIGN 538, [25]), per byte of
// UTF-8: a text decoded from and encoded to each of them.
//   charsets <decode|encode> <encoding> <file>
// The file is a UTF-8 text (golang.org/x/text's test data in the module
// cache: rashomon-utf-8.txt for the Japanese encodings, sunzi-bingfa-*-utf-8
// for the Chinese, unsu-joh-eun-nal-utf-8.txt for Korean); the text is
// repeated to 1 MB. Prints nanoseconds per byte of UTF-8. The reference is
// golang.org/x/text/encoding over the same file (a scratch module, not in
// the repository), measured the same way.
#include <benchmarks/common.h>
#include <sgcl/core.h>
#include <sgcl/txt.h>
#include <sgcl/txt/encodings/all.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace {
    using namespace sgcl;

    volatile size_t sink = 0;
}

int main(int argc, char** argv) {
    if (argc < 4 || !bench::has_variant(argv[1], {"decode", "encode"})) {
        std::fprintf(stderr, "usage: charsets <decode|encode> <encoding> <file>\n");
        return 2;
    }
    auto e = txt::encoding_from_name(string(argv[2]));
    if (!e) {
        std::fprintf(stderr, "charsets: no encoding called %s\n", argv[2]);
        return 2;
    }
    std::ifstream in(argv[3], std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    std::string one = ss.str(), raw;
    if (!in || one.empty()) {   // an empty sample would never fill the megabyte below
        std::fprintf(stderr, "charsets: cannot read a sample from %s\n", argv[3]);
        return 2;
    }
    while (raw.size() < (1u << 20)) {
        raw += one;
    }
    string text(raw.data(), raw.size());
    auto bytes = txt::encode(text, *e);
    bool decode = !std::strcmp(argv[1], "decode");
    auto pass = [&] {
        if (decode) {
            sink += txt::decode(bytes, *e).size();
        } else {
            sink += txt::encode(text, *e).size();
        }
    };
    for (int i = 0; i < 3; ++i) {
        pass();
    }
    size_t passes = 0;
    auto t0 = bench::Clock::now();
    double spent = 0;
    while (spent < 2.0) {
        pass();
        ++passes;
        spent = bench::seconds_since(t0);
    }
    std::printf("charsets %s %s bytes=%zu ns/byte=%.3f\n", argv[1], argv[2], raw.size(),
                spent / double(passes) / double(raw.size()) * 1e9);
    return 0;
}
