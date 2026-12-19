//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The WebP encoder on any image or animation: the first bytes pick the pixel
// format, the size (up to 48 × 48), the frames (1 to 3), lossless or lossy,
// the quality and the loop count; the rest are the pixels (repeated to fill
// every frame, each frame shifted so that frames differ in places, some
// frames repeated). The file must decode, frame by frame, to the canvases
// given (as rgba8): pixel for pixel when lossless; with the same alpha when
// lossy; the delays and the loop count as given, the stream's bytes the
// vector's. libwebp reads the file too: WebPAnimDecoder takes it, with the
// frames and the loop count given, each canvas the module's (an
// animation's within the error of libwebp's fixed-point blending, as
// webp_decode_fuzz holds it: one in alpha, about 255 / A in a color, equal
// where alpha is 0 on both sides by alpha alone), and a still image is
// WebPDecodeRGBA's bit for bit.
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>
#include <tests/fuzz/input.h>

#include <webp/decode.h>
#include <webp/demux.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    std::string pixels_of(const codec::image& im) {
        auto px = im.pixels();
        return std::string(reinterpret_cast<const char*>(px.data()), px.size());
    }

    // Our canvas against libwebp's: exact, or within the blend's error
    // (webp_decode_fuzz's near)
    bool near(const std::string& ours, const std::string& theirs, bool animated) {
        if (ours.size() != theirs.size()) {
            return false;
        }
        if (!animated) {
            return ours == theirs;
        }
        for (size_t p = 0; p < ours.size(); p += 4) {
            const auto* x = reinterpret_cast<const uint8_t*>(ours.data() + p);
            const auto* y = reinterpret_cast<const uint8_t*>(theirs.data() + p);
            if (std::memcmp(x, y, 4) == 0 || (x[3] == 0 && y[3] == 0)) {
                continue;
            }
            if (std::abs(int(x[3]) - int(y[3])) > 1) {
                return false;
            }
            const int a = std::max(1, std::min(int(x[3]), int(y[3])));
            for (int c = 0; c < 3; ++c) {
                if (std::abs(int(x[c]) - int(y[c])) > 1 + 255 / a) {
                    return false;
                }
            }
        }
        return true;
    }

    // libwebp's reading of the file: false when WebPAnimDecoder refuses it
    // or a frame; the canvases RGBA and the loop count
    bool libwebp(const slice<const byte>& file, std::vector<std::string>& canvases, uint32_t& loops, uint32_t& width, uint32_t& height) {
        sgcl_fuzz::unmetered off;   // libwebp's memory is not the library's (tests/fuzz/memory.h)
        WebPData wd = {reinterpret_cast<const uint8_t*>(file.data()), file.size()};
        WebPAnimDecoderOptions o;
        WebPAnimDecoderOptionsInit(&o);
        o.color_mode = MODE_RGBA;
        o.use_threads = 0;
        WebPAnimDecoder* d = WebPAnimDecoderNew(&wd, &o);
        if (!d) {
            return false;
        }
        WebPAnimInfo info;
        WebPAnimDecoderGetInfo(d, &info);
        width = info.canvas_width;
        height = info.canvas_height;
        loops = info.loop_count;
        const size_t canvas = size_t(width) * height * 4;
        bool all = true;
        while (WebPAnimDecoderHasMoreFrames(d)) {
            uint8_t* buf;
            int ts;
            if (!WebPAnimDecoderGetNext(d, &buf, &ts)) {
                all = false;
                break;
            }
            canvases.emplace_back(reinterpret_cast<const char*>(buf), canvas);
        }
        WebPAnimDecoderDelete(d);
        return all;
    }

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
    if (size < 6) {
        return 0;
    }
    const auto f = static_cast<codec::pixel_format>(data[0] % 9);
    const uint32_t w = 1 + data[1] % 48;
    const uint32_t h = 1 + data[2] % 48;
    const size_t count = 1 + data[3] % 3;
    const bool lossless = data[4] & 1;
    const bool animated = data[4] & 2;
    const bool repeat = data[4] & 4;
    const int quality = 1 + data[5] % 100;
    const uint32_t loops = data[4] >> 3;
    data += 6;
    size -= 6;
    vector<codec::frame> frames;
    for (size_t k = 0; k < count; ++k) {
        if (repeat && k > 0) {
            frames.push_back({frames[k - 1].picture, std::chrono::milliseconds(7 * int(k))});
            continue;
        }
        codec::image picture(w, h, f);
        auto px = picture.pixels();
        for (size_t i = 0; i < px.size(); ++i) {
            px[i] = size ? std::byte(data[(i + k * 5 * (i / 11 % 2)) % size]) : std::byte(i * 3 + k);
        }
        frames.push_back({picture, std::chrono::milliseconds(7 * int(k))});
    }
    const codec::webp::options o{.lossless = lossless, .quality = quality, .loop_count = loops};
    auto file = animated ? codec::webp::encode(frames, o) : codec::webp::encode(frames[0].picture, o);
    if (!file) {
        std::abort();
    }
    const sgcl_fuzz::exact held(file->data(), file->size());   // a buffer of exactly its size, which ASan watches
    auto back = codec::webp::frames(held.bytes());
    if (!back) {
        std::abort();
    }
    const size_t given = animated ? count : 1;
    std::vector<std::string> ours;
    for (size_t k = 0; k < given; ++k) {
        auto n = back->next();
        if (!n || !*n) {
            std::abort();
        }
        const codec::image want = frames[k].picture.convert(codec::pixel_format::rgba8);
        const codec::image got = (*n)->picture;
        if (got.width() != w || got.height() != h || got.format() != codec::pixel_format::rgba8) {
            std::abort();
        }
        ours.push_back(pixels_of(got));
        auto a = want.pixels(), b = got.pixels();
        if (lossless) {
            if (std::memcmp(a.data(), b.data(), a.size()) != 0) {
                std::abort();
            }
        } else {
            for (size_t i = 3; i < a.size(); i += 4) {
                if (a[i] != b[i]) {
                    std::abort();
                }
            }
        }
        if (animated && (*n)->delay.milliseconds() != int64_t(7 * k)) {
            std::abort();
        }
    }
    auto end = back->next();
    if (!end || *end) {
        std::abort();
    }
    if (animated && back->loop_count() != loops) {
        std::abort();
    }
    // libwebp's reading: the frames, canvases and loop count the module's
    {
        std::vector<std::string> theirs;
        uint32_t their_loops = 0, tw = 0, th = 0;
        if (!libwebp(held.bytes(), theirs, their_loops, tw, th) || tw != w || th != h || theirs.size() != given ||
            (animated && their_loops != loops)) {
            std::abort();
        }
        for (size_t k = 0; k < given; ++k) {
            if (!near(ours[k], theirs[k], animated)) {
                std::abort();
            }
        }
        if (!animated) {
            int sw = 0, sh = 0;
            sgcl_fuzz::unmetered off;
            uint8_t* rgba = WebPDecodeRGBA(reinterpret_cast<const uint8_t*>(held.bytes().data()), held.bytes().size(), &sw, &sh);
            const bool same = rgba && uint32_t(sw) == w && uint32_t(sh) == h &&
                              std::string(reinterpret_cast<const char*>(rgba), size_t(sw) * size_t(sh) * 4) == ours[0];
            WebPFree(rgba);
            if (!same) {
                std::abort();
            }
        }
    }
    vector<byte> streamed;
    tracked_ptr<collect> c = make_tracked<collect>(&streamed);
    auto s = animated ? codec::webp::encode(frames, io::writer(c), o) : codec::webp::encode(frames[0].picture, io::writer(c), o);
    if (!s || streamed.size() != file->size() || std::memcmp(streamed.data(), file->data(), file->size()) != 0) {
        std::abort();
    }
    return 0;
}
