//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The progressive JPEG encoder and the scaled decoder on any pixels: the
// first bytes pick the pixel format, the size (up to 80 × 80), the quality,
// the subsampling and a max_size; the rest are the pixels. The progressive
// file must decode to the baseline file's pixels; both decoded at the
// max_size, from memory and from a stream, to the same image of the sides
// the scale gives.
#include <sgcl/codec/codec.h>
#include <sgcl/io/stream.h>

#include <cstdlib>
#include <cstring>

namespace {
    using namespace sgcl;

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
    const int quality = 1 + data[3] % 100;
    const auto sub = codec::jpeg::subsampling(data[4] % 3);
    const uint32_t max_size = data[5] % 90;
    data += 6;
    size -= 6;
    codec::image im(w, h, f);
    auto px = im.pixels();
    for (size_t i = 0; i < px.size(); ++i) {
        px[i] = size ? std::byte(data[i % size]) : std::byte(i * 13);
    }
    const vector<byte> base = *codec::jpeg::encode(im, {.quality = quality, .subsampling = sub});
    const vector<byte> prog = *codec::jpeg::encode(im, {.quality = quality, .subsampling = sub, .progressive = true});
    auto a = codec::jpeg::decode(base);
    auto b = codec::jpeg::decode(prog);
    check(a && b && same(*a, *b));
    auto sa = codec::jpeg::decode(base, {.max_size = max_size});
    auto sb = codec::jpeg::decode(prog, {.max_size = max_size});
    check(sa && sb && same(*sa, *sb));
    io::buffer in(prog);
    auto ss = codec::jpeg::decode(in, {.max_size = max_size});
    check(ss && same(*sa, *ss));
    check(std::max(sa->width(), sa->height()) >= std::min<uint32_t>(max_size, std::max(w, h)));
    return 0;
}
