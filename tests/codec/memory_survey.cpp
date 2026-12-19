//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The memory survey, part 2 (DESIGN 558): each suspicion of part 1's codec
// group (E1-E15, .agent/handoff/audit/reports/memory-survey-part1.md)
// measured. Each test states the bound the fixed decoder or encoder must
// meet, derived in its comment, and fails on today's code; it is DISABLED_
// so that the suite stays green, and enabled with the fix. This program has
// an operator new of its own (alloc_probe.cpp), so memory_meter counts no
// unmanaged memory here: own_new_probe (tests/common/own_new_probe.h) counts
// this thread's operator new and new[] instead, in every build; managed
// memory (images, sgcl::vector) is counted in Debug only (memory_meter).
// Each test prints one line, "memory-survey <id>: ...", with its numbers.
#include <tests/codec/png_builder.h>
#include <src/codec/detail/input.h>
#include <tests/common/memory_meter.h>
#include <tests/common/own_new_probe.h>
#include <tests/source_root.h>
#include <tests/codec/webp_builder.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;

namespace {
    // What a call held and allocated on this thread: unmanaged (this
    // program's operator new) in every build, managed in Debug only
    struct Use {
        size_t peak;        // unmanaged: the most held at once
        size_t allocated;   // unmanaged: allocated in all
        size_t largest;     // unmanaged: the largest block
        size_t managed;     // managed bytes allocated (0 in Release)
    };

    template<class F>
    Use use_of(F&& f) {
        memory_meter m;
        own_new_probe::meter u;
        off_frame(f);
        u.stop();
        m.stop();
        return {u.peak_bytes(), u.allocated_bytes(), u.largest(), memory_meter::managed_counted ? m.managed().allocated_bytes : 0};
    }

    void print_use(const char* id, const char* what, size_t input, const Use& u) {
        std::printf("memory-survey %s: %s input=%zu unmanaged_peak=%zu unmanaged_allocated=%zu unmanaged_largest=%zu managed=%zu%s\n", id, what, input,
                    u.peak, u.allocated, u.largest, u.managed, memory_meter::managed_counted ? "" : " (managed not counted: Release)");
    }

    struct Pieces {
        using families = sgcl::families<io::family::reader>;

        const std::string* data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            size_t n = std::min({size_t(1000), b.size(), data->size() - at});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };

    std::string as_string(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    void sv_put16(std::string& s, uint32_t v) {
        s += char(v);
        s += char(v >> 8);
    }

    void sv_put32(std::string& s, uint32_t v) {
        sv_put16(s, v);
        sv_put16(s, v >> 16);
    }

    void sv_put64(std::string& s, uint64_t v) {
        sv_put32(s, uint32_t(v));
        sv_put32(s, uint32_t(v >> 32));
    }

    // An IFD entry: a SHORT of count 1 in the entry, a LONG of count 1 in
    // the entry, or the offset of the values
    struct SvEntry {
        uint16_t tag, type;
        uint32_t count, value;
    };

    void sv_put_entry(std::string& s, const SvEntry& e) {
        sv_put16(s, e.tag);
        sv_put16(s, e.type);
        sv_put32(s, e.count);
        if (e.type == 3 && e.count <= 2) {
            sv_put16(s, e.value);
            sv_put16(s, e.count == 2 ? e.value : 0);
        } else {
            sv_put32(s, e.value);
        }
    }

    // A little-endian TIFF: the data at offset 8, then one IFD
    std::string sv_tiff(const std::string& data, const std::vector<SvEntry>& entries) {
        std::string s = "II";
        sv_put16(s, 42);
        sv_put32(s, uint32_t(8 + data.size() + (data.size() & 1)));
        s += data;
        if (data.size() & 1) {
            s += '\0';
        }
        sv_put16(s, uint32_t(entries.size()));
        for (const SvEntry& e : entries) {
            sv_put_entry(s, e);
        }
        sv_put32(s, 0);
        return s;
    }

    // A gray TIFF of width x height in uncompressed tiles of 16 x 16, each
    // tile's 256 bytes in the data in order
    std::string sv_tiled_gray(uint32_t width, uint32_t height, uint32_t seed) {
        const uint32_t tiles = (width / 16) * (height / 16);
        std::mt19937 rng(seed);
        std::string s = "II";
        sv_put16(s, 42);
        sv_put32(s, 0);
        for (uint32_t i = 0; i < tiles * 256; ++i) {
            s += char(rng());
        }
        const uint32_t offsets_at = uint32_t(s.size());
        for (uint32_t i = 0; i < tiles; ++i) {
            sv_put32(s, 8 + i * 256);
        }
        const uint32_t counts_at = uint32_t(s.size());
        for (uint32_t i = 0; i < tiles; ++i) {
            sv_put32(s, 256);
        }
        const uint32_t ifd = uint32_t(s.size());
        s[4] = char(ifd);
        s[5] = char(ifd >> 8);
        s[6] = char(ifd >> 16);
        s[7] = char(ifd >> 24);
        const std::vector<SvEntry> entries = {{256, 4, 1, width}, {257, 4, 1, height}, {258, 3, 1, 8}, {259, 3, 1, 1}, {262, 3, 1, 1},
                                              {322, 4, 1, 16}, {323, 4, 1, 16}, {324, 4, tiles, offsets_at}, {325, 4, tiles, counts_at}};
        sv_put16(s, uint32_t(entries.size()));
        for (const SvEntry& e : entries) {
            sv_put_entry(s, e);
        }
        sv_put32(s, 0);
        return s;
    }

    void sv_exr_attribute(std::string& s, const std::string& name, const std::string& type, const std::string& value) {
        s += name;
        s += '\0';
        s += type;
        s += '\0';
        sv_put32(s, uint32_t(value.size()));
        s += value;
    }

    // A single-part scanline OpenEXR header of the channels (name, type: 1
    // HALF, 2 FLOAT), the compression and the data window
    std::string sv_exr_header(const std::vector<std::pair<std::string, int>>& channels, int compression, int32_t x1, int32_t y1) {
        std::string s("\x76\x2f\x31\x01", 4);
        sv_put32(s, 2);
        std::string list;
        for (const auto& [name, type] : channels) {
            list += name;
            list += '\0';
            sv_put32(list, uint32_t(type));
            list += std::string(4, '\0');
            sv_put32(list, 1);
            sv_put32(list, 1);
        }
        list += '\0';
        sv_exr_attribute(s, "channels", "chlist", list);
        sv_exr_attribute(s, "compression", "compression", std::string(1, char(compression)));
        std::string box;
        for (int32_t v : {0, 0, x1, y1}) {
            sv_put32(box, uint32_t(v));
        }
        sv_exr_attribute(s, "dataWindow", "box2i", box);
        s += '\0';
        return s;
    }

    // An image of noise
    codec::image sv_noise(uint32_t w, uint32_t h, pixel_format f, uint32_t seed) {
        codec::image im(w, h, f);
        std::mt19937 rng(seed);
        auto px = im.pixels();
        for (size_t i = 0; i < px.size(); ++i) {
            px[i] = std::byte(rng());
        }
        return im;
    }

    // An image whose pixels have few colors in blocks (so that GIF's
    // palette holds them without dithering noise into every pixel)
    codec::image sv_blocks(uint32_t w, uint32_t h, uint32_t seed) {
        codec::image im(w, h, pixel_format::rgba8);
        std::mt19937 rng(seed);
        auto px = im.pixels();
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint32_t c = ((x / 8) * 31 + (y / 8) * 17 + seed) % 200;
                std::byte* p = px.data() + (size_t(y) * w + x) * 4;
                p[0] = std::byte(c);
                p[1] = std::byte(c * 3);
                p[2] = std::byte(c * 7);
                p[3] = std::byte(255);
            }
        }
        (void)rng;
        return im;
    }
}

// --- 1. sizes a header declares ------------------------------------------

// memory survey E1: measured 112 B -> 16.0 MB unmanaged page (1-bit) and 16.1 MB managed image (gray8) on 675b0e0e2; enable with the fix
// A TIFF of 4000 x 4000 whose one uncompressed strip is 1 byte: the image
// (gray8, the common strip path: 16 MB managed) or the unpacked page
// (1-bit gray, every other path: a 16 MB page buffer and a 2 MB strip
// buffer, unmanaged) is made from the IFD before the strip is read. The
// fix (part 1: unique strip bytes x the compression's largest ratio + 64 KiB
// must reach the page's bytes before anything is allocated; uncompressed
// ratio 1) refuses both with unexpected_end after the IFD's arrays only: as
// the ClaimPastTheDataSetsNothingAside tests of JPEG/PNG/GIF/PNM/BMP/QOI,
// under 1 MB of unmanaged and managed memory.
TEST(CodecMemorySurvey, E1_TiffClaimPastTheDataSetsNothingAside) {
    const std::string one(1, '\x55');
    const std::string bilevel = sv_tiff(one, {{256, 3, 1, 4000}, {257, 3, 1, 4000}, {258, 3, 1, 1}, {259, 3, 1, 1}, {262, 3, 1, 1},
                                              {273, 4, 1, 8}, {278, 3, 1, 4000}, {279, 4, 1, 1}});
    const std::string gray = sv_tiff(one, {{256, 3, 1, 4000}, {257, 3, 1, 4000}, {258, 3, 1, 8}, {259, 3, 1, 1}, {262, 3, 1, 1},
                                           {273, 4, 1, 8}, {278, 3, 1, 4000}, {279, 4, 1, 1}});
    for (const std::string* file : {&bilevel, &gray}) {
        bool refused = false;
        const Use u = use_of([&] { refused = !codec::tiff::decode(bytes(*file)); });
        print_use("E1", file == &bilevel ? "1-bit page 4000x4000, 1-byte strip" : "gray8 4000x4000, 1-byte strip", file->size(), u);
        EXPECT_TRUE(refused);
        EXPECT_LT(u.largest, size_t(1) << 20);
        EXPECT_LT(u.managed, size_t(1) << 20);
    }
}

// The fix of E1 in every compression the reader takes, each strip at its
// format's best ratio short of the page (fix-mem-pa): 4000 x 4000 gray8
// from 10 bytes of Deflate (10 836 bytes at most), 10 of LZW (45: 9 codes), 2 of
// PackBits (256), and gray16 from 1 uncompressed byte; a compression the
// reader does not take (2, CCITT) refused as unsupported, as before, and
// now before the image too. Each under 1 MB of either kind
TEST(CodecMemorySurvey, E1_TiffEveryCompressionShortOfThePage) {
    struct Case {
        unsigned compression, bits;
        std::string data;
        codec::errc code;
    };
    const Case cases[] = {
        {8, 8, std::string("\x78\x9c\x63\x60\x18\x05\xa3\x60\x14\x0c", 10), codec::errc::unexpected_end},
        {5, 8, std::string("\x80\x00\x20\x08\x02\x00\x80\x20\x08\x02", 10), codec::errc::unexpected_end},
        {32773, 8, std::string("\x81\x00", 2), codec::errc::unexpected_end},
        {1, 16, std::string(1, '\0'), codec::errc::unexpected_end},
        {2, 8, std::string(1, '\0'), codec::errc::unsupported},
    };
    for (const Case& c : cases) {
        const std::string file = sv_tiff(c.data, {{256, 3, 1, 4000}, {257, 3, 1, 4000}, {258, 3, 1, c.bits}, {259, 3, 1, c.compression}, {262, 3, 1, 1},
                                                  {273, 4, 1, 8}, {278, 3, 1, 4000}, {279, 4, 1, uint32_t(c.data.size())}});
        codec::errc code{};
        const Use u = use_of([&] {
            auto r = codec::tiff::decode(bytes(file));
            code = r ? codec::errc{} : r.error().code();
        });
        print_use("E1", ("compression " + std::to_string(c.compression) + ", " + std::to_string(c.bits) + " bits").c_str(), file.size(), u);
        EXPECT_EQ(code, c.code) << c.compression;
        EXPECT_LT(u.largest, size_t(1) << 20) << c.compression;
        EXPECT_LT(u.managed, size_t(1) << 20) << c.compression;
    }
}

// memory survey E3: measured 1.2 KB -> 67.2 MB managed image on 675b0e0e2; enable with the fix
// A ZIP OpenEXR of 2048 x 2048, channels A, B, G, R as FLOAT, whose offset
// table (128 entries of 16 lines) is all zeros and no block follows: about
// 1.3 KB. A block is 4 x 2048 x 16 x 4 B = 512 KiB, 128 blocks 64 MiB, inside
// 16 B x max_pixels (1.6 GB), so the rgba_f32 image, 64 MiB, is made before
// the first offset fails. The fix (part 1: blocks x largest <= 2048 x the
// bytes after the table + 64 KiB for every compression but DWA; 2048 is
// twice deflate's largest ratio) refuses it before the image: 2048 x 0 +
// 64 KiB < 64 MiB. Managed memory: Debug only.
TEST(CodecMemorySurvey, E3_ExrClaimPastTheDataSetsNothingAside) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the image is managed memory, counted in Debug only";
    }
    std::string f = sv_exr_header({{"A", 2}, {"B", 2}, {"G", 2}, {"R", 2}}, 3, 2047, 2047);
    for (int b = 0; b < 128; ++b) {
        sv_put64(f, 0);
    }
    bool refused = false;
    const Use u = use_of([&] { refused = !codec::exr::decode(bytes(f)); });
    print_use("E3", "zip rgba_f32 2048x2048, table of zeros", f.size(), u);
    EXPECT_TRUE(refused);
    EXPECT_LT(u.managed, size_t(1) << 20);
    EXPECT_LT(u.largest, size_t(1) << 20);
}

// memory survey E4: measured 51 B -> 192 MB managed image (Y first); + 192 MB unmanaged whole buffer (X first) on 675b0e0e2; enable with the fix
// A Radiance file of 50 bytes whose resolution line says 4000 x 4000 and
// no scanline follows: the rgb_f32 image, 192 MB managed (12 B a pixel), is
// made before the first scanline; X first ("+X 4000 -Y 4000") also a
// second whole float buffer, 192 MB unmanaged. A scanline is 8 bytes at
// least (one pixel and an old-style run), so the fix (part 1: `ahead`,
// pixels_ahead(n1 x 8) before the image, as BMP/PNM; X-first columns
// written straight into the image) refuses both before the image: under
// 1 MB of each kind.
TEST(CodecMemorySurvey, E4_HdrClaimPastTheDataSetsNothingAside) {
    const std::string head = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n";
    const std::string y_first = head + "-Y 4000 +X 4000\n";
    const std::string x_first = head + "+X 4000 -Y 4000\n";
    for (const std::string* file : {&y_first, &x_first}) {
        bool refused = false;
        const Use u = use_of([&] { refused = !codec::hdr::decode(bytes(*file)); });
        print_use("E4", file == &y_first ? "-Y 4000 +X 4000, no scanline" : "+X 4000 -Y 4000, no scanline", file->size(), u);
        EXPECT_TRUE(refused);
        EXPECT_LT(u.largest, size_t(1) << 20);
        EXPECT_LT(u.managed, size_t(1) << 20);
    }
}

// The fix of E4 (DESIGN 561 (3)) on lines that do come: "-Y 4000 +X 4000"
// with 100 scanlines of old runs (a pixel, a run of 159 and one of 15 x
// 256: 12 bytes, 4000 pixels) and then the end. The image (192 MB) waits
// for a sixteenth of the scanlines (250); the 100 that came are held as
// RGBE, 16 000 bytes each, in a buffer doubled from one line: 128 lines
// (2 MB) at most, 3 MB at its last growth (64 and 128 lines held at once).
// Bounds: unmanaged peak under 4 MB, no managed image (under 1 MB)
TEST(CodecMemorySurvey, E4_HdrLinesThatStopShortHoldWhatCame) {
    std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 4000 +X 4000\n";
    for (int i = 0; i < 100; ++i) {
        file += std::string("\x40\x40\x40\x81\x01\x01\x01\x9f\x01\x01\x01\x0f", 12);
    }
    bool refused = false;
    const Use u = use_of([&] { refused = !codec::hdr::decode(bytes(file)); });
    print_use("E4", "-Y 4000 +X 4000, 100 old-run scanlines", file.size(), u);
    EXPECT_TRUE(refused);
    EXPECT_LT(u.peak, size_t(4) << 20);
    EXPECT_LT(u.managed, size_t(1) << 20);
}

// memory survey E4: measured 3.15 MB unmanaged peak (12 B a pixel) for a 512 x 512 X-first file on 675b0e0e2; enable with the fix
// The X-first half of E4 on a whole file: a valid "+X 512 -Y 512" picture
// (flat RGBE, 512 scanlines of 512 pixels) gathers every pixel as rgb_f32
// in a second buffer (12 B a pixel, 3 MB) before the image is filled.
// Written column by column into the image (the fix) the unmanaged memory is
// the scanline's two line buffers, 512 x (4 + 12) B = 8 KiB: under 64 KiB.
// Bound adjusted with the fix (fix-mem-pa): the image is made once a
// sixteenth of the scanlines are decoded (DESIGN 561 (3), from the lines and
// not the header), the 32 columns before it held as RGBE, 512 x 4 B each, in
// a buffer doubled up to them: 64 KiB, and 96 KiB at its last growth (32 and
// 64 KiB at once), plus the line buffers: under 128 KiB, against 3 MB of the
// second image before.
TEST(CodecMemorySurvey, E4_HdrXFirstGathersNoSecondImage) {
    std::string file = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n+X 512 -Y 512\n";
    for (int i = 0; i < 512 * 512; ++i) {
        file += std::string("\x80\x40\x20\x81", 4);   // flat RGBE: not a run's marker (1 1 1) nor RLE's (2 2)
    }
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::hdr::decode(bytes(file))); });
    print_use("E4", "valid +X 512 -Y 512 flat", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.peak, size_t(128) << 10);
}

// memory survey E5: measured 66 B -> 151 MB unmanaged planes in Debug, 243 MB peak in Release (largest block 100 to 192 MB) on 675b0e0e2; enable with the fix
// A VP8 key frame of 16383 x 6103 (99,985,449 pixels, inside max_pixels)
// whose first partition is 32 bytes: the Y, U and V planes (1.5 B a pixel
// padded to macroblocks, zero-filled, about 150 MB) and the filter table are
// assigned before the first macroblock row fails. A key frame's macroblock
// codes its y mode and uv mode in partition 0, at least 1 bit each (RFC
// 6386's fixed key-frame probabilities), so the fix (part 1: first_partition
// bytes x 8 >= macroblocks before the planes; DESIGN 561: the planes follow
// DESIGN 560's rule) refuses 32 bytes (256 bits) for 391,170 macroblocks: no plane,
// under 1 MB.
TEST(CodecMemorySurvey, E5_Vp8PlanesWaitForTheirMacroblocks) {
    namespace wb = codec_test::webp;
    // frame tag: key frame, version 0, shown, first partition of 32 bytes
    // (the frame header's fields and coefficient-update flags fit in it)
    std::string vp8 = std::string("\x10\x04\x00\x9d\x01\x2a", 6);
    vp8 += std::string{char(0xFF), char(0x3F)};   // width 16383, scale 0
    vp8 += std::string{char(0xD7), char(0x17)};   // height 6103
    vp8 += std::string(32, '\0');   // the first partition
    vp8 += std::string(4, '\0');   // the one token partition (it has to begin before the end)
    const std::string file = wb::riff(wb::chunk("VP8 ", vp8));
    bool refused = false;
    std::string why;
    const Use u = use_of([&] {
        auto r = codec::webp::decode(bytes(file));
        refused = !r;
        if (!r) {
            why = std::string(r.error().message().as_string_view());
        }
    });
    std::printf("memory-survey E5: refused with \"%s\"\n", why.c_str());
    print_use("E5", "vp8 16383x6103, 32-byte partition", file.size(), u);
    EXPECT_TRUE(refused);
    EXPECT_LT(u.largest, size_t(1) << 20);
    EXPECT_LT(u.managed, size_t(1) << 20);
}

// memory survey E14: measured 94 B -> 4.2 MB largest block on 675b0e0e2; enable with the fix
// A WebP stream (pieces of 1000 bytes) whose VP8 chunk claims 4 GB and holds
// 74 bytes: _read_into resizes its buffer to the first step, 4 MB, before
// the bytes come. With IngressReserve (the library's rule a: 64 KiB, then
// doubling as the bytes arrive, capped at the claim) the most set aside for
// 74 bytes is 64 KiB: the largest block under 256 KiB.
TEST(CodecMemorySurvey, E14_WebpStreamChunkGrowsByArrival) {
    namespace wb = codec_test::webp;
    const std::string vp8_head = std::string("\x70\x01\x00\x9d\x01\x2a\x10\x00\x10\x00", 10);
    const std::string file = "RIFF" + wb::le32(0xFFFFFFF0) + "WEBP" + "VP8 " + wb::le32(0xFFFFF000) + vp8_head + std::string(64, '\x5a');
    bool refused = false;
    const Use u = use_of([&] {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
        refused = !codec::webp::decode(io::reader(p));
    });
    print_use("E14", "stream, VP8 chunk claiming 4 GB", file.size(), u);
    EXPECT_TRUE(refused);
    EXPECT_LT(u.largest, size_t(256) << 10);
}

// --- 2. decoders: copies of the whole image -----------------------------

// memory survey E2: measured 1.11 MB unmanaged page next to the 1.11 MB image on 675b0e0e2
// A tiled gray TIFF of 1024 x 1024 (4096 uncompressed tiles of 16 x 16,
// 1 MB): a tiled page takes the page path, every sample unpacked into a page
// buffer of 1 B a pixel (1 MB unmanaged) next to the image (1 MB managed).
// Chunky 8-bit tiles written straight into the image's rows (now) hold
// one tile's buffer (256 B) and the page's offset and count arrays (2 x 4096
// x 8 B = 64 KiB): unmanaged peak under 256 KiB.
TEST(CodecMemorySurvey, E2_TiffTilesGoStraightIntoTheImage) {
    const std::string file = sv_tiled_gray(1024, 1024, 7);
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::tiff::decode(bytes(file))); });
    print_use("E2", "tiled gray8 1024x1024, 16x16 tiles", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.peak, size_t(256) << 10);
}

// memory survey E2: measured 5.3 MB managed for a 1 MB image (the strip inflated whole, grown by doubling, then copied) on 675b0e0e2
// A gray TIFF of 1024 x 1024 in one Deflate strip (rows of zeros, about
// 1 KB): the strip is inflated whole into a vector of its own (1 MB, managed,
// as compress::zlib::decompress makes it) and copied into the image (1 MB
// managed). Inflated straight into the image's rows (now: inflate with a
// stop at the strip's bytes) the managed memory is the image and the
// inflater's state: under the image + 256 KiB.
TEST(CodecMemorySurvey, E2_TiffDeflateStripInflatesIntoTheImage) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the inflated strip is managed memory, counted in Debug only";
    }
    const std::string z = zlib_of(std::string(1024 * 1024, '\0'));
    const std::string file = sv_tiff(z, {{256, 3, 1, 1024}, {257, 3, 1, 1024}, {258, 3, 1, 8}, {259, 3, 1, 8}, {262, 3, 1, 1},
                                         {273, 4, 1, 8}, {278, 3, 1, 1024}, {279, 4, 1, uint32_t(z.size())}});
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::tiff::decode(bytes(file))); });
    print_use("E2", "gray8 1024x1024, one Deflate strip", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.managed + u.peak, size_t(1024 * 1024) + (size_t(256) << 10));
}

// memory survey E6: measured 1.06 MB unmanaged ARGB (4 B a pixel) next to the 1.11 MB image on 675b0e0e2
// A lossless WebP of 512 x 512 noise (rgba8): VP8L decodes into its own
// ARGB words (4 B a pixel, 1 MB unmanaged) and webp_image copies them into
// the image (4 B a pixel, managed). Decoded into the image's buffer (now:
// ARGB words to RGBA bytes in place after the inverse transforms) the
// unmanaged memory is the transforms' images (the predictor's: a word per
// 16 pixels at least), the prefix codes and the cache: under 256 KiB = 1 B
// a pixel.
TEST(CodecMemorySurvey, E6_WebpLosslessDecodesIntoTheImage) {
    const auto im = sv_noise(512, 512, pixel_format::rgba8, 3);
    auto encoded = codec::webp::encode(im, codec::webp::options{.lossless = true, .quality = 10});
    ASSERT_TRUE(encoded);
    const std::string file = as_string(*encoded);
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::webp::decode(bytes(file))); });
    print_use("E6", "lossless 512x512 noise", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.peak, size_t(256) << 10);
}

// memory survey E6: measured 2.0 MB unmanaged (7.6 B a pixel) next to the image on 675b0e0e2
// A lossy WebP of 512 x 512 with an ALPH chunk (noise alpha, lossless):
// the alpha plane is decoded as VP8L ARGB words (4 B a pixel) to keep its
// green byte, then a 1 B a pixel plane, next to VP8's planes (1.5 B a
// pixel): 6.5 B a pixel unmanaged. Now (libwebp's 8-bit path, for an alpha
// image whose pixels are their green: an encoder's palette of the alpha
// values) the alpha plane and the YUV planes are kept: 2.5 B
// a pixel, 640 KiB; with 256 KiB for the codes and rows, under 896 KiB.
TEST(CodecMemorySurvey, E6_WebpAlphaKeepsNoArgbPlane) {
    const auto im = sv_noise(512, 512, pixel_format::rgba8, 5);
    auto encoded = codec::webp::encode(im, codec::webp::options{.lossless = false, .quality = 50});
    ASSERT_TRUE(encoded);
    const std::string file = as_string(*encoded);
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::webp::decode(bytes(file))); });
    print_use("E6", "lossy+alpha 512x512 noise", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.peak, size_t(896) << 10);
}

// memory survey E7: measured 1.36 MB unmanaged (5.2 B a pixel) next to the 1.11 MB image on 675b0e0e2
// A one-frame GIF of 512 x 512: the decoder's canvas (4 B a pixel,
// unmanaged), the frame's indices (1 B a pixel, unmanaged) and picture()'s
// copy of the canvas as the image (4 B a pixel, managed): 9 B a pixel for a
// 4 B a pixel result. The canvas made as the image's own pixels (now, for
// rgba8, the default) leaves the indices and the LZW tables (24 KB)
// unmanaged: under 1 B a pixel + 64 KiB = 320 KiB.
TEST(CodecMemorySurvey, E7_GifCanvasIsTheImage) {
    const auto im = sv_blocks(512, 512, 11);
    auto encoded = codec::gif::encode(im, codec::gif::options{.colors = 256, .dither = false});
    ASSERT_TRUE(encoded);
    const std::string file = as_string(*encoded);
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::gif::decode(bytes(file))); });
    print_use("E7", "gif 512x512 one frame", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.peak, size_t(320) << 10);
}

// memory survey E8: measured 1.23 MB unmanaged allocated for a 262 KB frame (largest block 541 KB) on 675b0e0e2
// An APNG of two rgba8 frames of 256 x 256 noise (each about 256 KB of
// deflate, stored as incompressible): the second frame's fdAT bodies are
// concatenated into `z` (a vector that grows by insert) and copied again
// into a synthetic PNG with CRCs before the decoder sees them: about 2-3
// bytes allocated per compressed byte. Decoded over the chunk bodies in
// place (now) the frame allocates its decoder's block and its rows:
// the unmanaged bytes allocated by next() under a quarter of the compressed
// bytes + 128 KiB.
TEST(CodecMemorySurvey, E8_ApngFramesAreNotCopiedTwice) {
    const uint32_t w = 256, h = 256;
    const std::string rows0 = random_rows(h, size_t(w) * 4, 1), rows1 = random_rows(h, size_t(w) * 4, 2);
    // filter bytes 0..4 per row are as random_rows writes them
    const std::string z0 = zlib_of(rows0), z1 = zlib_of(rows1);
    auto fctl = [&](uint32_t seq) {
        return png_chunk("fcTL", be32(seq) + be32(w) + be32(h) + be32(0) + be32(0) + std::string{0, 1, 0, 1} + std::string{0, 0});
    };
    const std::string file = png_signature() + png_ihdr(w, h, 8, 6) + png_chunk("acTL", be32(2) + be32(0)) + fctl(0) + png_chunk("IDAT", z0) + fctl(1) +
                             png_chunk("fdAT", be32(2) + z1) + png_chunk("IEND", "");
    auto f = codec::png::frames(bytes(file));
    ASSERT_TRUE(f);
    auto first = f->next();
    ASSERT_TRUE(first && *first);
    bool second_ok = false;
    const Use u = use_of([&] {
        auto second = f->next();
        second_ok = second && *second;
    });
    print_use("E8", "apng second frame 256x256 rgba8", z1.size(), u);
    EXPECT_TRUE(second_ok);
    EXPECT_LT(u.allocated, z1.size() / 4 + (size_t(128) << 10));
}

// memory survey E9: measured 5.2 MB managed: 16 images from 596 bytes on 675b0e0e2
// An ICO of 16 entries that all point at one PNG of 256 x 256 zeros (rgba8,
// about 1 KB): decode_all decoded the PNG 16 times, 16 images of 256 KiB
// (4 MiB managed) from about 1.3 KB, bounded only by max_total_pixels. Now
// (DESIGN 564 (7)) the data is decoded once and the 16 images share its
// pixels: one image (256 KiB) and the PNG decoder's own, under
// 2 x 256 KiB + 64 KiB. Managed memory: Debug only.
TEST(CodecMemorySurvey, E9_IcoRepeatedEntriesDecodeOnce) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the images are managed memory, counted in Debug only";
    }
    std::string zeros;
    for (int y = 0; y < 256; ++y) {
        zeros += '\0';
        zeros += std::string(256 * 4, '\0');
    }
    const std::string png = png_file(256, 256, 8, 6, zeros);
    const uint32_t k = 16;
    std::string file;
    sv_put16(file, 0);
    sv_put16(file, 1);
    sv_put16(file, k);
    for (uint32_t i = 0; i < k; ++i) {
        file += std::string{0, 0, 0, 0};   // 256 x 256, no palette, reserved
        sv_put16(file, 1);
        sv_put16(file, 32);
        sv_put32(file, uint32_t(png.size()));
        sv_put32(file, 6 + 16 * k);
    }
    file += png;
    size_t images = 0;
    bool shared = false;
    const Use u = use_of([&] {
        auto all = codec::ico::decode_all(bytes(file));
        images = all ? all->size() : 0;
        shared = images == k && std::all_of(all->begin(), all->end(), [&](const codec::image& im) {
                     return im.width() == 256 && im.pixels().data() == (*all)[0].pixels().data();
                 });
    });
    print_use("E9", "ico 16 entries -> one 256x256 png", file.size(), u);
    std::printf("memory-survey E9: images=%zu\n", images);
    EXPECT_EQ(images, k);
    EXPECT_TRUE(shared);
    EXPECT_LT(u.managed, 2 * (size_t(256) << 10) + (size_t(64) << 10));
}

// memory survey E10: measured 25.2 MB managed + 4.2 MB unmanaged for a 4 MiB XMP (7 B per XMP byte) on 675b0e0e2
// A PNG with an iTXt XMP packet of 4 MiB compressed (zlib): the inflated
// packet (managed, compress::zlib::decompress), its copy into xmp_own
// (unmanaged) and the copy into the result's string (managed): 3 bytes per
// XMP byte. Keeping the inflated vector and building the string once (the
// fix) holds 2 bytes per XMP byte at most (the inflated bytes and the
// string, or 1 with a direct string): under 2 x 4 MiB + 256 KiB, counting
// both kinds. Managed memory: Debug only.
TEST(CodecMemorySurvey, E10_MetadataXmpIsNotCopiedThreeTimes) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "two of the copies are managed memory, counted in Debug only";
    }
    const size_t n = size_t(4) << 20;
    std::string xmp = "<x:xmpmeta xmlns:x=\"adobe:ns:meta/\">";
    xmp += std::string(n - xmp.size() - 13, ' ');
    xmp += "</x:xmpmeta>\n";
    const std::string itxt = std::string("XML:com.adobe.xmp", 17) + std::string(1, '\0') + std::string{1, 0} + std::string(1, '\0') +
                             std::string(1, '\0') + zlib_of(xmp);
    const std::string file = png_signature() + png_ihdr(1, 1, 8, 0) + png_chunk("iTXt", itxt) + png_chunk("IDAT", zlib_of(std::string(2, '\0'))) +
                             png_chunk("IEND", "");
    size_t got = 0;
    codec::limits l;
    l.max_metadata = size_t(16) << 20;
    const Use u = use_of([&] {
        auto m = codec::metadata::read(bytes(file), l);
        got = m ? m->xmp().size() : 0;
    });
    print_use("E10", "png iTXt XMP 4 MiB", n, u);
    EXPECT_EQ(got, n);
    EXPECT_LT(u.peak + u.managed, 2 * n + (size_t(256) << 10));
}

// memory survey E10: measured 2.1 MB managed for a 793 KB stream on 675b0e0e2
// metadata::read of a stream holds the whole stream (a managed vector grown
// by insert, up to 8 B x max_pixels + 64 MB) before it looks at a header,
// also for JPEG, whose metadata comes before its scan. A JPEG of 1024 x 1024
// noise (about 1 MB) read through a reader in pieces: today about the file
// twice over (the vector's doubling). Read to its start of scan only (the
// fix for JPEG/PNG/WebP), the memory is the reader's block and the segments
// before SOS: under 256 KiB.
TEST(CodecMemorySurvey, E10_MetadataFromAStreamStopsAtTheScan) {
    if (!memory_meter::managed_counted) {
        GTEST_SKIP() << "the stream's bytes are held in managed memory, counted in Debug only";
    }
    auto encoded = codec::jpeg::encode(sv_noise(1024, 1024, pixel_format::rgb8, 9));
    ASSERT_TRUE(encoded);
    const std::string file = as_string(*encoded);
    bool read = false;
    const Use u = use_of([&] {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&file);
        read = bool(codec::metadata::read(io::reader(p)));
    });
    print_use("E10", "jpeg stream 1024x1024 noise", file.size(), u);
    EXPECT_TRUE(read);
    EXPECT_LT(u.peak + u.managed, size_t(256) << 10);
}

// memory survey E15: measured 4.2 MB rows (the native image) next to the 8.5 MB result on 675b0e0e2
// HEIF through ImageIO (macOS) with decode_options.want other than the
// native format: vImage writes the native image into `rows` (a std::vector
// of the whole image) before the rows are converted into the result. A
// HEIC of 1024 x 1024 rgb8 asked as rgba16: rows = the native image (3 or
// 4 MB). Now the native rows go to the end of the result's own buffer and
// are converted from the top a strip of 64 rows at a time (a strip copied
// out first): 64 x 1024 x 3 B = 192 KiB at most, under 512 KiB. ImageIO's
// own buffers are malloc's, not counted here.
TEST(CodecMemorySurvey, E15_ImageIoConvertsWithoutASecondImage) {
#if !defined(__APPLE__)
    GTEST_SKIP() << "ImageIO is macOS's";
#else
    auto heic = codec::heif::encode(sv_noise(1024, 1024, pixel_format::rgb8, 13));
    if (!heic) {
        GTEST_SKIP() << "no HEIF encoder on this system: " << heic.error().message().as_string_view();
    }
    const std::string file = as_string(*heic);
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::decode(bytes(file), codec::decode_options{.want = pixel_format::rgba16})); });
    print_use("E15", "heic 1024x1024 as rgba16", file.size(), u);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.largest, size_t(512) << 10);
#endif
}

// --- 3. encoders ----------------------------------------------------------

// memory survey E11: measured 4.2 MB reserved for an 11 KB output on 675b0e0e2
// exr::encode of a flat rgba_f16 image of 1024 x 1024 (8 MB of samples) as
// ZIP: the file's vector reserves half the samples (4 MB) before a block is
// compressed, whatever the blocks come to (a flat image's ZIP file is a few
// KB), then the whole file is copied into the result. Reserving exactly
// only for NONE and letting the vector double otherwise (now), the
// largest unmanaged block is under twice the output + 64 KiB (the block's
// own row buffers of 1024 x 8 B x 16 lines = 128 KiB aside: + 256 KiB).
// (PIZ's Huffman state, 528 KB, was made for every compression too: now
// at the first PIZ block.)
TEST(CodecMemorySurvey, E11_ExrEncodeReservesWhatItWrites) {
    codec::image im(1024, 1024, pixel_format::rgba_f16);
    size_t out = 0;
    const Use u = use_of([&] {
        auto r = codec::exr::encode(im, codec::exr::options{.compression = codec::exr::compression::zip});
        out = r ? r->size() : 0;
    });
    print_use("E11", "exr zip flat rgba_f16 1024x1024", size_t(1024) * 1024 * 8, u);
    std::printf("memory-survey E11: output=%zu\n", out);
    ASSERT_GT(out, 0u);
    EXPECT_LT(u.largest, 2 * out + (size_t(256) << 10));
}

// Fuzzing's memory mode (exr_roundtrip, 2026-10-13): PIZ in tiles of 2 x 2
// of a 70 x 73 image allocated 363 MB in all for a 58-byte input (two
// encodes and a decode): every block made PIZ's bitmap and table of values
// again (136 KB a block, 1295 tiles, 176 MB an encode). Now they are made
// once a call: under 4 MB allocated. What is held is the Huffman encoder's
// tables of the 16-bit alphabet (851 KB: the wavelet's values span it) and
// the image: under 1.25 MB
TEST(CodecMemorySurvey, ExrPizEncodeIsSizedByItsBlocks) {
    codec::image im(70, 73, pixel_format::rgba8);
    std::mt19937 rng(5);
    for (auto& b : im.pixels()) {
        b = std::byte(rng() & 0x0f);
    }
    const codec::exr::options o{.compression = codec::exr::compression::piz, .tiled = true, .tile_size = 2};
    size_t out = 0;
    (void)codec::exr::encode(im, o);
    const Use u = use_of([&] {
        auto r = codec::exr::encode(im, o);
        out = r ? r->size() : 0;
    });
    print_use("F-exr", "exr piz tiles of 2 rgba8 70x73", im.pixels().size(), u);
    ASSERT_GT(out, 0u);
    EXPECT_LT(u.peak, size_t(1280) << 10);
    EXPECT_LT(u.allocated, size_t(4) << 20);
    auto back = codec::exr::decode(*codec::exr::encode(im, o));
    ASSERT_TRUE(back);
    EXPECT_EQ(back->convert(pixel_format::rgba8).pixels().size(), im.pixels().size());
}

// quality-1 Q12 (P-A's VP8L Huffman groups): the fuzz seed
// regress_vp8l_300_meta_groups, 3442 bytes, an 80 x 60 VP8L image (115 KB
// out) of 300 meta groups, held 1.78 MB of prefix-code tables and
// allocated 7 MB in its harness: a group's five codes take a table of 256
// entries each, also a code of one symbol, which most of them are, and
// room for every group used was set aside before their codes came. Codes
// of one symbol now share the table of their symbol (its entries depend on
// the symbol alone)
TEST(CodecMemorySurvey, Q12_VP8LCodesOfOneSymbolShareATable) {
    std::ifstream in(source_root() / "tests/codec/fuzz/seeds/webp_decode/regress_vp8l_300_meta_groups", std::ios::binary);
    const std::string file((std::istreambuf_iterator<char>(in)), {});
    ASSERT_EQ(file.size(), 3442u);
    const auto data = span<const std::byte>(reinterpret_cast<const std::byte*>(file.data()), file.size());
    (void)codec::webp::decode(data);
    bool ok = false;
    const Use u = use_of([&] { ok = bool(codec::webp::decode(data)); });
    print_use("Q12", "vp8l 300 meta groups", file.size(), u);
    (void)ok;
    // and the room set aside before the codes came is that of 32 groups at
    // most, then grows with what they make: 591 KB held, 600 KB allocated
    EXPECT_LT(u.peak, size_t(768) << 10);
    EXPECT_LT(u.allocated, size_t(768) << 10);
}

// Fuzzing (close-codec's 60 s run): a VP8L entropy image of 2146 bytes
// naming 65411 groups set aside their room (1.3 MB of groups, 65 KB of
// marks) before their codes, which the data cannot hold: a group's five
// codes take 20 bits at least. Such a file now ends in a prefix code, as
// reading the codes would make it, before the room
TEST(CodecMemorySurvey, VP8LGroupsPastTheDataSetNothingAside) {
    std::ifstream in(source_root() / "tests/codec/fuzz/seeds/webp_decode/regress_vp8l_65411_groups_cut", std::ios::binary);
    const std::string file((std::istreambuf_iterator<char>(in)), {});
    ASSERT_EQ(file.size(), 2146u);
    const auto data = span<const std::byte>(reinterpret_cast<const std::byte*>(file.data()), file.size());
    (void)codec::webp::decode(data);
    expected<codec::image, codec::error> r = unexpected(codec::error(codec::errc::corrupt, 0, "none"));
    const Use u = use_of([&] { r = codec::webp::decode(data); });
    print_use("F-webp", "vp8l 65411 groups in 2146 bytes", file.size(), u);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), codec::errc::unexpected_end);
    EXPECT_LT(u.peak, size_t(256) << 10);
}

// P-A leftover (fuzz exr_decode, 5.9 KB): a file whose last chunk's size
// passes the end of the data made its image (5.6 MB) before the walk of
// its chunks found that. The chunks' extents are checked first: a cut
// file fails with nothing made (codec's count of what its decoders make,
// input.h: the image's bytes before)
TEST(CodecMemorySurvey, PA3_ExrCutInItsLastChunkMakesNoImage) {
    codec::image im(256, 256, pixel_format::rgba_f16);
    std::mt19937 rng(3);
    for (auto& b : im.pixels()) {
        b = std::byte(rng() & 0x3f);
    }
    auto file = codec::exr::encode(im, codec::exr::options{.compression = codec::exr::compression::zip});
    ASSERT_TRUE(file);
    const auto cut = span<const std::byte>(file->data(), file->size() - 3);
    codec::detail::output_made() = 0;
    auto r = codec::exr::decode(cut);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), codec::errc::unexpected_end);
    EXPECT_EQ(codec::detail::output_made(), 0u);
    ASSERT_TRUE(codec::exr::decode(*file));
}

// memory survey E12: measured peak per pixel lossless 44-55 B, lossy rgb8 12.6 B, lossy rgba8 46.7 B on 675b0e0e2
// The WebP encoder's working set per pixel on noise, the peak (unmanaged
// and, in Debug, managed) at 256 x 256 and 512 x 512, its difference over
// the 196,608 pixels between them (what a call makes once drops out).
// Lossless: VP8L holds `px`, a second copy of the ARGB words it is given
// (vp8l_encoder.h:354, 4 B a pixel), and `dcodes`, the distance code of
// every position (:909, a uint32_t a pixel), which is derivable from
// `dists` on use; part 1's fix drops both: 8 B a pixel under today's peak
// per pixel (the bound below is today's measured value less those 8 B,
// rounded down). Lossy of an opaque image (rgb8 noise, no ALPH): still()
// makes the ARGB words of the whole image (webp_encoder.h:65, 4 B a pixel)
// although VP8 builds its own YUV planes from the image; fed from the
// image's rows (the fix) that copy goes: 4 B a pixel under today's.
// Measured today: see the line above; the bounds are those values less the
// copies the fix removes. The bounds are of the working set: the file made
// (managed, counted in Debug only) is the result, not working set, and is
// taken out of the managed bytes; with it Debug read 4.0 B a pixel more
// than Release on lossless noise (2026-10-15: 1,114,112 managed bytes for a
// file of 1,049,026 at 512 x 512, 327,680 for 262,340 at 256 x 256: the
// file in whole pages plus 3 pages either way), 36.002 against 36.
TEST(CodecMemorySurvey, E12_WebpEncoderWorkingSetPerPixel) {
    auto per_pixel = [](const codec::image& small, const codec::image& large, const codec::webp::options& o, const char* what) {
        (void)codec::webp::encode(small, o);
        size_t s_file = 0;
        size_t l_file = 0;
        const Use s = use_of([&] { s_file = codec::webp::encode(small, o)->size(); });
        const Use l = use_of([&] { l_file = codec::webp::encode(large, o)->size(); });
        print_use("E12", what, size_t(large.width()) * large.height(), l);
        const size_t s_set = s.peak + (s.managed - std::min(s.managed, s_file));
        const size_t l_set = l.peak + (l.managed - std::min(l.managed, l_file));
        const double px = double(large.width()) * large.height() - double(small.width()) * small.height();
        return double(l_set - std::min(l_set, s_set)) / px;
    };
    const double lossless = per_pixel(sv_noise(256, 256, pixel_format::rgba8, 19), sv_noise(512, 512, pixel_format::rgba8, 19),
                                      codec::webp::options{.lossless = true, .quality = 10}, "lossless rgba8 noise 512x512");
    const double lossy = per_pixel(sv_noise(256, 256, pixel_format::rgb8, 23), sv_noise(512, 512, pixel_format::rgb8, 23),
                                   codec::webp::options{.lossless = false, .quality = 75}, "lossy rgb8 noise 512x512");
    const double lossy_alpha = per_pixel(sv_noise(256, 256, pixel_format::rgba8, 29), sv_noise(512, 512, pixel_format::rgba8, 29),
                                         codec::webp::options{.lossless = false, .quality = 75}, "lossy rgba8 noise 512x512 (ALPH by VP8L)");
    std::printf("memory-survey E12: peak per pixel lossless=%.1f lossy=%.1f lossy_with_alpha=%.1f\n", lossless, lossy, lossy_alpha);
    EXPECT_LT(lossless, 36.0);
    EXPECT_LT(lossy, 8.5);
}

// memory survey E13: measured 304 B unmanaged allocated a channel (311 KB for a 52 KB header) on 675b0e0e2
// OpenEXR channel names: each channel's name is a std::string in the
// header (exr.h:89), copied again for DWA (names) and split into prefix and
// suffix (exr_dwa.h). A scanline NONE file of 1024 HALF channels of
// 31-character names over 1 x 1 pixel, decoded: the unmanaged bytes
// allocated per channel. Names as views into the file (now) leave the
// Channel record (its fields, about 40 B) per channel, in a vector that
// doubles (80 B allocated a channel): under 128 B a channel.
TEST(CodecMemorySurvey, E13_ExrChannelNamesAreViews) {
    std::vector<std::pair<std::string, int>> channels;
    for (int i = 0; i < 1024; ++i) {
        char name[40];
        std::snprintf(name, sizeof name, "layer%04d.aaaaaaaaaaaaaaaaaaaa.R", i);   // 31 characters
        channels.emplace_back(name, 1);
    }
    std::sort(channels.begin(), channels.end());
    std::string f = sv_exr_header(channels, 0, 0, 0);
    const uint64_t chunk = f.size() + 8;
    sv_put64(f, chunk);
    sv_put32(f, 0);
    sv_put32(f, 1024 * 2);
    f += std::string(1024 * 2, '\0');
    bool decoded = false;
    const Use u = use_of([&] { decoded = bool(codec::exr::decode(bytes(f))); });
    print_use("E13", "exr 1024 channels of 31-char names", f.size(), u);
    std::printf("memory-survey E13: unmanaged allocated per channel=%zu\n", u.allocated / 1024);
    EXPECT_TRUE(decoded);
    EXPECT_LT(u.allocated / 1024, 128u);
}

// --- 4. quality-1 findings (Q14, Q15) -------------------------------------

// quality-1 Q14: PNG's encoder set aside 256 KiB of output and its
// Deflater a window of 96 KB (zeroed) and 64 KB of symbols whatever the
// image: a 16 x 16 rgba8 image's encode held about 0.45 MB. They are made
// for the rows' bytes (16 rows of 65 = 1040 bytes): the window's first
// 4 KB, symbols and tables of that size, the output's 1.1 KB. Unmanaged
// peak under 64 KiB; and a 512 x 512 image still encodes as before
// (its window whole, its output's room 256 KiB)
TEST(CodecMemorySurvey, Q14_PngEncoderOfASmallImageHoldsItsSize) {
    const auto small = sv_noise(16, 16, pixel_format::rgba8, 31);
    (void)codec::png::encode(small);   // what a first call makes once
    size_t out = 0;
    const Use u = use_of([&] {
        auto r = codec::png::encode(small);
        out = r ? r->size() : 0;
    });
    print_use("Q14", "png encode 16x16 rgba8", size_t(16) * 16 * 4, u);
    ASSERT_GT(out, 0u);
    EXPECT_LT(u.peak, size_t(64) << 10);
    const auto large = sv_noise(512, 512, pixel_format::rgba8, 37);
    auto file = codec::png::encode(large);
    ASSERT_TRUE(file);
    auto back = codec::png::decode(*file);
    ASSERT_TRUE(back);
    EXPECT_EQ(std::memcmp(back->pixels().data(), large.pixels().data(), large.pixels().size()), 0);
}

// quality-1 Q15: the GIF quantizer's tables were of the color grid's size
// whatever the frame (a histogram of 2^15 cells and their sums, 512 KB;
// 2^17 slots of colors met, 640 KB; the cells' candidates, 128 KB; with
// dithering 2^18 fine cells, 512 KB: 1.9 MB a frame). A frame of 64 x 64
// (4096 pixels) now holds the cells it meets: its pixels sorted by cell
// (8 B a pixel, 32 KB), the cells met (up to 4096 of 20 B: 80 KB), and
// tables of twice its pixels' slots (8192: 40 KB of colors met, 64 KB of
// candidates, 48 KB of fine cells): under 384 KiB with dithering, the
// palette the same as the grid's (the encoders' tests hold it against
// giflib and the image)
TEST(CodecMemorySurvey, Q15_GifQuantizerOfASmallFrameHoldsItsSize) {
    const auto frame = sv_noise(64, 64, pixel_format::rgba8, 41);
    for (bool dither : {false, true}) {
        const codec::gif::options o{.colors = 256, .dither = dither};
        (void)codec::gif::encode(frame, o);
        size_t out = 0;
        const Use u = use_of([&] {
            auto r = codec::gif::encode(frame, o);
            out = r ? r->size() : 0;
        });
        print_use("Q15", dither ? "gif encode 64x64 noise, dithered" : "gif encode 64x64 noise", size_t(64) * 64 * 4, u);
        ASSERT_GT(out, 0u);
        EXPECT_LT(u.peak, size_t(384) << 10) << dither;
    }
}
