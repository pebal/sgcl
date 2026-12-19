//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: reading barcodes (barcode::read, read_all). Data Matrix of every
// size (square, rectangular, DMRE) and every encodation, built here from
// their codewords and first read by Vision to the text expected (holding
// the builder to a reader of its own); Aztec compact and full of every
// layer count, its modes, FLG(n), structured append and runes; PDF417 of
// every level and many column counts, normal and compact, its compactions,
// ECI and Macro; the linear symbologies in every turn, upside down, at one
// pixel a module; GS1 DataMatrix; damage within and past the correction
// (never a wrong text); the false readings of text and texture; the bounds.
#include <tests/codec/barcode_scene.h>
#include <tests/codec/oracle.h>
#include <tests/expected_access.h>

#include <src/codec/detail/aztec.h>
#include <src/codec/detail/datamatrix.h>
#include <src/codec/detail/eci.h>
#include <src/codec/detail/pdf417.h>
#include <src/codec/detail/pdf417_patterns.h>

#include <algorithm>
#include <fstream>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace sgcl;
using namespace codec_test;
using codec::barcode;

namespace {
    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    std::string bytes(const vector<byte>& v) {
        std::string s;
        for (byte b : v) {
            s += char(uint8_t(b));
        }
        return s;
    }

    string s(const std::string& x) {
        return string(x.data(), x.size());
    }

    // An image of a symbol built here: scale pixels a module, a border of
    // `border` modules; a linear symbol's bars 40 modules tall
    codec::image image_of(const codec::detail::BarcodeSymbol& sym, uint32_t scale = 4, uint32_t border = 4) {
        const uint32_t rows = sym.bar_height ? 40 : sym.height;
        const uint32_t w = (sym.width + 2 * border) * scale, h = (rows + 2 * border) * scale;
        codec::image out(w, h, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < h; ++y) {
            auto row = out.row(y);
            for (uint32_t x = 0; x < w; ++x) {
                const int mx = int(x / scale) - int(border), my = int(y / scale) - int(border);
                bool d = false;
                if (mx >= 0 && my >= 0 && uint32_t(mx) < sym.width && uint32_t(my) < rows) {
                    d = sym.modules[size_t(sym.bar_height ? 0 : uint32_t(my)) * sym.width + uint32_t(mx)] != 0;
                }
                row[x] = byte(d ? 0 : 255);
            }
        }
        return out;
    }

    // What Vision reads of images: for each, (symbology, text)
    std::vector<std::vector<std::pair<std::string, std::string>>> vision(const vector<codec::image>& images, const std::string& name,
                                                                         const std::string& symbologies = "") {
        std::vector<std::vector<std::pair<std::string, std::string>>> found(images.size());
        const std::string& exe = barcode_oracle();
        if (exe.empty()) {
            return found;
        }
        const std::filesystem::path dir = scratch_path("sgcl_barcode_read_tests");
        std::filesystem::create_directories(dir);
        std::string list;
        for (size_t i = 0; i < images.size(); ++i) {
            const std::string path = (dir / (name + std::to_string(i) + ".png")).string();
            if (!images[i].save(path.c_str())) {
                return found;
            }
            list += path + "\n";
        }
        std::ofstream(dir / (name + ".txt")) << list;
        auto out = run_text("'" + exe + "' --batch '" + (dir / (name + ".txt")).string() + "'" + (symbologies.empty() ? "" : " " + symbologies), convert_cap);
        if (!out) {
            return found;
        }
        size_t at = 0;
        int index = -1;
        while (at < out->size()) {
            const size_t nl = out->find('\n', at);
            const std::string line = out->substr(at, nl - at);
            at = nl == std::string::npos ? out->size() : nl + 1;
            if (line.size() > 1 && line[0] == '#') {
                index = std::stoi(line.substr(1));
                continue;
            }
            const size_t t1 = line.find('\t'), t2 = line.find('\t', t1 + 1);
            std::string text;
            for (size_t i = t1 + 1; i + 1 < t2 && i + 1 < line.size(); i += 2) {
                text += char(std::stoi(line.substr(i, 2), nullptr, 16));
            }
            if (index >= 0) {
                found[size_t(index)].push_back({line.substr(0, t1), text});
            }
        }
        return found;
    }

    // Whether Vision read the text (any symbology whose name holds `symbology`)
    bool vision_read(const std::vector<std::pair<std::string, std::string>>& found, const std::string& symbology, const std::string& text) {
        for (const auto& [sym, t] : found) {
            if (sym.find(symbology) != std::string::npos && t == text) {
                return true;
            }
        }
        return false;
    }

    // ---- Data Matrix codeword builders (the encodations by their rules) ----

    std::vector<unsigned> c40_triples(const std::vector<unsigned>& v) {
        std::vector<unsigned> cw;
        for (size_t i = 0; i + 2 < v.size() + 2; i += 3) {
            const unsigned a = v[i], b = i + 1 < v.size() ? v[i + 1] : 0, c = i + 2 < v.size() ? v[i + 2] : 0;
            const unsigned x = 1600 * a + 40 * b + c + 1;
            cw.push_back(x / 256);
            cw.push_back(x % 256);
        }
        return cw;
    }

    codec::detail::BarcodeSymbol datamatrix_of(std::vector<unsigned> cw, const codec::detail::DataMatrixSize* z = nullptr) {
        if (!z) {
            for (const auto& size : codec::detail::DataMatrixSizes) {
                if (size.data >= cw.size()) {
                    z = &size;
                    break;
                }
            }
        }
        return codec::detail::datamatrix_symbol(codec::detail::datamatrix_codewords(cw, *z), *z);
    }

    unsigned randomized_255(unsigned value, size_t position) {
        const unsigned r = (149 * unsigned(position) % 255) + 1;
        return (value + r) % 256;
    }
}

// ---- Data Matrix ------------------------------------------------------------

TEST(CodecBarcodeRead, DataMatrixEverySize) {
    vector<codec::image> images;
    std::vector<std::string> texts;
    auto check = [&](const codec::detail::DataMatrixSize& z, bool vision_reads) {
        // digits that fill the size in ASCII pairs: the symbol zint builds of
        // them, module for module (CodecBarcodeZint.DataMatrixEverySizeSameModules)
        std::string text;
        for (unsigned i = 0; i + 1 < z.data; ++i) {
            text += char('0' + (i * 7) % 10);
            text += char('0' + (i * 3) % 10);
        }
        std::vector<unsigned> cw = codec::detail::datamatrix_ascii(text);
        const codec::detail::BarcodeSymbol sym = datamatrix_of(cw, &z);
        const codec::image im = image_of(sym, z.cols > 100 ? 3 : 4);
        auto back = barcode::read(im, {.kinds = {barcode::kind::datamatrix}});
        ASSERT_TRUE(back) << z.rows << "x" << z.cols;
        EXPECT_EQ(str(back->text()), text);
        EXPECT_EQ(back->width(), z.cols);
        EXPECT_EQ(back->height(), z.rows);
        for (int turn : {90, 180, 270}) {
            auto t = barcode::read(im.rotated(turn), {.kinds = {barcode::kind::datamatrix}});
            ASSERT_TRUE(t) << z.rows << "x" << z.cols << " turned " << turn;
            EXPECT_EQ(str(t->text()), text);
        }
        if (vision_reads) {
            images.push_back(im);
            texts.push_back(text);
        }
    };
    for (const auto& z : codec::detail::DataMatrixSizes) {
        // Vision reads no 96 x 96, 104 x 104 or 120 x 120 of these digits,
        // at 2 to 6 pixels a module, ours or zint's alike (the same modules):
        // held by our round trip and zint's builder alone
        check(z, z.rows != 96 && z.rows != 104 && z.rows != 120);
    }
    for (const auto& z : codec::detail::DataMatrixRectSizes) {
        check(z, true);
    }
    for (const auto& z : codec::detail::DataMatrixDmreSizes) {
        check(z, false);   // no reader on the machine takes DMRE: our builder's round trip alone
    }
    const auto found = vision(images, "dm_sizes", "DataMatrix");
    if (!barcode_oracle().empty()) {
        for (size_t i = 0; i < images.size(); ++i) {
            EXPECT_TRUE(vision_read(found[i], "DataMatrix", texts[i])) << "Vision, size " << i;
        }
    }
}

TEST(CodecBarcodeRead, DataMatrixEncodations) {
    struct Case {
        const char* name;
        std::vector<unsigned> cw;
        std::string text;
        std::string data;
        bool gs1 = false;
    };
    std::vector<Case> cases;
    // C40: AIMAIMAIM
    {
        std::vector<unsigned> v;
        for (int r = 0; r < 3; ++r) {
            for (char c : std::string("AIM")) {
                v.push_back(unsigned(c - 'A' + 14));
            }
        }
        std::vector<unsigned> cw = {230};
        auto t = c40_triples(v);
        cw.insert(cw.end(), t.begin(), t.end());
        cw.push_back(254);
        cases.push_back({"C40", cw, "AIMAIMAIM", "AIMAIMAIM"});
    }
    // Text: aim12 (digits 4..13 in the basic set)
    {
        std::vector<unsigned> v = {unsigned('a' - 'a' + 14), unsigned('i' - 'a' + 14), unsigned('m' - 'a' + 14), 5, 6, 3};
        std::vector<unsigned> cw = {239};
        auto t = c40_triples(v);
        cw.insert(cw.end(), t.begin(), t.end());
        cw.push_back(254);
        cases.push_back({"Text", cw, "aim12 ", "aim12 "});
    }
    // X12: AB*>\r1
    {
        std::vector<unsigned> v = {14, 15, 1, 2, 0, 5};
        std::vector<unsigned> cw = {238};
        auto t = c40_triples(v);
        cw.insert(cw.end(), t.begin(), t.end());
        cw.push_back(254);
        cases.push_back({"X12", cw, "AB*>\r1", "AB*>\r1"});
    }
    // EDIFACT: ABC.DEF, then the unlatch
    {
        const std::string e = "ABC.DEF";
        std::vector<unsigned> six;
        for (char c : e) {
            six.push_back(unsigned(c) & 0x3F);
        }
        six.push_back(31);
        while (six.size() % 4) {
            six.push_back(0);
        }
        std::vector<unsigned> cw = {240};
        for (size_t i = 0; i < six.size(); i += 4) {
            const unsigned x = six[i] << 18 | six[i + 1] << 12 | six[i + 2] << 6 | six[i + 3];
            cw.push_back(x >> 16);
            cw.push_back((x >> 8) & 255);
            cw.push_back(x & 255);
        }
        cases.push_back({"EDIFACT", cw, "ABC.DEF", "ABC.DEF"});
    }
    // Base256: 4 bytes, the length and the bytes randomized by position
    {
        const std::string b = std::string("\x00\xFF\x10\x80", 4);
        std::vector<unsigned> cw = {231};
        cw.push_back(randomized_255(unsigned(b.size()), cw.size() + 1));
        for (unsigned char c : b) {
            cw.push_back(randomized_255(c, cw.size() + 1));
        }
        cases.push_back({"Base256", cw, std::string("\x00\xC3\xBF\x10\xC2\x80", 6), b});
    }
    // upper shift: 0xE9 (é) as 235, 0xE9 - 127
    cases.push_back({"upper shift", {235, 0xE9 - 127, 'x' + 1}, "\xC3\xA9x", "\xE9x"});
    // ECI 26 then UTF-8 bytes (2 codewords a byte past 127)
    cases.push_back({"ECI", {241, 27, 235, 0xC4 - 127, 235, 0x85 - 127}, "\xC4\x85", "\xC4\x85"});
    // FNC1 first: GS1
    {
        std::vector<unsigned> cw = {232};
        for (int p : {1, 9, 50, 11, 1, 53, 0, 3}) {
            cw.push_back(130 + unsigned(p));   // 0109501101530003 in pairs
        }
        cw.push_back(130 + 10);
        cw.push_back('A' + 1);
        cw.push_back('B' + 1);
        cases.push_back({"GS1", cw, "(01)09501101530003(10)AB", "0109501101530003" "10AB", true});
    }
    // Macro 05
    cases.push_back({"Macro 05", {236, 'X' + 1, 'Y' + 1}, "[)>\x1E" "05\x1DXY\x1E\x04", "[)>\x1E" "05\x1DXY\x1E\x04"});
    vector<codec::image> images;
    for (const auto& c : cases) {
        const codec::image im = image_of(datamatrix_of(c.cw));
        images.push_back(im);
        auto back = barcode::read(im);
        ASSERT_TRUE(back) << c.name;
        EXPECT_EQ(str(back->text()), c.text) << c.name;
        EXPECT_EQ(bytes(back->data()), c.data) << c.name;
        EXPECT_EQ(back->gs1(), c.gs1) << c.name;
    }
    // Vision reads the builder's symbols to the same text (its text has no
    // GS1 parentheses: it shows the raw element string, FNC1 left out)
    const auto found = vision(images, "dm_encodations", "DataMatrix");
    if (!barcode_oracle().empty()) {
        for (size_t i = 0; i < cases.size(); ++i) {
            if (cases[i].text.find('\x00') != std::string::npos || cases[i].gs1 || cases[i].name == std::string("Macro 05")) {
                continue;   // Vision shows neither NULs, nor GS1's parentheses, nor the macro's envelope as we do
            }
            EXPECT_TRUE(vision_read(found[i], "DataMatrix", cases[i].text)) << "Vision: " << cases[i].name;
        }
    }
    // structured append
    {
        auto back = barcode::read(image_of(datamatrix_of({233, (1 << 4) | (17 - 3), 12, 34, 'h' + 1, 'i' + 1})));
        ASSERT_TRUE(back);
        auto p = back->part();
        ASSERT_TRUE(p.has_value());
        EXPECT_EQ(p->index, 1u);
        EXPECT_EQ(p->count, 3u);
        EXPECT_EQ(str(p->id), std::to_string(12 * 256 + 34));
        EXPECT_EQ(str(back->text()), "hi");
    }
}

TEST(CodecBarcodeRead, Gs1DataMatrix) {
    auto made = barcode::gs1_datamatrix("(01)09506000134352(17)271231(10)A1B2(21)7Q9X");
    ASSERT_TRUE(made);
    EXPECT_TRUE(made->gs1());
    EXPECT_EQ(made->type(), barcode::kind::datamatrix);
    EXPECT_EQ(bytes(made->data()), "0109506000134352" "17271231" "10A1B2\x1D" "217Q9X");
    auto back = barcode::read(made->to_image(4));
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->gs1());
    EXPECT_EQ(str(back->text()), "(01)09506000134352(17)271231(10)A1B2(21)7Q9X");
    EXPECT_EQ(error_of(barcode::gs1_datamatrix("01)123")).code(), codec::errc::invalid_argument);
    EXPECT_EQ(error_of(barcode::gs1_datamatrix("(01)123")).code(), codec::errc::invalid_argument);
    vector<codec::image> one = {made->to_image(4)};
    const auto found = vision(one, "gs1dm", "DataMatrix");
    if (!barcode_oracle().empty()) {
        // Vision gives the element strings without the parentheses
        bool any = false;
        for (const auto& [sym, text] : found[0]) {
            any |= text.find("0109506000134352") != std::string::npos;
        }
        EXPECT_TRUE(any) << "Vision did not read the GS1 DataMatrix";
    }
}

// The GS1 keys with a check digit (GS1 General Specifications' mod-10:
// weights 3, 1, 3 ... from the right, the check the sum's complement to the
// next ten), worked by hand:
//   (00) SSCC 10614141123456789: 9*3 + 8 + 7*3 + 6 + 5*3 + 4 + 3*3 + 2 + 1*3
//        + 1 + 4*3 + 1 + 4*3 + 1 + 6*3 + 0 + 1*3 = 143, check 7;
//   (01) GTIN 0950110153000: 0 + 0 + 0 + 3 + 5*3 + 1 + 0 + 1 + 1*3 + 0 + 5*3
//        + 9 + 0 = 47, check 3;
//   (02) 1061414100041: 1*3 + 4 + 0 + 0 + 0 + 1 + 4*3 + 1 + 4*3 + 1 + 6*3 + 0
//        + 1*3 = 55, check 5.
// The writers refuse a wrong one (invalid_argument); a reader returns what a
// symbol carries
TEST(CodecBarcodeRead, Gs1CheckDigits) {
    const char* good[] = {"(00)106141411234567897", "(01)09501101530003", "(02)10614141000415"};
    const char* bad[] = {"(00)106141411234567898", "(01)09501101530004", "(02)10614141000416"};
    for (const char* text : good) {
        EXPECT_TRUE(barcode::gs1_128(text)) << text;
        EXPECT_TRUE(barcode::gs1_datamatrix(text)) << text;
        EXPECT_TRUE(barcode::databar_expanded(text)) << text;
        // and after another element string
        const std::string two = std::string("(10)AB1") + text;
        EXPECT_TRUE(barcode::gs1_128(s(two))) << two;
    }
    for (const char* text : bad) {
        EXPECT_EQ(error_of(barcode::gs1_128(text)).code(), codec::errc::invalid_argument) << text;
        EXPECT_EQ(error_of(barcode::gs1_datamatrix(text)).code(), codec::errc::invalid_argument) << text;
        EXPECT_EQ(error_of(barcode::databar_expanded(text)).code(), codec::errc::invalid_argument) << text;
        const std::string two = std::string("(10)AB1") + text;
        EXPECT_EQ(error_of(barcode::gs1_128(s(two))).code(), codec::errc::invalid_argument) << two;
    }
    // a key of other than digits
    EXPECT_EQ(error_of(barcode::gs1_128("(01)0950110153000A")).code(), codec::errc::invalid_argument);
    // a symbol carrying a wrong check digit (built from its codewords, not by
    // the writer) reads as it is
    std::vector<unsigned> cw = {232};   // FNC1
    for (unsigned c : codec::detail::datamatrix_ascii("0109501101530004")) {
        cw.push_back(c);
    }
    auto back = barcode::read(image_of(datamatrix_of(cw)), {.kinds = {barcode::kind::datamatrix}});
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->gs1());
    EXPECT_EQ(str(back->text()), "(01)09501101530004");
}

// FNC1 first, then a value with a byte past 0x7F (fuzz, barcode_payload): no
// element string; the text is the bytes' own, valid UTF-8 (it was "(10)"
// and the raw byte, invalid UTF-8, before)
TEST(CodecBarcodeRead, Gs1ValueOfOtherBytesIsNoElementString) {
    std::vector<unsigned> cw = {232};   // FNC1
    for (unsigned c : codec::detail::datamatrix_ascii("10A\x88")) {
        cw.push_back(c);
    }
    auto back = barcode::read(image_of(datamatrix_of(cw)), {.kinds = {barcode::kind::datamatrix}});
    ASSERT_TRUE(back);
    EXPECT_TRUE(back->text().is_valid_utf8());
    EXPECT_EQ(str(back->text()).find('('), std::string::npos);
    EXPECT_EQ(bytes(back->data()), "10A\x88");
    // and a value of printable ASCII still is one
    std::string out;
    EXPECT_TRUE(codec::detail::gs1_bracketed("10A~!", out));
    EXPECT_EQ(out, "(10)A~!");
    EXPECT_FALSE(codec::detail::gs1_bracketed("10A B", out));
    EXPECT_FALSE(codec::detail::gs1_bracketed(std::string_view("10A\x01", 4), out));
}

// A label sheet of 100 Data Matrix symbols with their quiet zones, 4 pixels
// a module: a reading capped at the 64 largest components read 64 (review
// M2); the grouping now takes every component within the budget
TEST(CodecBarcodeRead, DataMatrixLabelSheet) {
    const uint32_t cols = 10, count = 100;
    vector<codec::image> tiles;
    std::set<std::string> texts;
    for (uint32_t i = 0; i < count; ++i) {
        const std::string text = "DM " + std::to_string(1000 + i);
        texts.insert(text);
        tiles.push_back(value_of(barcode::datamatrix(s(text))).to_image(4));
    }
    const uint32_t w = tiles[0].width(), h = tiles[0].height();
    codec::image im(w * cols, h * (count / cols), codec::pixel_format::gray8);
    for (size_t i = 0; i < tiles.size(); ++i) {
        for (uint32_t y = 0; y < h; ++y) {
            const auto src = tiles[i].row(y);
            auto dst = im.row(uint32_t(i / cols) * h + y);
            for (uint32_t x = 0; x < w; ++x) {
                dst[uint32_t(i % cols) * w + x] = src[x];
            }
        }
    }
    vector<barcode> all = barcode::read_all(im, {.kinds = {barcode::kind::datamatrix}});
    std::set<std::string> got;
    for (const auto& b : all) {
        got.insert(str(b.text()));
    }
    EXPECT_EQ(all.size(), size_t(count));
    EXPECT_EQ(got, texts);
}

TEST(CodecBarcodeRead, DataMatrixDamage) {
    std::mt19937 rng(5);
    const std::string text = "DAMAGE TEST 0123456789 abcdefghij";
    auto made = barcode::datamatrix(s(text));
    ASSERT_TRUE(made);
    for (int trial = 0; trial < 100; ++trial) {
        codec::image im = made->to_image(4);
        const int blots = trial < 50 ? 3 : 60;
        for (int k = 0; k < blots; ++k) {
            // a module inside the data regions, flipped
            const uint32_t mx = 2 + rng() % (made->width() - 4), my = 2 + rng() % (made->height() - 4);
            for (uint32_t dy = 0; dy < 4; ++dy) {
                for (uint32_t dx = 0; dx < 4; ++dx) {
                    auto row = im.row((my + 1) * 4 + dy);
                    row[(mx + 1) * 4 + dx] = byte(255 - uint8_t(row[(mx + 1) * 4 + dx]));
                }
            }
        }
        auto back = barcode::read(im, {.kinds = {barcode::kind::datamatrix}});
        if (trial < 50) {
            ASSERT_TRUE(back) << trial;
        }
        if (back) {
            EXPECT_EQ(str(back->text()), text) << "a wrong text read from a damaged symbol";
        }
    }
}

// ---- Aztec --------------------------------------------------------------------

TEST(CodecBarcodeRead, AztecEveryLayerCount) {
    vector<codec::image> images;
    std::vector<std::string> texts;
    for (int compact = 1; compact >= 0; --compact) {
        for (int layers = 1; layers <= (compact ? 4 : 32); layers += compact ? 1 : 3) {
            // data that fills about half the layers
            const size_t bits = codec::detail::aztec::capacity_bits(layers, compact);
            std::string text;
            for (size_t i = 0; i < bits / 2 / 5; ++i) {
                text += char('A' + i % 26);
            }
            auto made = barcode::aztec(s(text), {.correction = 23, .compact = bool(compact)});
            ASSERT_TRUE(made);
            const codec::image im = made->to_image(made->width() > 100 ? 3 : 4);
            for (int turn : {0, 90, 180, 270}) {
                auto back = barcode::read(turn ? im.rotated(turn) : im, {.kinds = {barcode::kind::aztec}});
                ASSERT_TRUE(back) << "layers " << layers << " compact " << compact << " turned " << turn;
                EXPECT_EQ(str(back->text()), text);
                EXPECT_EQ(back->width(), made->width());
            }
            auto mirrored = barcode::read(im.flipped(codec::flip::horizontal), {.kinds = {barcode::kind::aztec}});
            ASSERT_TRUE(mirrored) << "mirrored, layers " << layers;
            EXPECT_EQ(str(mirrored->text()), text);
            images.push_back(im);
            texts.push_back(text);
        }
    }
    const auto found = vision(images, "aztec_layers", "Aztec");
    if (!barcode_oracle().empty()) {
        for (size_t i = 0; i < images.size(); ++i) {
            EXPECT_TRUE(vision_read(found[i], "Aztec", texts[i])) << "Vision, Aztec " << i;
        }
    }
}

TEST(CodecBarcodeRead, AztecModes) {
    // every mode the writer reaches: upper, lower, mixed, punctuation, digits, binary shift
    for (const char* text : {"HELLO world 12345", "a@b\\c^d_e`f|g~h", "Price: $12.50, (net)!", "\x01\x02\x7F tab\there",
                             "binary \xC3\xA9\xFF\x80 bytes", "1234567890123456789012345678901234567890"}) {
        auto made = barcode::aztec(string(text));
        ASSERT_TRUE(made);
        auto back = barcode::read(made->to_image(4));
        ASSERT_TRUE(back) << text;
        EXPECT_EQ(bytes(back->data()), text);
    }
    // FLG(0) first (GS1) and FLG(2) (an ECI of two digits), by hand: Punct shift, FLG, digits
    auto words_of = [](const std::vector<uint8_t>& bits, int layers) {
        return codec::detail::aztec::stuff(bits, codec::detail::aztec::word_size(layers));
    };
    auto put = [](std::vector<uint8_t>& b, unsigned v, int n) {
        for (int i = n - 1; i >= 0; --i) {
            b.push_back(uint8_t((v >> i) & 1));
        }
    };
    {
        std::vector<uint8_t> bits;
        put(bits, 0, 5);   // P/S
        put(bits, 0, 5);   // FLG
        put(bits, 0, 3);   // FLG(0): FNC1
        put(bits, 30, 5);  // D/L
        for (char c : std::string("0109501101530003")) {
            put(bits, unsigned(c - '0' + 2), 4);
        }
        const auto words = words_of(bits, 2);
        auto back = barcode::read(image_of(codec::detail::aztec_symbol(words, 2, true)));
        ASSERT_TRUE(back);
        EXPECT_TRUE(back->gs1());
        EXPECT_EQ(str(back->text()), "(01)09501101530003");
    }
    {
        std::vector<uint8_t> bits;
        put(bits, 0, 5);   // P/S
        put(bits, 0, 5);   // FLG
        put(bits, 2, 3);   // FLG(2)
        put(bits, 2 + 2, 4);
        put(bits, 6 + 2, 4);   // ECI 26
        put(bits, 31, 5);   // B/S
        put(bits, 2, 5);
        put(bits, 0xC4, 8);
        put(bits, 0x85, 8);
        const auto words = words_of(bits, 2);
        auto back = barcode::read(image_of(codec::detail::aztec_symbol(words, 2, true)));
        ASSERT_TRUE(back);
        EXPECT_EQ(str(back->text()), "\xC4\x85");
    }
    // structured append: ML UL, " id ", then B (position 2) and C (count 3)
    {
        std::vector<uint8_t> bits;
        put(bits, 29, 5);   // M/L
        put(bits, 29, 5);   // U/L
        put(bits, 1, 5);    // space
        put(bits, 'X' - 'A' + 2, 5);
        put(bits, 1, 5);
        put(bits, 'B' - 'A' + 2, 5);
        put(bits, 'C' - 'A' + 2, 5);
        for (char c : std::string("PART")) {
            put(bits, unsigned(c - 'A' + 2), 5);
        }
        const auto words = words_of(bits, 2);
        auto back = barcode::read(image_of(codec::detail::aztec_symbol(words, 2, true)));
        ASSERT_TRUE(back);
        auto p = back->part();
        ASSERT_TRUE(p.has_value());
        EXPECT_EQ(p->index, 1u);
        EXPECT_EQ(p->count, 3u);
        EXPECT_EQ(str(p->id), "X");
        EXPECT_EQ(str(back->text()), "PART");
    }
    // runes
    for (unsigned v : {0u, 1u, 127u, 255u}) {
        auto back = barcode::read(image_of(codec::detail::aztec_rune(v)), {.kinds = {barcode::kind::aztec}});
        ASSERT_TRUE(back) << "rune " << v;
        EXPECT_EQ(str(back->text()), std::to_string(v));
        EXPECT_TRUE(back->data().empty());
    }
}

// ---- PDF417 -------------------------------------------------------------------

TEST(CodecBarcodeRead, Pdf417LevelsAndColumns) {
    vector<codec::image> images;
    std::vector<std::string> texts;
    for (int level = 0; level <= 8; level += 2) {
        for (uint32_t columns : {1u, 2u, 5u, 10u, 20u, 30u}) {
            for (bool compact : {false, true}) {
                std::string text = "PDF417 level " + std::to_string(level) + " columns " + std::to_string(columns);
                auto made = barcode::pdf417(s(text), {.level = level, .columns = columns, .compact = compact});
                if (!made) {
                    continue;   // past 90 rows or 928 codewords
                }
                const codec::image im = made->to_image(2);
                for (int turn : {0, 90, 180, 270}) {
                    auto back = barcode::read(turn ? im.rotated(turn) : im, {.kinds = {barcode::kind::pdf417}});
                    ASSERT_TRUE(back) << "level " << level << " columns " << columns << " compact " << compact << " turned " << turn;
                    EXPECT_EQ(str(back->text()), text);
                    EXPECT_EQ(back->width(), made->width());
                    EXPECT_EQ(back->height(), made->height());
                }
                if (!compact && columns == 5) {
                    images.push_back(im);
                    texts.push_back(text);
                }
            }
        }
    }
    const auto found = vision(images, "pdf417_levels", "PDF417");
    if (!barcode_oracle().empty()) {
        for (size_t i = 0; i < images.size(); ++i) {
            EXPECT_TRUE(vision_read(found[i], "PDF417", texts[i])) << "Vision, PDF417 " << i;
        }
    }
}

TEST(CodecBarcodeRead, Pdf417Compactions) {
    // text sub-modes, bytes of 901 and 924, numbers short and long, through the writer
    for (const std::string& text : {std::string("Mixed Case text, with: punctuation!? and digits 42"),
                                    std::string("\x00\x01\x02\xFF\xFE bytes", 10), std::string("123456"),
                                    std::string(44, '7'), std::string(45, '3'), std::string(300, '9'),
                                    std::string("ABCDEFabcdef") + std::string(12, '\x80')}) {
        auto made = barcode::pdf417(s(text));
        ASSERT_TRUE(made);
        auto back = barcode::read(made->to_image(2));
        ASSERT_TRUE(back) << text.size();
        EXPECT_EQ(bytes(back->data()), text);
    }
    // codewords by hand: 913 (a byte inside text), 927 ECI, Macro
    auto symbol_of = [](std::vector<unsigned> words, int level = 2) {
        const size_t k = size_t(2) << level;
        const uint32_t cols = 4;
        const size_t n = words.size() + 1;
        const uint32_t rows = std::max<uint32_t>(3, uint32_t((n + k + cols - 1) / cols));
        std::vector<unsigned> all = {unsigned(size_t(rows) * cols - k)};
        all.insert(all.end(), words.begin(), words.end());
        all.resize(size_t(rows) * cols - k, 900);
        const auto ec = codec::detail::pdf417::check(all, k);
        all.insert(all.end(), ec.begin(), ec.end());
        return codec::detail::pdf417_symbol(all, rows, cols, level, false);
    };
    {
        // "AB" then a shifted byte 0xE9, then "CD" (text resumes in Alpha)
        auto back = barcode::read(image_of(symbol_of({0 * 30 + 1, 913, 0xE9, 2 * 30 + 3})));
        ASSERT_TRUE(back);
        EXPECT_EQ(bytes(back->data()), "AB\xE9" "CD");
    }
    {
        // ECI 26 then bytes of UTF-8
        auto back = barcode::read(image_of(symbol_of({927, 26, 901, 0xC4, 0x85})));
        ASSERT_TRUE(back);
        EXPECT_EQ(str(back->text()), "\xC4\x85");
    }
    {
        // Macro PDF417: segment 2 of a file 007, the segment count 5, then
        // data "AB" before it. The segment index is two codewords read as a
        // number in base 900 with a 1 in front: 111 · 900 + 102 = 100002,
        // the index 2; the count (field 1) 111 · 900 + 105, 5
        auto back = barcode::read(image_of(symbol_of({0 * 30 + 1, 928, 111, 102, 7, 923, 1, 111, 105})));
        ASSERT_TRUE(back);
        auto p = back->part();
        ASSERT_TRUE(p.has_value());
        EXPECT_EQ(p->index, 2u);
        EXPECT_EQ(p->count, 5u);
        EXPECT_EQ(str(p->id), "007");
        EXPECT_EQ(str(back->text()), "AB");
    }
    {
        // a segment count of fifteen codewords (44 digits): no count the
        // standard allows, read as none (it threw std::out_of_range)
        std::vector<unsigned> words = {0 * 30 + 1, 928, 111, 102, 7, 923, 1};
        words.insert(words.end(), 15, 111);
        auto back = barcode::read(image_of(symbol_of(words)));
        ASSERT_TRUE(back);
        auto p = back->part();
        ASSERT_TRUE(p.has_value());
        EXPECT_EQ(p->index, 2u);
        EXPECT_EQ(p->count, 0u);
    }
}

TEST(CodecBarcodeRead, Pdf417CodewordsLikeTheCompactTerminator) {
    // codewords whose pattern starts with a bar of one module and a space of
    // two or more (the 16 low bits below 0x4000), which compact PDF417's
    // terminator (a bar of a module, then the margin) resembles: at level 0
    // (no correction left for erasures) a row cut at one of them fails the
    // whole symbol. They must read as codewords: the symbol rebuilt from what
    // was read is the one written
    std::vector<unsigned> like;
    for (unsigned v = 0; v < 900 && like.size() < 24; ++v) {
        if (codec::detail::Pdf417Patterns[0][v] < 0x4000) {
            like.push_back(v);
        }
    }
    ASSERT_GE(like.size(), 8u);
    const uint32_t cols = 4, rows = 6;
    const size_t k = 2;   // level 0
    std::vector<unsigned> all = {unsigned(rows * cols - k)};
    for (size_t i = 1; i < rows * cols - k; ++i) {
        all.push_back(like[i % like.size()]);
    }
    const auto ec = codec::detail::pdf417::check(all, k);
    all.insert(all.end(), ec.begin(), ec.end());
    for (bool compact : {false, true}) {
        const codec::detail::BarcodeSymbol sym = codec::detail::pdf417_symbol(all, rows, cols, 0, compact);
        auto back = barcode::read(image_of(sym), {.kinds = {barcode::kind::pdf417}});
        ASSERT_TRUE(back) << (compact ? "compact" : "full");
        ASSERT_EQ(back->width(), sym.width);
        ASSERT_EQ(back->height(), sym.height);
        bool same = true;
        for (uint32_t y = 0; y < sym.height && same; ++y) {
            for (uint32_t x = 0; x < sym.width; ++x) {
                same &= back->dark(x, y) == (sym.modules[size_t(y) * sym.width + x] != 0);
            }
        }
        EXPECT_TRUE(same) << (compact ? "compact" : "full");
    }
}

TEST(CodecBarcodeRead, Pdf417Erasures) {
    std::mt19937 rng(9);
    const std::string text = "ERASURES ACROSS ROWS 0123456789";
    auto made = barcode::pdf417(s(text), {.level = 5, .columns = 6});
    ASSERT_TRUE(made);
    for (int trial = 0; trial < 40; ++trial) {
        codec::image im = made->to_image(2);
        // a crease: a band of rows wiped light
        const uint32_t y0 = 10 + rng() % (im.height() - 30);
        for (uint32_t y = y0; y < y0 + 6; ++y) {
            for (byte& b : im.row(y)) {
                b = byte(255);
            }
        }
        auto back = barcode::read(im, {.kinds = {barcode::kind::pdf417}});
        ASSERT_TRUE(back) << trial;
        EXPECT_EQ(str(back->text()), text);
    }
}

// ---- linear -------------------------------------------------------------------

TEST(CodecBarcodeRead, LinearEveryTurn) {
    struct Case {
        barcode code;
        barcode::kind kind;
        std::string text;
    };
    vector<Case> cases = {
        {value_of(barcode::code128("Code 128 test")), barcode::kind::code128, "Code 128 test"},
        {value_of(barcode::code128("0123456789012345")), barcode::kind::code128, "0123456789012345"},
        {value_of(barcode::gs1_128("(01)09501101530003(17)140704(10)AB-123")), barcode::kind::gs1_128, "(01)09501101530003(17)140704(10)AB-123"},
        {value_of(barcode::ean13("590123412345")), barcode::kind::ean13, "5901234123457"},
        {value_of(barcode::upca("03600029145")), barcode::kind::upca, "036000291452"},
        {value_of(barcode::ean8("9638507")), barcode::kind::ean8, "96385074"},
        {value_of(barcode::upce("0425261")), barcode::kind::upce, "04252614"},
        {value_of(barcode::itf("12345678901231")), barcode::kind::itf, "12345678901231"},
    };
    for (const auto& c : cases) {
        for (uint32_t scale : {1u, 2u, 3u}) {
            const codec::image im = c.code.to_image(scale);
            for (int turn : {0, 90, 180, 270}) {
                auto back = barcode::read(turn ? im.rotated(turn) : im);
                ASSERT_TRUE(back) << c.text << " scale " << scale << " turned " << turn;
                EXPECT_EQ(back->type(), c.kind) << c.text;
                EXPECT_EQ(str(back->text()), c.text);
            }
        }
        // turned by angles between: a scene
        for (int a = 0; a < 360; a += 15) {
            const codec_scene::Modules m = codec_scene::of(c.code, c.text, "linear", 40);
            // a module of at most 3 pixels, the symbol with its quiet zone
            // within 540 of the image's 600 rows at every angle (GS1-128 is
            // 266 modules and more)
            const double module = std::min(3.0, 540.0 / (m.width + 2.0 * m.quiet));
            const codec::image im = codec_scene::render(m, 800, 600, {.module = module, .angle = double(a)});
            auto back = barcode::read(im);
            ASSERT_TRUE(back) << c.text << " at " << a;
            EXPECT_EQ(str(back->text()), c.text);
        }
    }
    // Code 128 of every value in each code set, FNC4's bytes, control characters
    std::string all;
    for (int c = 0; c < 128; ++c) {
        all += char(c);
    }
    auto ascii = barcode::code128(s(all));
    ASSERT_TRUE(ascii);
    auto back = barcode::read(ascii->to_image(2));
    ASSERT_TRUE(back);
    EXPECT_EQ(bytes(back->data()), all);
}

TEST(CodecBarcodeRead, FalseReadings) {
    // text, textures and stripes with no barcode: nothing read, of any kind
    std::mt19937 rng(13);
    for (int i = 0; i < 300; ++i) {
        codec_scene::Distortion d;
        d.background = 2 + i % 2;
        d.seed = uint32_t(i);
        d.noise = double(rng() % 20);
        const codec::image im = codec_scene::render(std::vector<std::pair<codec_scene::Modules, codec_scene::Distortion>>{}, 640, 480, d);
        auto back = barcode::read_all(im);
        EXPECT_TRUE(back.empty()) << "scene " << i << ": read " << (back.empty() ? "" : str(back[0].text()));
        EXPECT_FALSE(codec::qr::read(im)) << "scene " << i;
    }
    // stripes: a grille of equal bars
    codec::image grille(640, 200, codec::pixel_format::gray8);
    for (uint32_t y = 0; y < 200; ++y) {
        auto row = grille.row(y);
        for (uint32_t x = 0; x < 640; ++x) {
            row[x] = byte((x / 3) % 2 ? 255 : 0);
        }
    }
    EXPECT_TRUE(barcode::read_all(grille).empty());
}

TEST(CodecBarcodeRead, KindsAndBoundaries) {
    const codec::image ean = value_of(barcode::ean13("400638133393")).to_image(2);
    EXPECT_EQ(error_of(barcode::read(ean, {.kinds = {barcode::kind::code128}})).code(), codec::errc::not_found);
    EXPECT_TRUE(barcode::read(ean, {.kinds = {barcode::kind::ean13, barcode::kind::ean13}}));
    EXPECT_TRUE(barcode::read(ean, {.fast = true}));
    EXPECT_EQ(error_of(barcode::read(codec::image(1, 1, codec::pixel_format::gray8))).code(), codec::errc::not_found);
    EXPECT_TRUE(barcode::read_all(codec::image(1, 1, codec::pixel_format::gray8)).empty());
    // a single row of pixels holds a linear symbol
    const codec::image one = value_of(barcode::code128("ROW")).to_image({.scale = 2, .bar_height = 1});
    codec::image line(one.width(), 1, codec::pixel_format::gray8);
    for (uint32_t x = 0; x < one.width(); ++x) {
        line.row(0)[x] = one.row(one.height() / 2)[x];
    }
    auto back = barcode::read(line);
    ASSERT_TRUE(back);
    EXPECT_EQ(str(back->text()), "ROW");
    // made symbols: data, corners in modules, no part
    auto made = barcode::code128("AB");
    ASSERT_TRUE(made);
    EXPECT_EQ(bytes(made->data()), "AB");
    EXPECT_EQ(made->corners()[2].x, float(made->width()));
    EXPECT_FALSE(made->part().has_value());
    EXPECT_FALSE(made->gs1());
    EXPECT_TRUE(value_of(barcode::gs1_128("(01)09501101530003")).gs1());
}

// A kind outside barcode::kind (a cast from a number) is refused once a
// call, read and read_all alike: it shifted a bit by its value, undefined
// from 64 on (review M5); the last kind reads
TEST(CodecBarcodeRead, KindOutsideTheEnumerationIsRefused) {
    const codec::image im = value_of(barcode::databar_expanded("(01)09501101530003")).to_image(3);
    EXPECT_TRUE(barcode::read(im, {.kinds = {barcode::kind::databar_expanded}}));
    for (unsigned v : {15u, 63u, 64u, 200u, 255u}) {
        EXPECT_THROW((void)barcode::read(im, {.kinds = {barcode::kind::code128, barcode::kind(v)}}), invalid_argument) << v;
        EXPECT_THROW((void)barcode::read_all(im, {.kinds = {barcode::kind(v)}}), invalid_argument) << v;
    }
}

TEST(CodecBarcodeRead, ReadAllMany) {
    std::vector<std::pair<codec_scene::Modules, codec_scene::Distortion>> symbols;
    symbols.push_back({codec_scene::of(value_of(barcode::datamatrix("DM ONE")), "DM ONE", "dm"), {.module = 5, .angle = 10, .cx = 0.2, .cy = 0.25}});
    symbols.push_back({codec_scene::of(value_of(barcode::aztec("AZTEC TWO")), "AZTEC TWO", "aztec"), {.module = 5, .angle = 40, .cx = 0.75, .cy = 0.25}});
    symbols.push_back({codec_scene::of(value_of(barcode::code128("LINE THREE")), "LINE THREE", "c128", 40), {.module = 2, .cx = 0.3, .cy = 0.75}});
    symbols.push_back({codec_scene::of(value_of(barcode::pdf417("PDF FOUR")), "PDF FOUR", "pdf"), {.module = 2, .cx = 0.75, .cy = 0.75}});
    const codec::image im = codec_scene::render(symbols, 1200, 900, {});
    vector<barcode> all = barcode::read_all(im);
    ASSERT_EQ(all.size(), 4u);
    EXPECT_EQ(str(all[0].text()), "DM ONE");
    EXPECT_EQ(str(all[1].text()), "AZTEC TWO");
    EXPECT_EQ(str(all[2].text()), "LINE THREE");
    EXPECT_EQ(str(all[3].text()), "PDF FOUR");
}
