//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// xml::reader over a document whose declaration names a multi byte encoding
// of txt (sgcl/txt/encodings/, DESIGN 538 [25]: the reader decodes it through
// a txt::decoder that carries its state from piece to piece), as a stream in
// pieces against the same bytes in memory, without an oracle: whatever the
// pieces, the two give the same tokens (kind, names, text, attributes), each
// from the same offset at the same depth, every text valid UTF-8, and they
// end alike: both without an error, or both with the same error. The input:
//   byte 0      bits 0-2: k, the number of piece sizes less one (1 to 8);
//               bits 3-5: the encoding the declaration names (Shift_JIS,
//               EUC-JP, ISO-2022-JP, GBK, gb18030, Big5, EUC-KR, and the
//               seventh again as its alias windows-949)
//   bytes 1..k  the sizes of the pieces, taken in turn and again: a byte b
//               is b + 1 bytes below 192, else (b - 191) KB
//   the rest    the document after the declaration, in that encoding
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/xml_cjk_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>
#include <sgcl/txt/encodings/all.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    constexpr const char* Names[] = {
        "Shift_JIS", "EUC-JP", "ISO-2022-JP", "GBK", "gb18030", "Big5", "EUC-KR", "windows-949",
    };

    // The document's bytes in pieces of the sizes given, in turn
    struct pieces {
    public:
        using families = sgcl::families<io::family::reader>;

        const uint8_t* data;
        size_t size;
        const uint8_t* sizes;
        size_t count;
        size_t at = 0;
        size_t turn = 0;

        static size_t piece(uint8_t b) {
            return b < 192 ? size_t(b) + 1 : size_t(b - 191) << 10;
        }

        expected<size_t, io::error> read(span<std::byte> out) {
            size_t n = std::min({piece(sizes[turn % count]), out.size(), size - at});
            std::memcpy(out.data(), data + at, n);
            at += n;
            ++turn;
            return n;
        }
    };

    bool same(const xml::token& a, const xml::token& b) {
        if (a.type() != b.type() || a.name() != b.name() || a.local_name() != b.local_name() ||
            a.namespace_uri() != b.namespace_uri() || a.text() != b.text()) {
            return false;
        }
        auto x = a.attributes();
        auto y = b.attributes();
        if (x.size() != y.size()) {
            return false;
        }
        for (size_t i = 0; i < x.size(); ++i) {
            if (!(x[i] == y[i])) {
                return false;
            }
        }
        return true;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3)
        return 0;
    }
    const size_t k = 1 + (data[0] & 7);
    if (size < 1 + k) {
        return 0;
    }
    std::string doc = std::string("<?xml version=\"1.0\" encoding=\"") + Names[(data[0] >> 3) & 7] + "\"?>";
    doc.append(reinterpret_cast<const char*>(data) + 1 + k, size - 1 - k);
    string text(std::string_view(doc.data(), doc.size()));
    xml::reader whole(text);
    xml::reader streamed(io::reader(pieces{reinterpret_cast<const uint8_t*>(doc.data()), doc.size(), data + 1, k}));
    for (;;) {
        check(whole.offset() == streamed.offset());
        check(whole.depth() == streamed.depth());
        auto a = whole.next();
        auto b = streamed.next();
        check(a.has_value() == b.has_value());
        if (!a) {
            break;
        }
        check(same(*a, *b));
        check(utf8::valid(a->text().as_string_view()) && utf8::valid(a->name().as_string_view()));
    }
    const auto& x = whole.last_error();
    const auto& y = streamed.last_error();
    check(x.has_value() == y.has_value());
    if (x) {
        check(*x == *y);
    }
    return 0;
}
