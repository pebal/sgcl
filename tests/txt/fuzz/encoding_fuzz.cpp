//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// txt::decode, encode and decoder over bytes from outside (DESIGN 538, [25]):
// the first byte chooses the encoding (every value of the enum, the multi
// byte ones with their tables) and a size of pieces (1 to 8 bytes, times
// one more for every 4 KB of the input, so that an input of up to 1 MB is
// fed in at most some 2000 pieces), the rest is decoded from a buffer of
// exactly its size. What must hold:
//   - the text decoded is valid UTF-8, and is the text strict decoding
//     gives whenever strict decoding finds nothing wrong (and then the
//     input held no U+FFFD that was not written as one);
//   - a decoder given the bytes in pieces of every size gives the text
//     decode gives in one piece, and strict decoding through it fails at
//     the same offset;
//   - a decoder copied in the middle of the stream (by construction, and by
//     assignment to one of another encoding) is a decoder of its own: the
//     copy given the rest gives the one-shot text, and so does the original
//     after it, or fed in turn with it (the owner's decision, DESIGN 605);
//   - the text encoded and decoded again is a text that encodes to the same
//     bytes (what an encoding cannot write is a '?', which stays one).
// Built with libFuzzer (tests/fuzz/run.sh tests/txt/fuzz/encoding_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/txt/encoding.h>
#include <sgcl/txt/encodings/all.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <string>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr uint8_t Encodings = uint8_t(txt::detail::FirstMultiByte + txt::detail::MultiByteCount);
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size == 0 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3)
        return 0;
    }
    auto e = txt::encoding(data[0] % Encodings);
    size_t piece = (1 + (data[0] >> 5)) * (1 + size / 4096);
    sgcl_fuzz::exact in(data + 1, size - 1);
    auto text = txt::decode(in.bytes(), e);
    check(utf8::valid(text.as_string_view()));
    auto strict = txt::decode(in.bytes(), e, txt::strict);
    if (strict) {
        check(*strict == text);
    }
    // in pieces; at a piece the input's last byte picks, the decoder is
    // copied (by construction) and assigned (to one of another encoding):
    // the copy given the rest of the pieces first, then the original, and
    // the assigned one a piece at a time in turn with the original — each is
    // a decoder of its own, so each gives the one-shot text
    txt::decoder d(e);
    std::string joined;
    size_t pieces = (in.size() + piece - 1) / piece;
    size_t split = pieces ? data[size - 1] % (pieces + 1) : 0;
    for (size_t at = 0, k = 0; at < in.size(); at += piece, ++k) {
        if (k == split) {
            txt::decoder copy = d;
            std::string rest;
            for (size_t r = at; r < in.size(); r += piece) {
                rest += copy.decode(in.bytes().subslice(r, piece)).as_string_view();
            }
            rest += copy.finish().as_string_view();
            check(joined + rest == text.as_string_view());
            txt::decoder assigned(txt::encoding::utf16be);
            assigned = d;
            std::string other = joined;
            for (size_t r = at; r < in.size(); r += piece) {
                other += assigned.decode(in.bytes().subslice(r, piece)).as_string_view();
                joined += d.decode(in.bytes().subslice(r, piece)).as_string_view();
            }
            other += assigned.finish().as_string_view();
            check(other == text.as_string_view());
            break;
        }
        joined += d.decode(in.bytes().subslice(at, piece)).as_string_view();
    }
    joined += d.finish().as_string_view();
    check(joined == text.as_string_view());
    txt::decoder s(e);
    bool failed = false;
    size_t failed_at = 0;
    for (size_t at = 0; at < in.size() && !failed; at += piece) {
        auto r = s.decode(in.bytes().subslice(at, piece), txt::strict);
        if (!r) {
            failed = true;
            failed_at = r.error().offset();
        }
    }
    if (!failed) {
        auto r = s.finish(txt::strict);
        if (!r) {
            failed = true;
            failed_at = r.error().offset();
        }
    }
    check(failed == !strict.has_value());
    if (failed) {
        check(failed_at == strict.error().offset());
    }
    // and back
    auto bytes = txt::encode(text, e);
    auto again = txt::decode(bytes, e);
    auto bytes_again = txt::encode(again, e);
    check(bytes == bytes_again);
    return 0;
}
