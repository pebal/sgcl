//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// APNG on any bytes: the first byte picks the format asked for (the file's
// own or one of the 13); png::frames from memory (the bytes with their
// owner, and the same bytes through the span form, which copies them; DESIGN
// 1011) and from a stream fed in pieces of the size the last byte picks,
// every frame read from each, the three alike frame by frame (the same
// canvases, or an error of the same code at the same frame). Seeds:
// animations of the module and of ffmpeg, a still PNG (seeds/apng_frames/).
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
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    const unsigned want = data[0] % 15;
    ++data;
    --size;
    codec::decode_options o;
    o.limits.max_pixels = 1u << 18;
    o.limits.max_metadata = 1u << 16;
    if (want < 13) {
        o.want = codec::pixel_format(want);
    }
    const sgcl_fuzz::exact input(data, size);   // the owner the kept slice holds (DESIGN 825, 832)
    const slice<const std::byte> in = input.bytes();
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? 1 + data[size - 1] % 61u : 1);
    auto a = codec::png::frames(in, o);
    auto b = codec::png::frames(io::reader(p), o);
    auto c = codec::png::frames(span<const std::byte>(in.data(), in.size()), o);   // the span form: the same bytes, copied
    if (bool(a) != bool(b) || (!a && a.error().code() != b.error().code())) {
        std::abort();
    }
    if (bool(a) != bool(c) || (!a && a.error().code() != c.error().code())) {
        std::abort();
    }
    if (!a) {
        return 0;
    }
    auto same = [](const codec::image& i, const codec::image& j) {
        return i.width() == j.width() && i.height() == j.height() && i.format() == j.format() &&
               std::memcmp(i.pixels().data(), j.pixels().data(), i.pixels().size()) == 0;
    };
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
        const codec::image& i = (*x)->picture;
        const codec::image& j = (*y)->picture;
        const codec::image& l = (*z)->picture;
        sgcl_fuzz::output(i.pixels().size() + j.pixels().size() + l.pixels().size());   // what the library produced (tests/fuzz/memory.h)
        if (!same(i, j) || !same(i, l) || (*x)->delay != (*z)->delay) {
            std::abort();
        }
    }
    return 0;
}
