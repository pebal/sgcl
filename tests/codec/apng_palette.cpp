//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: APNG (png::frames, decode_frames, png::encode of an animation) and
// the palette PNG (png::options::colors). Animations written here read back
// frame for frame, and by ffmpeg (Homebrew's, its apng demuxer composing the
// frames) as here; ffmpeg's own APNG files (every frame whole, and of
// rectangles with blend and dispose) read as ffmpeg reads them; hand-made
// APNGs of every dispose and blend, of a default image that is not a frame,
// of 16-bit samples; malformed sequences and rectangles. Palettes: exact for
// an image of few colors (every alpha kept, tRNS of the translucent entries
// alone, 1/2/4/8 bits), quantized for one of many (read by ffmpeg as here),
// the sizes against truecolor.
#include <tests/codec/oracle.h>
#include <sgcl/hash/crc32.h>
#include <src/codec/detail/quantize.h>   // the quantizer read (the library's, DESIGN 571)
#include <tests/common/held_window.h>
#include <tests/common/plain_bytes.h>

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;
using namespace std::chrono_literals;

namespace {
    std::string scratch(const std::string& name) {
        return (scratch_path("sgcl_codec_apng_tests") / name).string();
    }

    std::string save_bytes(const std::string& name, const vector<byte>& data) {
        const std::string path = scratch(name);
        std::ofstream(path, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        return path;
    }

    std::string pixels_of(const codec::image& im) {
        return std::string(reinterpret_cast<const char*>(im.pixels().data()), im.pixels().size());
    }

    bool have_ffmpeg() {
        static const bool yes = have_program("ffmpeg");
        return yes;
    }

    // every frame ffmpeg composes of a file, rgba8 one after another
    std::optional<std::string> ffmpeg_frames(const std::string& path) {
        return run_text("ffmpeg -v error -i '" + path + "' -fps_mode passthrough -f rawvideo -pix_fmt rgba -");
    }

    codec::image canvas_of(uint32_t w, uint32_t h, int k) {
        codec::image im(w, h, pixel_format::rgba8);
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const bool moving = x >= uint32_t(k) * 3 && x < uint32_t(k) * 3 + 6 && y > 4 && y < 12;
                im.row(y)[4 * x] = byte(moving ? 255 : x * 4);
                im.row(y)[4 * x + 1] = byte(y * 8);
                im.row(y)[4 * x + 2] = byte(moving ? 0 : 128);
                im.row(y)[4 * x + 3] = byte(x < 2 ? 0 : x < 4 ? 128 : 255);
            }
        }
        return im;
    }

    vector<codec::image> read_all(codec::frames f, std::vector<int64_t>* delays = nullptr) {
        vector<codec::image> out;
        for (;;) {
            auto n = f.next();
            if (!n) {
                ADD_FAILURE() << n.error().message().c_str();
                return out;
            }
            if (!*n) {
                return out;
            }
            out.push_back((*n)->picture);
            if (delays) {
                delays->push_back(duration((*n)->delay).milliseconds());
            }
        }
    }

    // chunk writing for hand-made files
    void be32(std::string& s, uint32_t v) {
        s += char(v >> 24);
        s += char(v >> 16);
        s += char(v >> 8);
        s += char(v);
    }

    void chunk(std::string& out, const char* type, const std::string& body) {
        be32(out, uint32_t(body.size()));
        const std::string tb = std::string(type, 4) + body;
        out += tb;
        be32(out, hash::crc32::of(span<const byte>(reinterpret_cast<const byte*>(tb.data()), tb.size())));
    }

    // the IDAT data (zlib) of an rgba8 image, from the module's own PNG
    std::string zdata(const codec::image& im) {
        const vector<byte> png = codec::png::encode(im.convert(pixel_format::rgba8));
        const std::string s(reinterpret_cast<const char*>(png.data()), png.size());
        std::string z;
        for (size_t at = 8; at + 12 <= s.size();) {
            const uint32_t n = uint32_t(uint8_t(s[at])) << 24 | uint32_t(uint8_t(s[at + 1])) << 16 | uint32_t(uint8_t(s[at + 2])) << 8 | uint8_t(s[at + 3]);
            if (s.compare(at + 4, 4, "IDAT") == 0) {
                z += s.substr(at + 8, n);
            }
            at += 12 + n;
        }
        return z;
    }

    std::string fctl(uint32_t seq, uint32_t w, uint32_t h, uint32_t x, uint32_t y, uint16_t num, uint16_t den, uint8_t dispose, uint8_t blend) {
        std::string b;
        be32(b, seq);
        be32(b, w);
        be32(b, h);
        be32(b, x);
        be32(b, y);
        b += char(num >> 8);
        b += char(num);
        b += char(den >> 8);
        b += char(den);
        b += char(dispose);
        b += char(blend);
        return b;
    }

    std::string ihdr(uint32_t w, uint32_t h) {
        std::string b;
        be32(b, w);
        be32(b, h);
        b += std::string("\x08\x06\x00\x00\x00", 5);   // 8 bits, RGBA
        return b;
    }

    vector<byte> bytes_of(const std::string& s) {
        vector<byte> v(s.size());
        std::memcpy(v.data(), s.data(), s.size());
        return v;
    }

    // over, straight alpha, as the specification composes (in double)
    void over(uint8_t* d, const uint8_t* s) {
        const double sa = s[3] / 255.0, da = d[3] / 255.0, a = sa + da * (1 - sa);
        if (a == 0) {
            return;
        }
        for (int k = 0; k < 3; ++k) {
            d[k] = uint8_t(std::lround((s[k] * sa + d[k] * da * (1 - sa)) / a));
        }
        d[3] = uint8_t(std::lround(a * 255));
    }
}

TEST(CodecApng, RoundTrip) {
    vector<codec::frame> clip;
    for (int k = 0; k < 6; ++k) {
        clip.push_back({canvas_of(40, 20, k), duration(std::chrono::milliseconds(20 * (k + 1)))});
    }
    clip.push_back({canvas_of(40, 20, 5), 70000ms});   // the same picture again: one pixel; a delay in hundredths
    auto file = codec::png::encode(clip, {.loop_count = 3});
    ASSERT_TRUE(file);
    auto f = codec::png::frames(*file);
    ASSERT_TRUE(f);
    EXPECT_EQ(f->width(), 40u);
    EXPECT_EQ(f->loop_count(), 3u);
    std::vector<int64_t> delays;
    const auto got = read_all(*f, &delays);
    ASSERT_EQ(got.size(), clip.size());
    for (size_t k = 0; k < got.size(); ++k) {
        EXPECT_EQ(pixels_of(got[k]), pixels_of(clip[k].picture)) << k;
    }
    EXPECT_EQ(delays[0], 20);
    EXPECT_EQ(delays[5], 120);
    EXPECT_EQ(delays[6], 70000);
    // the default image is the first frame; decode gives it
    EXPECT_EQ(pixels_of(codec::png::decode(*file).value()), pixels_of(clip[0].picture));
    // decode_frames by the signature, from a stream too
    EXPECT_EQ(read_all(codec::decode_frames(*file).value()).size(), clip.size());
    io::buffer in(*file);
    EXPECT_EQ(read_all(codec::decode_frames(in).value()).size(), clip.size());
    // a still PNG: one frame, plays once
    auto still = codec::decode_frames(codec::png::encode(canvas_of(8, 8, 0)).value());
    ASSERT_TRUE(still);
    EXPECT_EQ(still->loop_count(), 1u);
    EXPECT_EQ(read_all(*still).size(), 1u);
    // want
    auto f16 = codec::png::frames(*file, {.want = pixel_format::rgb16});
    ASSERT_TRUE(f16);
    EXPECT_EQ(pixels_of(read_all(*f16)[2]), pixels_of(clip[2].picture.convert(pixel_format::rgb16)));
}

TEST(CodecApng, FormatsOfTheFrames) {
    // gray frames stay gray; one with alpha and one deep make the file rgba16
    vector<codec::frame> gray;
    for (int k = 0; k < 3; ++k) {
        codec::image g(16, 16, pixel_format::gray8);
        g.pixels()[size_t(k)] = byte(200);
        gray.push_back({g, 50ms});
    }
    const vector<byte> gf = codec::png::encode(gray).value();
    EXPECT_EQ(codec::png::decode(gf)->format(), pixel_format::gray8);
    auto frames = read_all(codec::png::frames(gf).value());
    ASSERT_EQ(frames.size(), 3u);
    EXPECT_EQ(pixels_of(frames[2]), pixels_of(gray[2].picture.convert(pixel_format::rgba8)));
    vector<codec::frame> mixed = {{canvas_of(16, 16, 0), 10ms}, {codec::image(16, 16, pixel_format::rgb16), 10ms}};
    const vector<byte> mf = codec::png::encode(mixed).value();
    EXPECT_EQ(codec::png::decode(mf)->format(), pixel_format::rgba16);
    auto deep = read_all(codec::png::frames(mf).value());
    ASSERT_EQ(deep.size(), 2u);
    EXPECT_EQ(deep[0].format(), pixel_format::rgba16);
    EXPECT_EQ(pixels_of(deep[1]), pixels_of(mixed[1].picture.convert(pixel_format::rgba16)));
}

TEST(CodecApng, Refusals) {
    vector<codec::frame> none;
    EXPECT_EQ(codec::png::encode(none).error().code(), codec::errc::invalid_argument);
    vector<codec::frame> sizes = {{canvas_of(8, 8, 0), 10ms}, {canvas_of(9, 8, 0), 10ms}};
    EXPECT_EQ(codec::png::encode(sizes).error().code(), codec::errc::invalid_argument);
    vector<codec::frame> one = {{canvas_of(8, 8, 0), 10ms}};
    EXPECT_EQ(codec::png::encode(one, {.colors = 16}).error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::png::frames(bytes_of("not a png")).error().code(), codec::errc::corrupt);
    EXPECT_EQ(codec::png::frames(vector<byte>(), {.want = pixel_format(200)}).error().code(), codec::errc::invalid_argument);
}

TEST(CodecApng, HandMadeDisposeAndBlend) {
    // a canvas of 8 × 8: the default image not a frame; frame 0 whole
    // (source), frame 1 a rectangle over it with dispose previous, frame 2
    // a rectangle with dispose background, frame 3 over what is left
    const codec::image base = canvas_of(8, 8, 0), hidden = canvas_of(8, 8, 2);
    codec::image patch(4, 4, pixel_format::rgba8);
    for (size_t i = 0; i < 16; ++i) {
        patch.pixels()[4 * i] = byte(10);
        patch.pixels()[4 * i + 1] = byte(250);
        patch.pixels()[4 * i + 3] = byte(i % 2 ? 255 : 100);
    }
    std::string f("\x89PNG\r\n\x1a\n", 8);
    chunk(f, "IHDR", ihdr(8, 8));
    std::string actl;
    be32(actl, 4);
    be32(actl, 0);
    chunk(f, "acTL", actl);
    chunk(f, "IDAT", zdata(hidden));   // not a frame: no fcTL before it
    uint32_t seq = 0;
    auto fdat = [&](const codec::image& im) {
        std::string b;
        be32(b, seq++);
        chunk(f, "fdAT", b + zdata(im));
    };
    chunk(f, "fcTL", fctl(seq++, 8, 8, 0, 0, 1, 10, 0, 0));
    fdat(base);
    chunk(f, "fcTL", fctl(seq++, 4, 4, 2, 2, 1, 0, 2, 1));   // over, dispose previous; a denominator of 0: 1/100 s
    fdat(patch);
    chunk(f, "fcTL", fctl(seq++, 4, 4, 0, 4, 3, 100, 1, 0));   // source, dispose background
    fdat(patch);
    chunk(f, "fcTL", fctl(seq++, 4, 4, 4, 0, 1, 1, 0, 1));
    fdat(patch);
    chunk(f, "IEND", "");
    const vector<byte> file = bytes_of(f);
    std::vector<int64_t> delays;
    auto got = read_all(codec::png::frames(file).value(), &delays);
    ASSERT_EQ(got.size(), 4u);
    EXPECT_EQ(delays, (std::vector<int64_t>{100, 10, 30, 1000}));
    // the expected canvases, composed here in double
    std::vector<uint8_t> canvas(8 * 8 * 4);
    std::memcpy(canvas.data(), base.pixels().data(), canvas.size());
    EXPECT_EQ(pixels_of(got[0]), std::string(reinterpret_cast<const char*>(canvas.data()), canvas.size()));
    std::vector<uint8_t> before = canvas;
    auto draw = [&](uint32_t x0, uint32_t y0, bool blend) {
        for (uint32_t y = 0; y < 4; ++y) {
            for (uint32_t x = 0; x < 4; ++x) {
                uint8_t* d = canvas.data() + ((y0 + y) * 8 + x0 + x) * 4;
                const auto* s = reinterpret_cast<const uint8_t*>(patch.pixels().data()) + (y * 4 + x) * 4;
                if (blend) {
                    over(d, s);
                } else {
                    std::memcpy(d, s, 4);
                }
            }
        }
    };
    draw(2, 2, true);
    for (size_t i = 0; i < canvas.size(); ++i) {
        ASSERT_NEAR(int(got[1].pixels()[i]), int(canvas[i]), 1) << i;
    }
    canvas = before;   // dispose previous
    draw(0, 4, false);
    EXPECT_EQ(pixels_of(got[2]), std::string(reinterpret_cast<const char*>(canvas.data()), canvas.size()));
    for (uint32_t y = 4; y < 8; ++y) {
        std::memset(canvas.data() + (y * 8) * 4, 0, 16);   // dispose background
    }
    draw(4, 0, true);
    for (size_t i = 0; i < canvas.size(); ++i) {
        ASSERT_NEAR(int(got[3].pixels()[i]), int(canvas[i]), 1) << i;
    }
    // decode gives the default image, which is no frame
    EXPECT_EQ(pixels_of(codec::png::decode(file).value()), pixels_of(hidden));
    // against ffmpeg's composition
    if (have_ffmpeg()) {
        auto theirs = ffmpeg_frames(save_bytes("hand.png", file));
        ASSERT_TRUE(theirs);
        ASSERT_EQ(theirs->size(), size_t(4) * 8 * 8 * 4);
        for (size_t k = 0; k < 4; ++k) {
            for (size_t i = 0; i < 256; ++i) {
                ASSERT_NEAR(int(uint8_t((*theirs)[k * 256 + i])), int(got[k].pixels()[i]), 1) << k << " " << i;
            }
        }
    }
}

namespace {
    constexpr uint32_t DisposeSide = 256;

    // Three frames of 256 x 256, the second disposing to the previous
    // canvas: the whole canvas kept while it is drawn
    vector<byte> dispose_previous_apng() {
        constexpr uint32_t Side = DisposeSide;
        const codec::image whole = canvas_of(Side, Side, 1), other = canvas_of(Side, Side, 3);
        std::string f("\x89PNG\r\n\x1a\n", 8);
        chunk(f, "IHDR", ihdr(Side, Side));
        std::string actl;
        be32(actl, 3);
        be32(actl, 0);
        chunk(f, "acTL", actl);
        uint32_t seq = 0;
        chunk(f, "fcTL", fctl(seq++, Side, Side, 0, 0, 1, 10, 0, 0));
        chunk(f, "IDAT", zdata(whole));   // the default image is the first frame
        auto fdat = [&](const codec::image& im) {
            std::string b;
            be32(b, seq++);
            chunk(f, "fdAT", b + zdata(im));
        };
        chunk(f, "fcTL", fctl(seq++, Side, Side, 0, 0, 1, 10, 2, 0));   // dispose previous: the whole canvas kept
        fdat(other);
        chunk(f, "fcTL", fctl(seq++, Side, Side, 0, 0, 1, 10, 0, 0));
        fdat(whole);
        chunk(f, "IEND", "");
        return bytes_of(f);
    }
}

// A dispose-previous frame's rectangle is counted while the frames hold it
// and given back when they end (DESIGN 1417; managed before, each larger
// rectangle leaving the last one to the sweep)
TEST(CodecCountedApng, ADisposePreviousRectangleIsCountedUntilTheEnd) {
    constexpr uint32_t Side = DisposeSide;
    const vector<byte> file = dispose_previous_apng();
    sgcl::collector::force_collect(true);
    auto frames = codec::png::frames(file);
    ASSERT_TRUE(frames);
    const size_t base = counted_plain_bytes();
    ASSERT_TRUE(frames->next());
    ASSERT_TRUE(frames->next());   // the rectangle saved before this frame was drawn
    const size_t rectangle = size_t(Side) * Side * 4;
    EXPECT_GE(counted_plain_bytes() + (size_t(64) << 10), base + rectangle);
    auto last = frames->next();
    ASSERT_TRUE(last && *last);
    auto end = frames->next();
    ASSERT_TRUE(end && !*end);
    EXPECT_LE(counted_plain_bytes(), base + (size_t(64) << 10));
}

// While the frames hold the saved rectangle, the heap they took is what
// their figure says (DESIGN 1417, round 1)
TEST(CodecCountedApng, TheFramesHeapIsWhatTheirFigureSaysWhileHeld) {
    const vector<byte> file = dispose_previous_apng();
    const HeldWindow w = held_window([&](HeldWindowMeter& m) {
        m.open();
        auto frames = codec::png::frames(file);
        ASSERT_TRUE(frames);
        ASSERT_TRUE(frames->next());
        ASSERT_TRUE(frames->next());
        m.read();
    });
    expect_counted_while_held(w, 24576, "apng", "frames");
}

TEST(CodecApng, Malformed) {
    const codec::image base = canvas_of(8, 8, 0);
    auto make = [&](uint32_t seq0, uint32_t w, uint32_t x, bool idat_frame) {
        std::string f("\x89PNG\r\n\x1a\n", 8);
        chunk(f, "IHDR", ihdr(8, 8));
        std::string actl;
        be32(actl, 2);
        be32(actl, 0);
        chunk(f, "acTL", actl);
        if (idat_frame) {
            chunk(f, "fcTL", fctl(0, 8, 8, 0, 0, 1, 10, 0, 0));
        }
        chunk(f, "IDAT", zdata(base));
        chunk(f, "fcTL", fctl(seq0, w, 8, x, 0, 1, 10, 0, 0));
        std::string b;
        be32(b, seq0 + 1);
        chunk(f, "fdAT", b + zdata(canvas_of(w, 8, 1)));
        chunk(f, "IEND", "");
        return bytes_of(f);
    };
    // well made: two frames
    EXPECT_EQ(read_all(codec::png::frames(make(1, 4, 4, true)).value()).size(), 2u);
    // a sequence out of order, a rectangle past the canvas: the error at that frame
    for (const vector<byte>& bad : {make(5, 4, 4, true), make(1, 6, 4, true)}) {
        auto f = codec::png::frames(bad).value();
        ASSERT_TRUE(f.next());
        auto second = f.next();
        ASSERT_FALSE(second);
        EXPECT_EQ(second.error().code(), codec::errc::corrupt);
        EXPECT_FALSE(f.next());   // and again
    }
    // every truncation: an error or fewer frames, never a crash
    const vector<byte> whole = make(1, 4, 4, true);
    for (size_t n = 0; n < whole.size(); ++n) {
        vector<byte> cut(whole.begin(), whole.begin() + ptrdiff_t(n));
        auto f = codec::png::frames(cut);
        if (f) {
            for (int k = 0; k < 4; ++k) {
                auto r = f->next();
                if (!r || !*r) {
                    break;
                }
            }
        }
    }
}

// acTL's num_frames must equal the number of fcTL chunks, and 0 is not a
// valid value (PNG 3rd ed., acTL): 0 gave an animation of no frame, a
// larger count ended silently at IEND, a smaller one dropped the rest
TEST(CodecApng, FrameCountOfAcTL) {
    auto make = [&](uint32_t declared, uint32_t frames) {
        std::string f("\x89PNG\r\n\x1a\n", 8);
        chunk(f, "IHDR", ihdr(8, 8));
        std::string actl;
        be32(actl, declared);
        be32(actl, 0);
        chunk(f, "acTL", actl);
        uint32_t seq = 0;
        chunk(f, "fcTL", fctl(seq++, 8, 8, 0, 0, 1, 10, 0, 0));
        chunk(f, "IDAT", zdata(canvas_of(8, 8, 0)));
        for (uint32_t k = 1; k < frames; ++k) {
            chunk(f, "fcTL", fctl(seq++, 8, 8, 0, 0, 1, 10, 0, 0));
            std::string b;
            be32(b, seq++);
            chunk(f, "fdAT", b + zdata(canvas_of(8, 8, int(k))));
        }
        chunk(f, "IEND", "");
        return bytes_of(f);
    };
    // as many as declared: every frame, then the end
    for (uint32_t n : {1u, 2u, 3u}) {
        EXPECT_EQ(read_all(codec::png::frames(make(n, n)).value()).size(), n) << n;
    }
    // 0: corrupt where the header is read
    auto zero = codec::png::frames(make(0, 1));
    ASSERT_FALSE(zero);
    EXPECT_EQ(zero.error().code(), codec::errc::corrupt);
    // fewer frames than declared: corrupt at IEND, after the frames there are
    for (auto [declared, frames] : {std::pair{3u, 2u}, std::pair{2u, 1u}}) {
        auto f = codec::png::frames(make(declared, frames)).value();
        for (uint32_t k = 0; k < frames; ++k) {
            auto r = f.next();
            ASSERT_TRUE(r && *r) << declared << " " << k;
        }
        auto last = f.next();
        ASSERT_FALSE(last) << declared;
        EXPECT_EQ(last.error().code(), codec::errc::corrupt);
    }
    // more frames than declared: corrupt where the next fcTL stands
    {
        auto f = codec::png::frames(make(1, 2)).value();
        auto first = f.next();
        ASSERT_TRUE(first && *first);
        auto more = f.next();
        ASSERT_FALSE(more);
        EXPECT_EQ(more.error().code(), codec::errc::corrupt);
    }
    // png::decode still gives the default image (it reads no acTL)
    EXPECT_TRUE(codec::png::decode(make(0, 1)));
}

TEST(CodecApng, FfmpegReadsOursAndWeReadFfmpegs) {
    if (!have_ffmpeg()) {
        GTEST_SKIP() << "no ffmpeg";
    }
    vector<codec::frame> clip;
    for (int k = 0; k < 5; ++k) {
        clip.push_back({canvas_of(48, 24, k), 40ms});
    }
    const std::string ours = save_bytes("ours.png", codec::png::encode(clip).value());
    auto theirs = ffmpeg_frames(ours);
    ASSERT_TRUE(theirs);
    ASSERT_EQ(theirs->size(), size_t(5) * 48 * 24 * 4);
    for (size_t k = 0; k < 5; ++k) {
        ASSERT_EQ(theirs->substr(k * 48 * 24 * 4, 48 * 24 * 4), pixels_of(clip[k].picture)) << k;
    }
    // ffmpeg's APNG of frames (PNGs it reads, an image2 sequence), whole and of rectangles
    for (int k = 0; k < 5; ++k) {
        save_bytes("seq_" + std::to_string(k) + ".png", codec::png::encode(clip[size_t(k)].picture).value());
    }
    for (const char* args : {"-plays 2", "-plays 0 -pred mixed"}) {
        const std::string made = scratch("ffmpeg.apng");
        ASSERT_EQ(run_status("ffmpeg -v error -y -framerate 25 -i '" + scratch("seq_%d.png") + "' -f apng " + args + " '" + made + "'", convert_cap), 0);
        std::ifstream is(made, std::ios::binary);
        const std::string s((std::istreambuf_iterator<char>(is)), {});
        const vector<byte> file = bytes_of(s);
        auto got = read_all(codec::png::frames(file).value());
        ASSERT_EQ(got.size(), 5u) << args;
        auto again = ffmpeg_frames(made);
        ASSERT_TRUE(again);
        for (size_t k = 0; k < 5; ++k) {
            ASSERT_EQ(pixels_of(got[k].convert(pixel_format::rgba8)), again->substr(k * 48 * 24 * 4, 48 * 24 * 4)) << args << " " << k;
        }
    }
}

TEST(CodecPngPalette, ExactAndQuantized) {
    // few colors: every alpha kept, the image back as it was
    codec::image icon(37, 21, pixel_format::rgba8);
    for (uint32_t y = 0; y < 21; ++y) {
        for (uint32_t x = 0; x < 37; ++x) {
            const int k = int((x / 5 + y / 7) % 6);
            icon.row(y)[4 * x] = byte(k * 40);
            icon.row(y)[4 * x + 1] = byte(255 - k * 30);
            icon.row(y)[4 * x + 3] = byte(k == 0 ? 0 : k == 1 ? 77 : 255);
        }
    }
    for (int colors : {6, 16, 256}) {
        const vector<byte> file = codec::png::encode(icon, {.colors = colors}).value();
        auto back = codec::png::decode(file);
        ASSERT_TRUE(back);
        EXPECT_EQ(back->format(), pixel_format::rgba8);   // a palette of tRNS decodes to rgba8
        EXPECT_EQ(pixels_of(*back), pixels_of(icon)) << colors;
        // color type 3 at 4 bits (6 entries), PLTE of 6, tRNS of the two translucent ones
        const std::string s(reinterpret_cast<const char*>(file.data()), file.size());
        EXPECT_EQ(uint8_t(s[24]), 4);
        EXPECT_EQ(uint8_t(s[25]), 3);
        const size_t plte = s.find("PLTE"), trns = s.find("tRNS");
        ASSERT_NE(plte, std::string::npos);
        ASSERT_NE(trns, std::string::npos);
        EXPECT_EQ(uint8_t(s[plte - 1]), 18);
        EXPECT_EQ(uint8_t(s[trns - 1]), 2);
    }
    // the bits by the entries: 2 colors 1 bit, 4 colors 2 bits
    for (auto [n, bits] : {std::pair{2, 1}, std::pair{3, 2}, std::pair{4, 2}, std::pair{17, 8}}) {
        codec::image im(20, 3, pixel_format::rgb8);
        for (uint32_t x = 0; x < 20; ++x) {
            im.row(0)[3 * x] = byte((x % uint32_t(n)) * 10);
        }
        const vector<byte> f = codec::png::encode(im, {.colors = 256}).value();
        EXPECT_EQ(uint8_t(f[24]), bits) << n;
        EXPECT_EQ(pixels_of(codec::png::decode(f, {.want = pixel_format::rgb8}).value()), pixels_of(im)) << n;
    }
    // many colors: quantized, near the image; a gradient smaller than truecolor
    codec::image photo(256, 128, pixel_format::rgb8);
    for (uint32_t y = 0; y < 128; ++y) {
        for (uint32_t x = 0; x < 256; ++x) {
            photo.row(y)[3 * x] = byte(x);
            photo.row(y)[3 * x + 1] = byte(y * 2);
            photo.row(y)[3 * x + 2] = byte((x + y) / 2);
        }
    }
    const vector<byte> true_color = codec::png::encode(photo).value();
    for (bool dither : {true, false}) {
        const vector<byte> pal = codec::png::encode(photo, {.colors = 256, .dither = dither}).value();
        auto back = codec::png::decode(pal, {.want = pixel_format::rgb8});
        ASSERT_TRUE(back);
        double err = 0;
        for (size_t i = 0; i < back->pixels().size(); ++i) {
            err += std::abs(std::to_integer<int>(back->pixels()[i]) - std::to_integer<int>(photo.pixels()[i]));
        }
        EXPECT_LT(err / double(back->pixels().size()), 8.0) << dither;
        std::printf("[ palette ] gradient 256x128: truecolor %zu bytes, 256 colors%s %zu bytes\n", true_color.size(), dither ? " dithered" : "", pal.size());
    }
    EXPECT_EQ(codec::png::encode(photo, {.colors = 1}).error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::png::encode(photo, {.colors = 257}).error().code(), codec::errc::invalid_argument);
    // a 16-bit and a float image through rgba8; a stream the same bytes
    codec::image deep = icon.convert(pixel_format::rgba16);
    EXPECT_EQ(pixels_of(codec::png::decode(codec::png::encode(deep, {.colors = 256}).value()).value()), pixels_of(icon));
    io::buffer out;
    ASSERT_TRUE(codec::png::encode(icon, out, {.colors = 16}));
    EXPECT_EQ(out.size(), codec::png::encode(icon, {.colors = 16})->size());
}

// The median cut's 32-bit sums of a cell's colors were folded into 64 bits
// only between rows: one row of more than 2^32 / 255 (16.8 million) pixels
// of one cell wrapped them, and that box's entry came out a wrong color.
// A strip of 17 million pixels, white but for 300 dark ones: white's entry
// is white
TEST(CodecPngPalette, SumsOfOneWideRowDoNotWrap) {
    const uint32_t w = 17'000'000;
    std::vector<uint32_t> row(w, 0xFFFFFFFFu);
    for (uint32_t i = 0; i < 300; ++i) {
        const uint32_t r = i % 100, g = (i * 7) % 100, b = (i * 13) % 100;
        row[size_t(i) * 50000] = 0xFF000000u | b << 16 | g << 8 | r;
    }
    codec::detail::Quantizer q(16, false);
    q.build([&](uint32_t) { return row.data(); }, w, 1);
    ASSERT_FALSE(q.exact());
    const codec::detail::Palette& p = q.palette();
    bool white = false;
    for (unsigned i = 0; i < p.size; ++i) {
        white = white || (p.rgb[i][0] == 255 && p.rgb[i][1] == 255 && p.rgb[i][2] == 255);
    }
    EXPECT_TRUE(white);
    // the same pixels over many rows (folded between rows, as before)
    codec::detail::Quantizer rows(16, false);
    rows.build([&](uint32_t y) { return row.data() + size_t(y) * 1000; }, 1000, w / 1000);
    bool white_too = false;
    for (unsigned i = 0; i < rows.palette().size; ++i) {
        const auto& e = rows.palette().rgb[i];
        white_too = white_too || (e[0] == 255 && e[1] == 255 && e[2] == 255);
    }
    EXPECT_TRUE(white_too);
}

TEST(CodecPngPalette, OthersReadIt) {
    if (!have_ffmpeg()) {
        GTEST_SKIP() << "no ffmpeg";
    }
    codec::image photo(96, 64, pixel_format::rgba8);
    std::mt19937 rng(3);
    for (byte& b : photo.pixels()) {
        b = byte(rng() % 3 ? rng() % 64 : 255);
    }
    for (int colors : {2, 16, 64, 256}) {
        const vector<byte> file = codec::png::encode(photo, {.colors = colors}).value();
        const std::string path = save_bytes("pal_" + std::to_string(colors) + ".png", file);
        auto theirs = run_text("ffmpeg -v error -i '" + path + "' -frames:v 1 -f rawvideo -pix_fmt rgba -");
        ASSERT_TRUE(theirs);
        EXPECT_EQ(*theirs, pixels_of(codec::png::decode(file, {.want = pixel_format::rgba8}).value())) << colors;
    }
}
