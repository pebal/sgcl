//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// gRPC-Web's parts of net::grpc on any bytes: the trailer frame's block of
// fields (detail::parse_web_trailer) and the -text body's decoder
// (detail::TextDecoder) fed in pieces the first byte sizes. What must hold:
// a block that parses, written again (web_trailer) and parsed, gives the
// same fields; text the decoder takes decodes to at most three bytes for
// every four characters, the same in pieces as whole; and any bytes put in
// -text form (web_text) decode back to themselves.
#include <sgcl/net/grpc.h>

#include <cstdint>
#include <string>

namespace {
    using namespace sgcl;
    namespace gd = sgcl::net::grpc::detail;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const size_t piece = size_t(data[0] % 16) + 1;
    const span<const byte> rest(reinterpret_cast<const byte*>(data + 1), size - 1);   // libFuzzer's bytes, read where they lie

    if (auto t = gd::parse_web_trailer(rest)) {
        auto framed = gd::web_trailer(*t);
        check(uint8_t(framed[0]) == gd::FlagTrailer);
        auto again = gd::parse_web_trailer(span<const byte>(framed.data() + gd::PrefixSize, framed.size() - gd::PrefixSize));
        check(again && again->size() == t->size());
        auto a = t->begin();
        auto b = again->begin();
        for (; a != t->end(); ++a, ++b) {
            check((*a).first == (*b).first && (*a).second == (*b).second);
        }
    }

    gd::TextDecoder whole;
    vector<byte> out_whole;
    const bool ok_whole = whole.feed(rest, out_whole);
    gd::TextDecoder parts;
    vector<byte> out_parts;
    bool ok_parts = true;
    for (size_t at = 0; at < rest.size() && ok_parts; at += piece) {
        const size_t k = rest.size() - at < piece ? rest.size() - at : piece;
        ok_parts = parts.feed(rest.subspan(at, k), out_parts);
    }
    check(ok_whole == ok_parts);
    if (ok_whole) {
        check(out_whole.size() == out_parts.size());
        check(out_whole.size() <= (rest.size() / 4 + 1) * 3);
        for (size_t i = 0; i < out_whole.size(); ++i) {
            check(out_whole[i] == out_parts[i]);
        }
    }

    auto text = gd::web_text(rest);
    gd::TextDecoder back;
    vector<byte> decoded;
    check(back.feed(text, decoded));
    check(back.pending() == 0 && decoded.size() == rest.size());
    for (size_t i = 0; i < rest.size(); ++i) {
        check(decoded[i] == rest[i]);
    }
    return 0;
}
