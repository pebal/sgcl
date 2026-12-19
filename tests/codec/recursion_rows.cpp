//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The recursions of codec the rules lint's G2 listed (package 1214, DESIGN
// 545, 546): those whose depth the format bounds, each at its deepest on a
// thread of exactly 128 KB (tests/common/small_stack.h); XMP's walk of the
// rdf:Description elements, a loop now, at the depth xml::parse takes.
#include <tests/common/small_stack.h>
#include <tests/expected_access.h>

#include <sgcl/codec/barcode.h>
#include <sgcl/codec/image.h>
#include <sgcl/codec/metadata.h>
#include <sgcl/codec/webp.h>
#include <src/codec/detail/databar.h>   // the library's: the lists of widths (DataBarList)

#include <cstdint>
#include <cstring>
#include <string>

using namespace sgcl;

namespace {
    constexpr size_t Small = 128 * 1024;

    // A packet of `levels` rdf:Description elements, each inside the one
    // before, the last `inner`: x:xmpmeta and rdf:RDF take two levels of
    // xml::parse's 512 (its max_depth)
    string packet(size_t levels, const std::string& inner) {
        std::string x = R"(<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" )"
                        R"(xmlns:tiff="http://ns.adobe.com/tiff/1.0/">)";
        for (size_t i = 1; i < levels; ++i) {
            x += "<rdf:Description>";
        }
        x += inner;
        for (size_t i = 1; i < levels; ++i) {
            x += "</rdf:Description>";
        }
        x += "</rdf:RDF></x:xmpmeta>";
        return string(x.c_str());
    }

    optional<std::string> make_of(const string& xmp) {
        const auto& m = codec::metadata::from_exif({}, xmp).make();
        return m ? optional<std::string>(std::string(m->as_string_view())) : nullopt;
    }

    // rgba pixels of a gradient with noise (a fixed generator), so that a
    // lossless file of high effort splits its tiles into several groups of
    // codes and a lossy one picks among the subblock modes
    codec::image picture(uint32_t w, uint32_t h, codec::pixel_format f) {
        codec::image im(w, h, f);
        const size_t bpp = f == codec::pixel_format::rgba8 ? 4 : 3;
        auto px = im.pixels();
        uint32_t state = 12345;
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                state = state * 1103515245u + 12345u;
                const uint8_t noise = uint8_t(state >> 24) & 0x3f;
                std::byte* p = px.data() + (size_t(y) * w + x) * bpp;
                p[0] = std::byte(uint8_t(x * 255 / w) ^ noise);
                p[1] = std::byte(uint8_t(y * 255 / h) + (x / 16 % 2 ? noise : 0));
                p[2] = std::byte(uint8_t((x + y) * 7) & (y / 32 % 2 ? 0xf0 : 0xff));
                if (bpp == 4) {
                    p[3] = std::byte(uint8_t(255 - (x / 8 % 4) * 40));
                }
            }
        }
        return im;
    }

    // an encoding's bytes as plain text, to carry out of a small thread
    std::string bytes_text(const vector<byte>& v) {
        return std::string(reinterpret_cast<const char*>(v.data()), v.size());
    }

    bool same_pixels(const codec::image& a, const codec::image& b) {
        return a.width() == b.width() && a.height() == b.height() && a.format() == b.format() &&
               a.pixels().size() == b.pixels().size() && std::memcmp(a.pixels().data(), b.pixels().data(), a.pixels().size()) == 0;
    }
}

// The lists of a DataBar charset's widths are made by a call a width: k - 1
// calls under the first, k = 4 in every charset of the standard and 8 at
// most (the width array). The counts are the compositions of n into k
// parts of 1..widest (by inclusion and exclusion): 13 into 4 parts of 1..8,
// C(12,3) - 4 C(4,3) = 220 - 16 = 204 (the outside charset's largest
// group); 16 into 8 parts of 1..8, C(15,7) - 8 C(7,7) = 6435 - 8 = 6427
TEST(CodecRecursionRows, DataBarListOnASmallStack) {
    size_t four = 0, eight = 0;
    optional<std::string> text;
    small_stack::on_stack([&] {
        four = codec::detail::DataBarList(13, 4, 8, true).list.size();
        eight = codec::detail::DataBarList(16, 8, 8, true).list.size();
        auto b = codec::barcode::databar("0950110153000");
        if (b) {
            text = std::string(b->text().as_string_view());
            (void)b->to_image(2);
        }
    }, Small);
    EXPECT_EQ(four, 204u);
    EXPECT_EQ(eight, 6427u);
    EXPECT_EQ(text, optional<std::string>("(01)09501101530003"));
}

// VP8's mode trees are walked by a call a node, 7 levels at most (the
// deepest leaves of bmode_tree): a lossy encode on 128 KB gives the bytes
// it gives on the main thread, and they decode on 128 KB
TEST(CodecRecursionRows, LossyWebpOnASmallStack) {
    const codec::image im = picture(96, 64, codec::pixel_format::rgb8);
    auto main_bytes = codec::webp::encode(im, {.quality = 90});
    ASSERT_TRUE(main_bytes);
    // plain data out of the small thread: a library handle built there in
    // this thread's stack breaks the placement rule (RULES §14 point 11)
    const std::string want = bytes_text(*main_bytes);
    bool encoded = false, decoded = false;
    std::string got;
    uint32_t width = 0, height = 0;
    small_stack::on_stack([&] {
        auto e = codec::webp::encode(im, {.quality = 90});
        if (e) {
            encoded = true;
            got = bytes_text(*e);
            auto d = codec::webp::decode(span<const byte>(e->data(), e->size()));
            if (d) {
                decoded = true;
                width = d->width();
                height = d->height();
            }
        }
    }, Small);
    ASSERT_TRUE(encoded);
    EXPECT_TRUE(got == want);
    ASSERT_TRUE(decoded);
    EXPECT_EQ(width, 96u);
    EXPECT_EQ(height, 64u);
}

// VP8L's entropy image is a stream inside the main one, never deeper (two
// levels): 256 × 256 pixels at the highest effort (65536 >= 16384 pixels,
// so the tiles get several groups of codes and the image of them), its
// bytes as on the main thread, and every pixel back
TEST(CodecRecursionRows, LosslessWebpOnASmallStack) {
    const codec::image im = picture(256, 256, codec::pixel_format::rgba8);
    auto main_bytes = codec::webp::encode(im, {.lossless = true, .quality = 100});
    ASSERT_TRUE(main_bytes);
    const std::string want = bytes_text(*main_bytes);
    bool encoded = false, decoded = false, same = false;
    std::string got;
    small_stack::on_stack([&] {
        auto e = codec::webp::encode(im, {.lossless = true, .quality = 100});
        if (e) {
            encoded = true;
            got = bytes_text(*e);
            auto d = codec::webp::decode(span<const byte>(e->data(), e->size()));
            if (d) {
                decoded = true;
                same = same_pixels(*d, im);
            }
        }
    }, Small);
    ASSERT_TRUE(encoded);
    EXPECT_TRUE(got == want);
    ASSERT_TRUE(decoded);
    EXPECT_TRUE(same);
}

// XMP's rdf:Description elements at every depth xml::parse takes (512
// levels: x:xmpmeta, rdf:RDF and 510 Descriptions), walked by a loop over
// the elements open on 128 KB; the walk before stopped silently past 64
// levels and read nothing deeper. One level more and the packet does not
// parse: nothing is read, nothing crashes
TEST(CodecRecursionRows, XmpDescriptionsAtTheDepthXmlTakes) {
    const string deepest = packet(510, R"(<rdf:Description tiff:Make="deep"/>)");
    const string past = packet(511, R"(<rdf:Description tiff:Make="deep"/>)");
    // a property element one level below its Description: 509 Descriptions
    const string as_element = packet(509, R"(<rdf:Description><tiff:Make>element</tiff:Make></rdf:Description>)");
    optional<std::string> a, b, c;
    small_stack::on_stack([&] {
        a = make_of(deepest);
        b = make_of(past);
        c = make_of(as_element);
    }, Small);
    EXPECT_EQ(a, optional<std::string>("deep"));
    EXPECT_EQ(b, optional<std::string>());
    EXPECT_EQ(c, optional<std::string>("element"));
}

// The walk's order is the recursion's: a Description's attributes, then its
// children depth first, the first value of a property kept; a property
// element is read as a value and not walked into
TEST(CodecRecursionRows, XmpWalkOrder) {
    auto xmp = [](const std::string& body) {
        return string((R"(<x:xmpmeta xmlns:x="adobe:ns:meta/"><rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" )"
                       R"(xmlns:tiff="http://ns.adobe.com/tiff/1.0/">)" + body + "</rdf:RDF></x:xmpmeta>").c_str());
    };
    // the attribute before the children
    EXPECT_EQ(make_of(xmp(R"(<rdf:Description tiff:Make="outer"><rdf:Description tiff:Make="inner"/></rdf:Description>)")),
              optional<std::string>("outer"));
    // a first child's depth before a later sibling
    EXPECT_EQ(make_of(xmp(R"(<rdf:Description><rdf:Description><rdf:Description tiff:Make="first"/></rdf:Description></rdf:Description>)"
                          R"(<rdf:Description tiff:Make="later"/>)")),
              optional<std::string>("first"));
    // a property element read as its value
    EXPECT_EQ(make_of(xmp(R"(<rdf:Description><tiff:Make>text</tiff:Make><tiff:Make>second</tiff:Make></rdf:Description>)")),
              optional<std::string>("text"));
    // a property element holding a structure is not walked into: its
    // Description's Model is not read
    {
        const auto m = codec::metadata::from_exif(
            {}, xmp(R"(<rdf:Description><tiff:Make><rdf:Description tiff:Model="inside"/></tiff:Make></rdf:Description>)"));
        EXPECT_FALSE(m.model());
        EXPECT_FALSE(m.make());
    }
    // an element outside rdf:Description is walked into (its Descriptions
    // read), its own attributes are not
    EXPECT_EQ(make_of(xmp(R"(<rdf:Bag tiff:Make="bag"><rdf:Description tiff:Make="in"/></rdf:Bag>)")), optional<std::string>("in"));
    // no packet, an empty one
    EXPECT_EQ(make_of(string()), optional<std::string>());
    EXPECT_EQ(make_of(xmp("")), optional<std::string>());
}
