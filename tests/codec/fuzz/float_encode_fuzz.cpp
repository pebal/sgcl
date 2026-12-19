//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The float formats on any pixels: the first bytes pick a float format, the
// size (up to 64 × 64) and the format and transfer of a conversion; the rest
// are the pixels' bytes (NaNs, infinities and subnormals among them). The
// conversion to every format must hold; PFM must give an rgb_f32 image back
// bit for bit (of the float image's rgb_f32 conversion); Radiance must read
// back to a picture that writes back the same; PNG and TIFF must give the
// image's 16-bit conversion; the stream's bytes must be the vector's.
// The memory mode's unit is what the harness made and the library produced
// (an encoder's harness, as png_encode's: tests/fuzz/memory_bounds.txt):
// the image, its conversions, each file and each image read back.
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
    if (size < 5) {
        return 0;
    }
    const auto f = static_cast<codec::pixel_format>(9 + data[0] % 4);
    const uint32_t w = 1 + data[1] % 64, h = 1 + data[2] % 64;
    const auto to = static_cast<codec::pixel_format>(data[3] % 13);
    const auto t = static_cast<codec::transfer>(data[4] & 1);
    data += 5;
    size -= 5;
    codec::image im(w, h, f);
    auto px = im.pixels();
    for (size_t i = 0; i < px.size(); ++i) {
        px[i] = size ? std::byte(data[i % size]) : std::byte(i * 13);
    }
    // a conversion there and, from an integer format, back
    codec::image there = im.convert(to, t);
    check(there.width() == w && there.format() == to);
    codec::image back = there.convert(f, t);
    check(back.format() == f);
    // PFM: the floats as they are
    const codec::image f32 = im.convert(codec::pixel_format::rgb_f32);
    vector<byte> pfm = codec::pnm::encode(im);
    auto pfm_back = codec::pnm::decode(pfm);
    check(pfm_back && same(*pfm_back, f32));
    // Radiance: a picture read writes back as it was
    vector<byte> hdr = codec::hdr::encode(im);
    auto first = codec::hdr::decode(hdr);
    check(first && first->width() == w && first->height() == h);
    auto second = codec::hdr::decode(codec::hdr::encode(*first));
    check(second && same(*first, *second));
    vector<byte> streamed;
    tracked_ptr<collect> c = make_tracked<collect>(&streamed);
    check(codec::hdr::encode(im, io::writer(c)) && streamed.size() == hdr.size() && std::memcmp(streamed.data(), hdr.data(), hdr.size()) == 0);
    // PNG and TIFF: 16 bits a channel, sRGB
    const auto deep = codec::detail::alpha(f) ? codec::pixel_format::rgba16 : codec::pixel_format::rgb16;
    const codec::image want = im.convert(deep);
    auto png_file = codec::png::encode(im);
    auto png = codec::png::decode(*png_file);
    check(png && same(*png, want));
    auto tiff_file = codec::tiff::encode(im);
    auto tiff = codec::tiff::decode(*tiff_file);
    check(tiff && same(*tiff, want));
    sgcl_fuzz::output(px.size() + there.pixels().size() + back.pixels().size() + f32.pixels().size() + pfm.size() + pfm_back->pixels().size() +
                      2 * hdr.size() + first->pixels().size() + second->pixels().size() + streamed.size() + want.pixels().size() +
                      png_file->size() + png->pixels().size() + tiff_file->size() + tiff->pixels().size());
    return 0;
}
