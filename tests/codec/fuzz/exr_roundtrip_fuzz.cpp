//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The OpenEXR encoder on any pixels: the first bytes pick the pixel format
// (any of the 13), the size (up to 80 × 80), the compression, tiles or
// scanlines and the tile's side; the rest are the pixels' bytes (NaNs,
// infinities and subnormals among the floats). The file must decode; to the
// image's half or float form bit for bit in the lossless compressions (NONE,
// RLE, ZIPS, ZIP, PIZ, PXR24 of halves) and, in the lossy ones, to a picture
// that PXR24 writes back the same, and in DWAA and DWAB (a level the fifth
// byte picks) to alpha exact; the stream's bytes must be the vector's.
// An encoder's memory follows its image, which a few bytes of input make
// (up to 80 x 80 x 16 B): the image, the file and the decoded image are
// reported as output (tests/fuzz/memory.h; memory_bounds.txt's row).
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <cstdlib>
#include <cstring>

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

    bool same(const codec::image& a, const codec::image& b) {
        return a.width() == b.width() && a.height() == b.height() && a.format() == b.format() &&
               std::memcmp(a.pixels().data(), b.pixels().data(), a.pixels().size()) == 0;
    }

    void check(bool ok) {
        if (!ok) {
            std::abort();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 6) {
        return 0;
    }
    const auto f = static_cast<codec::pixel_format>(data[0] % 13);
    const uint32_t w = 1 + data[1] % 80, h = 1 + data[2] % 80;
    const auto c = static_cast<codec::exr::compression>(data[3] % 10);
    const bool tiled = data[4] & 1;
    const uint32_t tile = 1 + (data[4] >> 1) % 40;
    const float level = float(data[5]) * 2.0f;
    data += 6;
    size -= 6;
    codec::image im(w, h, f);
    auto px = im.pixels();
    for (size_t i = 0; i < px.size(); ++i) {
        px[i] = size ? std::byte(data[i % size]) : std::byte(i * 13);
    }
    const codec::exr::options o{.compression = c, .tiled = tiled, .tile_size = tile, .dwa_level = level};
    auto file = codec::exr::encode(im, o);
    check(bool(file));
    auto back = codec::exr::decode(*file);
    check(bool(back) && back->width() == w && back->height() == h);
    sgcl_fuzz::output(px.size() + file->size() + back->pixels().size());
    const bool f32 = f == codec::pixel_format::rgb_f32 || f == codec::pixel_format::rgba_f32;
    const bool a = codec::detail::alpha(f);
    const auto native = f32 ? (a ? codec::pixel_format::rgba_f32 : codec::pixel_format::rgb_f32) : (a ? codec::pixel_format::rgba_f16 : codec::pixel_format::rgb_f16);
    using comp = codec::exr::compression;
    const bool lossy = (c == comp::pxr24 && f32) || c == comp::b44 || c == comp::b44a || c == comp::dwaa || c == comp::dwab;
    if (c == comp::dwaa || c == comp::dwab) {
        // alpha whole (run-length); the color lossy
        if (a) {
            const auto want = im.convert(native);
            const size_t n = size_t(w) * h, s = f32 ? 4 : 2;
            for (size_t i = 0; i < n; ++i) {
                check(std::memcmp(back->pixels().data() + (4 * i + 3) * s, want.pixels().data() + (4 * i + 3) * s, s) == 0);
            }
        }
    } else if (!lossy) {
        check(same(*back, im.convert(native)));
    } else if (c == comp::pxr24) {
        auto again = codec::exr::decode(*codec::exr::encode(*back, o));
        check(again && same(*again, *back));
    }
    vector<byte> streamed;
    tracked_ptr<collect> sink = make_tracked<collect>(&streamed);
    check(codec::exr::encode(im, io::writer(sink), o) && streamed.size() == file->size() && std::memcmp(streamed.data(), file->data(), file->size()) == 0);
    return 0;
}
