//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// PNG on any bytes: decoded in memory and through a stream fed in pieces of
// the size the last byte picks, the two alike (the same pixels, or an error
// of the same code); an image that decodes decodes again into the format
// the length picks (any of the 13), as the native one converted. Seeds: PngSuite files
// (seeds/png_decode/), the dictionary tests/fuzz/dict/png_decode.dict.
// Against libpng (the oracle of tools/codec_oracle.c, set up the same way:
// expanded to RGBA, 16 bits kept, interlace undone): a file both decode
// gives the same pixels (DESIGN 562).
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <tests/codec/fuzz/libpng_oracle.h>

#include <cstdlib>
#include <cstring>
#include <vector>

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
               std::memcmp(a.pixels().data(), b.pixels().data(), a.pixels().size()) == 0 &&
               a.exif().size() == b.exif().size() && a.icc().size() == b.icc().size() && a.orientation() == b.orientation();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    codec::decode_options o;
    o.limits.max_pixels = 1u << 22;
    o.limits.max_metadata = 1u << 20;
    const span<const std::byte> in(reinterpret_cast<const std::byte*>(data), size);
    auto whole = codec::png::decode(in, o);
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? 1 + data[size - 1] % 61u : 1);
    auto streamed = codec::png::decode(io::reader(p), o);
    if (bool(whole) != bool(streamed)) {
        std::abort();
    }
    if (!whole) {
        if (whole.error().code() != streamed.error().code()) {
            std::abort();
        }
        return 0;
    }
    sgcl_fuzz::output(whole->pixels().size() + streamed->pixels().size());   // what the library produced (tests/fuzz/memory.h)
    if (!same(*whole, *streamed)) {
        std::abort();
    }
    auto want = static_cast<codec::pixel_format>(size % 13);   // every format, the float ones too (Adam7 into 12 and 16 bytes a pixel)
    o.want = want;
    auto converted = codec::png::decode(in, o);
    sgcl_fuzz::output(converted ? 2 * converted->pixels().size() : 0);   // and convert()'s image of the same size
    if (!converted || !same(*converted, whole->convert(want))) {
        std::abort();
    }
    // libpng's pixels where libpng decodes the file too
    std::vector<uint8_t> ref;
    uint32_t w = 0, h = 0;
    int depth = 8;
    if (sgcl_fuzz::libpng_decode(data, size, ref, w, h, depth)) {
        if (w != whole->width() || h != whole->height()) {
            std::abort();
        }
        auto rgba = whole->convert(depth == 16 ? codec::pixel_format::rgba16 : codec::pixel_format::rgba8);
        auto px = rgba.pixels();
        if (px.size() != ref.size()) {
            std::abort();
        }
        for (size_t i = 0; i < ref.size(); i += depth / 8) {
            const uint16_t ours = depth == 16 ? uint16_t(uint8_t(px[i]) | uint8_t(px[i + 1]) << 8) : uint8_t(px[i]);
            const uint16_t theirs = depth == 16 ? uint16_t(ref[i] << 8 | ref[i + 1]) : ref[i];
            if (ours != theirs) {
                std::abort();
            }
        }
    }
    return 0;
}
