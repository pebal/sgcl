//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// xml::reader over a stream against xml::reader over the same bytes in
// memory, without an oracle: the stream comes in pieces of sizes the input
// picks, and whatever the pieces, the two give the same tokens (kind, name,
// local name, namespace, text, attributes), each from the same offset at the
// same depth, and end alike: at the end of the document both without an
// error, or both with the same error (code, offset, line, column, path and
// words). The input:
//   byte 0      bits 0-2: k, the number of piece sizes less one (1 to 8);
//               bit 3: max_depth 4 (else the default, 512)
//   bytes 1..k  the sizes of the pieces, taken in turn and again: a byte b
//               is b + 1 bytes below 192, else (b - 191) KB (up to 64 KB),
//               so that pieces fall at and across the stream buffer's
//               sizes (8 KB, then its size classes and pages)
//   the rest    the document
// options::max_token_size stays at its default (16 MB, past any input): it
// holds only a stream to its size, which a document in memory is not.
// Seeds: the XML of the documents, c14n and xpath corpora, each behind a
// header, and large ones (tests/fuzz/large_seeds.py); the dictionary
// tests/fuzz/dict/xml_stream.dict. The memory bound: memory_bounds.txt.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/xml_stream_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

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
    if (size < 2 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    const size_t k = 1 + (data[0] & 7);
    if (size < 1 + k) {
        return 0;
    }
    xml::options o;
    if (data[0] & 8) {
        o.max_depth = 4;
    }
    const uint8_t* doc = data + 1 + k;
    const size_t n = size - 1 - k;
    string text(std::string_view(reinterpret_cast<const char*>(doc), n));
    xml::reader whole(text, o);
    xml::reader streamed(io::reader(pieces{doc, n, data + 1, k}), o);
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
    }
    const auto& x = whole.last_error();
    const auto& y = streamed.last_error();
    check(x.has_value() == y.has_value());
    if (x) {
        check(*x == *y);
    }
    return 0;
}
