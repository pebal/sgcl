//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The APNG and palette encoders on any pixels: the first bytes pick the
// pixel format (any of the 13), the size (up to 48 × 48), the frames (1 to
// 6) and the palette's colors (0, or 2..256) and dithering; the rest are the
// pixels (each frame the bytes from another place). An animation must read
// back frame for frame as each frame's conversion to the file's format; a
// palette PNG must decode, and where the image has no more colors than the
// palette, to the image's rgba8 exactly; the stream's bytes the vector's.
// The memory mode's unit is what the harness made and the library produced
// (an encoder's harness, as png_encode's: tests/fuzz/memory_bounds.txt):
// the frames, the file, each frame read back, the stream, the palette file.
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>

#include <chrono>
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
    const uint32_t w = 1 + data[1] % 48, h = 1 + data[2] % 48;
    const unsigned count = 1 + data[3] % 6;
    const int colors = data[4] % 2 ? 0 : 2 + data[4] % 255;
    const bool dither = data[5] & 1;
    data += 6;
    size -= 6;
    vector<codec::frame> clip;
    for (unsigned k = 0; k < count; ++k) {
        codec::image im(w, h, f);
        auto px = im.pixels();
        for (size_t i = 0; i < px.size(); ++i) {
            px[i] = size ? std::byte(data[(i + k * 7) % size]) : std::byte(i * 13 + k);
        }
        clip.push_back({im, std::chrono::milliseconds(10 * k)});
    }
    // the animation
    auto file = codec::png::encode(clip.as_slice());
    check(bool(file));
    auto frames = codec::png::frames(*file);
    check(bool(frames));
    const auto fmt = codec::png::decode(*file)->format();
    for (unsigned k = 0; k < count; ++k) {
        auto n = frames->next();
        check(n && *n);
        const codec::image want = clip[k].picture.convert(fmt).convert((*n)->picture.format());
        check(std::memcmp((*n)->picture.pixels().data(), want.pixels().data(), want.pixels().size()) == 0);
        sgcl_fuzz::output(clip[k].picture.pixels().size() + (*n)->picture.pixels().size() + 2 * want.pixels().size());
    }
    sgcl_fuzz::output(2 * file->size());   // the file, and the stream's
    auto end = frames->next();
    check(end && !*end);
    vector<byte> streamed;
    tracked_ptr<collect> c = make_tracked<collect>(&streamed);
    check(codec::png::encode(clip.as_slice(), io::writer(c)) && streamed.size() == file->size() && std::memcmp(streamed.data(), file->data(), file->size()) == 0);
    // the palette of the first frame
    if (colors) {
        auto pal = codec::png::encode(clip[0].picture, {.colors = colors, .dither = dither});
        check(bool(pal));
        auto back = codec::png::decode(*pal, {.want = codec::pixel_format::rgba8});
        check(back && back->width() == w);
        sgcl_fuzz::output(pal->size() + back->pixels().size());
    }
    return 0;
}
