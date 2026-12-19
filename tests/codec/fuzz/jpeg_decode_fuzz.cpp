//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// JPEG on any bytes: decoded in memory and through a stream fed in pieces
// of the size the last byte picks, the two alike (the same pixels and
// metadata, or an error of the same code); an image that decodes decodes
// again into the format the length picks, as the native one converted.
// Seeds: small files cjpeg made of every sampling, restart interval, color
// space and scan layout (progressive ones with successive approximation, a
// Motion-JPEG frame without DHT), with EXIF and ICC, and the tests' photo
// (tools/test_photo.py: photo.jpg, photo_fast.jpg and the seeds it makes of
// them) (seeds/jpeg_decode/); the dictionary tests/fuzz/dict/jpeg_decode.dict.
// Against libjpeg-turbo, set up as the unit tests hold the module to it
// bit for bit (tests/codec/fuzz/libjpeg_oracle.h: the integer IDCT, fancy
// upsampling, no block smoothing): a gray or three-component file both
// decode, libjpeg without a warning (no corrupt data it patched over),
// gives the same samples, every one (DESIGN 562; finding Q10, below:
// libjpeg-turbo held to its C code).
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <tests/codec/fuzz/libjpeg_oracle.h>

#include <algorithm>
#include <cstdio>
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
    auto whole = codec::jpeg::decode(in, o);
    tracked_ptr<pieces> p = make_tracked<pieces>(data, size, size ? 1 + data[size - 1] % 61u : 1);
    auto streamed = codec::jpeg::decode(io::reader(p), o);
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
    auto want = static_cast<codec::pixel_format>(size % 9);
    o.want = want;
    auto converted = codec::jpeg::decode(in, o);
    sgcl_fuzz::output(converted ? 2 * converted->pixels().size() : 0);   // and convert()'s image of the same size
    if (!converted || !same(*converted, whole->convert(want))) {
        std::abort();
    }
    // libjpeg-turbo's samples where it decodes the file cleanly
    std::vector<uint8_t> ref;
    uint32_t w = 0, h = 0;
    int channels = 0;
    if ((whole->format() == codec::pixel_format::gray8 || whole->format() == codec::pixel_format::rgb8) &&
        sgcl_fuzz::libjpeg_decode(data, size, ref, w, h, channels)) {
        if (w != whole->width() || h != whole->height() || size_t(channels) != codec::detail::bytes_per_pixel(whole->format())) {
            std::abort();
        }
        // the same samples, every one of them (finding quality-1 Q10): the
        // module's IDCT wraps its sums as libjpeg's C range limit wraps them,
        // and libjpeg-turbo is held to its C code (JSIMD_FORCENONE,
        // libjpeg_oracle.h): its SIMD IDCT's 16-bit lanes part
        // ways from the C code in a block whose output leaves [-512, 511]
        // (seeds/jpeg_decode/idct_past_range_*, dc_al13_past_int.jpg), which
        // the harness once exempted (libjpeg_wrap_mask), now compared whole
        if (whole->pixels().size() != ref.size() || std::memcmp(whole->pixels().data(), ref.data(), ref.size()) != 0) {
            std::abort();
        }
    }
    return 0;
}
