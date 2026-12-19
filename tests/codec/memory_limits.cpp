//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: what a file may make the decoders allocate and walk (the audit's
// codec-a findings 1, 2, 3, 4, 6, 7, 8, 9 and 15; DESIGN 540, package P1).
// Files made here: a 16-bit CMYK TIFF (its rows once overran the image),
// tiles whose sides wrapped the size of their buffer or asked for terabytes,
// an IFD of 65 000 entries each over the whole file, strips that all point
// at one large JPEG, an EXR of 4096 channels, HEIF iloc boxes of extents of
// no bytes (for the guard and for metadata::read), endless HEIF and JPEG XL
// streams, and streams read whole with limits.max_pixels at UINT64_MAX.
#include <tests/codec/common.h>
#include <tests/common/linearity.h>
#include <sgcl/compress/brotli.h>
#include <src/codec/detail/tiff_codec.h>   // the codecs' limits read (the library's, DESIGN 571)
#include <src/codec/detail/exr_dwa.h>
#include <src/codec/detail/heif_guard.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace sgcl;
using codec::pixel_format;
using namespace codec_test;

namespace {
    void put8(std::string& s, uint32_t v) {
        s += char(v);
    }

    void put16(std::string& s, uint32_t v) {
        s += char(v);
        s += char(v >> 8);
    }

    void put32(std::string& s, uint32_t v) {
        put16(s, v);
        put16(s, v >> 16);
    }

    void put64(std::string& s, uint64_t v) {
        put32(s, uint32_t(v));
        put32(s, uint32_t(v >> 32));
    }

    std::string be16(uint32_t v) {
        return std::string{char(v >> 8), char(v)};
    }

    std::string be32(uint32_t v) {
        return std::string{char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    }

    // An IFD entry: the value in the entry (a SHORT of count 1 or 2 in its
    // first two bytes) or the offset of the values
    struct Entry {
        uint16_t tag, type;
        uint32_t count, value;
    };

    void put_entry(std::string& s, const Entry& e) {
        put16(s, e.tag);
        put16(s, e.type);
        put32(s, e.count);
        if (e.type == 3 && e.count <= 2) {
            put16(s, e.value);
            put16(s, e.count == 2 ? e.value : 0);
        } else if (e.type == 1 && e.count <= 4) {
            put8(s, e.value);
            put8(s, 0);
            put16(s, 0);
        } else {
            put32(s, e.value);
        }
    }

    // A little-endian TIFF: the data at offset 8, then one IFD of the
    // entries in the order given
    std::string tiff_file(const std::string& data, const std::vector<Entry>& entries) {
        std::string s = "II";
        put16(s, 42);
        put32(s, uint32_t(8 + data.size() + (data.size() & 1)));
        s += data;
        if (data.size() & 1) {
            s += '\0';
        }
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, 0);
        return s;
    }

    // A 1 x 1 gray page of the one byte at offset 8
    std::vector<Entry> one_gray_pixel() {
        return {{256, 3, 1, 1}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1}, {273, 4, 1, 8}, {279, 4, 1, 1}};
    }

    std::string bytes_of(const slice<const byte>& s) {
        return std::string(reinterpret_cast<const char*>(s.data()), s.size());
    }

    // OpenEXR: an attribute of the header
    void exr_attribute(std::string& s, const std::string& name, const std::string& type, const std::string& value) {
        s += name;
        s += '\0';
        s += type;
        s += '\0';
        put32(s, uint32_t(value.size()));
        s += value;
    }

    // A single-part header of the channels (name, type: 1 HALF, 2 FLOAT),
    // the compression and the data window: of scanlines, or of tiles of
    // tile_w x tile_h (one level) when they are given
    std::string exr_header(const std::vector<std::pair<std::string, int>>& channels, int compression, int32_t x0, int32_t y0, int32_t x1, int32_t y1,
                           uint32_t tile_w = 0, uint32_t tile_h = 0) {
        std::string s("\x76\x2f\x31\x01", 4);
        put32(s, tile_w ? 2 | 0x200 : 2);
        std::string list;
        for (const auto& [name, type] : channels) {
            list += name;
            list += '\0';
            put32(list, uint32_t(type));
            list += std::string(4, '\0');   // pLinear and reserved
            put32(list, 1);
            put32(list, 1);
        }
        list += '\0';
        exr_attribute(s, "channels", "chlist", list);
        exr_attribute(s, "compression", "compression", std::string(1, char(compression)));
        std::string box;
        for (int32_t v : {x0, y0, x1, y1}) {
            put32(box, uint32_t(v));
        }
        exr_attribute(s, "dataWindow", "box2i", box);
        if (tile_w) {
            std::string tiles;
            put32(tiles, tile_w);
            put32(tiles, tile_h);
            tiles += '\0';   // one level, rounded down
            exr_attribute(s, "tiles", "tiledesc", tiles);
        }
        s += '\0';
        return s;
    }

    std::string heif_box(const std::string& type, const std::string& body) {
        return be32(uint32_t(body.size() + 8)) + type + body;
    }

    std::string heif_ftyp() {
        return heif_box("ftyp", std::string("heic") + be32(0) + "mif1heic");
    }

    // An infe of version 2: the item's id and type
    std::string infe(uint32_t id, const std::string& type) {
        return heif_box("infe", std::string("\x02\0\0\0", 4) + be16(id) + be16(0) + type + '\0');
    }

    // A stream of the head and then zeros, `total` bytes in all, in
    // pieces of up to 1 MB
    struct Endless {
        using families = sgcl::families<io::family::reader>;

        std::string head;
        uint64_t total = 0;
        uint64_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            const uint64_t left = total - at;
            const size_t n = size_t(std::min<uint64_t>({uint64_t(b.size()), left, uint64_t(1) << 20}));
            for (size_t i = 0; i < n; ++i) {
                const uint64_t k = at + i;
                b.data()[i] = k < head.size() ? std::byte(uint8_t(head[size_t(k)])) : std::byte{0};
            }
            at += n;
            return n;
        }
    };

    // A stream of a string's bytes in pieces of 64 KB
    struct Pieces {
        using families = sgcl::families<io::family::reader>;

        const std::string* data;
        size_t at = 0;

        expected<size_t, io::error> read(span<std::byte> b) {
            const size_t n = std::min({size_t(65536), b.size(), data->size() - at});
            std::memcpy(b.data(), data->data() + at, n);
            at += n;
            return n;
        }
    };
}

// codec-a 1: a 16-bit CMYK page goes to cmyk8, four bytes a pixel; the
// samples were written two bytes each, eight a pixel, past the image's rows
TEST(CodecMemory_Tests, TiffCmyk16NarrowsIntoItsRows) {
    std::string data;
    std::string want;
    for (int i = 0; i < 2 * 2 * 4; ++i) {
        const uint8_t b = uint8_t(10 + 13 * i);
        put16(data, b * 257u);   // narrows to b exactly
        want += char(b);
    }
    auto im = codec::tiff::decode(bytes(tiff_file(data, {{256, 3, 1, 2}, {257, 3, 1, 2}, {258, 3, 1, 16}, {259, 3, 1, 1}, {262, 3, 1, 5},
                                                          {273, 4, 1, 8}, {277, 3, 1, 4}, {278, 3, 1, 2}, {279, 4, 1, uint32_t(data.size())}})));
    ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    EXPECT_EQ(im->format(), pixel_format::cmyk8);
    EXPECT_EQ(bytes_of(im->row(0)), want.substr(0, 8));
    EXPECT_EQ(bytes_of(im->row(1)), want.substr(8, 8));
    // a wide page: the same narrowing
    std::string wide;
    std::string wide_want;
    for (int x = 0; x < 300; ++x) {
        for (int k = 0; k < 4; ++k) {
            const uint8_t b = uint8_t(x * 7 + k);
            put16(wide, b * 257u);
            wide_want += char(b);
        }
    }
    auto w = codec::tiff::decode(bytes(tiff_file(wide, {{256, 3, 1, 300}, {257, 3, 1, 1}, {258, 3, 1, 16}, {262, 3, 1, 5}, {273, 4, 1, 8},
                                                         {277, 3, 1, 4}, {279, 4, 1, uint32_t(wide.size())}})));
    ASSERT_TRUE(w.has_value()) << w.error().message().as_string_view();
    EXPECT_EQ(bytes_of(w->row(0)), wide_want);
}

// codec-a 2: tiles of 2^31 x 2^31 made the size of a tile's buffer wrap to
// 0 (12 000 bytes read past it into the pixels); tiles of 2^20 x 2^20
// asked for 4 TB; a tile side near 2^32 made the count of tiles across
// wrap to 0 (a blank page accepted)
TEST(CodecMemory_Tests, TiffTileLargerThanItsPageIsCorrupt) {
    {
        auto im = codec::tiff::decode(bytes(tiff_file("", {{256, 3, 1, 1000}, {257, 3, 1, 1}, {258, 3, 1, 16}, {259, 3, 1, 1}, {262, 3, 1, 2},
                                                           {277, 3, 1, 6}, {322, 4, 1, 0x80000000u}, {323, 4, 1, 0x80000000u}, {324, 4, 1, 8},
                                                           {325, 4, 1, 0}})));
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), codec::errc::corrupt);
    }
    {
        auto im = codec::tiff::decode(bytes(tiff_file(std::string(16, '\0'), {{256, 3, 1, 16}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                                                             {322, 4, 1, 1u << 20}, {323, 4, 1, 1u << 20}, {324, 4, 1, 8}, {325, 4, 1, 16}})));
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), codec::errc::corrupt);
    }
    {
        auto im = codec::tiff::decode(bytes(tiff_file("", {{256, 3, 1, 32}, {257, 3, 1, 16}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                                           {322, 4, 1, 0xFFFFFFF0u}, {323, 4, 1, 16}})));
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), codec::errc::corrupt);
    }
    // the same for a page of JPEG tiles
    {
        auto im = codec::tiff::decode(bytes(tiff_file("", {{256, 3, 1, 32}, {257, 3, 1, 16}, {258, 3, 1, 8}, {259, 3, 1, 7}, {262, 3, 1, 1},
                                                           {322, 4, 1, 0xFFFFFFF0u}, {323, 4, 1, 16}})));
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), codec::errc::corrupt);
    }
}

// The boundary of a tile: 4096 x 4096 over a page of one pixel is read (the
// overviews of a cloud-optimized GeoTIFF keep the full image's tiles); 4096
// x 4112 is not; above that floor, a tile no larger than the page with its
// sides rounded up to 16 is read and a larger one is not
TEST(CodecMemory_Tests, TiffTileBoundaries) {
    auto packed = [](size_t n, uint8_t first) {
        std::vector<uint8_t> raw(n, 0);
        raw[0] = first;
        std::vector<uint8_t> out;
        codec::detail::tiff_codec::packbits(raw.data(), raw.size(), out);
        return std::string(reinterpret_cast<const char*>(out.data()), out.size());
    };
    auto tiled = [](const std::string& tile, uint32_t w, uint32_t h, uint32_t tw, uint32_t th) {
        return tiff_file(tile, {{256, 3, 1, w}, {257, 3, 1, h}, {258, 3, 1, 8}, {259, 3, 1, 32773}, {262, 3, 1, 1},
                                {322, 4, 1, tw}, {323, 4, 1, th}, {324, 4, 1, 8}, {325, 4, 1, uint32_t(tile.size())}});
    };
    const std::string tile = packed(4096 * 4096, 77);
    auto at_floor = codec::tiff::decode(bytes(tiled(tile, 1, 1, 4096, 4096)));
    ASSERT_TRUE(at_floor.has_value()) << at_floor.error().message().as_string_view();
    EXPECT_EQ(bytes_of(at_floor->row(0)), std::string(1, char(77)));
    const std::string taller = packed(4096 * 4112, 77);
    auto past = codec::tiff::decode(bytes(tiled(taller, 1, 1, 4096, 4112)));
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().code(), codec::errc::corrupt);
    // a page of 5000 x 4000 (past the floor) under one tile of 5008 x 4000,
    // its width rounded up to 16; one of 5024 x 4000 is refused
    const std::string page_tile = packed(5008 * 4000, 5);
    auto page = codec::tiff::decode(bytes(tiled(page_tile, 5000, 4000, 5008, 4000)));
    ASSERT_TRUE(page.has_value()) << page.error().message().as_string_view();
    EXPECT_EQ(page->width(), 5000u);
    const std::string wider = packed(5024 * 4000, 5);
    auto refused = codec::tiff::decode(bytes(tiled(wider, 5000, 4000, 5024, 4000)));
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), codec::errc::corrupt);
}

// An LZW tile of no bytes wanted writes nothing (it wrote its first code)
TEST(CodecMemory_Tests, TiffLzwOfNoBytesWritesNothing) {
    const uint8_t in[] = {0x80, 0x00, 0x20, 0x20};   // the clear code, then the code 0
    uint8_t out[1] = {0xEE};
    bool ok = false;
    EXPECT_EQ(codec::detail::tiff_codec::unlzw(in, sizeof in, out, 0, ok), 0u);
    EXPECT_TRUE(ok);
    EXPECT_EQ(out[0], 0xEE);
}

// codec-a 6: every entry's values were read whatever its tag: an IFD of n
// entries each over the whole file was n times the file
TEST(CodecMemory_Tests, TiffIfdOfManyEntriesIsLinear) {
    auto file_of = [](size_t n) {
        std::vector<Entry> entries = one_gray_pixel();
        const uint32_t size = uint32_t(8 + 2 + 2 + 12 * (entries.size() + n) + 4);
        for (size_t i = 0; i < n; ++i) {
            entries.push_back({50000, 1, size - 8, 8});
        }
        std::string f = tiff_file(std::string(1, char(99)), entries);
        EXPECT_EQ(f.size(), size);
        return f;
    };
    auto im = codec::tiff::decode(bytes(file_of(65000 - 6)));
    ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    EXPECT_EQ(bytes_of(im->row(0)), std::string(1, char(99)));
    EXPECT_LINEAR([&](size_t n) { return file_of(n); },
                  [](const std::string& f) { return codec::tiff::decode(bytes(f)).has_value(); },
                  linearity::Options{.n = 256, .max_n = 65000});
}

// A tag repeated keeps its first entry, and its repeats are not read (each
// copied an array of the file's size)
TEST(CodecMemory_Tests, TiffRepeatedTagKeepsTheFirstAndIsLinear) {
    auto file_of = [](size_t n) {
        std::vector<Entry> entries = {{256, 3, 1, 1}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1}, {273, 4, 1, 8}};
        const uint32_t size = uint32_t(8 + 2 + 2 + 12 * (entries.size() + 1 + n) + 4);
        for (size_t i = 0; i < n; ++i) {
            entries.push_back({273, 4, (size - 8) / 4, 8});
        }
        entries.push_back({279, 4, 1, 1});
        return tiff_file(std::string(1, char(42)), entries);
    };
    auto im = codec::tiff::decode(bytes(file_of(1000)));
    ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    EXPECT_EQ(bytes_of(im->row(0)), std::string(1, char(42)));
    EXPECT_LINEAR([&](size_t n) { return file_of(n); },
                  [](const std::string& f) { return codec::tiff::decode(bytes(f)).has_value(); },
                  linearity::Options{.n = 256, .max_n = 65000});
}

// The chain of IFDs: each page's offset looked up in a list of those read
// (quadratic in the pages); a chain that loops is still refused
TEST(CodecMemory_Tests, TiffChainOfIfdsIsLinear) {
    auto chain = [](size_t pages) {
        std::string s = "II";
        put16(s, 42);
        put32(s, 10);
        s += char(7);
        s += '\0';
        const std::vector<Entry> entries = one_gray_pixel();
        for (size_t i = 0; i < pages; ++i) {
            put16(s, uint32_t(entries.size()));
            for (const Entry& e : entries) {
                put_entry(s, e);
            }
            put32(s, i + 1 < pages ? uint32_t(s.size() + 4) : 0);
        }
        return s;
    };
    auto all = codec::tiff::decode_all(bytes(chain(3)));
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    EXPECT_EQ(all->size(), 3u);
    std::string loop = chain(2);
    const uint32_t second = 10 + 2 + 12 * 6 + 4;
    loop[second + 2 + 12 * 6] = char(10);   // the second page's next: the first
    auto looped = codec::tiff::decode_all(bytes(loop));
    ASSERT_FALSE(looped.has_value());
    EXPECT_EQ(looped.error().code(), codec::errc::corrupt);
    EXPECT_LINEAR([&](size_t n) { return chain(n); },
                  [](const std::string& f) { return codec::tiff::decode_all(bytes(f)).has_value(); },
                  linearity::Options{.n = 16000, .max_n = 65536});   // n at once: the old scan of the chain dominates at 64000 pages
}

// A chain of small pages each with a StripOffsets array of the whole file:
// the arrays were read whole for every page (pages times the file); a page
// now reads as many values as it has strips
TEST(CodecMemory_Tests, TiffChainOfPagesWithLargeArraysIsLinear) {
    auto chain = [](size_t pages) {
        // at 8 the LONG 12 (the first offset), at 12 the pixel
        std::string s = "II";
        put16(s, 42);
        put32(s, 0);
        put32(s, 12);
        s += char(9);
        s += std::string(3, '\0');
        s[4] = char(16);
        const size_t ifd = 2 + 6 * 12 + 4;
        const uint32_t size = uint32_t(16 + pages * ifd);
        for (size_t i = 0; i < pages; ++i) {
            const std::vector<Entry> entries = {{256, 3, 1, 1}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                                {273, 4, (size - 8) / 4, 8}, {279, 4, 1, 1}};
            put16(s, uint32_t(entries.size()));
            for (const Entry& e : entries) {
                put_entry(s, e);
            }
            put32(s, i + 1 < pages ? uint32_t(s.size() + 4) : 0);
        }
        return s;
    };
    auto all = codec::tiff::decode_all(bytes(chain(3)));
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    ASSERT_EQ(all->size(), 3u);
    EXPECT_EQ(bytes_of((*all)[2].row(0)), std::string(1, char(9)));
    EXPECT_LINEAR([&](size_t n) { return chain(n); },
                  [](const std::string& f) { return codec::tiff::decode_all(bytes(f)).has_value(); },
                  linearity::Options{.n = 250, .max_n = 65536});
}

// Pages that all point at one ICC profile keep it while the profiles kept
// come to at most max_metadata and the file's size; the pages past that
// are read without it
TEST(CodecMemory_Tests, TiffProfilesOfAllPagesAreBounded) {
    const size_t pages = 2000;
    const std::string profile(65536, 'p');
    std::string s = "II";
    put16(s, 42);
    put32(s, uint32_t(8 + 2 + profile.size()));
    s += char(3);
    s += '\0';
    s += profile;
    const size_t ifd = 2 + 7 * 12 + 4;
    for (size_t i = 0; i < pages; ++i) {
        const std::vector<Entry> entries = {{256, 3, 1, 1}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                            {273, 4, 1, 8}, {279, 4, 1, 1}, {34675, 7, uint32_t(profile.size()), 10}};
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, i + 1 < pages ? uint32_t(s.size() + 4) : 0);
    }
    ASSERT_EQ(s.size(), 8 + 2 + profile.size() + pages * ifd);
    codec::decode_options o;
    o.limits.max_metadata = profile.size();
    auto all = codec::tiff::decode_all(bytes(s), o);
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    ASSERT_EQ(all->size(), pages);
    size_t kept = 0;
    for (size_t i = 0; i < pages; ++i) {
        kept += (*all)[i].icc().size() == profile.size();
    }
    const uint64_t budget = profile.size() + s.size();
    EXPECT_EQ(kept, budget / profile.size());
    EXPECT_EQ((*all)[0].icc().size(), profile.size());
}

// Strips that point at overlapping bytes: what the strips of a page come
// to is at most twice the file and the page's decoded bytes (strips of
// empty Deflate blocks or long counts each walked the file). Strips at
// offsets 1 apart are distinct references, each charged: too_large; the
// same 1000 strips all at one offset and count are one reference, decoded
// once and copied (TiffRepeats), and read
TEST(CodecMemory_Tests, TiffStripsSharingBytesAreTooLarge) {
    const uint32_t rows = 1000;
    const std::string data(65536, '\x11');
    auto file_of = [&](bool shifted) {
        std::string s = "II";
        put16(s, 42);
        put32(s, 0);
        s += data;
        const uint32_t offsets = uint32_t(s.size());
        for (uint32_t i = 0; i < rows; ++i) {
            put32(s, shifted ? 8 + i : 8);
        }
        const uint32_t counts = uint32_t(s.size());
        for (uint32_t i = 0; i < rows; ++i) {
            put32(s, uint32_t(data.size()) - rows);
        }
        const uint32_t at = uint32_t(s.size());
        s[4] = char(at);
        s[5] = char(at >> 8);
        s[6] = char(at >> 16);
        s[7] = char(at >> 24);
        const std::vector<Entry> entries = {{256, 3, 1, 1}, {257, 3, 1, rows}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                            {273, 4, rows, offsets}, {278, 3, 1, 1}, {279, 4, rows, counts}};
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, 0);
        return s;
    };
    auto im = codec::tiff::decode(bytes(file_of(true)));
    ASSERT_FALSE(im.has_value());
    EXPECT_EQ(im.error().code(), codec::errc::too_large);
    auto same = codec::tiff::decode(bytes(file_of(false)));
    ASSERT_TRUE(same.has_value()) << same.error().message().as_string_view();
    ASSERT_EQ(same->height(), rows);
    EXPECT_EQ(bytes_of(same->row(0)), std::string(1, '\x11'));
    EXPECT_EQ(bytes_of(same->row(rows - 1)), std::string(1, '\x11'));
    // two strips of the same byte: inside twice the file, read
    std::string pair_of = "II";
    put16(pair_of, 42);
    put32(pair_of, 10);
    pair_of += char(6);
    pair_of += '\0';
    const std::vector<Entry> two = {{256, 3, 1, 1}, {257, 3, 1, 2}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                    {273, 4, 2, 8}, {278, 3, 1, 1}, {279, 4, 2, 1}};
    // offsets 8, 8 and counts 1, 1 fit their entries only as SHORTs
    put16(pair_of, uint32_t(two.size()));
    for (const Entry& e : two) {
        if (e.tag == 273 || e.tag == 279) {
            put16(pair_of, e.tag);
            put16(pair_of, 3);
            put32(pair_of, 2);
            put16(pair_of, e.value);
            put16(pair_of, e.value);
        } else {
            put_entry(pair_of, e);
        }
    }
    put32(pair_of, 0);
    auto shared = codec::tiff::decode(bytes(pair_of));
    ASSERT_TRUE(shared.has_value()) << shared.error().message().as_string_view();
    EXPECT_EQ(bytes_of(shared->row(1)), std::string(1, char(6)));
}

// Tiles that point at the same bytes (writers that deduplicate tiles:
// GDAL's sparse and repeated tiles) are decoded once and copied, and their
// bytes charged once: a page of 10 000 tiles of one tile decodes, in time
// linear in the tiles, to that tile everywhere; tiles at offsets 1 apart
// are each charged and pass the budget
namespace {
    // A gray page of width x height in tiles of tw x th, of the
    // compression given, the data at 8 and each tile at offsets[i] with
    // `count` bytes
    std::string tiff_tiles(uint32_t width, uint32_t height, uint32_t tw, uint32_t th, uint32_t compression, const std::string& data,
                           const std::vector<uint32_t>& offsets, uint32_t count) {
        std::string s = "II";
        put16(s, 42);
        put32(s, 0);
        s += data;
        if (s.size() & 1) {
            s += '\0';
        }
        const uint32_t offsets_at = uint32_t(s.size());
        for (uint32_t o : offsets) {
            put32(s, o);
        }
        const uint32_t counts_at = uint32_t(s.size());
        for (size_t i = 0; i < offsets.size(); ++i) {
            put32(s, count);
        }
        const uint32_t ifd = uint32_t(s.size());
        s[4] = char(ifd);
        s[5] = char(ifd >> 8);
        s[6] = char(ifd >> 16);
        s[7] = char(ifd >> 24);
        const std::vector<Entry> entries = {{256, 4, 1, width}, {257, 4, 1, height}, {258, 3, 1, 8}, {259, 3, 1, compression}, {262, 3, 1, 1},
                                            {322, 4, 1, tw}, {323, 4, 1, th}, {324, 4, uint32_t(offsets.size()), offsets_at},
                                            {325, 4, uint32_t(offsets.size()), counts_at}};
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, 0);
        return s;
    }

    // A gray page of across x down tiles of 16 x 16, uncompressed
    std::string tiled_page(uint32_t across, uint32_t down, const std::string& data, const std::vector<uint32_t>& offsets, uint32_t count) {
        return tiff_tiles(across * 16, down * 16, 16, 16, 1, data, offsets, count);
    }

    // A tile's 256 bytes, then padding to `count`: a count past what the
    // tile needs, as a writer may leave
    std::string one_tile(uint32_t count) {
        std::string t(count, '\0');
        for (int i = 0; i < 256; ++i) {
            t[size_t(i)] = char(i * 7 + 3);
        }
        return t;
    }
}

TEST(CodecMemory_Tests, TiffRepeatedTilesDecodeOnce) {
    const uint32_t count = 4096;
    const std::string tile = one_tile(count);
    auto file_of = [&](size_t tiles) {
        return tiled_page(uint32_t(tiles), 1, tile, std::vector<uint32_t>(tiles, 8), count);
    };
    {
        const std::string file = tiled_page(100, 100, tile, std::vector<uint32_t>(10'000, 8), count);
        auto im = codec::tiff::decode(bytes(file));
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        ASSERT_EQ(im->width(), 1600u);
        ASSERT_EQ(im->height(), 1600u);
        bool same = true;
        for (uint32_t y = 0; y < 1600 && same; ++y) {
            std::string want;
            for (int t = 0; t < 100; ++t) {
                want += tile.substr(size_t(y % 16) * 16, 16);
            }
            same = bytes_of(im->row(y)) == want;
        }
        EXPECT_TRUE(same);
    }
    EXPECT_LINEAR([&](size_t n) { return file_of(n); },
                  [](const std::string& f) { return codec::tiff::decode(bytes(f)).has_value(); },
                  linearity::Options{.n = 256, .max_n = 1u << 18});
    // the same tiles at offsets 1 apart: distinct references, each charged
    const size_t tiles = 1000;
    std::vector<uint32_t> shifted(tiles);
    for (size_t i = 0; i < tiles; ++i) {
        shifted[i] = uint32_t(8 + i);
    }
    const std::string padded = one_tile(count) + std::string(tiles, '\0');
    auto refused = codec::tiff::decode(bytes(tiled_page(uint32_t(tiles), 1, padded, shifted, count)));
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), codec::errc::too_large);
}

// The same for JPEG tiles: one JPEG of noise decoded once for every tile
// pointing at it, over a page of 1000 x 1000 (the last column and row of
// tiles clipped at its edges, 8 of their 16 pixels). Before the repeats the
// tiles' bytes were each charged: a JPEG of more than about 252 bytes (this
// one) over 3969 tiles came past twice the file and the page
TEST(CodecMemory_Tests, TiffRepeatedJpegTilesDecodeOnce) {
    codec::image tile(16, 16, pixel_format::gray8);
    uint32_t seed = 12345;
    for (uint32_t y = 0; y < 16; ++y) {
        for (uint32_t x = 0; x < 16; ++x) {
            seed = seed * 1103515245u + 12345u;
            tile.row(y).data()[x] = std::byte(seed >> 24);
        }
    }
    auto j = codec::jpeg::encode(tile);
    ASSERT_TRUE(j.has_value());
    const std::string js(reinterpret_cast<const char*>(j->data()), j->size());
    ASSERT_GT(js.size(), 300u);
    const uint32_t side = 1000, across = (side + 15) / 16;
    auto im = codec::tiff::decode(bytes(tiff_tiles(side, side, 16, 16, 7, js, std::vector<uint32_t>(size_t(across) * across, 8), uint32_t(js.size()))));
    ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    auto one = codec::jpeg::decode(*j);
    ASSERT_TRUE(one.has_value());
    bool same = true;
    for (uint32_t y = 0; y < side && same; ++y) {
        const std::string row = bytes_of(one->row(y % 16));
        std::string want;
        for (uint32_t x = 0; x < side; ++x) {
            want += row[x % 16];
        }
        same = bytes_of(im->row(y)) == want;
    }
    EXPECT_TRUE(same);
}

// Repeats clipped at the page's edges, uncompressed: tiles of 16 x 16 over
// a page of 40 x 24 (the last column 8 pixels wide, the last row 8 high),
// all of one tile; strips of 4 rows over a page of 10 rows, all at one
// strip's bytes: the last strip, of 2 rows, decodes its own (fewer bytes
// than the strip decoded first)
TEST(CodecMemory_Tests, TiffRepeatsClippedAtThePageEdges) {
    const std::string tile = one_tile(256);
    auto tiled = codec::tiff::decode(bytes(tiff_tiles(40, 24, 16, 16, 1, tile, std::vector<uint32_t>(6, 8), 256)));
    ASSERT_TRUE(tiled.has_value()) << tiled.error().message().as_string_view();
    for (uint32_t y = 0; y < 24; ++y) {
        std::string want;
        for (uint32_t x = 0; x < 40; ++x) {
            want += tile[size_t(y % 16) * 16 + x % 16];
        }
        ASSERT_EQ(bytes_of(tiled->row(y)), want) << y;
    }
    std::string data;
    for (int i = 0; i < 16; ++i) {
        data += char(i);
    }
    // three strips of 4 rows (the last of 2) at the 16 bytes at 8: the
    // offsets and counts as LONGs after the data, then the IFD
    std::string s = "II";
    put16(s, 42);
    put32(s, 0);
    s += data;
    const uint32_t offsets = uint32_t(s.size());
    for (int i = 0; i < 3; ++i) {
        put32(s, 8);
    }
    const uint32_t counts = uint32_t(s.size());
    for (int i = 0; i < 3; ++i) {
        put32(s, 16);
    }
    const uint32_t at = uint32_t(s.size());
    s[4] = char(at);
    s[5] = char(at >> 8);
    const std::vector<Entry> entries = {{256, 3, 1, 4}, {257, 3, 1, 10}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                        {273, 4, 3, offsets}, {278, 3, 1, 4}, {279, 4, 3, counts}};
    put16(s, uint32_t(entries.size()));
    for (const Entry& e : entries) {
        put_entry(s, e);
    }
    put32(s, 0);
    auto strips = codec::tiff::decode(bytes(s));
    ASSERT_TRUE(strips.has_value()) << strips.error().message().as_string_view();
    for (uint32_t y = 0; y < 10; ++y) {
        ASSERT_EQ(bytes_of(strips->row(y)), data.substr(size_t(y % 4) * 4, 4)) << y;
    }
}

// Tiles that cover their page many times: each within the bound of one tile
// (the page with its sides rounded up to 16, or 4096 x 4096), but laid
// across the short side of a thin page: 4096 tiles of 16 x 2^20 over a page
// of 65536 x 1 decoded 2^36 pixels. The tiles together cover at most eight
// times the page, 4096 x 4096 or max_pixels, whichever is more: with
// max_pixels 2^22, 256 tiles of 16 x 8192 over 4096 x 1024 (exactly eight
// times) are read, of 16 x 8208 are not; with the default the same are read
TEST(CodecMemory_Tests, TiffTilesCoveringThePageManyTimesAreTooLarge) {
    auto thin = codec::tiff::decode(bytes(tiff_tiles(65536, 1, 16, 1u << 20, 1, std::string(1, '\0'), std::vector<uint32_t>(4096, 8), 1)));
    ASSERT_FALSE(thin.has_value());
    EXPECT_EQ(thin.error().code(), codec::errc::too_large);
    codec::decode_options o;
    o.limits.max_pixels = 1u << 22;
    auto packed = [](size_t n) {
        std::vector<uint8_t> raw(n, 9);
        std::vector<uint8_t> out;
        codec::detail::tiff_codec::packbits(raw.data(), raw.size(), out);
        return std::string(reinterpret_cast<const char*>(out.data()), out.size());
    };
    const std::string at_tile = packed(16 * 8192);
    auto at = codec::tiff::decode(bytes(tiff_tiles(4096, 1024, 16, 8192, 32773, at_tile, std::vector<uint32_t>(256, 8), uint32_t(at_tile.size()))), o);
    ASSERT_TRUE(at.has_value()) << at.error().message().as_string_view();
    EXPECT_EQ(bytes_of(at->row(1023)), std::string(4096, char(9)));
    const std::string past_tile = packed(16 * 8208);
    const std::string past_file = tiff_tiles(4096, 1024, 16, 8208, 32773, past_tile, std::vector<uint32_t>(256, 8), uint32_t(past_tile.size()));
    auto past = codec::tiff::decode(bytes(past_file), o);
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().code(), codec::errc::too_large);
    auto past_default = codec::tiff::decode(bytes(past_file));
    ASSERT_TRUE(past_default.has_value()) << past_default.error().message().as_string_view();
    // a page of 3000 x 50 under two tiles of 2048 x 2048 (the overviews of
    // a cloud-optimized GeoTIFF) is read
    const std::string big = packed(2048 * 2048);
    auto overview = codec::tiff::decode(bytes(tiff_tiles(3000, 50, 2048, 2048, 32773, big, std::vector<uint32_t>(2, 8), uint32_t(big.size()))));
    ASSERT_TRUE(overview.has_value()) << overview.error().message().as_string_view();
    EXPECT_EQ(bytes_of(overview->row(49)), std::string(3000, char(9)));
}

// A strip whose bytes lie past the file is corrupt, before its bytes are
// charged (a count past twice the file was too_large). The file is 88
// bytes, the strip at 8: a count of 80 ends at its end and is read
TEST(CodecMemory_Tests, TiffStripPastTheFileIsCorrupt) {
    for (uint32_t count : {80u, 81u, 1000u, 0xFFFFFF00u}) {
        const std::string file = tiff_file(std::string(1, char(5)), {{256, 3, 1, 1}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                                                    {273, 4, 1, 8}, {279, 4, 1, count}});
        ASSERT_EQ(file.size(), 88u);
        auto im = codec::tiff::decode(bytes(file));
        if (count == 80) {
            ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
            EXPECT_EQ(bytes_of(im->row(0)), std::string(1, char(5)));
            continue;
        }
        ASSERT_FALSE(im.has_value()) << count;
        EXPECT_EQ(im.error().code(), codec::errc::corrupt) << count;
    }
}

// JPEGTables past 64 KB are corrupt (they go in front of every strip)
TEST(CodecMemory_Tests, TiffJpegTablesPast64KbAreCorrupt) {
    const codec::image part(16, 16, pixel_format::gray8);
    auto pj = codec::jpeg::encode(part);
    ASSERT_TRUE(pj.has_value());
    const std::string j(reinterpret_cast<const char*>(pj->data()), pj->size());
    for (uint32_t n : {65536u, 65537u}) {
        const std::string data = j + std::string(n, '\0');
        auto im = codec::tiff::decode(bytes(tiff_file(data, {{256, 3, 1, 16}, {257, 3, 1, 16}, {258, 3, 1, 8}, {259, 3, 1, 7}, {262, 3, 1, 1},
                                                             {273, 4, 1, 8}, {279, 4, 1, uint32_t(j.size())},
                                                             {347, 7, n, uint32_t(8 + j.size())}})));
        ASSERT_FALSE(im.has_value());   // tables of zeros are no JPEG tables
        if (n > 65536) {
            EXPECT_EQ(im.error().code(), codec::errc::corrupt);
            EXPECT_NE(std::string(im.error().message().as_string_view()).find("64 KB"), std::string::npos);
        } else {
            EXPECT_EQ(std::string(im.error().message().as_string_view()).find("64 KB"), std::string::npos);
        }
    }
}

// codec-a 7: each strip's JPEG was decoded with the page's limits, so
// strips of one row could all point at one large JPEG; a strip's JPEG is
// now no larger than the strip padded to 16
TEST(CodecMemory_Tests, TiffJpegStripsAreBoundedByTheirSize) {
    const codec::image big(64, 64, pixel_format::rgb8);
    auto jpg = codec::jpeg::encode(big);
    ASSERT_TRUE(jpg.has_value());
    const std::string j(reinterpret_cast<const char*>(jpg->data()), jpg->size());
    // two strips of one row, both at the same 64 x 64 JPEG
    // the JPEG at 8, the offsets and the counts after it, then the IFD
    std::string shared = "II";
    put16(shared, 42);
    put32(shared, 0);   // the IFD's offset, set below
    shared += j;
    if (j.size() & 1) {
        shared += '\0';
    }
    const uint32_t arrays = uint32_t(shared.size());
    put32(shared, 8);
    put32(shared, 8);
    std::string counts;
    put32(counts, uint32_t(j.size()));
    put32(counts, uint32_t(j.size()));
    shared[4] = char(arrays + 16);
    shared[5] = char((arrays + 16) >> 8);
    shared[6] = char((arrays + 16) >> 16);
    shared[7] = char((arrays + 16) >> 24);
    shared += counts;
    const std::vector<Entry> fields = {{256, 3, 1, 64}, {257, 3, 1, 2}, {258, 3, 1, 8}, {259, 3, 1, 7}, {262, 3, 1, 2},
                                       {273, 4, 2, arrays}, {277, 3, 1, 3}, {278, 3, 1, 1}, {279, 4, 2, arrays + 8}};
    put16(shared, uint32_t(fields.size()));
    for (const Entry& e : fields) {
        put_entry(shared, e);
    }
    put32(shared, 0);
    auto im = codec::tiff::decode(bytes(shared));
    ASSERT_FALSE(im.has_value());
    EXPECT_EQ(im.error().code(), codec::errc::too_large);
    // a strip of 16 rows: a JPEG of 64 x 16 is read, one of 64 x 17 is not
    for (uint32_t h : {16u, 17u}) {
        const codec::image part(64, h, pixel_format::rgb8);
        auto pj = codec::jpeg::encode(part);
        ASSERT_TRUE(pj.has_value());
        const std::string pjs(reinterpret_cast<const char*>(pj->data()), pj->size());
        auto one = codec::tiff::decode(bytes(tiff_file(pjs, {{256, 3, 1, 64}, {257, 3, 1, 16}, {258, 3, 1, 8}, {259, 3, 1, 7}, {262, 3, 1, 2},
                                                             {273, 4, 1, 8}, {277, 3, 1, 3}, {278, 3, 1, 16}, {279, 4, 1, uint32_t(pjs.size())}})));
        if (h == 16) {
            ASSERT_TRUE(one.has_value()) << h << ": " << one.error().message().as_string_view();
            EXPECT_EQ(one->height(), 16u);
        } else {
            ASSERT_FALSE(one.has_value());
            EXPECT_EQ(one.error().code(), codec::errc::too_large);
        }
    }
}

// PA-1: a JPEG page was made before its first strip decoded, so a header of
// 8192 x 8192 over one strip cut short set 64 MB aside; the page is made at
// the first strip that decodes, the cut strip ends the decode as before. The
// managed heap's committed bytes (Release counts no managed bytes per
// thread) grow by less than the page across the call: 64 MB before
TEST(CodecMemory_Tests, TiffJpegPageWaitsForItsFirstStrip) {
    codec::image part(16, 16, pixel_format::gray8);
    uint32_t seed = 1;
    for (auto& b : part.pixels()) {
        seed = seed * 1103515245u + 12345u;
        b = std::byte(seed >> 24);
    }
    auto pj = codec::jpeg::encode(part);
    ASSERT_TRUE(pj.has_value());
    const std::string cut(reinterpret_cast<const char*>(pj->data()), pj->size() - 40);
    const std::string file = tiff_file(cut, {{256, 3, 1, 8192}, {257, 3, 1, 8192}, {258, 3, 1, 8}, {259, 3, 1, 7}, {262, 3, 1, 1},
                                             {273, 4, 1, 8}, {278, 3, 1, 8192}, {279, 4, 1, uint32_t(cut.size())}});
    collector::force_collect(true);
    const size_t before = collector::get_committed_memory();
    bool failed = false;
    off_frame([&] {
        auto im = codec::tiff::decode(bytes(file));
        failed = !im.has_value();
    });
    const size_t after = collector::get_committed_memory();
    EXPECT_TRUE(failed);
    EXPECT_LT(after > before ? after - before : 0, size_t(16) << 20);
    // the same page whose strip is whole decodes (the page made at it)
    const std::string whole(reinterpret_cast<const char*>(pj->data()), pj->size());
    auto im = codec::tiff::decode(bytes(tiff_file(whole, {{256, 3, 1, 16}, {257, 3, 1, 16}, {258, 3, 1, 8}, {259, 3, 1, 7}, {262, 3, 1, 1},
                                                          {273, 4, 1, 8}, {278, 3, 1, 16}, {279, 4, 1, uint32_t(whole.size())}})));
    ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    auto direct = codec::jpeg::decode(*pj);
    ASSERT_TRUE(direct.has_value());
    EXPECT_TRUE(std::equal(im->pixels().begin(), im->pixels().end(), direct->pixels().begin(), direct->pixels().end()));
}

// codec-a 3: a block's buffer was its channels times its lines, bounded by
// nothing: 4096 FLOAT channels over a window of 10^6 x 100 (inside
// max_pixels) and a ZIP chunk of 10 bytes asked for 262 GB
TEST(CodecMemory_Tests, ExrChannelsPastTheImageBoundAreTooLarge) {
    std::vector<std::pair<std::string, int>> channels = {{"R", 2}};
    for (int i = 0; channels.size() < 4096; ++i) {
        char name[8];
        std::snprintf(name, sizeof name, "c%04d", i);
        channels.emplace_back(name, 2);
    }
    std::string f = exr_header(channels, 3, 0, 0, 999'999, 99);
    const uint64_t chunk = f.size() + 7 * 8;
    for (int b = 0; b < 7; ++b) {
        put64(f, chunk);
    }
    put32(f, 0);
    put32(f, 10);
    f += std::string(10, '\0');
    auto im = codec::exr::decode(bytes(f));
    ASSERT_FALSE(im.has_value());
    EXPECT_EQ(im.error().code(), codec::errc::too_large);
}

// The bound: 16 bytes a pixel of max_pixels over the largest block, every
// channel's samples in it. A line of 16 pixels of four FLOAT channels is at
// it with max_pixels 16 and decodes; a fifth channel passes it. Many
// channels over the window are not refused while each block is inside
TEST(CodecMemory_Tests, ExrBlockBoundBoundaries) {
    codec::image four(16, 1, pixel_format::rgba_f32);
    auto file = codec::exr::encode(four);
    ASSERT_TRUE(file.has_value());
    codec::decode_options o;
    o.limits.max_pixels = 16;
    auto at = codec::exr::decode(*file, o);
    ASSERT_TRUE(at.has_value()) << at.error().message().as_string_view();
    const std::string five = exr_header({{"A", 2}, {"B", 2}, {"G", 2}, {"R", 2}, {"Z", 2}}, 0, 0, 0, 15, 0);
    auto past = codec::exr::decode(bytes(five), o);
    ASSERT_FALSE(past.has_value());
    EXPECT_EQ(past.error().code(), codec::errc::too_large);
    // half channels take half: five HALF channels are inside the bound
    const std::string halves = exr_header({{"A", 1}, {"B", 1}, {"G", 1}, {"R", 1}, {"Z", 1}}, 0, 0, 0, 15, 0);
    auto inside = codec::exr::decode(bytes(halves), o);
    ASSERT_FALSE(inside.has_value());
    EXPECT_NE(inside.error().code(), codec::errc::too_large);   // the file ends after its header
    // a window of 16 x 16 of five FLOAT channels with max_pixels 256: the
    // window's samples (5120 bytes) pass 16 bytes a pixel (4096), a block of
    // one line (320 bytes) does not: read on
    codec::decode_options wide;
    wide.limits.max_pixels = 256;
    const std::string passes = exr_header({{"A", 2}, {"B", 2}, {"G", 2}, {"R", 2}, {"Z", 2}}, 0, 0, 0, 15, 15);
    auto read_on = codec::exr::decode(bytes(passes), wide);
    ASSERT_FALSE(read_on.has_value());
    EXPECT_NE(read_on.error().code(), codec::errc::too_large);
    // the same window as ZIP, blocks of 16 lines: a block of the whole
    // window, 5120 bytes, past 4096
    const std::string zip = exr_header({{"A", 2}, {"B", 2}, {"G", 2}, {"R", 2}, {"Z", 2}}, 3, 0, 0, 15, 15);
    auto zip_past = codec::exr::decode(bytes(zip), wide);
    ASSERT_FALSE(zip_past.has_value());
    EXPECT_EQ(zip_past.error().code(), codec::errc::too_large);
    // tiles: one of 16 x 16 is the window (past), one of 16 x 8 half of it
    // (inside: read on); a tile wider than the window counts the window's width
    for (uint32_t th : {16u, 8u}) {
        const std::string tiled = exr_header({{"A", 2}, {"B", 2}, {"G", 2}, {"R", 2}, {"Z", 2}}, 0, 0, 0, 15, 15, 64, th);
        auto im = codec::exr::decode(bytes(tiled), wide);
        ASSERT_FALSE(im.has_value());
        if (th == 16) {
            EXPECT_EQ(im.error().code(), codec::errc::too_large);
        } else {
            EXPECT_NE(im.error().code(), codec::errc::too_large) << im.error().message().as_string_view();
        }
    }
}

// The blocks together: each entry of the offset table decodes at most the
// largest block, and entries that all point at one chunk of a few KB over a
// window of many channels decompressed terabytes (each block inside the
// bound of one). The blocks come to at most 16 bytes a pixel of max_pixels
// or 2048 times the file, whichever is more: a window of 1024 x 1024 of 16
// FLOAT channels, ZIPS (a line a block, 65,536 bytes), is 2^26 bytes of
// blocks from a file of about 8.6 KB (the bounds 2^24, and about 17.6 MB):
// too_large before any chunk is read; 4 channels, 2^24 bytes, are inside
// both and pass this bound, to a table of offsets of nothing. 5 channels,
// 21 MB, pass 16 bytes a pixel: refused from a file of 8.4 KB, pass it in
// one of 12.5 KB (2048 times it, 25.6 MB). Past this bound, the bytes after
// the table hold no sample (DESIGN 561 (3), fix-mem-pa): refused as
// unexpected_end before the image (corrupt at the first offset before)
TEST(CodecMemory_Tests, ExrBlocksTogetherAreBoundedByTheFile) {
    codec::decode_options o;
    o.limits.max_pixels = 1u << 20;
    for (int count : {5, 16, 4}) {
        std::vector<std::pair<std::string, int>> channels = {{"R", 2}};
        for (int i = 1; i < count; ++i) {
            char name[8];
            std::snprintf(name, sizeof name, "c%02d", i);
            channels.emplace_back(name, 2);
        }
        std::string f = exr_header(channels, 2, 0, 0, 1023, 1023);
        std::string table;
        for (int b = 0; b < 1024; ++b) {
            put64(table, 0);
        }
        ASSERT_LT(f.size() + table.size(), 9000u);
        auto im = codec::exr::decode(bytes(f + table), o);
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), count == 4 ? codec::errc::unexpected_end : codec::errc::too_large) << count << ": " << im.error().message().as_string_view();
        if (count == 5) {
            // 4 KB more of header: 2048 times the file passes 20 MB
            f.pop_back();
            exr_attribute(f, "notes", "string", std::string(4096, 'x'));
            f += '\0';
            auto longer = codec::exr::decode(bytes(f + table), o);
            ASSERT_FALSE(longer.has_value());
            EXPECT_EQ(longer.error().code(), codec::errc::unexpected_end) << longer.error().message().as_string_view();
        }
    }
}

// Entries of the offset table that point at one chunk: each block's work
// (its rules and streams for DWA, its decompression) was done over again
// from bytes read once. The chunks the entries point at come to at most
// twice the file: 64 lines of NONE, every entry at the first line's chunk of
// 264 bytes (16 896 bytes from a file of 890), too_large; two lines at
// one chunk, inside twice the file, read
TEST(CodecMemory_Tests, ExrChunksPointedAtPastTwiceTheFileAreTooLarge) {
    for (int lines : {64, 2}) {
        std::string f = exr_header({{"R", 2}}, 0, 0, 0, 63, lines - 1);
        const uint64_t chunk = f.size() + 8 * uint64_t(lines);
        for (int b = 0; b < lines; ++b) {
            put64(f, chunk);
        }
        put32(f, 0);     // the chunk's first line
        put32(f, 256);   // its bytes: 64 FLOAT samples
        f += std::string(256, '\0');
        auto im = codec::exr::decode(bytes(f));
        if (lines == 64) {
            ASSERT_FALSE(im.has_value());
            EXPECT_EQ(im.error().code(), codec::errc::too_large) << im.error().message().as_string_view();
        } else {
            ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
            EXPECT_EQ(im->height(), 2u);
        }
    }
}

// A max_metadata of SIZE_MAX ("no limit") bounds the header at that, not at
// 1 MB (the sum with 1 MB wrapped): a header of 1.5 MB, an attribute after
// its first MB, is read on
TEST(CodecMemory_Tests, ExrHeaderWithNoMetadataLimit) {
    std::string f = exr_header({{"R", 2}}, 0, 0, 0, 0, 0);
    f.pop_back();   // the header's end, put back after a long attribute
    exr_attribute(f, "notes", "string", std::string(3u << 19, 'x'));
    exr_attribute(f, "owner", "string", "x");   // an attribute past 1 MB of header
    f += '\0';
    codec::decode_options o;
    o.limits.max_metadata = SIZE_MAX;
    auto im = codec::exr::decode(bytes(f), o);
    ASSERT_FALSE(im.has_value());
    EXPECT_NE(im.error().code(), codec::errc::too_large) << im.error().message().as_string_view();
    // with the default (64 MB) the same
    auto def = codec::exr::decode(bytes(f));
    ASSERT_FALSE(def.has_value());
    EXPECT_NE(def.error().code(), codec::errc::too_large);
}

// DWA: the count of AC words a block declares, within what its channels
// hold (63 a block of 8 x 8, padded), was allocated before any word was
// read, twice: for a window of one line, eight times its samples, 12 GB from
// a file of 100 KB. A count past 516 words a packed byte and 64 is corrupt
// before anything is made for it (here 2^63 words of no packed bytes, which
// made the old buffer's resize throw)
TEST(CodecMemory_Tests, DwaAcCountPastItsPackedBytesIsCorrupt) {
    using namespace codec::detail::openexr;
    auto block = [](uint64_t ac_count, uint64_t dc_count) {
        std::string b;
        const uint64_t fields[DwaFields] = {2, 0, 0, 0, 0, 0, 0, 0, ac_count, dc_count, 0};
        for (uint64_t f : fields) {
            put64(b, f);
        }
        put16(b, 6);   // the rules' size, itself counted, then one: "Y", DCT, HALF
        b += std::string("Y\0\x04\x01", 4);
        return b;
    };
    const std::vector<std::string_view> names = {"Y"};
    auto st = std::make_unique<DwaState>();
    auto inflate = std::make_unique<compress::detail::InflateState>();
    uint16_t words[8] = {};
    // a channel of 2^61 x 1 samples: 2^58 blocks of 8 x 8, 63 AC words each
    std::vector<BlockChannel> huge = {BlockChannel{1, false, 1, 1, size_t(1) << 61, 1}};
    const std::string past = block(uint64_t(1) << 63, uint64_t(1) << 58);
    EXPECT_EQ(dwa_decode(reinterpret_cast<const uint8_t*>(past.data()), past.size(), names, huge, words, *st, *inflate), DwaStatus::corrupt);
}

// Within what the packed bytes may carry, the AC words still came to 16
// times a block's samples for a window of one line (25 GB from a file of 12
// MB): they take at most the block's bound, two bytes a word for the
// Huffman code, four with zlib's copy, too_large past it. With a bound of
// 1024 bytes, 512 Huffman words (256 zlib) of one packed byte go on to the
// decoding (which refuses the byte), 513 (257) are too_large
TEST(CodecMemory_Tests, DwaAcWordsPastTheLimitAreTooLarge) {
    using namespace codec::detail::openexr;
    auto block = [](uint64_t ac_count, uint64_t zlib) {
        std::string b;
        // one packed AC byte; ten 8 x 8 blocks of the channel (80 x 1)
        const uint64_t fields[DwaFields] = {2, 0, 0, 1, 0, 0, 0, 0, ac_count, 10, zlib};
        for (uint64_t f : fields) {
            put64(b, f);
        }
        put16(b, 6);
        b += std::string("Y\0\x04\x01", 4);
        b += '\0';
        return b;
    };
    const std::vector<std::string_view> names = {"Y"};
    const std::vector<BlockChannel> bc = {BlockChannel{1, false, 1, 1, 80, 1}};
    uint16_t words[80] = {};
    for (uint64_t zlib : {0u, 1u}) {
        const uint64_t at = zlib ? 256 : 512;
        for (uint64_t count : {at, at + 1}) {
            auto st = std::make_unique<DwaState>();
            auto inflate = std::make_unique<compress::detail::InflateState>();
            const std::string b = block(count, zlib);
            EXPECT_EQ(dwa_decode(reinterpret_cast<const uint8_t*>(b.data()), b.size(), names, bc, words, *st, *inflate, 1024),
                      count == at ? DwaStatus::corrupt : DwaStatus::too_large)
                << zlib << " " << count;
        }
    }
}

// DWA's channels were classed by the rules in every block: channels times
// rules a block (4096 channels and 1024 rules, 4 million comparisons a
// block of a few bytes). They are classed when the rules change: n blocks
// of n rules (none matching) take time linear in n
TEST(CodecMemory_Tests, DwaClassesAreMadeOncePerRules) {
    using namespace codec::detail::openexr;
    const size_t channels = 256;
    std::vector<std::string> texts;   // the names' bytes; the decoder takes views of them, as of a file's header
    std::vector<BlockChannel> bc;
    for (size_t i = 0; i < channels; ++i) {
        char name[8];
        std::snprintf(name, sizeof name, "c%03zu", i);
        texts.push_back(name);
        bc.push_back(BlockChannel{1, false, 1, 1, 1, 1});
    }
    const std::vector<std::string_view> names(texts.begin(), texts.end());
    const std::string raw(2 * channels, '\0');
    const vector<byte> zeros = compress::zlib::compress(bytes(raw));
    auto block_of = [&](size_t rules) {
        std::string b;
        const uint64_t fields[DwaFields] = {2, 2 * channels, zeros.size(), 0, 0, 0, 0, 0, 0, 0, 0};
        for (uint64_t f : fields) {
            put64(b, f);
        }
        put16(b, uint32_t(2 + 7 * rules));
        for (size_t r = 0; r < rules; ++r) {
            b += std::string("c99x\0\x00\x01", 7);   // a suffix no channel has, the rest as it is, HALF
        }
        b += std::string(reinterpret_cast<const char*>(zeros.data()), zeros.size());
        return b;
    };
    EXPECT_LINEAR([&](size_t n) { return std::make_pair(block_of(n), n); },
                  [&](const std::pair<std::string, size_t>& in) {
                      auto st = std::make_unique<DwaState>();
                      auto inflate = std::make_unique<compress::detail::InflateState>();
                      std::vector<uint16_t> words(channels);
                      bool ok = true;
                      for (size_t i = 0; i < in.second; ++i) {
                          ok = ok && dwa_decode(reinterpret_cast<const uint8_t*>(in.first.data()), in.first.size(), names, bc, words.data(), *st, *inflate) ==
                                         DwaStatus::ok;
                      }
                      return ok;
                  },
                  linearity::Options{.n = 256, .max_n = 1024});
    // the block itself reads: every word 0
    auto st = std::make_unique<DwaState>();
    auto inflate = std::make_unique<compress::detail::InflateState>();
    std::vector<uint16_t> words(channels, 7);
    const std::string one = block_of(3);
    ASSERT_EQ(dwa_decode(reinterpret_cast<const uint8_t*>(one.data()), one.size(), names, bc, words.data(), *st, *inflate), DwaStatus::ok);
    EXPECT_EQ(std::count(words.begin(), words.end(), uint16_t(0)), ptrdiff_t(channels));
}

// codec-a 4: the guard's iloc took extents of no bytes (index, offset and
// length all 0 bytes) one by one: 65535 items of 65535 of them pushed 68 GB
TEST(CodecMemory_Tests, HeifGuardIlocOfEmptyExtents) {
    // 65535 items of m extents each
    auto file_of = [](size_t m) {
        std::string iloc = std::string("\0\0\0\0", 4) + char(0x00) + char(0x00) + be16(65535);
        for (uint32_t i = 0; i < 65535; ++i) {
            iloc += be16(i + 1) + be16(0) + be16(uint16_t(m));
        }
        return heif_ftyp() + heif_box("meta", be32(0) + heif_box("iloc", iloc));
    };
    const std::string file = file_of(65535);
    EXPECT_FALSE(codec::detail::heif_guard(reinterpret_cast<const uint8_t*>(file.data()), file.size()).has_value());
    // the extents kept once as growth, not against the clock (RULES,
    // tests under load): 16 times the extents an item in the same bytes,
    // about the same time; one by one before, 16 times
    EXPECT_LINEAR(file_of, [](const std::string& f) { return codec::detail::heif_guard(reinterpret_cast<const uint8_t*>(f.data()), f.size()).has_value(); },
                  linearity::Options{.n = 4095, .factor = 16, .max_ratio = 4, .max_n = 65520, .repeats = 3});
}

// The extents of no bytes kept once still read as the extents they stand
// for: an item of three of them joins its data three times, as an item of
// three extents of offset 0 and length 0 written out does
TEST(CodecMemory_Tests, HeifGuardEmptyExtentsReadAsBefore) {
    using namespace codec::detail;
    // the iloc box's body first, then 300 bytes; the item's base the last 5
    // of them ("abcde"), each extent to the end of the file
    const std::string pad = std::string(295, 'x') + "abcde";
    auto file_of = [&](uint8_t sizes, size_t extent_bytes) {
        const size_t body = 4 + 2 + 2 + 2 + 2 + 4 + 2 + 3 * extent_bytes;
        std::string iloc = std::string("\0\0\0\0", 4) + char(sizes) + char(0x40) + be16(1) + be16(1) + be16(0) + be32(uint32_t(body + 295)) + be16(3);
        iloc += std::string(3 * extent_bytes, '\0');   // offsets and lengths of 0
        return iloc + pad;
    };
    auto read = [](const std::string& file, size_t body, HeifMeta& m) {
        HeifBox b;
        b.type = heif_fourcc("iloc");
        b.body = 0;
        b.end = body;
        heif_read_iloc(reinterpret_cast<const uint8_t*>(file.data()), b, m);
    };
    const std::string fa = file_of(0x00, 0), fb = file_of(0x44, 8);
    HeifMeta a, b;
    read(fa, fa.size() - pad.size(), a);
    read(fb, fb.size() - pad.size(), b);
    ASSERT_EQ(a.locations.size(), 1u);
    ASSERT_EQ(b.locations.size(), 1u);
    EXPECT_EQ(a.extents.size(), 1u);
    EXPECT_EQ(b.extents.size(), 3u);
    std::vector<uint8_t> ja, jb;
    const uint8_t* da = nullptr;
    const uint8_t* db = nullptr;
    size_t la = 0, lb = 0, at = 0;
    ASSERT_TRUE(heif_item_data(reinterpret_cast<const uint8_t*>(fa.data()), fa.size(), a, a.locations[0], ja, da, la, at));
    ASSERT_TRUE(heif_item_data(reinterpret_cast<const uint8_t*>(fb.data()), fb.size(), b, b.locations[0], jb, db, lb, at));
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(da), la), "abcdeabcdeabcde");
    EXPECT_EQ(std::string(reinterpret_cast<const char*>(db), lb), "abcdeabcdeabcde");
}

// Classing the channels by the rules takes time (channels + rules) x
// log(rules), not channels x rules: blocks of two sets of rules taking turns
// class them in every block. n channels and n rules (none matching), each
// classing a fresh state, take time near linear in n
TEST(CodecMemory_Tests, DwaClassesAreLinearInChannelsAndRules) {
    using namespace codec::detail::openexr;
    struct Input {
        std::string block;
        std::vector<std::string> names;
        std::vector<BlockChannel> bc;
    };
    auto gen = [](size_t n) {
        Input in;
        for (size_t i = 0; i < n; ++i) {
            char name[8];
            std::snprintf(name, sizeof name, "c%04zu", i);
            in.names.push_back(name);
            in.bc.push_back(BlockChannel{1, false, 1, 1, 1, 1});
        }
        const std::string raw(2 * n, '\0');
        const vector<byte> zeros = compress::zlib::compress(bytes(raw));
        const uint64_t fields[DwaFields] = {2, 2 * n, zeros.size(), 0, 0, 0, 0, 0, 0, 0, 0};
        for (uint64_t f : fields) {
            put64(in.block, f);
        }
        put16(in.block, uint32_t(2 + 8 * n));
        for (size_t r = 0; r < n; ++r) {
            char suffix[8];
            std::snprintf(suffix, sizeof suffix, "z%04zu", r);   // of the channels' length, none of their names
            in.block += std::string(suffix, 5) + std::string("\0\x00\x01", 3);
        }
        in.block += std::string(reinterpret_cast<const char*>(zeros.data()), zeros.size());
        return in;
    };
    EXPECT_LINEAR(gen,
                  [](const Input& in) {
                      bool ok = true;
                      std::vector<uint16_t> words(in.names.size());
                      const std::vector<std::string_view> names(in.names.begin(), in.names.end());
                      for (int k = 0; k < 20; ++k) {
                          auto st = std::make_unique<DwaState>();
                          auto inflate = std::make_unique<compress::detail::InflateState>();
                          ok = ok && dwa_decode(reinterpret_cast<const uint8_t*>(in.block.data()), in.block.size(), names, in.bc, words.data(), *st,
                                                *inflate) == DwaStatus::ok;
                      }
                      return ok;
                  },
                  linearity::Options{.n = 256, .max_n = 1024});
    // a rule of any case and one in case: the first in the list wins, as before
    const std::vector<std::string_view> names = {"x.y", "x.Y", "Y"};
    const std::vector<BlockChannel> bc(3, BlockChannel{1, false, 1, 1, 1, 1});
    const std::vector<DwaRule> rules = {{"Y", -1, DwaScheme::rle, false, 1}, {"y", -1, DwaScheme::dct, true, 1}, {"y", -1, DwaScheme::unknown, false, 1}};
    std::vector<DwaScheme> scheme;
    std::vector<DwaSet> sets;
    ASSERT_TRUE(dwa_classify(rules, names, bc, scheme, sets));
    EXPECT_EQ(scheme[0], DwaScheme::dct);   // "y": the any-case rule comes before the exact one
    EXPECT_EQ(scheme[1], DwaScheme::rle);   // "Y": the exact rule first
    EXPECT_EQ(scheme[2], DwaScheme::rle);
}

// The guard charged an item's bytes only when the item came whole: an item
// of two extents, the first the whole file (length 0) and the second
// outside it, copied the file and was refused, uncharged, and each of 20 000
// iloc entries of it copied the file again (7 GB from 360 KB). What a
// refused item copied is charged: past four times the file, unsupported,
// in milliseconds
TEST(CodecMemory_Tests, HeifGuardRefusedItemsAreCharged) {
    const std::string iinf = heif_box("iinf", be32(0) + be16(1) + infe(1, "hvc1"));
    const uint32_t entries = 20'000;
    // iloc v2: offsets of 4 bytes, lengths of none (0: to the end)
    auto file_of = [&iinf](size_t n) {
        std::string iloc = std::string("\x02\0\0\0", 4) + char(0x40) + char(0x00) + be32(uint32_t(n));
        for (size_t i = 0; i < n; ++i) {
            iloc += be32(1) + be16(0) + be16(0) + be16(2) + be32(0) + be32(0xFFFFFFFFu);
        }
        return heif_ftyp() + heif_box("meta", be32(0) + iinf + heif_box("iloc", iloc));
    };
    const std::string file = file_of(entries);
    optional<codec::error> e = codec::detail::heif_guard(reinterpret_cast<const uint8_t*>(file.data()), file.size());
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->code(), codec::errc::unsupported);
    // as growth, not against the clock (RULES, tests under load):
    // 4 times the entries, about 4 times the time; each entry a copy of the
    // file before, n entries of a file of n: 16 times
    EXPECT_LINEAR(file_of, [](const std::string& f) { return codec::detail::heif_guard(reinterpret_cast<const uint8_t*>(f.data()), f.size()).has_value(); },
                  linearity::Options{.n = 1250, .max_n = entries, .repeats = 3});
    // one such entry is charged once and the file goes on (no HEVC slice to check)
    std::string one = std::string("\x02\0\0\0", 4) + char(0x40) + char(0x00) + be32(1) + be32(1) + be16(0) + be16(0) + be16(2) + be32(0) +
                      be32(0xFFFFFFFFu);
    const std::string small = heif_ftyp() + heif_box("meta", be32(0) + iinf + heif_box("iloc", one));
    EXPECT_FALSE(codec::detail::heif_guard(reinterpret_cast<const uint8_t*>(small.data()), small.size()).has_value());
}

// codec-a 8: metadata::read walked 65535 extents of no bytes for each iloc
// entry (a loop of 65535 iterations for 10 bytes)
TEST(CodecMemory_Tests, MetadataIlocOfEmptyExtentsIsFast) {
    const std::string iinf = heif_box("iinf", be32(0) + be16(1) + infe(1, "Exif"));
    // 100 000 entries of m extents each
    auto file_of = [&iinf](size_t m) {
        std::string iloc = std::string("\x02\0\0\0", 4) + char(0x00) + char(0x00) + be32(100'000);
        for (uint32_t i = 0; i < 100'000; ++i) {
            iloc += be32(1) + be16(0) + be16(0) + be16(uint16_t(m));
        }
        return heif_ftyp() + heif_box("meta", be32(0) + iinf + heif_box("iloc", iloc));
    };
    const std::string file = file_of(65535);
    expected<codec::metadata, codec::error> m = codec::metadata::read(bytes(file));
    ASSERT_TRUE(m.has_value()) << m.error().message().as_string_view();
    EXPECT_TRUE(m->exif().empty());
    // as growth, not against the clock (RULES, tests under load):
    // 16 times the extents of no bytes an entry in the same bytes, about
    // the same time; walked one by one before, 16 times
    EXPECT_LINEAR(file_of, [](const std::string& f) { return codec::metadata::read(bytes(f)).has_value(); },
                  linearity::Options{.n = 4095, .factor = 16, .max_ratio = 4, .max_n = 65520, .repeats = 3});
}

// An Exif item whose header offset points past its bytes is not taken, and
// each later iloc entry of it copied its extent again: the bytes copied out
// of extents are at most four times the file and 1 MB
TEST(CodecMemory_Tests, MetadataRefusedExifItemIsNotCopiedAgain) {
    const std::string iinf = heif_box("iinf", be32(0) + be16(1) + infe(1, "Exif"));
    const uint32_t entries = 100'000;
    // iloc v2: offset and length of 4 bytes; each entry the Exif item, one
    // extent of `length` bytes from the 1 MB at the end of the file
    auto build = [&](uint32_t at, const std::string& items, uint32_t length = 1u << 20) {
        std::string iloc = std::string("\x02\0\0\0", 4) + char(0x44) + char(0x00) + be32(entries);
        for (uint32_t i = 0; i < entries; ++i) {
            iloc += be32(1) + be16(0) + be16(0) + be16(1) + be32(at) + be32(length);
        }
        return heif_ftyp() + heif_box("meta", be32(0) + items + heif_box("iloc", iloc));
    };
    const std::string mdat = heif_box("mdat", std::string(4, '\xff') + std::string((1u << 20) - 4, '\0'));
    const uint32_t at = uint32_t(build(0, iinf).size() + 8);
    const std::string file = build(at, iinf) + mdat;
    expected<codec::metadata, codec::error> m = codec::metadata::read(bytes(file));
    ASSERT_TRUE(m.has_value()) << m.error().message().as_string_view();
    EXPECT_TRUE(m->exif().empty());
    // against the clock no more (RULES, tests under load): against the
    // same file whose Exif extents are 4 bytes (the same 100 000 iloc
    // entries read, the item refused alike, 400 KB copied at most), times
    // under 1 ms counted as 1 ms: the 1 MB copied a few times at most (0.2
    // ms, measured 2026-10-14) against 100 000 copies of it before (100 GB,
    // seconds). An image item as the base read no entry: 0.003 ms against
    // 81 ms of the entries alone in Debug (2026-10-15), a ratio of the
    // parse, not of the copies
    const std::string plain = build(at, iinf, 4) + mdat;
    ASSERT_EQ(plain.size(), file.size());
    EXPECT_TIME_RATIO([&] { return codec::metadata::read(bytes(plain)).has_value(); }, [&] { return codec::metadata::read(bytes(file)).has_value(); },
                      10.0, linearity::Options{.repeats = 3, .resolution = 1e-3});
}

// Each iloc entry looked its item up in the whole list of iinf: n items and
// n entries were n^2
TEST(CodecMemory_Tests, MetadataIlocItemLookupIsLinear) {
    auto file_of = [](size_t n) {
        std::string entries;
        std::string locations;
        for (uint32_t i = 1; i <= n; ++i) {
            entries += heif_box("infe", std::string("\x03\0\0\0", 4) + be32(i) + be16(0) + "Exif" + '\0');
            locations += be32(i) + be16(0) + be16(0) + be16(1) + be32(0) + be32(0);
        }
        const std::string iinf = heif_box("iinf", std::string("\x01\0\0\0", 4) + be32(uint32_t(n)) + entries);
        const std::string iloc = heif_box("iloc", std::string("\x02\0\0\0", 4) + char(0x44) + char(0x00) + be32(uint32_t(n)) + locations);
        return heif_ftyp() + heif_box("meta", be32(0) + iinf + iloc);
    };
    EXPECT_LINEAR([&](size_t n) { return file_of(n); },
                  [](const std::string& f) { return codec::metadata::read(bytes(f)).has_value(); },
                  linearity::Options{.n = 1000, .max_n = 1u << 20});
}

// Sizes in iloc other than 0, 4 and 8 bytes are not read (ISO/IEC
// 14496-12 8.11.3): the item's metadata is not found
TEST(CodecMemory_Tests, MetadataIlocOfOtherSizesIsSkipped) {
    const std::string exif = std::string("MM\0\x2a\0\0\0\x08\0\0", 10) + std::string(4, '\0');
    const std::string item = be32(0) + exif;
    const std::string iinf = heif_box("iinf", be32(0) + be16(1) + infe(1, "Exif"));
    auto with = [&](uint8_t sizes) {
        const unsigned width = sizes >> 4;
        const std::string head = heif_ftyp();
        // the item in mdat after meta: its offset in `width` bytes (3: not allowed)
        auto build = [&](uint32_t at) {
            std::string off;
            for (unsigned k = 0; k < width; ++k) {
                off += char(at >> (8 * (width - 1 - k)));
            }
            std::string len;
            for (unsigned k = 0; k < width; ++k) {
                len += char(uint32_t(item.size()) >> (8 * (width - 1 - k)));
            }
            const std::string iloc = heif_box("iloc", std::string("\0\0\0\0", 4) + char(sizes) + char(0x00) + be16(1) + be16(1) + be16(0) + be16(1) + off + len);
            return head + heif_box("meta", be32(0) + iinf + iloc);
        };
        const uint32_t at = uint32_t(build(0).size() + 8);
        return build(at) + heif_box("mdat", item);
    };
    auto four = codec::metadata::read(bytes(with(0x44)));
    ASSERT_TRUE(four.has_value()) << four.error().message().as_string_view();
    EXPECT_FALSE(four->exif().empty());
    auto three = codec::metadata::read(bytes(with(0x33)));
    ASSERT_TRUE(three.has_value()) << three.error().message().as_string_view();
    EXPECT_TRUE(three->exif().empty());
}

// A max_metadata of SIZE_MAX ("no limit"): the sum with the 4 bytes of an
// EXIF item's offset wrapped to 3 and every HEIF item and JPEG XL brob box
// was past the limit (too_large); now it bounds nothing
TEST(CodecMemory_Tests, MetadataWithNoLimitReadsHeifExif) {
    const std::string exif = std::string("MM\0\x2a\0\0\0\x08\0\0", 10) + std::string(4, '\0');
    const std::string item = be32(0) + exif;
    const std::string iinf = heif_box("iinf", be32(0) + be16(1) + infe(1, "Exif"));
    auto build = [&](uint32_t at) {
        const std::string iloc = heif_box("iloc", std::string("\0\0\0\0", 4) + char(0x44) + char(0x00) + be16(1) + be16(1) + be16(0) + be16(1) + be32(at) +
                                                 be32(uint32_t(item.size())));
        return heif_ftyp() + heif_box("meta", be32(0) + iinf + iloc);
    };
    const std::string file = build(uint32_t(build(0).size() + 8)) + heif_box("mdat", item);
    // the same EXIF in a JPEG XL container, brotli-compressed in a brob box
    const vector<byte> packed = compress::brotli::compress(bytes(item));
    const std::string jxl = std::string("\0\0\0\x0cJXL \r\n\x87\n", 12) + heif_box("ftyp", std::string("jxl ") + be32(0) + "jxl ") +
                            heif_box("brob", "Exif" + std::string(reinterpret_cast<const char*>(packed.data()), packed.size()));
    for (size_t most : {SIZE_MAX, SIZE_MAX - 3, size_t(64) << 20}) {
        for (const std::string* f : {&file, &jxl}) {
            auto m = codec::metadata::read(bytes(*f), codec::limits{.max_metadata = most});
            ASSERT_TRUE(m.has_value()) << most << ": " << m.error().message().as_string_view();
            EXPECT_FALSE(m->exif().empty()) << most;
        }
    }
}

// codec-a 9: HEIF and JPEG XL from a stream were read whole without a bound
// (an endless stream from a peer was memory exhausted); now 8 bytes a pixel
// of max_pixels and 64 MB, errc::too_large past it
#if defined(__APPLE__)
TEST(CodecMemory_Tests, HeifAndJxlStreamsAreBounded) {
    codec::decode_options o;
    o.limits.max_pixels = 1;
    const uint64_t most = codec::detail::stream_limit(o.limits, 8);
    const std::string heic = be32(24) + "ftypheic" + be32(0) + "mif1heic";
    const std::string jxl("\xff\x0a", 2);
    for (const std::string& head : {heic, jxl}) {
        tracked_ptr<Endless> endless = make_tracked<Endless>(head, most + (uint64_t(16) << 20));
        auto im = codec::decode(io::reader(endless), o);
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), codec::errc::too_large) << im.error().message().as_string_view();
        EXPECT_LE(endless->at, most + (uint64_t(1) << 20));
    }
    // at the bound: read whole (and then not an image)
    tracked_ptr<Endless> exact = make_tracked<Endless>(heic, most);
    auto im = codec::decode(io::reader(exact), o);
    ASSERT_FALSE(im.has_value());
    EXPECT_NE(im.error().code(), codec::errc::too_large);
}
#endif

// codec-a 15: limits.max_pixels of UINT64_MAX ("no limit") made the bound
// of a stream read whole wrap to about 64 MB
TEST(CodecMemory_Tests, StreamLimitSaturates) {
    using codec::detail::stream_limit;
    EXPECT_EQ(stream_limit(codec::limits{}, 8), 100'000'000ull * 8 + (64ull << 20));
    EXPECT_EQ(stream_limit(codec::limits{.max_pixels = UINT64_MAX}, 8), UINT64_MAX);
    EXPECT_EQ(stream_limit(codec::limits{.max_pixels = UINT64_MAX}, 1, 0), UINT64_MAX);
    const uint64_t last = (UINT64_MAX - (64ull << 20)) / 16;
    EXPECT_EQ(stream_limit(codec::limits{.max_pixels = last}, 16), last * 16 + (64ull << 20));
    EXPECT_EQ(stream_limit(codec::limits{.max_pixels = last + 1}, 16), UINT64_MAX);
    EXPECT_EQ(stream_limit(codec::limits{.max_pixels = 0}, 8, 0), 0u);
}

TEST(CodecMemory_Tests, StreamsPast64MbWithNoPixelLimit) {
    std::string tiff = tiff_file(std::string(1, char(5)), one_gray_pixel());
    tiff += std::string(size_t(70) << 20, '\0');
    codec::decode_options o;
    o.limits.max_pixels = UINT64_MAX;
    {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&tiff);
        auto im = codec::tiff::decode(io::reader(p), o);
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
        EXPECT_EQ(bytes_of(im->row(0)), std::string(1, char(5)));
    }
    {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&tiff);
        auto im = codec::decode(io::reader(p), o);
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    }
    {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&tiff);
        auto m = codec::metadata::read(io::reader(p), codec::limits{.max_pixels = UINT64_MAX});
        ASSERT_TRUE(m.has_value()) << m.error().message().as_string_view();
    }
    {
        const codec::image px(1, 1, pixel_format::rgba_f32);
        auto exr = codec::exr::encode(px);
        ASSERT_TRUE(exr.has_value());
        std::string e(reinterpret_cast<const char*>(exr->data()), exr->size());
        e += std::string(size_t(70) << 20, '\0');
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&e);
        auto im = codec::exr::decode(io::reader(p), o);
        ASSERT_TRUE(im.has_value()) << im.error().message().as_string_view();
    }
    // the default limit still refuses a stream past it
    {
        codec::decode_options small;
        small.limits.max_pixels = 1;
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&tiff);
        auto im = codec::tiff::decode(io::reader(p), small);
        ASSERT_FALSE(im.has_value());
        EXPECT_EQ(im.error().code(), codec::errc::too_large);
    }
}

// limits.max_total_pixels (owner by recommendation, 2026-10-10): decode_all
// had no bound across pages or entries, only max_pixels for each; a file of
// many pages each under max_pixels could make one call return any number of
// them. The pages and entries together are now counted, the one that would
// pass the limit refused before anything is allocated for it.
namespace {
    codec::image filled(uint32_t w, uint32_t h, pixel_format f, uint8_t v) {
        codec::image im(w, h, f);
        for (uint32_t y = 0; y < h; ++y) {
            auto r = im.row(y);
            std::memset(r.data(), v, r.size());
        }
        return im;
    }

    uint32_t le32_at(const std::string& s, size_t at) {
        return uint32_t(uint8_t(s[at])) | uint32_t(uint8_t(s[at + 1])) << 8 | uint32_t(uint8_t(s[at + 2])) << 16 | uint32_t(uint8_t(s[at + 3])) << 24;
    }

    // The offsets of a little-endian TIFF's IFDs, in the chain's order
    std::vector<uint32_t> tiff_ifds(const std::string& s) {
        std::vector<uint32_t> out;
        for (uint32_t at = le32_at(s, 4); at != 0; at = le32_at(s, at + 2 + 12 * (uint32_t(uint8_t(s[at])) | uint32_t(uint8_t(s[at + 1])) << 8))) {
            out.push_back(at);
        }
        return out;
    }

    // The offsets of an ICO's entries' data, in the directory's order
    std::vector<uint32_t> ico_entries(const std::string& s) {
        std::vector<uint32_t> out;
        const uint32_t count = uint32_t(uint8_t(s[4])) | uint32_t(uint8_t(s[5])) << 8;
        for (uint32_t i = 0; i < count; ++i) {
            out.push_back(le32_at(s, 6 + 16 * i + 12));
        }
        return out;
    }
}

TEST(CodecMemory_Tests, TotalPixelsSaturate) {
    using codec::detail::check_total;
    const codec::limits none{.max_total_pixels = UINT64_MAX};
    uint64_t total = UINT64_MAX - 5;
    EXPECT_FALSE(check_total(total, 10, none, 0, "x"));   // the sum saturates: no limit
    EXPECT_EQ(total, UINT64_MAX);
    EXPECT_FALSE(check_total(total, UINT64_MAX, none, 0, "x"));
    EXPECT_EQ(total, UINT64_MAX);
    const codec::limits almost{.max_total_pixels = UINT64_MAX - 1};
    total = UINT64_MAX - 5;
    auto e = check_total(total, 10, almost, 77, "x");
    ASSERT_TRUE(e);
    EXPECT_EQ(e->code(), codec::errc::too_large);
    EXPECT_EQ(e->offset(), 77u);
    EXPECT_EQ(std::string(e->message().as_string_view()), "offset 77: x");
    EXPECT_EQ(total, UINT64_MAX - 5);   // nothing added
    const codec::limits ten{.max_pixels = 1, .max_total_pixels = 10};
    total = 0;
    EXPECT_FALSE(check_total(total, 4, ten, 0, "x"));
    EXPECT_FALSE(check_total(total, 6, ten, 0, "x"));   // at the limit
    EXPECT_TRUE(check_total(total, 1, ten, 0, "x"));    // past it
    EXPECT_EQ(total, 10u);
    EXPECT_FALSE(check_total(total, 0, ten, 0, "x"));
    EXPECT_EQ(codec::limits{}.max_total_pixels, 1'000'000'000u);
    // never less than max_pixels: the bound is the larger of the two
    const codec::limits wide{.max_pixels = 2'000'000'000};   // the total at its default, a billion
    total = 0;
    EXPECT_FALSE(check_total(total, 1'500'000'000, wide, 0, "x"));
    EXPECT_FALSE(check_total(total, 500'000'000, wide, 0, "x"));   // at max_pixels
    EXPECT_TRUE(check_total(total, 1, wide, 0, "x"));
    EXPECT_EQ(total, 2'000'000'000u);
    const codec::limits under{.max_pixels = 100, .max_total_pixels = 10};
    total = 0;
    EXPECT_FALSE(check_total(total, 100, under, 0, "x"));   // one image max_pixels allows
    EXPECT_TRUE(check_total(total, 1, under, 0, "x"));
}

// Three pages of 100 x 100, each at max_pixels (10 000 here): 30 000
// together
TEST(CodecMemory_Tests, TiffPagesTogetherPastMaxTotalPixels) {
    vector<codec::image> pages;
    pages.push_back(filled(100, 100, pixel_format::gray8, 1));
    pages.push_back(filled(100, 100, pixel_format::rgb8, 2));
    pages.push_back(filled(100, 100, pixel_format::gray8, 3));
    auto file = codec::tiff::encode(pages);
    ASSERT_TRUE(file.has_value());
    const std::string s = bytes_of(*file);
    const auto ifds = tiff_ifds(s);
    ASSERT_EQ(ifds.size(), 3u);
    auto with = [](uint64_t total) {
        codec::decode_options o;
        o.limits.max_pixels = 10'000;
        o.limits.max_total_pixels = total;
        return o;
    };
    // at the limit: every page
    auto all = codec::tiff::decode_all(bytes(s), with(30'000));
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    EXPECT_EQ(all->size(), 3u);
    // one pixel short: the third page, at its IFD
    auto short_one = codec::tiff::decode_all(bytes(s), with(29'999));
    ASSERT_FALSE(short_one.has_value());
    EXPECT_EQ(short_one.error().code(), codec::errc::too_large);
    EXPECT_EQ(short_one.error().offset(), ifds[2]);
    EXPECT_NE(std::string(short_one.error().message().as_string_view()).find("tiff: pages of more pixels together"), std::string::npos);
    // a total under max_pixels is max_pixels: the first page passes, the
    // second is refused at its IFD
    auto first = codec::tiff::decode_all(bytes(s), with(9'999));
    ASSERT_FALSE(first.has_value());
    EXPECT_EQ(first.error().code(), codec::errc::too_large);
    EXPECT_EQ(first.error().offset(), ifds[1]);
    // the stream overload, the same
    {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&s);
        auto r = codec::tiff::decode_all(io::reader(p), with(29'999));
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), codec::errc::too_large);
        EXPECT_EQ(r.error().offset(), ifds[2]);
    }
    // UINT64_MAX: no limit, with max_pixels lifted too
    codec::decode_options none = with(UINT64_MAX);
    none.limits.max_pixels = UINT64_MAX;
    auto unbounded = codec::tiff::decode_all(bytes(s), none);
    ASSERT_TRUE(unbounded.has_value()) << unbounded.error().message().as_string_view();
    EXPECT_EQ(unbounded->size(), 3u);
    // decode reads the first page only (and one image is never refused by
    // the total, which is never less than max_pixels)
    auto one = codec::tiff::decode(bytes(s), with(1));
    ASSERT_TRUE(one.has_value()) << one.error().message().as_string_view();
    // the default: a billion, every page
    EXPECT_TRUE(codec::tiff::decode_all(bytes(s)).has_value());
}

// Two pages: 1 x 1, then one that claims 9000 x 9000 (81 million pixels,
// what max_pixels allows) over the same one byte of data. Past the total
// the second page is refused at its IFD, before its strips or its image
// are looked at
TEST(CodecMemory_Tests, TiffPagePastMaxTotalPixelsIsRefusedBeforeItsWork) {
    std::string s = "II";
    put16(s, 42);
    put32(s, 10);   // the first IFD
    s += char(5);   // the data at 8, padded
    s += '\0';
    auto ifd = [&](const std::vector<Entry>& entries, uint32_t next) {
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, next);
    };
    const uint32_t second = 10 + 2 + 6 * 12 + 4;
    ifd(one_gray_pixel(), second);
    ifd({{256, 3, 1, 9000}, {257, 3, 1, 9000}, {258, 3, 1, 8}, {262, 3, 1, 1}, {273, 4, 1, 8}, {279, 4, 1, 1}}, 0);
    ASSERT_EQ(tiff_ifds(s), (std::vector<uint32_t>{10, second}));
    codec::decode_options o;
    o.limits.max_pixels = 81'000'000;
    o.limits.max_total_pixels = 81'000'000;
    auto r = codec::tiff::decode_all(bytes(s), o);
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), codec::errc::too_large);
    EXPECT_EQ(r.error().offset(), second);
}

// The owner's rule (by recommendation, 2026-10-10): max_total_pixels is
// never less than max_pixels, so raising max_pixels alone reads with
// decode_all what it reads with decode. A page of 50 000 x 30 000 (1.5
// billion pixels) with max_pixels at 2 billion and the total at its default
// (a billion) gets past the total and fails later, on its strip past the
// file (corrupt, before its image is allocated); the total's too_large at
// its IFD was the answer before
TEST(CodecMemory_Tests, TiffPageUnderMaxPixelsPassesTheTotal) {
    const std::string s = tiff_file(std::string(1, char(5)), {{256, 3, 1, 50000}, {257, 3, 1, 30000}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                                              {273, 4, 1, 8}, {279, 4, 1, 1000}});
    codec::decode_options o;
    o.limits.max_pixels = 2'000'000'000;
    ASSERT_EQ(o.limits.max_total_pixels, 1'000'000'000u);
    auto all = codec::tiff::decode_all(bytes(s), o);
    ASSERT_FALSE(all.has_value());
    EXPECT_EQ(all.error().code(), codec::errc::corrupt) << all.error().message().as_string_view();
    EXPECT_EQ(all.error().offset(), 8u);   // the strip's
    // decode, the same
    auto one = codec::tiff::decode(bytes(s), o);
    ASSERT_FALSE(one.has_value());
    EXPECT_EQ(one.error().code(), codec::errc::corrupt) << one.error().message().as_string_view();
    EXPECT_EQ(one.error().offset(), 8u);
    // the defaults: decode refuses the page by max_pixels at offset 0,
    // decode_all by the total (past both) at its IFD, first
    auto small = codec::tiff::decode(bytes(s));
    ASSERT_FALSE(small.has_value());
    EXPECT_EQ(small.error().code(), codec::errc::too_large);
    EXPECT_EQ(small.error().offset(), 0u);
    auto small_all = codec::tiff::decode_all(bytes(s));
    ASSERT_FALSE(small_all.has_value());
    EXPECT_EQ(small_all.error().code(), codec::errc::too_large);
    EXPECT_EQ(small_all.error().offset(), le32_at(s, 4));
}

// Entries of 16 x 16 and 32 x 32 (BMP inside) and 256 x 256 (PNG inside):
// 256 + 1024 + 65 536 = 66 816 pixels, counted from each entry's own header
TEST(CodecMemory_Tests, IcoEntriesTogetherPastMaxTotalPixels) {
    vector<codec::image> sizes;
    for (uint32_t side : {16u, 32u, 256u}) {
        sizes.push_back(filled(side, side, pixel_format::rgba8, uint8_t(side)));
    }
    auto file = codec::ico::encode(sizes);
    ASSERT_TRUE(file.has_value());
    const std::string s = bytes_of(*file);
    const auto at = ico_entries(s);
    ASSERT_EQ(at.size(), 3u);
    // max_pixels at the largest entry's, unless given: the total is never
    // less than it
    auto with = [](uint64_t total, uint64_t max_pixels = 65'536) {
        codec::decode_options o;
        o.limits.max_pixels = max_pixels;
        o.limits.max_total_pixels = total;
        return o;
    };
    auto all = codec::ico::decode_all(bytes(s), with(66'816));
    ASSERT_TRUE(all.has_value()) << all.error().message().as_string_view();
    EXPECT_EQ(all->size(), 3u);
    // the PNG entry past it
    auto png = codec::ico::decode_all(bytes(s), with(66'815));
    ASSERT_FALSE(png.has_value());
    EXPECT_EQ(png.error().code(), codec::errc::too_large);
    EXPECT_EQ(png.error().offset(), at[2]);
    EXPECT_NE(std::string(png.error().message().as_string_view()).find("ico: entries of more pixels together"), std::string::npos);
    // a BMP entry past it: its header's height is the image's and the mask's
    // (max_pixels at the second entry's, the PNG refused by the total first)
    auto two = codec::ico::decode_all(bytes(s), with(1'280, 1'024));
    ASSERT_FALSE(two.has_value());
    EXPECT_EQ(two.error().offset(), at[2]);   // the BMP entries at the limit, the PNG past it
    auto bmp = codec::ico::decode_all(bytes(s), with(1'279, 1'024));
    ASSERT_FALSE(bmp.has_value());
    EXPECT_EQ(bmp.error().code(), codec::errc::too_large);
    EXPECT_EQ(bmp.error().offset(), at[1]);
    {
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&s);
        auto r = codec::ico::decode_all(io::reader(p), with(66'815));
        ASSERT_FALSE(r.has_value());
        EXPECT_EQ(r.error().code(), codec::errc::too_large);
        EXPECT_EQ(r.error().offset(), at[2]);
    }
    auto unbounded = codec::ico::decode_all(bytes(s), with(UINT64_MAX));
    ASSERT_TRUE(unbounded.has_value()) << unbounded.error().message().as_string_view();
    EXPECT_EQ(unbounded->size(), 3u);
    // decode gives one entry, the largest (one image is never refused by
    // the total, which is never less than max_pixels)
    EXPECT_TRUE(codec::ico::decode(bytes(s), with(1)).has_value());
}

// An animation's frames come one at a time from next: max_total_pixels does
// not count them, however many the program reads (four canvases of 10 000
// pixels against a total of one canvas, max_pixels and max_total_pixels
// both 10 000), in each format and through decode_frames. There is no call
// that collects the frames into a vector (the owner's decision, by
// recommendation, 2026-10-10).
TEST(CodecMemory_Tests, FramesAreNotCountedAgainstMaxTotalPixels) {
    vector<codec::frame> clip;
    for (int k = 0; k < 4; ++k) {
        clip.push_back({filled(100, 100, pixel_format::rgba8, uint8_t(40 * k + 10)), duration(std::chrono::milliseconds(50))});
    }
    codec::decode_options o;
    o.limits.max_pixels = 10'000;   // one canvas: the bound of the total is one frame
    o.limits.max_total_pixels = 10'000;
    auto count = [](expected<codec::frames, codec::error> f) {
        EXPECT_TRUE(f.has_value());
        if (!f) {
            return size_t(0);
        }
        size_t n = 0;
        for (;;) {
            auto next = f->next();
            if (!next) {
                ADD_FAILURE() << next.error().message().as_string_view();
                return n;
            }
            if (!*next) {
                return n;
            }
            ++n;
        }
    };
    auto gif = codec::gif::encode(clip);
    ASSERT_TRUE(gif.has_value());
    EXPECT_EQ(count(codec::gif::frames(*gif, o)), 4u);
    EXPECT_EQ(count(codec::decode_frames(*gif, o)), 4u);
    auto apng = codec::png::encode(clip);
    ASSERT_TRUE(apng.has_value());
    EXPECT_EQ(count(codec::png::frames(*apng, o)), 4u);
    EXPECT_EQ(count(codec::decode_frames(*apng, o)), 4u);
    auto webp = codec::webp::encode(clip);
    ASSERT_TRUE(webp.has_value());
    EXPECT_EQ(count(codec::webp::frames(*webp, o)), 4u);
    EXPECT_EQ(count(codec::decode_frames(*webp, o)), 4u);
    {
        const std::string s = bytes_of(*gif);
        tracked_ptr<Pieces> p = make_tracked<Pieces>(&s);
        EXPECT_EQ(count(codec::decode_frames(io::reader(p), o)), 4u);
    }
}

// A planar page whose strips point at one PackBits stream: plane 0's last,
// one-row strip first (its short decode kept for the repeats), then every
// full strip of planes 1 to 3, which miss that copy and decode the stream
// again, each walking its 100 000 no-op bytes. Charged once, the page
// walked 300 MB of a 116 KB file and decoded; each decode past the first
// is charged now, and the page is too_large within twice the file and the
// page's bytes (P1 final review, finding 1)
TEST(CodecMemory_Tests, TiffPlanarStripsOfAnotherSizeAreChargedEachDecode) {
    const uint32_t w = 16, h = 2001, rps = 2, down = (h + rps - 1) / rps, planes = 4, chunks = planes * down;
    const std::string a = std::string(1, char(31)) + std::string(32, '\x22');            // 32 bytes literal
    const std::string x = std::string(100'000, '\x80') + std::string("\xe1\x33", 2);      // no-ops, then 32 x 0x33
    auto file_of = [&](bool repeated) {
        std::string s = "II";
        put16(s, 42);
        put32(s, 0);
        const uint32_t at_a = uint32_t(s.size());
        s += a;
        s += '\0';
        const uint32_t at_x = uint32_t(s.size());
        s += x;
        const uint32_t offsets = uint32_t(s.size());
        for (uint32_t k = 0; k < chunks; ++k) {
            const bool plain = !repeated || (k < down - 1);   // plane 0's strips but its last
            put32(s, plain ? at_a : at_x);
        }
        const uint32_t counts = uint32_t(s.size());
        for (uint32_t k = 0; k < chunks; ++k) {
            const bool plain = !repeated || (k < down - 1);
            put32(s, plain ? uint32_t(a.size()) : uint32_t(x.size()));
        }
        const uint32_t ifd = uint32_t(s.size());
        s[4] = char(ifd);
        s[5] = char(ifd >> 8);
        s[6] = char(ifd >> 16);
        s[7] = char(ifd >> 24);
        const std::vector<Entry> entries = {{256, 3, 1, w}, {257, 3, 1, h}, {258, 3, 1, 8}, {259, 3, 1, 32773}, {262, 3, 1, 1},
                                            {273, 4, chunks, offsets}, {277, 3, 1, planes}, {278, 3, 1, rps},
                                            {279, 4, chunks, counts}, {284, 3, 1, 2}};
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, 0);
        return s;
    };
    const std::string bomb = file_of(true);
    auto im = codec::tiff::decode(bytes(bomb));
    ASSERT_FALSE(im.has_value());
    EXPECT_EQ(im.error().code(), codec::errc::too_large);
    // every strip the plain one: repeats of one size, decoded once, read
    auto plain = codec::tiff::decode(bytes(file_of(false)));
    ASSERT_TRUE(plain.has_value()) << plain.error().message().as_string_view();
    EXPECT_EQ(plain->width(), w);
    EXPECT_EQ(plain->height(), h);
}

// decode_all of a chain of 1 x 1 pages under one shared tile: each page
// may decode a tile of up to max(8 x page, 4096^2, max_pixels) pixels, and
// only its one pixel was counted against max_total_pixels (65 536 pages
// under a 4096 x 4096 tile: 2^40 pixels decoded, 65 536 counted). A tiled
// page counts the pixels its tiles cover. Here 16 x 16 tiles, the total
// 2000: the eighth page passes it (P1 final review, finding 2)
TEST(CodecMemory_Tests, TiffTilesOfEveryPageCountAgainstTheTotal) {
    const uint32_t pages = 20;
    std::string s = "II";
    put16(s, 42);
    put32(s, 8 + 256);
    s += std::string(256, '\x40');   // the tile, 16 x 16 gray
    std::vector<uint32_t> ifds;
    for (uint32_t p = 0; p < pages; ++p) {
        ifds.push_back(uint32_t(s.size()));
        const std::vector<Entry> entries = {{256, 3, 1, 1}, {257, 3, 1, 1}, {258, 3, 1, 8}, {262, 3, 1, 1},
                                            {322, 3, 1, 16}, {323, 3, 1, 16}, {324, 4, 1, 8}, {325, 4, 1, 256}};
        put16(s, uint32_t(entries.size()));
        for (const Entry& e : entries) {
            put_entry(s, e);
        }
        put32(s, p + 1 < pages ? uint32_t(s.size() + 4) : 0);
    }
    codec::decode_options o;
    o.limits.max_pixels = 1000;
    o.limits.max_total_pixels = 2000;
    auto all = codec::tiff::decode_all(bytes(s), o);
    ASSERT_FALSE(all.has_value());
    EXPECT_EQ(all.error().code(), codec::errc::too_large);
    EXPECT_EQ(all.error().offset(), ifds[7]);   // 8 x 256 = 2048 > 2000
    // room for the tiles of all 20: read, each page its one pixel
    o.limits.max_total_pixels = 20 * 256;
    auto ok = codec::tiff::decode_all(bytes(s), o);
    ASSERT_TRUE(ok.has_value()) << ok.error().message().as_string_view();
    ASSERT_EQ(ok->size(), pages);
    EXPECT_EQ(bytes_of((*ok)[19].row(0)), std::string(1, '\x40'));
}
