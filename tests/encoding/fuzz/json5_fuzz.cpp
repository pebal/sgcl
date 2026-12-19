//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// json::options' comments, trailing_commas and json5 on any text. The first
// byte picks the options; the rest is the text, translated over libFuzzer's
// own buffer of exactly its size (ASan sees a read past it). What must hold:
// comments and trailing commas alone translate byte for byte, every line
// break kept; an error is at a place within the text; a value read writes
// strict JSON that reads back to the same value; the reader of a stream in
// pieces reads what the text reads, or fails as well, within the text,
// from a synchronous source and (bit 3 of the first byte) from one with
// async_read alone.
// Built with libFuzzer (tests/fuzz/run.sh tests/encoding/fuzz/json5_fuzz.cpp)
// or replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/encoding/encoding.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    using namespace sgcl::encoding;

    class dribble final : public io::mixin::reader<dribble> {
    public:
        using families = sgcl::families<io::family::reader>;

    public:
        dribble(const uint8_t* p, size_t n, size_t piece) : _p(p), _n(n), _piece(piece) {}

        expected<size_t, io::error> read(span<byte> out) {
            size_t k = std::min({out.size(), _piece, _n - _at});
            std::memcpy(out.data(), _p + _at, k);
            _at += k;
            return k;
        }

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            co_return read(out);
        }

    private:
        const uint8_t* _p;
        size_t _n;
        size_t _piece;
        size_t _at = 0;
    };

    // The same bytes from a source with the asynchronous half alone: its
    // synchronous read is io's bounce, which the reader of a stream reads
    // around (DESIGN 836): the relaxed source reads it whole through the
    // async form once
    struct async_dribble {
        using families = sgcl::families<io::family::reader>;

        const uint8_t* p;
        size_t n;
        size_t piece;
        size_t at = 0;

        async::task<expected<size_t, io::error>> async_read(slice<byte> out) {
            size_t k = std::min({out.size(), piece, n - at});
            if (k) {
                std::memcpy(out.data(), p + at, k);
            }
            at += k;
            co_return k;
        }
    };

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1 || size > (size_t(1) << 20)) {   // inputs up to 1 MiB (DESIGN 566 point 3: SGCL_FUZZ_MAX_LEN reaches them)
        return 0;
    }
    json::options o;
    o.comments = data[0] & 1;
    o.trailing_commas = data[0] & 2;
    o.json5 = data[0] & 4;
    if (!o.comments && !o.trailing_commas && !o.json5) {
        o.json5 = true;
    }
    const std::string_view in(reinterpret_cast<const char*>(data + 1), size - 1);
    // the translation over the exact buffer
    std::string strict;
    encoding::detail::JsonOffsetMap map;
    error failed;
    const encoding::detail::JsonRelaxedMode mode{o.comments || o.json5, o.trailing_commas || o.json5, o.json5};
    const bool translated = encoding::detail::json_relax(in, mode, strict, map, failed);
    if (translated && !o.json5) {
        check(strict.size() == in.size());
        check(std::count(strict.begin(), strict.end(), '\n') == std::count(in.begin(), in.end(), '\n'));
        check(map.points.empty());
    }
    if (!translated) {
        check(failed.offset() <= in.size());
    }
    // the public reading of the same text
    const string text(in);
    auto v = json::parse(text, o);
    if (!translated) {
        check(!v && v.error().code() == failed.code() && v.error().offset() == failed.offset());
    }
    if (v) {
        auto written = v->to_string();
        auto back = json::parse(written);
        check(back && *back == *v);
    } else {
        check(v.error().offset() <= in.size());
    }
    // bit 3 of the first byte: the stream from a source with async_read
    // alone (streaming == one-shot over io's bounce too)
    io::reader stream = (data[0] & 8) ? io::reader(make_tracked<async_dribble>(async_dribble{data + 1, size - 1, size_t(1) + data[0] % 5})) : io::reader(make_tracked<dribble>(data + 1, size - 1, 1 + data[0] % 5));
    auto s = json::parse(stream, o);
    check(bool(s) == bool(v));
    if (v) {
        check(*s == *v);
    } else {
        // the place may differ where strict JSON's reader of a stream and
        // its parser of a text differ (a reader weighs a deep nesting
        // before a bad byte inside it): within the text, as both are
        check(s.error().offset() <= in.size());
    }
    return 0;
}
