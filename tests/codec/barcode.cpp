//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: barcode generation (barcode.h). The symbologies' own examples and
// rules: GTIN check digits, the UPC-E expansion, Code 128's patterns (11
// modules, an even number of bar modules) read back to their values and
// their checksum, the fewest characters by code set C, GS1-128's FNC1s;
// Data Matrix's codewords of the standard's example ("123456": 142 164 186,
// then 114 25 5 88 102) and its finder pattern; Aztec's bullseye, its
// orientation marks and its mode message; then every symbol drawn and read
// by Vision (the system's barcode reader, tools/codec_oracle_barcode.m) back
// to its data; the refusals, the image and SVG forms, the bounds.
#include <tests/codec/oracle.h>
#include <src/codec/detail/barcode_linear.h>   // the linear symbols' tables (the library's, DESIGN 571)
#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/aztec.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <vector>

using namespace sgcl;
using namespace codec_test;

namespace {
    std::string scratch(const std::string& name) {
        return (scratch_path("sgcl_codec_barcode_tests") / name).string();
    }

    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string row_of(const codec::barcode& b) {
        std::string s;
        for (uint32_t x = 0; x < b.width(); ++x) {
            s += b.dark(x, 0) ? '1' : '0';
        }
        return s;
    }

    // Code 128's values read back from the modules: each character's six
    // widths looked up in the table
    std::vector<int> code128_values(const codec::barcode& b) {
        const std::string r = row_of(b);
        std::vector<int> v;
        size_t at = 0;
        while (at + 11 <= r.size()) {
            std::string widths;
            size_t i = at;
            for (int e = 0; e < 6; ++e) {
                const char c = r[i];
                size_t n = 0;
                while (i < r.size() && r[i] == c) {
                    ++i;
                    ++n;
                }
                widths += char('0' + n);
            }
            int found = -1;
            for (int k = 0; k < 107; ++k) {
                if (std::string(codec::detail::Code128Patterns[k]).substr(0, 6) == widths) {
                    found = k;
                }
            }
            v.push_back(found);
            if (found == 106) {
                break;
            }
            at += 11;
        }
        return v;
    }

    // what Vision reads of a symbol drawn at the scale: "symbology\thex"
    std::vector<std::pair<std::string, std::string>> vision(const codec::barcode& b, uint32_t scale, const std::string& name) {
        std::vector<std::pair<std::string, std::string>> found;
        const std::string& exe = barcode_oracle();
        if (exe.empty()) {
            return found;
        }
        const std::string path = scratch(name + ".png");
        if (!b.to_image(scale).save(path.c_str())) {
            return found;
        }
        auto out = run_text("'" + exe + "' '" + path + "'");
        if (!out) {
            return found;
        }
        size_t at = 0;
        while (at < out->size()) {
            size_t nl = out->find('\n', at);
            const std::string line = out->substr(at, nl - at);
            const size_t tab = line.find('\t');
            std::string bytes;
            for (size_t i = tab + 1; i + 1 < line.size(); i += 2) {
                bytes += char(std::stoi(line.substr(i, 2), nullptr, 16));
            }
            found.push_back({line.substr(0, tab), bytes});
            at = nl == std::string::npos ? out->size() : nl + 1;
        }
        return found;
    }

    bool read_as(const codec::barcode& b, uint32_t scale, const std::string& name, const std::string& symbology, const std::string& want) {
        if (barcode_oracle().empty()) {
            return true;   // no reader: the structural checks alone
        }
        for (const auto& [sym, bytes] : vision(b, scale, name)) {
            if (sym.find(symbology) != std::string::npos && bytes.find(want) != std::string::npos) {
                return true;
            }
        }
        ADD_FAILURE() << name << ": Vision did not read " << symbology << " " << want;
        return false;
    }
}

TEST(CodecBarcode, GtinCheckDigits) {
    EXPECT_EQ(str(codec::barcode::ean13("590123412345")->text()), "5901234123457");
    EXPECT_EQ(str(codec::barcode::ean13("400638133393")->text()), "4006381333931");
    EXPECT_EQ(str(codec::barcode::ean8("9638507")->text()), "96385074");
    EXPECT_EQ(str(codec::barcode::upca("03600029145")->text()), "036000291452");
    EXPECT_EQ(codec::barcode::ean13("5901234123458").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::ean13("59012341234").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::ean13("59012341234X").error().code(), codec::errc::invalid_argument);
    EXPECT_TRUE(codec::barcode::ean13("5901234123457"));
    // UPC-E 0425261 stands for UPC-A 04210000526, check 4
    EXPECT_EQ(str(codec::barcode::upce("0425261")->text()), "04252614");
    EXPECT_EQ(str(codec::barcode::upce("425261")->text()), "04252614");
    EXPECT_TRUE(codec::barcode::upce("04252614"));
    EXPECT_EQ(codec::barcode::upce("04252615").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::upce("2425261").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::detail::upce_expand('0', "425261"), "04210000526");
    EXPECT_EQ(codec::detail::upce_expand('0', "123453"), "01230000045");
    EXPECT_EQ(codec::detail::upce_expand('0', "123444"), "01234000004");
    EXPECT_EQ(codec::detail::upce_expand('1', "123457"), "11234500007");
}

TEST(CodecBarcode, EanLayout) {
    codec::barcode e = codec::barcode::ean13("590123412345").value();
    EXPECT_EQ(e.width(), 95u);
    EXPECT_EQ(e.height(), 1u);
    EXPECT_TRUE(e.linear());
    EXPECT_EQ(e.type(), codec::barcode::kind::ean13);
    const std::string r = row_of(e);
    EXPECT_EQ(r.substr(0, 3), "101");
    EXPECT_EQ(r.substr(45, 5), "01010");
    EXPECT_EQ(r.substr(92), "101");
    // the first digit 5: LGGLLG; the second digit 9 in L
    EXPECT_EQ(r.substr(3, 7), "0001011");
    EXPECT_EQ(codec::barcode::ean8("9638507")->width(), 67u);
    EXPECT_EQ(codec::barcode::upce("0425261")->width(), 51u);
    EXPECT_EQ(row_of(codec::barcode::upce("0425261").value()).substr(45), "010101");
    EXPECT_EQ(codec::barcode::upca("03600029145")->width(), 95u);
}

TEST(CodecBarcode, Code128) {
    for (int k = 0; k < 106; ++k) {
        const std::string p = codec::detail::Code128Patterns[k];
        ASSERT_EQ(p.size(), 6u);
        int sum = 0, bars = 0;
        for (size_t i = 0; i < 6; ++i) {
            sum += p[i] - '0';
            bars += i % 2 == 0 ? p[i] - '0' : 0;
        }
        ASSERT_EQ(sum, 11) << k;
        ASSERT_EQ(bars % 2, 0) << k;   // an even number of bar modules, the set's parity
        for (int j = 0; j < k; ++j) {
            ASSERT_NE(p, std::string(codec::detail::Code128Patterns[j])) << k << " " << j;
        }
    }
    // the values back, the checksum, the start and stop
    for (const char* t : {"PJJ123C", "Hello, World!", "1234567890", "ab\tcd", "A", "12", "123", "X1234Y"}) {
        codec::barcode b = codec::barcode::code128(t).value();
        const std::vector<int> v = code128_values(b);
        ASSERT_GE(v.size(), 3u) << t;
        ASSERT_EQ(v.back(), 106) << t;
        int sum = v[0];
        for (size_t i = 1; i + 2 < v.size(); ++i) {
            sum += int(i) * v[i];
        }
        EXPECT_EQ(sum % 103, v[v.size() - 2]) << t;
        EXPECT_EQ(b.width(), uint32_t(11 * (v.size() - 1) + 13)) << t;
    }
    // ten digits in set C: start C, five pairs, checksum, stop
    EXPECT_EQ(code128_values(codec::barcode::code128("1234567890").value()).size(), 8u);
    EXPECT_EQ(code128_values(codec::barcode::code128("1234567890").value())[0], 105);
    EXPECT_EQ(code128_values(codec::barcode::code128("PJJ123C").value())[0], 104);
    EXPECT_EQ(codec::barcode::code128("caf\xc3\xa9").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::code128("").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::code128("A")->quiet_zone(), 10u);
}

TEST(CodecBarcode, Gs1_128) {
    codec::barcode b = codec::barcode::gs1_128("(01)09501101530003(17)140704(10)AB-123").value();
    const std::vector<int> v = code128_values(b);
    EXPECT_EQ(v[0], 105);   // start C: digits first
    EXPECT_EQ(v[1], 102);   // FNC1
    EXPECT_EQ(str(b.text()), "(01)09501101530003(17)140704(10)AB-123");
    // a variable element before another: FNC1 between
    const std::vector<int> w = code128_values(codec::barcode::gs1_128("(10)ABC(21)12").value());
    EXPECT_EQ(std::count(w.begin(), w.end(), 102), 2);
    EXPECT_EQ(codec::barcode::gs1_128("(01)123").error().code(), codec::errc::invalid_argument);   // 01 is 14 digits
    EXPECT_EQ(codec::barcode::gs1_128("01)123").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::gs1_128("(1)23").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::gs1_128("(10)").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::gs1_128("(10)A\tB").error().code(), codec::errc::invalid_argument);
}

TEST(CodecBarcode, Itf) {
    codec::barcode b = codec::barcode::itf("15400141288763").value();
    EXPECT_EQ(b.width(), uint32_t(4 + 7 * 18 + 5));   // start, 7 pairs of 2 wide and 3 narrow each × 2, stop
    EXPECT_EQ(row_of(b).substr(0, 4), "1010");
    EXPECT_EQ(row_of(b).substr(b.width() - 5), "11101");
    EXPECT_EQ(codec::barcode::itf("123").error().code(), codec::errc::invalid_argument);
    EXPECT_EQ(codec::barcode::itf("").error().code(), codec::errc::invalid_argument);
}

TEST(CodecBarcode, DataMatrixCodewords) {
    // ISO/IEC 16022's example: "123456" in a 10 × 10 symbol
    const std::vector<unsigned> data = codec::detail::datamatrix_ascii("123456");
    EXPECT_EQ(data, (std::vector<unsigned>{142, 164, 186}));
    const std::vector<unsigned> all = codec::detail::datamatrix_codewords(data, codec::detail::DataMatrixSizes[0]);
    EXPECT_EQ(all, (std::vector<unsigned>{142, 164, 186, 114, 25, 5, 88, 102}));
    // ASCII: a letter + 1, the upper shift
    EXPECT_EQ(codec::detail::datamatrix_ascii("A\xC4"), (std::vector<unsigned>{66, 235, 69}));
    // pads: 129 first, then randomized
    const std::vector<unsigned> padded = codec::detail::datamatrix_codewords({66}, codec::detail::DataMatrixSizes[1]);
    EXPECT_EQ(padded[1], 129u);
    EXPECT_EQ(padded[2], unsigned(129 + (149 * 3) % 253 + 1 - 254 * ((129 + (149 * 3) % 253 + 1) > 254)));
    codec::barcode b = codec::barcode::datamatrix("123456").value();
    EXPECT_EQ(b.width(), 10u);
    EXPECT_EQ(b.height(), 10u);
    // the finder: the left column and the bottom row dark, the top and the right alternate
    for (uint32_t i = 0; i < 10; ++i) {
        EXPECT_TRUE(b.dark(0, i));
        EXPECT_TRUE(b.dark(i, 9));
        EXPECT_EQ(b.dark(i, 0), i % 2 == 0);
        EXPECT_EQ(b.dark(9, i), i % 2 == 1);
    }
    // sizes as the data grow, to 144 × 144, and past it
    uint32_t last = 0;
    for (size_t n : {1u, 10u, 50u, 200u, 1000u, 2000u, 3116u}) {
        codec::barcode d = codec::barcode::datamatrix(string(std::string(n, '7').c_str())).value();
        EXPECT_GE(d.width(), last);
        last = d.width();
    }
    EXPECT_EQ(last, 144u);
    EXPECT_EQ(codec::barcode::datamatrix(string(std::string(3117, '7').c_str())).error().code(), codec::errc::too_large);
    EXPECT_EQ(codec::barcode::datamatrix("").error().code(), codec::errc::invalid_argument);
}

TEST(CodecBarcode, AztecStructure) {
    codec::barcode a = codec::barcode::aztec("Code 2D!").value();
    EXPECT_EQ(a.width(), a.height());
    EXPECT_EQ((a.width() - 11) % 4, 0u);   // compact: 11 + 4 layers
    const uint32_t c = a.width() / 2;
    // the bullseye: rings at even distances dark
    for (uint32_t d = 0; d <= 4; ++d) {
        EXPECT_EQ(a.dark(c + d, c), d % 2 == 0) << d;
        EXPECT_EQ(a.dark(c, c - d), d % 2 == 0) << d;
    }
    // the orientation marks at the mode message's corners
    EXPECT_TRUE(a.dark(c - 5, c - 5));
    EXPECT_TRUE(a.dark(c - 4, c - 5));
    EXPECT_TRUE(a.dark(c - 5, c - 4));
    EXPECT_TRUE(a.dark(c + 5, c - 5));
    EXPECT_TRUE(a.dark(c + 5, c - 4));
    EXPECT_FALSE(a.dark(c - 5, c + 5));
    EXPECT_TRUE(a.dark(c + 5, c + 4));
    // full when compact is not allowed; its grid on the centre lines
    codec::barcode f = codec::barcode::aztec("Code 2D!", {.compact = false}).value();
    EXPECT_GT(f.width(), a.width());
    // a stuffed word: six ones become 111110 and the bit after
    EXPECT_EQ(codec::detail::aztec::stuff({1, 1, 1, 1, 1, 1, 0, 0}, 6), (std::vector<unsigned>{0b111110, 0b100111}));
    // the last word's padding of ones stuffed too
    EXPECT_EQ(codec::detail::aztec::stuff({0, 0, 0, 0, 0, 1}, 6), (std::vector<unsigned>{0b000001, 0b111110}));
    // the largest
    std::string big(1800, 'A');
    EXPECT_TRUE(codec::barcode::aztec(string(big.c_str())));
    EXPECT_EQ(codec::barcode::aztec(string(std::string(5000, 'A').c_str())).error().code(), codec::errc::too_large);
    EXPECT_THROW((void)codec::barcode::aztec("A", {.correction = 2}), std::invalid_argument);
    EXPECT_EQ(codec::barcode::aztec("").error().code(), codec::errc::invalid_argument);
}

TEST(CodecBarcode, VisionReadsEach) {
    if (barcode_oracle().empty()) {
        GTEST_SKIP() << "no Vision";
    }
    read_as(codec::barcode::ean13("590123412345").value(), 4, "ean13", "EAN13", "5901234123457");
    read_as(codec::barcode::ean8("9638507").value(), 4, "ean8", "EAN8", "96385074");
    read_as(codec::barcode::upca("03600029145").value(), 4, "upca", "EAN13", "036000291452");
    read_as(codec::barcode::upce("0425261").value(), 4, "upce", "UPCE", "0425261");
    read_as(codec::barcode::itf("15400141288763").value(), 4, "itf", "I", "15400141288763");
    for (const char* t : {"PJJ123C", "Hello, World!", "1234567890", "x1234567890y", "MIXED case 0123 &%"}) {
        read_as(codec::barcode::code128(t).value(), 3, "code128", "Code128", t);
    }
    read_as(codec::barcode::gs1_128("(01)09501101530003(17)140704(10)AB-123").value(), 3, "gs1", "Code128", "0109501101530003");
    for (const char* t : {"123456", "Hello, World!", "Data Matrix ECC 200 of a longer text, with 0123456789 and punctuation."}) {
        read_as(codec::barcode::datamatrix(t).value(), 8, "datamatrix", "DataMatrix", t);
    }
    std::string bytes;
    for (int i = 0; i < 256; ++i) {
        bytes += char(i);
    }
    read_as(codec::barcode::datamatrix(span<const byte>(reinterpret_cast<const byte*>(bytes.data()), 200)).value(), 6, "datamatrix_bytes", "DataMatrix",
            bytes.substr(65, 20));
    for (const char* t : {"Code 2D!", "aztec lower and UPPER 12345.67, punct: ;!?", "\x01\x02 mixed ~^", "ticket"}) {
        read_as(codec::barcode::aztec(t).value(), 8, "aztec", "Aztec", t);
        read_as(codec::barcode::aztec(t, {.compact = false}).value(), 8, "aztec_full", "Aztec", t);
    }
    std::string long_text;
    std::mt19937 rng(1);
    for (int i = 0; i < 600; ++i) {
        long_text += char(32 + rng() % 95);
    }
    read_as(codec::barcode::aztec(string(long_text.c_str())).value(), 6, "aztec_long", "Aztec", long_text.substr(0, 40));
    read_as(codec::barcode::aztec(string(long_text.c_str()), {.correction = 50}).value(), 6, "aztec_50", "Aztec", long_text.substr(0, 40));
}

// Whether to_image(scale) takes a T
template<class T>
concept barcode_takes_scale = requires(const codec::barcode& b, T scale) { b.to_image(scale); };

// image_options: to_image by name draws what the positional forms draw;
// each field left out its default (scale 2, the quiet zone, the nominal
// height); braces without names keep the order scale, border, bar_height
TEST(CodecBarcode, ImageOptions) {
    auto same = [](const codec::image& a, const codec::image& b) {
        ASSERT_EQ(a.width(), b.width());
        ASSERT_EQ(a.height(), b.height());
        for (uint32_t y = 0; y < a.height(); ++y) {
            ASSERT_EQ(std::memcmp(a.row(y).data(), b.row(y).data(), a.width()), 0) << y;
        }
    };
    codec::barcode e = codec::barcode::ean13("590123412345").value();
    codec::barcode d = codec::barcode::datamatrix("OPTIONS").value();
    // every field
    same(e.to_image({.scale = 3, .border = 4, .bar_height = 20}), e.to_image(3, 4, 20));
    same(d.to_image({.scale = 2, .border = 1, .bar_height = 7}), d.to_image(2, 1, 7));   // a 2D symbol: no bars
    // none: scale 2, the quiet zone, the nominal height
    same(e.to_image(), e.to_image(2));
    same(e.to_image(codec::barcode::image_options{}), e.to_image(2, e.quiet_zone(), 0));
    same(d.to_image(), d.to_image(2, d.quiet_zone()));
    // one field at a time, the others at their defaults
    same(e.to_image({.scale = 1}), e.to_image(1));
    same(e.to_image({.border = 0}), e.to_image(2, 0));
    same(e.to_image({.bar_height = 10}), e.to_image(2, e.quiet_zone(), 10));
    EXPECT_EQ(e.to_image({.scale = 1, .border = 0, .bar_height = 5}).height(), 5u);
    // braces without names: the positional order
    same(e.to_image({3, 4, 20}), e.to_image(3, 4, 20));
    same(e.to_image({1, 0}), e.to_image(1, 0));
    static_assert(std::is_aggregate_v<codec::barcode::image_options>);
    // set one after another
    codec::barcode::image_options o;
    o.scale = 4;
    o.border = 0u;
    same(e.to_image(o), e.to_image(4, 0));
    // the limits: what the positional form refuses, refused the same way
    EXPECT_THROW((void)e.to_image({.scale = 0}), std::invalid_argument);
    EXPECT_THROW((void)e.to_image(0, 1, 1), std::invalid_argument);
    EXPECT_THROW((void)e.to_image({.scale = 1u << 31}), std::length_error);
    EXPECT_THROW((void)e.to_image(1u << 31, e.quiet_zone(), 0), std::length_error);
    EXPECT_THROW((void)e.to_image({.scale = 1, .border = 0x7FFFFFFFu}), std::length_error);
    EXPECT_THROW((void)e.to_image({.scale = 1, .border = 0, .bar_height = 0xFFFFFFFFu}), std::length_error);
    // The overload set at its edges: empty braces are the options at their
    // defaults (not a scale of 0), an integer of any type is the scale,
    // braces with numbers are the options in their order. {}: what
    // to_image() draws, pixel for pixel, a linear and a 2D symbol
    same(e.to_image({}), e.to_image());
    same(d.to_image({}), d.to_image());
    same(e.to_image({}), e.to_image(2, e.quiet_zone(), 0));
    EXPECT_NO_THROW((void)e.to_image({}));
    // a scale of any integer type, literal or variable
    const codec::image three = e.to_image(3, e.quiet_zone(), 0);
    uint32_t u = 3;
    int i = 3;
    const int ci = 3;
    uint8_t small = 3;
    uint64_t wide = 3;
    size_t n = 3;
    same(e.to_image(3), three);
    same(e.to_image(3u), three);
    same(e.to_image(u), three);
    same(e.to_image(i), three);
    same(e.to_image(ci), three);
    same(e.to_image(small), three);
    same(e.to_image(wide), three);
    same(e.to_image(n), three);
    same(e.to_image(i, i, 0), e.to_image(3u, 3u, 0u));
    // one number in braces: the options' first field, the same scale
    same(e.to_image({3}), three);
    same(e.to_image({.scale = 3}), three);
    same(e.to_image({.scale = 3, .bar_height = 20}), e.to_image(3, e.quiet_zone(), 20));
    // the scale's limits through every form: 0 refused, a negative int is a
    // uint32_t past what an image holds, as the conversion makes it
    EXPECT_THROW((void)e.to_image(0), std::invalid_argument);
    EXPECT_THROW((void)e.to_image(0u), std::invalid_argument);
    EXPECT_THROW((void)e.to_image(uint64_t(0)), std::invalid_argument);
    EXPECT_THROW((void)e.to_image(-1), std::length_error);
    EXPECT_THROW((void)e.to_image(1u << 31), std::length_error);
    // a scale that is no integer does not compile (it was truncated)
    static_assert(!barcode_takes_scale<double>);
    static_assert(!barcode_takes_scale<float>);
    static_assert(barcode_takes_scale<int> && barcode_takes_scale<uint32_t> && barcode_takes_scale<uint64_t>);
}

TEST(CodecBarcode, ImagesAndSvg) {
    codec::barcode e = codec::barcode::ean13("590123412345").value();
    codec::image im = e.to_image(2);
    EXPECT_EQ(im.width(), (95u + 2 * 11) * 2);
    EXPECT_EQ(im.height(), (69u + 2 * 11) * 2);
    EXPECT_EQ(im.format(), codec::pixel_format::gray8);
    codec::image strip = e.to_image(1, 0, 5);
    EXPECT_EQ(strip.width(), 95u);
    EXPECT_EQ(strip.height(), 5u);
    EXPECT_EQ(std::to_integer<int>(strip.row(4)[0]), 0);   // the first guard bar
    EXPECT_EQ(std::to_integer<int>(strip.row(4)[1]), 255);
    EXPECT_THROW((void)e.to_image(0), std::invalid_argument);
    EXPECT_THROW((void)e.dark(95, 0), std::out_of_range);
    EXPECT_THROW((void)e.dark(0, 1), std::out_of_range);
    codec::barcode d = codec::barcode::datamatrix("SVG").value();
    const std::string svg = str(d.to_svg());
    EXPECT_EQ(svg.rfind("<svg", 0), 0u);
    EXPECT_NE(svg.find("viewBox=\"0 0 " + std::to_string(d.width() + 2) + " " + std::to_string(d.height() + 2) + "\""), std::string::npos);
    const std::string bars = str(codec::barcode::itf("12")->to_svg(0, 3));
    EXPECT_NE(bars.find("M0 0h1v3h-1z"), std::string::npos);
    codec::image big = d.to_image(5, 0);
    EXPECT_EQ(big.width(), d.width() * 5);
    // a copy shares the modules
    codec::barcode copy = d;
    EXPECT_EQ(copy.width(), d.width());
}
