//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The PNG encoder on any image: the first bytes pick the pixel format, the
// size (up to 96 × 96), the zlib level and whether EXIF and an ICC profile
// come along; the rest are the pixels (repeated to fill the image, every
// byte written). The file must decode to the image (a cmyk8 image to its
// rgb8 conversion) with its metadata, and the stream's bytes must be the
// vector's. libpng reads the file too (tests/codec/fuzz/libpng_oracle.h,
// as the unit tests' oracle reads it: RGBA, 16 bits kept): it must take it,
// to the image's size and depth and the same pixels, in RGBA.
#include <sgcl/codec/codec.h>

#include <tests/codec/fuzz/libpng_oracle.h>
#include <tests/fuzz/memory.h>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace {
    using namespace sgcl;

    struct collect {
        using families = sgcl::families<io::family::writer>;

        vector<byte>* out;

        expected<size_t, io::error> write(span<const std::byte> b) {
            out->insert(out->end(), b.begin(), b.end());
            return b.size();
        }
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 5) {
        return 0;
    }
    const auto f = static_cast<codec::pixel_format>(data[0] % 9);
    const uint32_t w = 1 + data[1] % 96;
    const uint32_t h = 1 + data[2] % 96;
    const int levels[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, compress::level::huffman_only};
    const int level = levels[data[3] % 11];
    const bool meta = data[4] & 1;
    data += 5;
    size -= 5;
    codec::image picture(w, h, f);
    auto px = picture.pixels();
    for (size_t i = 0; i < px.size(); ++i) {
        px[i] = size ? std::byte(data[i % size]) : std::byte(i * 7);
    }
    if (meta) {
        auto& s = codec::detail::ImageAccess::state(picture);
        const size_t n = size / 2;
        s.exif.insert(s.exif.end(), reinterpret_cast<const byte*>(data), reinterpret_cast<const byte*>(data) + n);
        s.icc.insert(s.icc.end(), reinterpret_cast<const byte*>(data) + n, reinterpret_cast<const byte*>(data) + size);
    }
    vector<byte> file = codec::png::encode(picture, {.level = level});
    auto back = codec::png::decode(file);
    if (!back) {
        std::abort();
    }
    // the encoder's unit (tests/fuzz/memory_bounds.txt): the image it was
    // given, which a few bytes of the input size, the file it made and the
    // decoder's image of it
    sgcl_fuzz::output(px.size() + file.size() + back->pixels().size());
    const auto readable = f == codec::pixel_format::cmyk8 ? codec::pixel_format::rgb8 : f;
    codec::image expected_pixels = picture.convert(readable);
    if (back->format() != readable || back->width() != w || back->height() != h ||
        std::memcmp(back->pixels().data(), expected_pixels.pixels().data(), expected_pixels.pixels().size()) != 0) {
        std::abort();
    }
    // libpng's reading: the same pixels, as RGBA of the file's depth
    // (16-bit channels big-endian there, in the machine's order here)
    {
        std::vector<uint8_t> ref;
        uint32_t rw = 0, rh = 0;
        int depth = 0;
        const bool wide = readable == codec::pixel_format::gray16 || readable == codec::pixel_format::gray_alpha16 ||
                          readable == codec::pixel_format::rgb16 || readable == codec::pixel_format::rgba16;
        if (!sgcl_fuzz::libpng_decode(reinterpret_cast<const uint8_t*>(file.data()), file.size(), ref, rw, rh, depth) || rw != w || rh != h ||
            depth != (wide ? 16 : 8)) {
            std::abort();
        }
        const codec::image rgba = expected_pixels.convert(wide ? codec::pixel_format::rgba16 : codec::pixel_format::rgba8);
        auto q = rgba.pixels();
        if (q.size() != ref.size()) {
            std::abort();
        }
        for (size_t i = 0; i < ref.size(); i += wide ? 2 : 1) {
            if (wide) {
                uint16_t v;
                std::memcpy(&v, q.data() + i, 2);
                if (ref[i] != uint8_t(v >> 8) || ref[i + 1] != uint8_t(v)) {
                    std::abort();
                }
            } else if (ref[i] != uint8_t(q[i])) {
                std::abort();
            }
        }
    }
    const auto& s = codec::detail::ImageAccess::state(picture);
    if (back->exif().size() != s.exif.size() || back->icc().size() != s.icc.size() ||
        (s.exif.size() && std::memcmp(back->exif().data(), s.exif.data(), s.exif.size()) != 0) ||
        (s.icc.size() && std::memcmp(back->icc().data(), s.icc.data(), s.icc.size()) != 0)) {
        std::abort();
    }
    vector<byte> streamed;
    tracked_ptr<collect> c = make_tracked<collect>(&streamed);
    const bool written = bool(codec::png::encode(picture, io::writer(c), {.level = level}));
    sgcl_fuzz::output(streamed.size());
    if (!written || streamed.size() != file.size() ||
        std::memcmp(streamed.data(), file.data(), file.size()) != 0) {
        std::abort();
    }
    return 0;
}
