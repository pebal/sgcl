//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The GIF encoder on any image or animation: the first bytes pick the pixel
// format, the size (up to 64 × 64), the frames (1 to 4), the colors (2 to
// 256), dithering and the loop count; the rest are the pixels (repeated to
// fill every frame, each frame shifted so that frames differ in places).
// The file must decode, frame by frame, to the canvases given as GIF shows
// them (alpha below 128 transparent): pixel for pixel where a frame has no
// more colors than the palette holds, else with the same transparent
// pixels and no more colors than asked; the loop count and the delays as
// given, and the stream's bytes the vector's. giflib reads the file too
// (DGifSlurp, the frames put on the canvas here as GIF89a's disposal
// methods say, the background transparent as the module and browsers show
// it): it must take it, with the screen's size, the frames, their delays
// and the NETSCAPE2.0 loop count given, each canvas the module's pixel for
// pixel.
#include <sgcl/codec/codec.h>
#include <tests/fuzz/memory.h>
#include <tests/fuzz/input.h>

#include <gif_lib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    [[noreturn]] void fail(const char* what) {
        std::fprintf(stderr, "gif_encode_fuzz: %s\n", what);
        std::abort();
    }

    struct gif_memory {
        const uint8_t* data;
        size_t size;
        size_t at = 0;
    };

    // giflib's reading of the file: the canvases RGBA (each frame drawn
    // over the last canvas, its transparent index leaving it; then disposal
    // 2 clears the frame's rectangle to transparent, 3 restores the canvas
    // from before the frame), the delays (1/100 s) and the plays as
    // frames::loop_count counts them (NETSCAPE2.0's count is of the loops
    // after the first play, 0 forever; one play without the block); false
    // when giflib refuses the file or a pixel names a color its map does not
    // hold
    bool giflib(const slice<const byte>& file, uint32_t& width, uint32_t& height, std::vector<std::string>& canvases, std::vector<int>& delays, long& loops) {
        sgcl_fuzz::unmetered off;   // giflib's memory is not the library's (tests/fuzz/memory.h)
        gif_memory in{reinterpret_cast<const uint8_t*>(file.data()), file.size()};
        int err = 0;
        GifFileType* g = DGifOpen(&in, [](GifFileType* f, GifByteType* b, int n) -> int {
            auto* m = static_cast<gif_memory*>(f->UserData);
            const size_t k = std::min(size_t(n), m->size - m->at);
            std::memcpy(b, m->data + m->at, k);
            m->at += k;
            return int(k);
        }, &err);
        if (!g) {
            return false;
        }
        bool ok = DGifSlurp(g) == GIF_OK && g->SWidth > 0 && g->SHeight > 0;
        width = uint32_t(g->SWidth);
        height = uint32_t(g->SHeight);
        loops = 1;
        const size_t cw = width, ch = height;
        std::string canvas(ok ? cw * ch * 4 : 0, '\0');
        for (int i = 0; ok && i < g->ImageCount; ++i) {
            const SavedImage& im = g->SavedImages[i];
            for (int e = 0; e + 1 < im.ExtensionBlockCount; ++e) {
                const ExtensionBlock& a = im.ExtensionBlocks[e];
                const ExtensionBlock& b = im.ExtensionBlocks[e + 1];
                if (a.Function == APPLICATION_EXT_FUNC_CODE && a.ByteCount == 11 && std::memcmp(a.Bytes, "NETSCAPE2.0", 11) == 0 &&
                    b.Function == CONTINUE_EXT_FUNC_CODE && b.ByteCount >= 3 && b.Bytes[0] == 1) {
                    const long n = long(b.Bytes[1]) | long(b.Bytes[2]) << 8;
                    loops = n == 0 ? 0 : n + 1;
                }
            }
            GraphicsControlBlock gcb{};
            gcb.TransparentColor = NO_TRANSPARENT_COLOR;
            DGifSavedExtensionToGCB(g, i, &gcb);
            const ColorMapObject* map = im.ImageDesc.ColorMap ? im.ImageDesc.ColorMap : g->SColorMap;
            if (!map) {
                ok = false;
                break;
            }
            const std::string before = canvas;
            const size_t left = size_t(im.ImageDesc.Left), top = size_t(im.ImageDesc.Top);
            const size_t fw = size_t(im.ImageDesc.Width), fh = size_t(im.ImageDesc.Height);
            for (size_t y = 0; y < fh && ok; ++y) {
                for (size_t x = 0; x < fw; ++x) {
                    const int c = im.RasterBits[y * fw + x];
                    if (c >= map->ColorCount) {
                        ok = false;
                        break;
                    }
                    if (c == gcb.TransparentColor || left + x >= cw || top + y >= ch) {
                        continue;
                    }
                    char* p = canvas.data() + ((top + y) * cw + left + x) * 4;
                    p[0] = char(map->Colors[c].Red);
                    p[1] = char(map->Colors[c].Green);
                    p[2] = char(map->Colors[c].Blue);
                    p[3] = char(255);
                }
            }
            canvases.push_back(canvas);
            delays.push_back(gcb.DelayTime);
            if (gcb.DisposalMode == DISPOSE_BACKGROUND) {
                for (size_t y = top; y < std::min(top + fh, ch); ++y) {
                    for (size_t x = left; x < std::min(left + fw, cw); ++x) {
                        std::memset(canvas.data() + (y * cw + x) * 4, 0, 4);
                    }
                }
            } else if (gcb.DisposalMode == DISPOSE_PREVIOUS) {
                canvas = before;
            }
        }
        DGifCloseFile(g, &err);
        return ok;
    }

    struct collect {
        using families = sgcl::families<io::family::writer>;

        vector<byte>* out;

        expected<size_t, io::error> write(span<const std::byte> b) {
            out->insert(out->end(), b.begin(), b.end());
            return b.size();
        }
    };

    // The frame as GIF shows it, rgba8
    codec::image shown(const codec::image& im) {
        codec::image out = im.convert(codec::pixel_format::rgba8);
        auto px = out.pixels();
        for (size_t i = 0; i < px.size(); i += 4) {
            if (uint8_t(px[i + 3]) < 128) {
                px[i] = px[i + 1] = px[i + 2] = px[i + 3] = std::byte(0);
            } else {
                px[i + 3] = std::byte(255);
            }
        }
        return out;
    }

    size_t colors_of(const codec::image& rgba, bool& transparent) {
        std::set<uint32_t> s;
        transparent = false;
        auto px = rgba.pixels();
        for (size_t i = 0; i < px.size(); i += 4) {
            uint32_t v;
            std::memcpy(&v, px.data() + i, 4);
            if (v == 0) {
                transparent = true;
            } else {
                s.insert(v);
            }
        }
        return s.size();
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 6) {
        return 0;
    }
    const auto f = static_cast<codec::pixel_format>(data[0] % 9);
    const uint32_t w = 1 + data[1] % 64;
    const uint32_t h = 1 + data[2] % 64;
    const size_t count = 1 + data[3] % 4;
    const int colors = 2 + data[4] % 255;
    const bool dither = data[5] & 1;
    const bool animated = data[5] & 2;
    const uint32_t loops = data[5] >> 2;
    data += 6;
    size -= 6;
    vector<codec::frame> frames;
    for (size_t k = 0; k < count; ++k) {
        codec::image picture(w, h, f);
        auto px = picture.pixels();
        for (size_t i = 0; i < px.size(); ++i) {
            px[i] = size ? std::byte(data[(i + k * 7 * (i / 13 % 2)) % size]) : std::byte(i * 7 + k);
        }
        frames.push_back({picture, std::chrono::milliseconds(10 * int(k))});
    }
    const codec::gif::options o{.colors = colors, .dither = dither, .loop_count = loops};
    auto file = animated ? codec::gif::encode(frames, o) : codec::gif::encode(frames[0].picture, o);
    if (!file) {
        std::abort();
    }
    // the encoder's unit (tests/fuzz/memory_bounds.txt): the frames made for
    // it, which a few bytes of the input size, and the file it made
    for (size_t k = 0; k < count; ++k) {
        sgcl_fuzz::output(frames[k].picture.pixels().size());
    }
    sgcl_fuzz::output(file->size());
    const sgcl_fuzz::exact held(file->data(), file->size());   // a buffer of exactly its size, which ASan watches
    auto back = codec::gif::frames(held.bytes());
    if (!back) {
        std::abort();
    }
    const size_t given = animated ? count : 1;
    bool all_exact = true;   // every frame so far within the palette: the canvas as given
    std::vector<std::string> ours;
    for (size_t k = 0; k < given; ++k) {
        auto n = back->next();
        if (!n || !*n) {
            std::abort();
        }
        const codec::image want = shown(frames[k].picture);
        const codec::image& got = (*n)->picture;
        if (got.width() != w || got.height() != h || got.format() != codec::pixel_format::rgba8) {
            std::abort();
        }
        sgcl_fuzz::output(got.pixels().size());   // and the decoder's frames
        ours.emplace_back(reinterpret_cast<const char*>(got.pixels().data()), got.pixels().size());
        bool transparent = false;
        const size_t distinct = colors_of(want, transparent);
        all_exact = all_exact && distinct + (transparent ? 1 : 0) <= size_t(colors);
        if (all_exact) {
            if (std::memcmp(got.pixels().data(), want.pixels().data(), want.pixels().size()) != 0) {
                std::abort();
            }
        } else {
            // the transparent pixels where given; a canvas of one frame
            // with no more colors than asked (a later one shows the
            // palettes of several)
            auto a = want.pixels(), b = got.pixels();
            for (size_t i = 3; i < a.size(); i += 4) {
                if ((a[i] == std::byte(0)) != (b[i] == std::byte(0))) {
                    std::abort();
                }
            }
            bool t = false;
            if (k == 0 && colors_of(got, t) > size_t(colors)) {
                std::abort();
            }
        }
        if (animated && (*n)->delay.milliseconds() != int64_t(10 * k)) {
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
    // giflib's reading: the module's canvases, delays and loop count
    {
        uint32_t gw = 0, gh = 0;
        std::vector<std::string> theirs;
        std::vector<int> delays;
        long their_loops = 1;
        if (!giflib(held.bytes(), gw, gh, theirs, delays, their_loops)) {
            fail("giflib refuses the file");
        }
        if (gw != w || gh != h || theirs.size() != given || (animated && their_loops != long(loops))) {
            fail("giflib reads another size, count of frames or loop count");
        }
        for (size_t k = 0; k < given; ++k) {
            if (theirs[k] != ours[k]) {
                fail("a canvas unlike giflib's");
            }
            if (animated && delays[k] != int(k)) {
                fail("a delay unlike giflib's");
            }
        }
    }
    vector<byte> streamed;
    tracked_ptr<collect> c = make_tracked<collect>(&streamed);
    auto s = animated ? codec::gif::encode(frames, io::writer(c), o) : codec::gif::encode(frames[0].picture, io::writer(c), o);
    sgcl_fuzz::output(streamed.size());
    if (!s || streamed.size() != file->size() || std::memcmp(streamed.data(), file->data(), file->size()) != 0) {
        std::abort();
    }
    return 0;
}
