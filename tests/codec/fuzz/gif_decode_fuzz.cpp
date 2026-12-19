//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// GIF on any bytes: every frame read from memory (the bytes with their owner,
// and the same bytes through the span form, which copies them; DESIGN 1011)
// and through a stream fed in pieces of the size the last byte picks, the
// three alike frame by frame (the same pixels, delays and loop count, or an
// error of the same code at the same frame); decode's image the first frame. At most 64 frames a file.
// Seeds: giflib's pictures, Go's testdata and animations of every disposal
// (seeds/gif_decode/); the dictionary tests/fuzz/dict/gif_decode.dict.
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>
#include <tests/fuzz/input.h>

#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;

    struct pieces {
        using families = sgcl::families<io::family::reader>;

        const uint8_t* data;
        size_t size;
        size_t step;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            size_t n = std::min({step, b.size(), size - at});
            std::memcpy(b.data(), data + at, n);
            at += n;
            return n;
        }
    };

    bool same(const codec::image& a, const codec::image& b) {
        return a.width() == b.width() && a.height() == b.height() && a.format() == b.format() &&
               std::memcmp(a.pixels().data(), b.pixels().data(), a.pixels().size()) == 0;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    codec::decode_options o;
    o.limits.max_pixels = 1u << 20;
    const sgcl_fuzz::exact input(data, size);   // the owner the kept slice holds (DESIGN 825, 832)
    const slice<const std::byte> in = input.bytes();
    auto a = codec::gif::frames(in, o);
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? 1 + data[size - 1] % 61u : 1);
    auto b = codec::gif::frames(io::reader(p), o);
    auto c = codec::gif::frames(span<const std::byte>(in.data(), in.size()), o);   // the span form: the same bytes, copied
    if (bool(a) != bool(b) || bool(a) != bool(c)) {
        std::abort();
    }
    if (!a) {
        if (a.error().code() != b.error().code() || a.error().code() != c.error().code()) {
            std::abort();
        }
        return 0;
    }
    if (a->width() != b->width() || a->height() != b->height() || a->width() != c->width() || a->height() != c->height()) {
        std::abort();
    }
    auto first = codec::gif::decode(in, o);
    sgcl_fuzz::output(first ? first->pixels().size() : 0);   // what the library produced (tests/fuzz/memory.h)
    for (int k = 0; k < 64; ++k) {
        auto x = a->next();
        auto y = b->next();
        auto z = c->next();
        if (bool(x) != bool(y) || bool(x) != bool(z)) {
            std::abort();
        }
        if (!x) {
            if (x.error().code() != y.error().code() || x.error().code() != z.error().code()) {
                std::abort();
            }
            break;
        }
        if (bool(*x) != bool(*y) || bool(*x) != bool(*z)) {
            std::abort();
        }
        if (!*x) {
            break;
        }
        sgcl_fuzz::output((*x)->picture.pixels().size() + (*y)->picture.pixels().size() + (*z)->picture.pixels().size());
        if (!same((*x)->picture, (*y)->picture) || (*x)->delay != (*y)->delay || !same((*x)->picture, (*z)->picture) ||
            (*x)->delay != (*z)->delay) {
            std::abort();
        }
        if (k == 0 && (!first || !same(*first, (*x)->picture))) {
            std::abort();
        }
    }
    if (a->loop_count() != b->loop_count() || a->loop_count() != c->loop_count()) {
        std::abort();
    }
    return 0;
}
