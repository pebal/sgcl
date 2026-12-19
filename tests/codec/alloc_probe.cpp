//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the allocation probe. The program's operator new counts the
// allocations of the thread that asks (a count of its own per thread, so
// that the collector's threads do not add to it), and a decoder's count
// must not grow with the rows: an image of 16 rows and one of 1024 cost
// the same, in plain memory and in managed objects (the image's two).
#include <tests/codec/png_builder.h>
#include <tests/common/capped_run.h>
#include <tests/common/memory_meter.h>
#include <tests/common/own_new_probe_hooks.h>
#include <tests/source_root.h>
#include <sgcl/compress/lzw.h>
#include <tests/codec/webp_builder.h>

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <new>

namespace {
    thread_local size_t news = 0;
    thread_local size_t largest = 0;   // the largest allocation of the thread since reset
}

void* operator new(size_t n) {
    ++news;
    largest = n > largest ? n : largest;
    if (void* p = std::malloc(n ? n : 1)) {
        own_new_probe::on_new(p, n);   // the memory survey's counts (tests/common/own_new_probe.h)
        return p;
    }
    throw std::bad_alloc();
}

void* operator new[](size_t n) {
    ++news;
    largest = n > largest ? n : largest;
    if (void* p = std::malloc(n ? n : 1)) {
        own_new_probe::on_new(p, n);   // the memory survey's counts (tests/common/own_new_probe.h)
        return p;
    }
    throw std::bad_alloc();
}

void operator delete(void* p) noexcept {
    own_new_probe::on_delete(p);
    std::free(p);
}

void operator delete[](void* p) noexcept {
    own_new_probe::on_delete(p);
    std::free(p);
}

void operator delete(void* p, size_t) noexcept {
    own_new_probe::on_delete(p);
    std::free(p);
}

void operator delete[](void* p, size_t) noexcept {
    own_new_probe::on_delete(p);
    std::free(p);
}

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;

namespace {
    // A reference encoder's run (cjpeg, cwebp) under the tests' time cap of
    // 300 s for a tool that makes a file (DESIGN 1604): its exit status; a
    // run the cap ended is a dropped query, which fails the test
    int reference_status(const std::string& cmd) {
        constexpr unsigned Cap = 300;
        const sgcl_test::capped_run r = sgcl_test::run_capped(cmd, Cap);
        if (r.capped) {
            ADD_FAILURE() << "a dropped query: " << cmd << " past its cap of " << Cap << " s";
        }
        return r.status;
    }

    struct Cost {
        size_t news;
        size_t objects;
    };

    // The plain allocations of this thread that one call of f makes: the
    // fewest of three calls, each in a frame of its own (DESIGN 927). The
    // heap's lists of free page ranges (Heap::_bins in core/detail/heap.h,
    // plain vectors that only grow) take one allocation on the thread
    // whose managed allocation first puts more ranges into a bin than its
    // capacity holds: a cost of the heap's history, not of the code
    // measured, and whether it falls inside a call depends on when the
    // collector's thread gives pages back. It came as one allocation more
    // in one of the two sizes, now and then in a probe run alone
    // (Heap::_insert_range under ArrayMaker::_alloc_range, from the
    // Deflater's ManagedTable and VP8L's buffers); the capacity it reaches
    // stays, so the same work called three times in a row is not charged
    // it each time, while an allocation of the code measured comes in
    // every call
    template<class F>
    size_t fewest_news(F f) {
        size_t fewest = SIZE_MAX;
        for (int call = 0; call < 3; ++call) {
            size_t before = 0, after = 0;
            off_frame([&] {
                before = news;
                f();
                after = news;
            });
            fewest = std::min(fewest, after - before);
        }
        return fewest;
    }

    // What one decode of the file allocates: plain allocations of this
    // thread (fewest_news), managed objects alive after it with the image
    // of the last call held
    // Each decode in a frame of its own, so that nothing it leaves on the
    // stack keeps an object alive for the collector's conservative scan
    template<class Decode>
    Cost cost(Decode decode) {
        off_frame([&] { (void)decode(); });   // what a first call makes once (a thread's registration)
        collector::force_collect(true);
        const size_t objects = collector::get_live_object_count();
        sgcl::vector<codec::image> held;
        held.reserve(1);
        const size_t news_of_one = fewest_news([&] {
            auto r = decode();
            EXPECT_TRUE(r);
            held.clear();   // the image of the call before: garbage for the count below
            if (r) {
                held.push_back(*r);
            }
        });
        collector::force_collect(true);
        const size_t alive = collector::get_live_object_count() - objects - 1;   // the vector's buffer: one
        return {news_of_one, alive};
    }

    // A reader of the test's own: it declares the family and is made with
    // make_tracked at each use, as a value binds no lvalue of a plain object
    // (DESIGN 763); managed, so no operator new of its own is counted
    struct Pieces {
        using families = sgcl::families<io::family::reader>;

        explicit Pieces(const std::string* d) noexcept : data(d) {}

        const std::string* data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            size_t n = std::min({size_t(1000), b.size(), data->size() - at});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };
}

TEST(CodecAllocProbe_Tests, PngAllocatesNothingPerRow) {
    struct Case { const char* what; int depth; int color; unsigned channels; int interlace; optional<pixel_format> want; };
    const Case cases[] = {
        {"rgb8, in place", 8, 2, 3, 0, nullopt},
        {"rgba16", 16, 6, 4, 0, nullopt},
        {"gray 4 bits", 4, 0, 1, 0, nullopt},
        {"palette 8 bits", 8, 3, 1, 0, nullopt},
        {"rgb8 as gray8", 8, 2, 3, 0, pixel_format::gray8},
        {"interlaced rgb8", 8, 2, 3, 1, nullopt},
        {"interlaced gray16 as rgba8", 16, 0, 1, 1, pixel_format::rgba8},
    };
    const uint32_t w = 300;
    for (const auto& c : cases) {
        Cost costs[2];
        int i = 0;
        for (uint32_t h : {16u, 1024u}) {
            const unsigned bits = c.channels * c.depth;
            const std::string rows = c.interlace ? random_interlaced_rows(w, h, bits, h) : random_rows(h, (size_t(w) * bits + 7) / 8, h);
            const std::string plte = c.color == 3 ? png_chunk("PLTE", std::string(768, '\x55')) : "";
            const std::string file = png_file(w, h, c.depth, c.color, rows, plte, c.interlace);
            codec::decode_options o{.want = c.want};
            costs[i] = cost([&] { return codec::png::decode(bytes(file), o); });
            ++i;
        }
        // the larger image (past 256 KiB) gathers its first sixteenth of
        // rows in one buffer before it is made (quality-1 Q11): one more
        EXPECT_EQ(costs[0].news + 1, costs[1].news) << c.what;
        EXPECT_EQ(costs[0].objects, costs[1].objects) << c.what;
        EXPECT_EQ(costs[1].objects, 2u) << c.what;   // the image: its state and its pixels
        EXPECT_LE(costs[1].news, 3u) << c.what;      // the block of the decoding, the gathering, and nothing else
    }
}

TEST(CodecAllocProbe_Tests, PngEncodingAllocatesNothingPerRow) {
    // the encoder's plain memory: the rows, the Deflater, its output
    // buffer; the file written to a stream that drops it, so that what is
    // counted is the encoder's (a vector of the file grows as appending
    // grows it, managed, and the heap's bookkeeping of large objects with it)
    // a sink of the test's own: it declares the family and is made with
    // make_tracked, as a value binds no lvalue of a plain object (DESIGN 763);
    // made before the counted region, and managed: no operator new of its own
    struct Drop {
        using families = sgcl::families<io::family::writer>;

        size_t bytes = 0;

        expected<size_t, io::error> write(span<const std::byte> b) {
            bytes += b.size();
            return b.size();
        }
    };
    const uint32_t w = 300;
    for (pixel_format f : {pixel_format::rgb8, pixel_format::rgba16, pixel_format::gray8, pixel_format::cmyk8}) {
        for (int level : {0, 6}) {
            size_t news_of[2];
            int i = 0;
            for (uint32_t h : {16u, 1024u}) {
                codec::image picture(w, h, f);
                std::mt19937 rng(h);
                for (auto& b : picture.pixels()) {
                    b = std::byte(rng() & 0x3F);   // compressible, written explicitly
                }
                tracked_ptr<Drop> sink = make_tracked<Drop>();
                off_frame([&] { (void)codec::png::encode(picture, io::writer(sink), {.level = level}); });
                news_of[i++] = fewest_news([&] {
                    EXPECT_TRUE(codec::png::encode(picture, io::writer(sink), {.level = level}));
                });
            }
            EXPECT_EQ(news_of[0], news_of[1]) << int(f) << " level " << level;
            EXPECT_LE(news_of[1], 8u) << int(f) << " level " << level;
        }
    }
}

TEST(CodecAllocProbe_Tests, PngFromAStreamAllocatesNothingPerRow) {
    const uint32_t w = 300;
    Cost costs[2];
    int i = 0;
    for (uint32_t h : {16u, 1024u}) {
        const std::string file = png_file(w, h, 8, 6, random_rows(h, size_t(w) * 4, h));
        costs[i++] = cost([&] {
            tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
            return codec::png::decode(io::reader(p));
        });
    }
    EXPECT_EQ(costs[0].news + 1, costs[1].news);   // the larger image's gathering of its first rows, once
    EXPECT_EQ(costs[0].objects, costs[1].objects);
}

TEST(CodecAllocProbe_Tests, JpegAllocatesNothingPerMcu) {
    // files cjpeg makes of one image 16 and 1024 rows high: the same
    // allocations for both (the image, one block of rows and buffers, the
    // segments' bodies), a stream of pieces too; a file of a scan per
    // component keeps its components whole, still in one block, and a
    // progressive one the coefficients of the image, in one block more
    std::string cjpeg;
    for (const char* dir : {"/opt/homebrew/opt/jpeg-turbo/bin/", "/opt/homebrew/bin/", "/usr/local/bin/"}) {
        if (std::filesystem::exists(std::string(dir) + "cjpeg")) {
            cjpeg = std::string(dir) + "cjpeg";
            break;
        }
    }
    if (cjpeg.empty()) {
        GTEST_SKIP() << "no cjpeg";
    }
    const auto dir = codec_test::scratch_path("sgcl_codec_alloc_probe");
    const std::string scans = (dir / "scans.txt").string();
    {
        std::ofstream out(scans);
        out << "0;\n1;\n2;\n";
    }
    struct Case { const char* what; std::string args; bool gray; };
    const Case cases[] = {
        {"4:2:0", "-sample 2x2", false},
        {"4:4:4", "-sample 1x1", false},
        {"gray", "-grayscale", true},
        {"4:2:2, restart every MCU", "-sample 2x1 -restart 1B", false},
        {"a scan per component", "-sample 2x2 -scans '" + scans + "'", false},
        {"progressive 4:2:0", "-progressive -sample 2x2", false},
        {"progressive gray, restart", "-progressive -grayscale -restart 1B", true},
    };
    const uint32_t w = 96;
    for (const auto& c : cases) {
        size_t news_of[2], stream_news_of[2], objects_of[2];
        int i = 0;
        for (uint32_t h : {16u, 1024u}) {
            std::string pnm = (c.gray ? "P5\n" : "P6\n") + std::to_string(w) + " " + std::to_string(h) + "\n255\n";
            std::mt19937 rng(h);
            for (size_t k = 0; k < size_t(w) * h * (c.gray ? 1 : 3); ++k) {
                pnm += char((k / 3 + (rng() & 15)) & 0xFF);
            }
            const std::string src = (dir / "src.pnm").string(), out = (dir / "probe.jpg").string();
            {
                std::ofstream f(src, std::ios::binary);
                f << pnm;
            }
            ASSERT_EQ(reference_status("'" + cjpeg + "' " + c.args + " -outfile '" + out + "' '" + src + "'"), 0) << c.what;
            std::ifstream f(out, std::ios::binary);
            std::stringstream ss;
            ss << f.rdbuf();
            const std::string file = ss.str();
            const Cost memory = cost([&] { return codec::jpeg::decode(bytes(file)); });
            const Cost streamed = cost([&] {
                tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
                return codec::jpeg::decode(io::reader(p));
            });
            news_of[i] = memory.news;
            stream_news_of[i] = streamed.news;
            objects_of[i] = memory.objects;
            ++i;
        }
        EXPECT_EQ(news_of[0], news_of[1]) << c.what;
        EXPECT_EQ(stream_news_of[0], stream_news_of[1]) << c.what;
        EXPECT_EQ(objects_of[0], objects_of[1]) << c.what;
        EXPECT_EQ(objects_of[1], 2u) << c.what;
    }
}

TEST(CodecAllocProbe_Tests, JpegEncodingAllocatesNothingPerMcu) {
    // the encoder's plain memory: one row of MCUs, the Huffman tables, a
    // block of output; the file written to a stream that drops it
    // a sink of the test's own: it declares the family and is made with
    // make_tracked, as a value binds no lvalue of a plain object (DESIGN 763);
    // made before the counted region, and managed: no operator new of its own
    struct Drop {
        using families = sgcl::families<io::family::writer>;

        size_t bytes = 0;

        expected<size_t, io::error> write(span<const std::byte> b) {
            bytes += b.size();
            return b.size();
        }
    };
    const uint32_t w = 200;
    for (pixel_format f : {pixel_format::rgb8, pixel_format::gray8, pixel_format::rgba16}) {
        for (auto s : {codec::jpeg::subsampling::s420, codec::jpeg::subsampling::s444}) {
            for (bool optimize : {false, true}) {
                size_t news_of[2];
                int i = 0;
                for (uint32_t h : {16u, 1024u}) {
                    codec::image picture(w, h, f);
                    std::mt19937 rng(h);
                    for (auto& b : picture.pixels()) {
                        b = std::byte(rng() & 0x3F);
                    }
                    const codec::jpeg::options o{.subsampling = s, .optimize = optimize};
                    tracked_ptr<Drop> sink = make_tracked<Drop>();
                    off_frame([&] { (void)codec::jpeg::encode(picture, io::writer(sink), o); });
                    news_of[i++] = fewest_news([&] {
                        EXPECT_TRUE(codec::jpeg::encode(picture, io::writer(sink), o));
                    });
                }
                EXPECT_EQ(news_of[0], news_of[1]) << int(f) << " " << int(s) << (optimize ? " optimize" : "");
            }
        }
    }
}

TEST(CodecAllocProbe_Tests, GifAllocatesNothingPerFrame) {
    // an animation of 4 frames and one of 64, each frame the whole canvas:
    // the same plain allocations (the canvas, the indices, the decoder's
    // state), and per frame only its image (two managed objects), read from
    // memory and from a stream of pieces
    auto make = [](int count) {
        auto le16 = [](unsigned v) { return std::string{char(v & 0xFF), char(v >> 8)}; };
        const unsigned w = 64, h = 48;
        std::string out = "GIF89a" + le16(w) + le16(h) + std::string{char(0x81), 0, 0};
        out += std::string("\xFF\x00\x00\x00\xFF\x00\x00\x00\xFF\xFF\xFF\x00", 12);
        for (int f = 0; f < count; ++f) {
            std::vector<std::byte> idx(size_t(w) * h);
            for (size_t i = 0; i < idx.size(); ++i) {
                idx[i] = std::byte((i / 5 + f) & 3);
            }
            auto z = compress::lzw::compress(span<const std::byte>(idx.data(), idx.size()), compress::lzw::order::lsb, 2);
            out += std::string("\x21\xF9\x04\x08\x02\x00\x00\x00", 8);   // disposal 2, 20 ms
            out += char(0x2C) + le16(0) + le16(0) + le16(w) + le16(h) + char(0) + char(2);
            for (size_t i = 0; i < z.size(); i += 255) {
                const size_t n = std::min<size_t>(255, z.size() - i);
                out += char(n);
                out.append(reinterpret_cast<const char*>(z.data()) + i, n);
            }
            out += char(0);
        }
        return out + ";";
    };
    for (bool stream : {false, true}) {
        size_t news_of[2], objects_of[2];
        int i = 0;
        for (int count : {4, 64}) {
            const std::string file = make(count);
            auto read = [&] {
                tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
                auto f = stream ? codec::gif::frames(io::reader(p)) : codec::gif::frames(bytes(file));
                int n = 0;
                for (;;) {
                    auto next = f->next();
                    EXPECT_TRUE(next);
                    if (!next || !*next) {
                        break;
                    }
                    ++n;
                }
                EXPECT_EQ(n, count);
            };
            off_frame(read);   // what a first call makes once
            collector::force_collect(true);
            news_of[i] = fewest_news(read);
            ++i;
        }
        EXPECT_EQ(news_of[0], news_of[1]) << (stream ? "stream" : "memory");
        (void)objects_of;
    }
}

TEST(CodecAllocProbe_Tests, LossyWebpAllocatesNothingPerRow) {
    // lossy files cwebp makes of one picture 16 and 1024 rows high, with
    // alpha and without: the same plain allocations (the planes, the rows
    // of the conversion, the alpha's buffers, each once), the image's two
    // managed objects, from memory and from a stream of pieces. From a
    // stream a chunk's buffer grows from 64 KiB by doubling as its bytes
    // come (IngressReserve, fix-mem-pa): one more allocation for each
    // doubling of the larger file's chunks past 64 KiB, a count that grows
    // with the log of the file, not with its rows
    std::string cwebp;
    for (const char* dir : {"/opt/homebrew/bin/", "/opt/homebrew/opt/webp/bin/", "/usr/local/bin/"}) {
        if (std::filesystem::exists(std::string(dir) + "cwebp")) {
            cwebp = std::string(dir) + "cwebp";
            break;
        }
    }
    if (cwebp.empty()) {
        GTEST_SKIP() << "no cwebp";
    }
    const auto dir = codec_test::scratch_path("sgcl_codec_alloc_probe");
    const uint32_t w = 300;
    for (bool alpha : {false, true}) {
        for (bool stream : {false, true}) {
            Cost costs[2];
            size_t doublings[2] = {};
            int i = 0;
            for (uint32_t h : {16u, 1024u}) {
                codec::image picture(w, h, alpha ? pixel_format::rgba8 : pixel_format::rgb8);
                std::mt19937 rng(h);
                auto px = picture.pixels();
                for (size_t k = 0; k < px.size(); ++k) {
                    px[k] = std::byte(((k / 7) + (rng() & 31)) & 0xFF);
                }
                const std::string src = (dir / "lossy.png").string(), out = (dir / "lossy.webp").string();
                {
                    vector<byte> png = codec::png::encode(picture);
                    std::ofstream f(src, std::ios::binary);
                    f.write(reinterpret_cast<const char*>(png.data()), std::streamsize(png.size()));
                }
                // the alpha raw and unfiltered: a stream whose shape does not change with the rows (the
                // encoder picks a lossless alpha's transforms and cache by its content; VP8L's own
                // probe is WebpAllocatesNothingPerRow)
                ASSERT_EQ(reference_status("'" + cwebp + "' -quiet -q 70 -alpha_method 0 -alpha_filter none '" + src + "' -o '" + out + "'"), 0);
                std::ifstream in(out, std::ios::binary);
                std::stringstream ss;
                ss << in.rdbuf();
                const std::string file = ss.str();
                auto decode = [&] {
                    tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
                    return stream ? codec::webp::decode(io::reader(p)) : codec::webp::decode(bytes(file));
                };
                // measured the second time: the first may grow the heap's
                // own lists of free pages (plain vectors of the collector,
                // not the decoder's), which the image's pages come back to
                (void)cost(decode);
                for (size_t room = size_t(64) << 10; stream && room < file.size(); room *= 2) {
                    ++doublings[i];
                }
                costs[i++] = cost(decode);
            }
            // and the planes grow with the rows of macroblocks decoded
            // (doubling: quality-1 Q11) through the first 16th of them (at
            // least one), then are set aside whole once (reg-netcodec):
            // three planes, a step for each doubling and one for the whole;
            // none past the first for one row of macroblocks, three for 64
            // (rows 2, 3 to 4, then the 64)
            auto steps = [](uint32_t rows) {
                const uint32_t proven = std::max<uint32_t>(1, rows >> 4);
                return size_t(1 + std::bit_width(proven - 1) + (rows > proven ? 1 : 0));
            };
            const size_t planes = 3 * (steps((1024 + 15) / 16) - steps((16 + 15) / 16));
            EXPECT_EQ(doublings[0], 0u);
            EXPECT_GE(costs[1].news, costs[0].news + planes) << (alpha ? "alpha" : "opaque") << (stream ? ", stream" : "");
            EXPECT_LE(costs[1].news, costs[0].news + planes + (alpha ? 2 : 1) * doublings[1]) << (alpha ? "alpha" : "opaque") << (stream ? ", stream" : "");
            EXPECT_EQ(costs[0].objects, costs[1].objects);
            EXPECT_EQ(costs[1].objects, 2u);   // the image: its state and its pixels
        }
    }
}

TEST(CodecAllocProbe_Tests, WebpAllocatesNothingPerRow) {
    // VP8L of 16 rows and of 1024, with each transform: the same plain
    // allocations (the decoder's buffers, each once), the image's two
    // managed objects, from memory and from a stream of pieces. An image of
    // more than 2^16 pixels gathers its first sixteenth before its room is
    // made (Vp8lDecoder, quality-1 Q11): 4096 words, doubled up to a
    // sixteenth of its coded pixels, a few allocations a decode, none a row
    namespace wb = codec_test::webp;
    auto gathering = [](size_t pixels, size_t coded) {
        size_t n = 0;
        if (pixels > (size_t(1) << 16)) {
            const size_t most = std::max<size_t>(coded / 16, 1);
            for (size_t c = 0; c < most; c = std::min(most, std::max<size_t>(2 * c, 4096))) {
                ++n;
            }
        }
        return n;
    };
    const uint32_t w = 300;
    struct Case { const char* what; int transforms; optional<pixel_format> want; };
    const Case cases[] = {
        {"plain", 0, nullopt},
        {"subtract green, color, predictor", 1, nullopt},
        {"palette of 4", 2, nullopt},
        {"as gray16", 1, pixel_format::gray16},
    };
    for (const auto& c : cases) {
        for (bool stream : {false, true}) {
            Cost costs[2];
            size_t gathered[2] = {0, 0};
            int i = 0;
            for (uint32_t h : {16u, 1024u}) {
                std::vector<wb::Transform> t;
                std::vector<uint32_t> px = wb::pattern(w, h, h, true);
                gathered[i] = gathering(size_t(w) * h, size_t(c.transforms == 2 ? (w + 3) / 4 : w) * h);
                if (c.transforms == 1) {
                    const uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4;
                    t = {{2, 2, {}}, {1, 2, wb::pattern(bw, bh, 1, false)}, {0, 2, wb::pattern(bw, bh, 2, false)}};
                } else if (c.transforms == 2) {
                    t = {{3, 0, {0xff000000u, 0xff0000ffu, 0x80ff0000u, 0xffffffffu}}};
                    px.assign(size_t((w + 3) / 4) * h, 0xff001b00u);
                }
                const std::string file = wb::riff(wb::chunk("VP8L", wb::vp8l(w, h, px, t)));
                const codec::decode_options d{.want = c.want};
                costs[i++] = cost([&] {
                    tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
                    return stream ? codec::decode(io::reader(p), d) : codec::decode(bytes(file), d);
                });
            }
            EXPECT_EQ(costs[0].news + gathered[1] - gathered[0], costs[1].news) << c.what << (stream ? ", stream" : "");
            EXPECT_EQ(costs[0].objects, costs[1].objects) << c.what;
            EXPECT_EQ(costs[1].objects, 2u) << c.what;   // the image: its state and its pixels
        }
    }
}

TEST(CodecAllocProbe_Tests, WebpAllocatesNothingPerFrame) {
    // an animation of 4 frames and one of 64: the decoder's buffers once,
    // kept from frame to frame; per frame only its image
    namespace wb = codec_test::webp;
    auto make = [](int count) {
        std::string body = wb::vp8x(0x12, 40, 30) + wb::anim(0);
        for (int f = 0; f < count; ++f) {
            body += wb::anmf(uint32_t(f % 3) * 2, 0, 30, 30, 20, f % 2 == 0, f % 4 == 1,
                             wb::chunk("VP8L", wb::vp8l(30, 30, wb::pattern(30, 30, unsigned(f), true), {{2, 2, {}}})));
        }
        return wb::riff(body);
    };
    for (bool stream : {false, true}) {
        size_t news_of[2];
        int i = 0;
        for (int count : {4, 64}) {
            const std::string file = make(count);
            auto read = [&] {
                tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
                auto f = stream ? codec::webp::frames(io::reader(p)) : codec::webp::frames(bytes(file));
                int n = 0;
                for (;;) {
                    auto next = f->next();
                    EXPECT_TRUE(next);
                    if (!next || !*next) {
                        break;
                    }
                    ++n;
                }
                EXPECT_EQ(n, count);
            };
            off_frame(read);
            collector::force_collect(true);
            news_of[i++] = fewest_news(read);
        }
        EXPECT_EQ(news_of[0], news_of[1]) << (stream ? "stream" : "memory");
    }
}

// A chunk whose size claims more than the data holds (the fuzzer's find: an
// ALPH chunk in an ANMF claiming 4 GB, in 144 bytes) is refused before
// anything of that size is allocated (from a stream 64 KiB, then twice
// what came: IngressReserve, fix-mem-pa; it was 4 MB at once, 1 MB is the
// bound now): from memory, from a stream in pieces, and
// through frames. The chunks: an ALPH past its ANMF; an ANMF and
// its ALPH both claiming 4 GB under a RIFF claiming 4 GB; a still image's
// ALPH; a VP8 chunk read from a stream; EXIF within max_metadata but past
// the data. The file of the find is a seed of the fuzzer too
// (seeds/webp_decode/regress_anmf_alph_size.webp)
TEST(CodecAllocProbe_Tests, WebpClaimedSizesAllocateWhatComes) {
    namespace wb = codec_test::webp;
    // a VP8 key frame's first ten bytes, 16x16
    const std::string vp8_head = std::string("\x70\x01\x00\x9d\x01\x2a\x10\x00\x10\x00", 10);
    auto chunk_claiming = [](const std::string& tag, uint32_t claimed, const std::string& payload) {
        return tag + wb::le32(claimed) + payload;
    };
    auto riff_claiming = [](uint32_t claimed, const std::string& chunks) {
        return "RIFF" + wb::le32(claimed) + "WEBP" + chunks;
    };
    const std::string filler(64, '\x5a');
    const std::string anmf_head = wb::le24(0) + wb::le24(0) + wb::le24(15) + wb::le24(15) + wb::le24(100) + std::string(1, '\0');
    struct Case {
        const char* what;
        std::string file;
    };
    const Case cases[] = {
        {"an ALPH past its ANMF",
         riff_claiming(0xF7FF013C, wb::vp8x(0x12, 16, 16) + wb::anim(0) +
                                       chunk_claiming("ANMF", 100, anmf_head + chunk_claiming("ALPH", 0xF0E04349, filler) + filler))},
        {"an ANMF and its ALPH claiming 4 GB",
         riff_claiming(0xFFFFFFF0, wb::vp8x(0x12, 16, 16) + wb::anim(0) +
                                       chunk_claiming("ANMF", 0xFFFFFF00, anmf_head + chunk_claiming("ALPH", 0xFFFFF000, filler)))},
        {"a still image's ALPH claiming 4 GB", riff_claiming(0xFFFFFFF0, wb::vp8x(0x10, 16, 16) + chunk_claiming("ALPH", 0xFFFFF000, filler))},
        {"a VP8 chunk claiming 4 GB", riff_claiming(0xFFFFFFF0, chunk_claiming("VP8 ", 0xFFFFF000, vp8_head + filler))},
        {"EXIF within max_metadata, past the data",
         riff_claiming(0xFFFFFFF0, wb::vp8x(0x08, 16, 16) + chunk_claiming("EXIF", 60u << 20, filler))},
    };
    for (const auto& c : cases) {
        span<const std::byte> bytes(reinterpret_cast<const std::byte*>(c.file.data()), c.file.size());
        // from memory
        largest = 0;
        auto whole = codec::webp::decode(bytes);
        EXPECT_FALSE(whole) << c.what;
        EXPECT_LT(largest, size_t(1) << 20) << c.what << " (memory)";
        // from a stream, in pieces of 1000 bytes
        largest = 0;
        tracked_ptr<Pieces> pieces = make_tracked<Pieces>(&c.file);
        auto streamed = codec::webp::decode(io::reader(pieces));
        EXPECT_FALSE(streamed) << c.what;
        EXPECT_LT(largest, size_t(1) << 20) << c.what << " (stream)";
        // through frames, from a stream
        largest = 0;
        tracked_ptr<Pieces> again = make_tracked<Pieces>(&c.file);
        auto frames = codec::decode_frames(io::reader(again));
        if (frames) {
            auto f = frames->next();
            EXPECT_FALSE(f && *f) << c.what;
        }
        EXPECT_LT(largest, size_t(1) << 20) << c.what << " (frames)";
    }
    // the fuzzer's file itself
    std::ifstream in(source_root() / "tests/codec/fuzz/seeds/webp_decode/regress_anmf_alph_size.webp", std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string seed = ss.str();
    ASSERT_FALSE(seed.empty());
    largest = 0;
    tracked_ptr<Pieces> pieces = make_tracked<Pieces>(&seed);
    auto frames = codec::decode_frames(io::reader(pieces));
    if (frames) {
        auto f = frames->next();
        EXPECT_FALSE(f && *f);
    }
    EXPECT_LT(largest, size_t(1) << 23);
}

// VP8L's meta prefix codes: the entropy image names up to 65536 groups of
// five codes in a few bytes each, and the tables of every group named were
// set aside (about 1.4 KB a group: 369 MB for 65536) before a code was
// read. A file of 4096 groups named and no code read after them asked for
// 23 MB at once; now the room is what the bits left can hold (64 groups
// and one a 20 bits). A file of 300 groups with their codes decodes whole
TEST(CodecAllocProbe_Tests, WebpMetaCodesTakeTheMemoryOfTheCodesRead) {
    namespace wb = codec_test::webp;
    // a VP8L stream of (4·pw) × (4·ph) whose blocks of 4 × 4 each use a
    // group of its own; the groups' codes after it when `codes`
    auto stream = [](uint32_t pw, uint32_t ph, bool codes) {
        const uint32_t groups = pw * ph;
        wb::BitWriter w;
        w.put(0x2F, 8);
        w.put(4 * pw - 1, 14);
        w.put(4 * ph - 1, 14);
        w.put(1, 1);   // alpha used
        w.put(0, 3);   // version
        w.put(0, 1);   // no transform
        w.put(0, 1);   // no color cache
        w.put(1, 1);   // meta prefix codes
        w.put(0, 3);   // prefix bits 2: blocks of 4 × 4
        std::vector<uint32_t> entropy(groups);
        for (uint32_t g = 0; g < groups; ++g) {
            entropy[g] = 0xFF000000u | (g >> 8) << 16 | (g & 0xFF) << 8;   // the group in red and green
        }
        wb::put_image(w, entropy, false);
        if (codes) {
            for (uint32_t g = 0; g < groups; ++g) {
                wb::put_single(w, g & 0xFF);   // green
                wb::put_single(w, g >> 8);     // red
                wb::put_single(w, 7);          // blue
                wb::put_single(w, 255);        // alpha
                wb::put_single(w, 0);          // distance
            }
        }
        return wb::riff(wb::chunk("VP8L", w.bytes()));
    };
    // 4096 groups named, the codes cut off: an error, and no allocation of
    // the 4096 groups' tables on the way
    const std::string cut = stream(64, 64, false);
    largest = 0;
    auto r = codec::webp::decode(span<const std::byte>(reinterpret_cast<const std::byte*>(cut.data()), cut.size()));
    EXPECT_FALSE(r);
    EXPECT_LT(largest, size_t(1) << 22);
    // 300 groups with their codes: every block its group's color. Their
    // codes of one symbol, 258 symbols: a table of 256 entries each (1 KB)
    // made the tables 260 KB for a 2 KB file (close-codec2: the fuzzing's
    // 3443 bytes held 590 KB of them); a first level is now as wide as its
    // code's longest length, an entry for one symbol: the largest
    // allocation under 64 KiB
    const std::string whole = stream(20, 15, true);
    largest = 0;
    auto im = codec::webp::decode(span<const std::byte>(reinterpret_cast<const std::byte*>(whole.data()), whole.size()));
    EXPECT_LT(largest, size_t(64) << 10);
    ASSERT_TRUE(im) << im.error().message().as_string_view();
    ASSERT_EQ(im->width(), 80u);
    ASSERT_EQ(im->height(), 60u);
    const codec::image rgba = im->convert(pixel_format::rgba8);
    for (uint32_t y = 0; y < 60; ++y) {
        for (uint32_t x = 0; x < 80; ++x) {
            const uint32_t g = (y / 4) * 20 + x / 4;
            const auto* p = reinterpret_cast<const uint8_t*>(rgba.row(y).data()) + 4 * x;
            ASSERT_EQ(p[0], g >> 8) << x << "," << y;
            ASSERT_EQ(p[1], g & 0xFF) << x << "," << y;
            ASSERT_EQ(p[2], 7);
            ASSERT_EQ(p[3], 255);
        }
    }
}

// QR, Aztec and PDF417 hold a few thousand bytes at most, but converted
// the whole input before they refused it: about 33 bytes a character for
// QR (1.6 GB for 50 MB of text), a byte a bit and 36 passes for Aztec, the
// compaction for PDF417. Past what any symbol holds the input is refused
// before that work: the largest allocation is no more than the input's
// copy the barcode's interface makes
TEST(CodecAllocProbe_Tests, BarcodesRefuseWhatNoSymbolHoldsBeforeTheirWork) {
    const size_t n = size_t(4) << 20;
    const std::string digits(n, '7');
    const string text(digits.c_str());
    const std::vector<std::byte> raw(n, std::byte{0xFF});
    const span<const std::byte> data(raw.data(), raw.size());
    largest = 0;
    auto q = codec::qr::encode(text);
    ASSERT_FALSE(q);
    EXPECT_EQ(q.error().code(), codec::errc::too_large);
    auto qb = codec::qr::encode(data);
    ASSERT_FALSE(qb);
    EXPECT_EQ(qb.error().code(), codec::errc::too_large);
    EXPECT_LT(largest, size_t(1) << 16) << "qr";
    for (int kind = 0; kind < 2; ++kind) {
        largest = 0;
        auto a = kind ? codec::barcode::aztec(text) : codec::barcode::aztec(data);
        ASSERT_FALSE(a);
        EXPECT_EQ(a.error().code(), codec::errc::too_large);
        EXPECT_LT(largest, n + n / 2) << "aztec " << kind;
        largest = 0;
        auto p = kind ? codec::barcode::pdf417(text) : codec::barcode::pdf417(data);
        ASSERT_FALSE(p);
        EXPECT_EQ(p.error().code(), codec::errc::too_large);
        EXPECT_LT(largest, n + n / 2) << "pdf417 " << kind;
        // Data Matrix past the most a symbol holds (3116 digits) refused
        // before its text is copied or turned into codewords (DESIGN 1009)
        largest = 0;
        auto d = kind ? codec::barcode::datamatrix(text) : codec::barcode::datamatrix(data);
        ASSERT_FALSE(d);
        EXPECT_EQ(d.error().code(), codec::errc::too_large);
        EXPECT_LT(largest, size_t(1) << 16) << "datamatrix " << kind;
        const std::string gs1 = "(91)" + digits;
        largest = 0;
        auto g = codec::barcode::gs1_datamatrix(gs1);
        ASSERT_FALSE(g);
        EXPECT_EQ(g.error().code(), codec::errc::too_large);
        EXPECT_LT(largest, size_t(1) << 16) << "gs1_datamatrix";
    }
    // at the bounds: the most a version-40 QR holds still fits, past the
    // bound of PDF417 and Aztec refused all the same as before
    codec::qr::options low;
    low.level = codec::qr::level::low;
    EXPECT_TRUE(codec::qr::encode(string(std::string(7089, '7').c_str()), low));
    EXPECT_FALSE(codec::qr::encode(string(std::string(7090, '7').c_str()), low));
    EXPECT_EQ(codec::barcode::pdf417(string(std::string(2721, '7').c_str())).error().code(), codec::errc::too_large);
    EXPECT_EQ(codec::barcode::aztec(string(std::string(7988, '7').c_str())).error().code(), codec::errc::too_large);
    EXPECT_TRUE(codec::barcode::datamatrix(string(std::string(3116, '7').c_str())));
    EXPECT_EQ(codec::barcode::datamatrix(string(std::string(3117, '7').c_str())).error().code(), codec::errc::too_large);
}

// A size a header claims is trusted only as far as the data can hold it
// (DESIGN 548 a, 560): a file of a few hundred bytes that claims an image of
// 4000 x 4000 is refused before the image, its canvas or its buffers are
// set aside. Each case read from memory and from a stream of pieces: the
// largest plain allocation (this program's operator new) and the managed
// bytes (Debug's counter; Release counts none) stay under 1 MB, where the
// claims cost 16 MB to 192 MB before
namespace {
    struct Held {
        size_t largest;   // the largest plain allocation
        size_t managed;   // managed bytes allocated (0 in Release)
    };

    template<class Decode>
    Held held_by(Decode decode) {
        largest = 0;
        memory_meter m;
        off_frame([&] { decode(); });
        m.stop();
        return {largest, memory_meter::managed_counted ? m.managed().allocated_bytes : 0};
    }

    // Each claim refused, from memory and from a stream, within 1 MB
    template<class Decode>
    void expect_refused_cheaply(const std::string& file, const char* what, Decode decode) {
        for (bool stream : {false, true}) {
            bool refused = false;
            const Held h = held_by([&] {
                if (stream) {
                    tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
                    refused = !decode(io::reader(p));
                } else {
                    refused = !decode(bytes(file));
                }
            });
            EXPECT_TRUE(refused) << what << (stream ? " (stream)" : "");
            EXPECT_LT(h.largest, size_t(1) << 20) << what << (stream ? " (stream)" : "");
            EXPECT_LT(h.managed, size_t(1) << 20) << what << (stream ? " (stream)" : "");
        }
    }

    std::string be16(uint32_t v) {
        return std::string{char(v >> 8), char(v)};
    }

    std::string le16(uint32_t v) {
        return std::string{char(v), char(v >> 8)};
    }
}

TEST(CodecAllocProbe_Tests, JpegClaimPastTheDataSetsNothingAside) {
    // a baseline file of 16 x 16 whose SOF says 4000 x 4000: its scan, a
    // few bytes, cannot hold 250 000 blocks of two bits at least
    codec::image small(16, 16, pixel_format::gray8);
    auto encoded = codec::jpeg::encode(small);
    ASSERT_TRUE(encoded);
    std::string file(reinterpret_cast<const char*>(encoded->data()), encoded->size());
    const size_t sof = file.find("\xFF\xC0");
    ASSERT_NE(sof, std::string::npos);
    file.replace(sof + 5, 4, be16(4000) + be16(4000));
    expect_refused_cheaply(file, "jpeg", [](const auto& in) {
        auto r = codec::jpeg::decode(in);
        EXPECT_TRUE(!r && r.error().code() == codec::errc::unexpected_end);
        return bool(r);
    });
}

TEST(CodecAllocProbe_Tests, JpegFrameOfOneRowHoldsItsRows) {
    // a frame of one row, 4:2:0, baseline and progressive: the planes hold
    // the blocks with samples (8 rows of the luma, one MCU row once), not
    // three MCU rows of 16 (the fuzzing's 36323 x 1: 2.8 MB for 109 KB
    // out). The largest allocation: the planes, 77 bytes a pixel before,
    // 22 now; progressive, the coefficients of all three components (the
    // padding's blocks too: the refinement scans read them), 48 bytes a
    // pixel. The row decodes as the first row of the same row repeated
    // 16 times (the encoder pads the frame with its last row)
    const uint32_t w = 4096;
    codec::image row(w, 1, pixel_format::rgb8), rows(w, 16, pixel_format::rgb8);
    auto px = row.pixels();
    for (uint32_t x = 0; x < w; ++x) {
        px[3 * x] = std::byte(x * 255 / w);
        px[3 * x + 1] = std::byte((x / 64) & 1 ? 200 : 40);
        px[3 * x + 2] = std::byte(255 - x * 255 / w);
    }
    for (uint32_t y = 0; y < 16; ++y) {
        std::copy(px.begin(), px.end(), rows.pixels().begin() + size_t(y) * w * 3);
    }
    for (bool progressive : {false, true}) {
        const char* what = progressive ? "progressive" : "baseline";
        codec::jpeg::options o;
        o.progressive = progressive;
        auto encoded = codec::jpeg::encode(row, o);
        auto encoded16 = codec::jpeg::encode(rows, o);
        ASSERT_TRUE(encoded && encoded16);
        sgcl::optional<codec::image> decoded;
        const Held h = held_by([&] {
            auto r = codec::jpeg::decode(*encoded);
            ASSERT_TRUE(r);
            decoded = *r;
        });
        EXPECT_LE(h.largest, size_t(progressive ? 49 : 24) * w) << what;
        ASSERT_TRUE(decoded);
        ASSERT_EQ(decoded->height(), 1u);
        auto decoded16 = codec::jpeg::decode(*encoded16);
        ASSERT_TRUE(decoded16);
        auto all16 = decoded16->pixels();
        EXPECT_TRUE(std::equal(decoded->pixels().begin(), decoded->pixels().end(), all16.begin(), all16.begin() + size_t(w) * 3)) << what;
    }
}

TEST(CodecAllocProbe_Tests, PngClaimPastTheDataSetsNothingAside) {
    auto png = [](const auto& in) {
        auto r = codec::png::decode(in);
        EXPECT_TRUE(!r && r.error().code() == codec::errc::unexpected_end);
        return bool(r);
    };
    // rows of 16 x 16 under an IHDR of 4000 x 4000: deflate's 1032 bytes a
    // byte at most cannot make 48 MB of rows of them
    expect_refused_cheaply(png_file(4000, 4000, 8, 2, random_rows(16, 16 * 3, 1)), "png rows", png);
    // eXIf and iCCP of 8 MB with 100 bytes of them there
    const std::string head = png_signature() + png_ihdr(1, 1, 8, 0);
    const std::string some(100, 'x');
    expect_refused_cheaply(head + be32(8u << 20) + "eXIf" + some, "png eXIf", png);
    expect_refused_cheaply(head + be32(8u << 20) + "iCCP" + some, "png iCCP", png);
}

TEST(CodecAllocProbe_Tests, GifClaimPastTheDataSetsNothingAside) {
    auto gif = [](const auto& in) {
        return bool(codec::gif::decode(in));
    };
    auto gif_frames = [](const auto& in) {
        auto f = codec::gif::frames(in);
        return f && f->next() && *f->next();
    };
    // a logical screen of 4000 x 4000 and no image: no canvas
    const std::string screen = std::string("GIF89a") + le16(4000) + le16(4000) + std::string(3, '\0');
    expect_refused_cheaply(screen, "gif screen", gif);
    expect_refused_cheaply(screen, "gif screen, frames", gif_frames);
    // a screen of 1 x 1 with a global table and an image of 4000 x 4000 of a
    // few bytes: 16 M indices take 6 KB at least
    const std::string image = std::string("GIF89a") + le16(1) + le16(1) + std::string{char(0x80), 0, 0} + std::string(6, '\0') +
                              "," + le16(0) + le16(0) + le16(4000) + le16(4000) + std::string(1, '\0') + "\x02\x02\x4c\x01\x00;";
    expect_refused_cheaply(image, "gif image", gif);
    // an image of 2000 x 2000 whose LZW data is there as far as the claim
    // asks (4 M indices: 1465 bytes at LZW's best) but makes a few thousand
    // indices and ends: the indices' buffer grows with what the data makes,
    // not 4 MB at once for the claim (fuzz 2026-10-15, gif_decode: 616
    // bytes made 1 MB). Zero bits are literal codes 0 whatever the code
    // width: 7 sub-blocks of 255 make at most 1785 * 8 / 3 indices
    std::string data;
    for (int i = 0; i < 7; ++i) {
        data += char(255) + std::string(255, '\0');
    }
    const std::string short_data = std::string("GIF89a") + le16(1) + le16(1) + std::string{char(0x80), 0, 0} + std::string(6, '\0') +
                                   "," + le16(0) + le16(0) + le16(2000) + le16(2000) + std::string(1, '\0') + "\x02" + data + std::string(1, '\0') + ";";
    expect_refused_cheaply(short_data, "gif image, data that ends early", gif);
    expect_refused_cheaply(short_data, "gif image, data that ends early, frames", gif_frames);
}

TEST(CodecAllocProbe_Tests, PnmClaimPastTheDataSetsNothingAside) {
    auto pnm = [](const auto& in) {
        auto r = codec::pnm::decode(in);
        EXPECT_TRUE(!r && r.error().code() == codec::errc::unexpected_end);
        return bool(r);
    };
    const std::string some(10, '1');
    expect_refused_cheaply("P5\n4000 4000\n255\n" + some, "pgm", pnm);
    expect_refused_cheaply("P3 4000 4000 255\n" + some, "plain ppm", pnm);
    expect_refused_cheaply("P1 4000 4000\n" + some, "plain pbm", pnm);
    expect_refused_cheaply("P4 4000 4000\n" + some, "pbm", pnm);
    expect_refused_cheaply("PF\n4000 4000\n-1.0\n" + some, "pfm", pnm);
}

TEST(CodecAllocProbe_Tests, BmpClaimPastTheDataSetsNothingAside) {
    // 4000 x 4000 of 24 bits stored as they are, 10 bytes of them there
    auto le32 = [](uint32_t v) { return std::string{char(v), char(v >> 8), char(v >> 16), char(v >> 24)}; };
    const std::string file = "BM" + le32(64) + le32(0) + le32(54) + le32(40) + le32(4000) + le32(4000) + le16(1) + le16(24) +
                             std::string(24, '\0') + std::string(10, '\x7f');
    expect_refused_cheaply(file, "bmp", [](const auto& in) {
        auto r = codec::bmp::decode(in);
        EXPECT_TRUE(!r && r.error().code() == codec::errc::unexpected_end);
        return bool(r);
    });
}

TEST(CodecAllocProbe_Tests, QoiClaimPastTheDataSetsNothingAside) {
    // 4000 x 4000 claimed, 10 bytes of pixels: a run byte gives 62 at most
    const std::string file = std::string("qoif") + be32(4000) + be32(4000) + std::string{4, 0} + std::string(10, char(0xFD));
    expect_refused_cheaply(file, "qoi", [](const auto& in) {
        auto r = codec::qoi::decode(in);
        EXPECT_TRUE(!r && r.error().code() == codec::errc::unexpected_end);
        return bool(r);
    });
}

TEST(CodecAllocProbe_Tests, WebpCanvasWaitsForAFrame) {
    // an animation's canvas of 4000 x 4000 with no frame: no canvas
    using namespace codec_test::webp;
    const std::string file = riff(vp8x(0x12, 4000, 4000) + anim(0));
    expect_refused_cheaply(file, "webp canvas", [](const auto& in) {
        auto f = codec::webp::frames(in);
        return f && f->next() && *f->next();
    });
}

TEST(CodecAllocProbe_Tests, WebpFramesLetGoOfTheirMemoryOnFailure) {
    // a frame of 2048 x 2048 of one color (codes of one symbol: no bits a
    // pixel), then a frame that fails: the canvas and the frame's pixels
    // (16 MB each) let go of at the failure, the frames still held. The
    // malloc heap's size tells it for the frame's pixels (under ASan the
    // sanitizer's count of the bytes not freed:
    // memory_meter::process_heap_in_use), the collector's live bytes after a
    // waited collection for the canvas (managed, DESIGN 886)
    using namespace codec_test::webp;
    BitWriter w;
    w.put(0x2F, 8);
    w.put(2047, 14);
    w.put(2047, 14);
    w.put(1, 1);
    w.put(0, 3);
    w.put(0, 1);   // no transform
    w.put(0, 1);   // no color cache
    w.put(0, 1);   // no meta prefix codes
    for (unsigned symbol : {0x80u, 0x40u, 0x20u, 0xFFu, 0u}) {
        put_single(w, symbol);
    }
    const std::string one_color = chunk("VP8L", w.bytes());
    const std::string file = riff(vp8x(0x12, 2048, 2048) + anim(0) + anmf(0, 0, 2048, 2048, 10, false, false, one_color) +
                                  anmf(0, 0, 2048, 2048, 10, false, false, chunk("VP8L", std::string(8, '\0'))));
    off_frame([&] {
        auto f = codec::webp::frames(bytes(file));
        ASSERT_TRUE(f);
        auto first = f->next();
        ASSERT_TRUE(first && *first);
        collector::force_collect(true);
        const size_t before = memory_meter::process_heap_in_use();
        const size_t managed_before = collector::get_statistics().live_bytes;
        EXPECT_FALSE(f->next());
        const size_t after = memory_meter::process_heap_in_use();
        collector::force_collect(true);
        const size_t managed_after = collector::get_statistics().live_bytes;
        // 16 MB of the frame's pixels in the malloc heap and the canvas's
        // 16 MB in managed memory (DESIGN 886) held before; a few
        // allocations of the error now
        EXPECT_LT(after, before - (size_t(12) << 20)) << before << " " << after;
        EXPECT_LT(managed_after, managed_before - (size_t(12) << 20)) << managed_before << " " << managed_after;
    });
}

TEST(CodecAllocProbe_Tests, FailedDecodesMakeNoImage) {
    // a file that fails before its end makes no image where the image is
    // written only at the end or once the data has decoded: a progressive
    // JPEG (its rows are made at EOI) cut before EOI, and a lossy WebP whose
    // VP8 data is cut short (its image made once the frame has decoded).
    // The managed bytes stay under the image's 3 MB (Debug's counter)
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    codec::image noisy(1024, 1024, pixel_format::rgb8);
    std::mt19937 rng(7);
    for (auto& b : noisy.pixels()) {
        b = std::byte(rng());
    }
    auto progressive = codec::jpeg::encode(noisy, codec::jpeg::options{.progressive = true});
    ASSERT_TRUE(progressive);
    const std::string jpeg(reinterpret_cast<const char*>(progressive->data()), progressive->size() / 2);
    auto lossy = codec::webp::encode(noisy);
    ASSERT_TRUE(lossy);
    std::string webp(reinterpret_cast<const char*>(lossy->data()), lossy->size());
    ASSERT_EQ(webp.substr(12, 4), "VP8 ");
    // the VP8 chunk and the RIFF cut to the frame's header and a quarter of its data
    const uint32_t vp8 = uint32_t(uint8_t(webp[16])) | uint32_t(uint8_t(webp[17])) << 8 | uint32_t(uint8_t(webp[18])) << 16;
    const uint32_t cut = (vp8 / 4) & ~1u;
    webp = codec_test::webp::riff(codec_test::webp::chunk("VP8 ", webp.substr(20, cut)));
    for (bool stream : {false, true}) {
        const Held j = held_by([&] {
            if (stream) {
                tracked_ptr<Pieces> p = make_tracked<Pieces>(&jpeg);
                EXPECT_FALSE(codec::jpeg::decode(io::reader(p)));
            } else {
                EXPECT_FALSE(codec::jpeg::decode(bytes(jpeg)));
            }
        });
        EXPECT_LT(j.managed, size_t(1) << 20) << "jpeg" << (stream ? " (stream)" : "");
        const Held w = held_by([&] {
            if (stream) {
                tracked_ptr<Pieces> p = make_tracked<Pieces>(&webp);
                EXPECT_FALSE(codec::webp::decode(io::reader(p)));
            } else {
                EXPECT_FALSE(codec::webp::decode(bytes(webp)));
            }
        });
        EXPECT_LT(w.managed, size_t(1) << 20) << "webp" << (stream ? " (stream)" : "");
    }
}

TEST(CodecAllocProbe_Tests, StreamReadAheadIsASixteenthOfThePixels) {
    // BMP and PNM from a stream look ahead for a sixteenth of the bytes their
    // pixels take, not all of them (DESIGN 560): a decode of 1000 x 1000
    // rgb8 (3 MB of pixels) allocates the image (managed, as the stream's
    // read-ahead buffer is) and a quarter of the file more at most (the
    // read-ahead's doublings come to twice its sixteenth, with the stream's
    // block and the size classes' rounding), where
    // reading ahead for all of it held the whole file a second time, after
    // doublings of 64 KB to 4 MB (Debug's counter; Release counts none)
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "managed memory is counted in Debug only";
    }
    codec::image picture(1000, 1000, pixel_format::rgb8);
    std::mt19937 rng(3);
    for (auto& b : picture.pixels()) {
        b = std::byte(rng());
    }
    auto as_string = [](const vector<byte>& v) { return std::string(reinterpret_cast<const char*>(v.data()), v.size()); };
    const std::string bmp = as_string(*codec::bmp::encode(picture));
    const std::string ppm = as_string(*codec::pnm::encode(picture));
    for (const std::string* file : {&bmp, &ppm}) {
        bool decoded = false;
        const Held h = held_by([&] {
            tracked_ptr<Pieces> p = make_tracked<Pieces>(file);
            auto r = file == &bmp ? codec::bmp::decode(io::reader(p)) : codec::pnm::decode(io::reader(p));
            decoded = r && r->width() == 1000;
        });
        EXPECT_TRUE(decoded) << (file == &bmp ? "bmp" : "ppm");
        EXPECT_LT(h.managed, picture.pixels().size() + file->size() / 4) << (file == &bmp ? "bmp" : "ppm");
    }
}

TEST(CodecAllocProbe_Tests, FilesAtTheLeastTheirPixelsTakeDecode) {
    // Each check's bound reached and the file taken (DESIGN 408)
    // QOI of runs only: 62 x 100 pixels in 100 bytes of QOI_OP_RUN (0xFD, a
    // run of 62), then the end marker; every pixel the start's opaque black
    {
        const std::string file = std::string("qoif") + be32(62) + be32(100) + std::string{4, 0} + std::string(100, char(0xFD)) +
                                 std::string(7, char(0)) + char(1);
        auto r = codec::qoi::decode(bytes(file));
        ASSERT_TRUE(r) << r.error().message().as_string_view();
        const auto px = r->pixels();
        bool black = true;
        for (size_t i = 0; i < px.size(); i += 4) {
            black = black && px[i] == std::byte(0) && px[i + 1] == std::byte(0) && px[i + 2] == std::byte(0) && px[i + 3] == std::byte(255);
        }
        EXPECT_TRUE(black);
    }
    // PBM P1 with no separator between its digits: a character a pixel (1 black)
    {
        auto r = codec::pnm::decode(bytes(std::string("P1\n4 2\n01011010")));
        ASSERT_TRUE(r) << r.error().message().as_string_view();
        const uint8_t want[8] = {255, 0, 255, 0, 0, 255, 0, 255};
        for (int i = 0; i < 8; ++i) {
            EXPECT_EQ(r->pixels()[size_t(i)], std::byte(want[i])) << i;
        }
    }
    // PNG of zeros, deflate near its 1032:1: 2048 x 2048 gray8, 4 MB of rows
    {
        const std::string rows(size_t(2048) * 2049, '\0');
        const std::string file = png_file(2048, 2048, 8, 0, rows);
        EXPECT_GE(file.size() * 1032, rows.size());   // deflate's bound, the check's
        EXPECT_LT(file.size() * 500, rows.size()) << file.size();   // zlib on zeros comes near it (about 1000:1, not derived exactly)
        auto r = codec::png::decode(bytes(file));
        ASSERT_TRUE(r) << r.error().message().as_string_view();
        EXPECT_EQ(r->pixels()[r->pixels().size() - 1], std::byte(0));
    }
    // A baseline JPEG of 64 x 64 gray at two bits a block: DC and AC tables of
    // one code of one bit (DC difference 0, EOB), every block "00", a restart
    // every 4 blocks (one byte, then RST0..7 in turn): 16 bytes, the least the
    // scan's 64 blocks take; every pixel 128 (DC 0, level shift 128)
    {
        std::string file = "\xFF\xD8";
        file += "\xFF\xDB" + be16(67) + std::string(1, '\0') + std::string(64, '\x01');                          // DQT: table 0, all 1
        file += "\xFF\xC0" + be16(11) + std::string{8} + be16(64) + be16(64) + std::string{1, 1, 0x11, 0};      // SOF0: gray 64 x 64
        const std::string one_code = std::string{1} + std::string(15, '\0') + std::string(1, '\0');            // one code of 1 bit, symbol 0
        file += "\xFF\xC4" + be16(2 + 2 * 18) + std::string(1, '\x00') + one_code + std::string(1, '\x10') + one_code;   // DHT: DC 0, AC 0
        file += "\xFF\xDD" + be16(4) + be16(4);                                                                 // DRI: 4 MCUs
        file += "\xFF\xDA" + be16(8) + std::string{1, 1, 0, 0, 63, 0};                                          // SOS
        for (int i = 0; i < 16; ++i) {
            if (i) {
                file += std::string{char(0xFF), char(0xD0 + (i - 1) % 8)};
            }
            file += std::string(1, '\0');
        }
        file += "\xFF\xD9";
        for (bool stream : {false, true}) {
            tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
            auto r = stream ? codec::jpeg::decode(io::reader(p)) : codec::jpeg::decode(bytes(file));
            ASSERT_TRUE(r) << r.error().message().as_string_view();
            bool gray = r->width() == 64 && r->height() == 64;
            for (auto b : r->pixels()) {
                gray = gray && b == std::byte(128);
            }
            EXPECT_TRUE(gray) << stream;
        }
    }
}
