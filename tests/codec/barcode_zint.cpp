//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the symbologies read and written against an independent generator,
// libzint (BSD-3-Clause; SGCL_ZINT_ORACLE names a program of its API, the
// tests skip without it). The symbols whose modules the standard fixes —
// DataBar Omnidirectional, Code 93, Data Matrix of every size for the same
// codewords — are ours module for module; every one of zint's symbols — DataBar in all its layouts, EAN/UPC with
// add-ons, Micro QR, Code 39 and its full ASCII, Codabar, Data Matrix in each
// DMRE size, Aztec runes — reads with the module to its data.
#include <tests/codec/oracle.h>
#include <tests/common/temp_dir.h>
#include <tests/expected_access.h>

#include <src/codec/detail/aztec.h>        // aztec_rune (the library's, DESIGN 571)
#include <src/codec/detail/barcode_linear.h>   // the GS1 table of AIs
#include <src/codec/detail/datamatrix.h>   // the builder at a size of the test's choice

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace sgcl;
using namespace codec_test;
using codec::barcode;

namespace {
    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    struct Zint {
        int rows = 0, width = 0;
        std::vector<double> heights;
        std::vector<std::string> modules;
    };

    bool zint(int symbology, int mode, int o1, int o2, int o3, const std::string& data, Zint& out) {
        const std::string exe = zint_oracle();
        auto text = run_text("'" + exe + "' " + std::to_string(symbology) + " " + std::to_string(mode) + " " + std::to_string(o1) + " " +
                             std::to_string(o2) + " " + std::to_string(o3) + " '" + data + "'");
        if (!text) {
            return false;
        }
        std::istringstream in(*text);
        in >> out.rows >> out.width;
        for (int r = 0; r < out.rows; ++r) {
            double h;
            std::string m;
            in >> h >> m;
            out.heights.push_back(h);
            out.modules.push_back(m);
        }
        return out.rows > 0;
    }

    // zint's symbol drawn: scale pixels a module, each row its height
    // (a height of 0 or less: 10 modules), a quiet zone of 12 modules
    codec::image image_of(const Zint& z, uint32_t scale) {
        std::vector<int> heights;
        int total = 0;
        for (double h : z.heights) {
            heights.push_back(h > 0 ? int(h + 0.5) : 10);
            total += heights.back();
        }
        const uint32_t q = 12;
        codec::image im((uint32_t(z.width) + 2 * q) * scale, (uint32_t(total) + 2 * q) * scale, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < im.height(); ++y) {
            for (byte& b : im.row(y)) {
                b = byte(255);
            }
        }
        int y0 = 0;
        for (int r = 0; r < z.rows; ++r) {
            for (int dy = 0; dy < heights[size_t(r)]; ++dy) {
                for (uint32_t sy = 0; sy < scale; ++sy) {
                    auto row = im.row((q + uint32_t(y0 + dy)) * scale + sy);
                    for (int x = 0; x < z.width; ++x) {
                        if (z.modules[size_t(r)][size_t(x)] == '1') {
                            for (uint32_t sx = 0; sx < scale; ++sx) {
                                row[(q + uint32_t(x)) * scale + sx] = byte(0);
                            }
                        }
                    }
                }
            }
            y0 += heights[size_t(r)];
        }
        return im;
    }

    std::string row_of(const barcode& b) {
        std::string s;
        for (uint32_t x = 0; x < b.width(); ++x) {
            s += b.dark(x, 0) ? '1' : '0';
        }
        return s;
    }

    constexpr int Code39 = 8, ExCode39 = 9, Codabar = 18, Code93 = 25, DbarOmn = 29, DbarExp = 31, Ean13 = 15, Upca = 34, Upce = 37,
                  DataMatrix = 71, DbarStk = 79, DbarOmnStk = 80, DbarExpStk = 81, MicroQr = 97, AzRune = 128, Pdf417 = 55, Qr = 58,
                  Aztec = 92;
    constexpr int DataMode = 0, Gs1Mode = 2;
}

TEST(CodecBarcodeZint, SameModules) {
    if (zint_oracle().empty()) {
        GTEST_SKIP() << "no libzint oracle (SGCL_ZINT_ORACLE)";
    }
    struct Case {
        int symbology;
        int mode;
        const char* zdata;
        barcode ours;
    };
    vector<Case> cases = {
        {DbarOmn, DataMode, "0950110153000", value_of(barcode::databar("0950110153000"))},
        {DbarOmn, DataMode, "0012345678905", value_of(barcode::databar("0012345678905"))},
        {Code93, DataMode, "TEST93", value_of(barcode::code93("TEST93"))},
    };
    for (const auto& c : cases) {
        Zint z;
        ASSERT_TRUE(zint(c.symbology, c.mode, 0, 0, 0, c.zdata, z)) << c.zdata;
        EXPECT_EQ(row_of(c.ours), z.modules[0]) << c.symbology << " " << c.zdata;
    }
}

// Data Matrix of every size, square, rectangular and DMRE (zint's sizes 1 to
// 48): digits, which both builders put in ASCII pairs, filling the symbol
// but for its pad, are zint's symbol module for module. This holds the
// codeword placement of every size against an independent builder; at
// 144 x 144 (size 24) the check words continue the data's turn of the ten
// blocks, which a check word i of block b at data + b + 10 i would not
TEST(CodecBarcodeZint, DataMatrixEverySizeSameModules) {
    if (zint_oracle().empty()) {
        GTEST_SKIP() << "no libzint oracle (SGCL_ZINT_ORACLE)";
    }
    for (int size = 1; size <= 48; ++size) {
        // the size's codewords from zint's symbol of one digit pair, then the text
        Zint probe;
        ASSERT_TRUE(zint(DataMatrix, DataMode, 0, size, size > 30 ? 101 : 0, "00", probe)) << size;
        const codec::detail::DataMatrixSize* z = codec::detail::datamatrix_size(unsigned(probe.rows), unsigned(probe.width));
        ASSERT_NE(z, nullptr) << size << ": " << probe.rows << "x" << probe.width;
        for (const unsigned step : {7u, 3u, 1u}) {
            std::string text;
            for (unsigned i = 0; i + 1 < z->data; ++i) {
                text += char('0' + (i * step) % 10);
                text += char('0' + (i * (step + 2) + i / 7) % 10);
            }
            Zint theirs;
            ASSERT_TRUE(zint(DataMatrix, DataMode, 0, size, size > 30 ? 101 : 0, text, theirs)) << size;
            const auto ours = codec::detail::datamatrix_symbol(
                codec::detail::datamatrix_codewords(codec::detail::datamatrix_ascii(text), *z), *z);
            ASSERT_EQ(int(ours.width), theirs.width) << size;
            ASSERT_EQ(int(ours.height), theirs.rows) << size;
            size_t differ = 0;
            for (uint32_t y = 0; y < ours.height; ++y) {
                for (uint32_t x = 0; x < ours.width; ++x) {
                    differ += (ours.modules[size_t(y) * ours.width + x] != 0) != (theirs.modules[y][x] == '1');
                }
            }
            EXPECT_EQ(differ, 0u) << "size " << size << ": " << z->rows << "x" << z->cols << ", step " << step;
        }
    }
}

TEST(CodecBarcodeZint, ReadsZintSymbols) {
    if (zint_oracle().empty()) {
        GTEST_SKIP() << "no libzint oracle (SGCL_ZINT_ORACLE)";
    }
    struct Case {
        int symbology, mode, o1, o2, o3;
        std::string data;
        std::string want;          // our text
        barcode::read_options o;
        bool qr = false;
    };
    vector<Case> cases = {
        {DbarOmn, DataMode, 0, 0, 0, "0950110153000", "(01)09501101530003", {}},
        {DbarStk, DataMode, 0, 0, 0, "0950110153000", "(01)09501101530003", {}},
        {DbarOmnStk, DataMode, 0, 0, 0, "0950110153000", "(01)09501101530003", {}},
        {DbarExp, Gs1Mode, 0, 0, 0, "[01]98898765432106[3202]012345[15]991231", "(01)98898765432106(3202)012345(15)991231", {}},
        {DbarExp, Gs1Mode, 0, 0, 0, "[01]90012345678908[3103]001750", "(01)90012345678908(3103)001750", {}},
        {DbarExp, Gs1Mode, 0, 0, 0, "[10]ABC123[21]xyz", "(10)ABC123(21)xyz", {}},
        {DbarExpStk, Gs1Mode, 0, 2, 0, "[01]98898765432106[3202]012345[15]991231", "(01)98898765432106(3202)012345(15)991231", {}},
        {Ean13, DataMode, 0, 0, 0, "978123456789+51995", "9781234567897", {}},
        {Upca, DataMode, 0, 0, 0, "03600029145+12", "036000291452", {}},
        {Upce, DataMode, 0, 0, 0, "0425261+12345", "04252614", {}},
        {Code39, DataMode, 0, 0, 0, "CODE 39", "CODE 39", {}},
        {Code39, DataMode, 0, 1, 0, "CODE 39", "CODE 39", {.code39 = {.check = true}}},
        {ExCode39, DataMode, 0, 0, 0, "Lot 7, $5%", "Lot 7, $5%", {.code39 = {.full_ascii = true}}},
        {Code93, DataMode, 0, 0, 0, "Serial 0042", "Serial 0042", {}},
        {Codabar, DataMode, 0, 0, 0, "A40156B", "40156", {}},
        {MicroQr, DataMode, 0, 0, 0, "A1-77", "A1-77", {}, true},
        {MicroQr, DataMode, 1, 4, 0, "MICRO QR 4", "MICRO QR 4", {}, true},
        {MicroQr, DataMode, 0, 1, 0, "12345", "12345", {}, true},
    };
    // Data Matrix 144 × 144 (zint's size 24): the one size whose 1558 data
    // codewords are not a multiple of its 10 blocks, where the check words'
    // interleaving continues the data's turn (blocks 8 and 9 first)
    {
        std::string text;
        for (int i = 0; i < 1500; ++i) {
            text += char('A' + i % 26);
        }
        cases.push_back({DataMatrix, DataMode, 0, 24, 0, text, text, {}});
    }
    // Data Matrix in each DMRE size (zint's sizes 31 to 48), the text filling some of it
    for (int size = 31; size <= 48; ++size) {
        cases.push_back({DataMatrix, DataMode, 0, size, 101, "DMRE " + std::to_string(size), "DMRE " + std::to_string(size), {}});
    }
    for (const auto& c : cases) {
        Zint z;
        ASSERT_TRUE(zint(c.symbology, c.mode, c.o1, c.o2, c.o3, c.data, z)) << c.data;
        const codec::image im = image_of(z, 3);
        if (c.qr) {
            auto back = codec::qr::read(im);
            EXPECT_TRUE(back) << c.data;
            if (!back) {
                continue;
            }
            EXPECT_TRUE(back->micro());
            EXPECT_EQ(str(back->text()), c.want);
            continue;
        }
        auto back = barcode::read(im, c.o);
        EXPECT_TRUE(back) << c.symbology << " " << c.data;
        if (!back) {
            continue;
        }
        EXPECT_EQ(str(back->text()), c.want) << c.symbology << " " << c.data;
        if (c.symbology == Ean13 || c.symbology == Upca || c.symbology == Upce) {
            EXPECT_EQ(str(back->add_on()), c.data.substr(c.data.find('+') + 1));
        }
        if (c.symbology == DataMatrix && c.o2 >= 31) {
            EXPECT_NE(back->width(), back->height()) << "a DMRE size is rectangular";
        }
    }
    // Aztec runes
    for (int v : {0, 1, 127, 255}) {
        Zint z;
        ASSERT_TRUE(zint(AzRune, DataMode, 0, 0, 0, std::to_string(v), z));
        auto back = barcode::read(image_of(z, 4), {.kinds = {barcode::kind::aztec}});
        ASSERT_TRUE(back) << "rune " << v;
        EXPECT_EQ(str(back->text()), std::to_string(v));
        // and our rune is zint's, module for module
        const auto ours = codec::detail::aztec_rune(unsigned(v));
        std::string ours_rows, zint_rows;
        for (uint32_t y = 0; y < ours.height; ++y) {
            for (uint32_t x = 0; x < ours.width; ++x) {
                ours_rows += ours.modules[size_t(y) * ours.width + x] ? '1' : '0';
            }
        }
        for (const auto& r : z.modules) {
            zint_rows += r;
        }
        EXPECT_EQ(ours_rows, zint_rows) << "rune " << v;
    }
    // Micro QR: ours read by zint's reader is not possible (zint makes, it does not read); our symbols of the
    // same data and level are the same version as zint's
    Zint z;
    ASSERT_TRUE(zint(MicroQr, DataMode, 0, 0, 0, "A1-77", z));
    auto ours = codec::qr::encode("A1-77", {.micro = true});
    ASSERT_TRUE(ours);
    EXPECT_EQ(int(ours->size()), z.width);
}

// zint's 2D symbols read by ours: Aztec of every size (compact 1-4 layers,
// full 1-32), QR of every version at each level, PDF417 of 1 to 30 columns
// at the security levels 0 to 8 (zint's own choices of mode and layout)
TEST(CodecBarcodeZint, ReadsZint2D) {
    if (zint_oracle().empty()) {
        GTEST_SKIP() << "no libzint oracle (SGCL_ZINT_ORACLE)";
    }
    for (int size = 1; size <= 36; ++size) {
        const std::string text = "AZ" + std::to_string(size);
        Zint z;
        ASSERT_TRUE(zint(Aztec, DataMode, 0, size, 0, text, z)) << size;
        auto back = barcode::read(image_of(z, 3), {.kinds = {barcode::kind::aztec}});
        EXPECT_TRUE(back) << "Aztec size " << size;
        if (back) {
            EXPECT_EQ(str(back->text()), text);
        }
    }
    for (int version = 1; version <= 40; ++version) {
        for (int level = 1; level <= 4; ++level) {
            const std::string text = "QR " + std::to_string(version) + "-" + std::to_string(level);
            Zint z;
            ASSERT_TRUE(zint(Qr, DataMode, level, version, 0, text, z)) << version << " " << level;
            auto back = codec::qr::read(image_of(z, 3));
            EXPECT_TRUE(back) << "QR version " << version << " level " << level;
            if (back) {
                EXPECT_EQ(str(back->text()), text);
            }
        }
    }
    for (int columns = 1; columns <= 30; ++columns) {
        for (int security : {0, 2, 5, 8}) {
            if (columns < 4 && security == 8) {
                continue;   // 512 check words do not fit 90 rows of so few columns
            }
            const std::string text = "PDF417 " + std::to_string(columns) + "/" + std::to_string(security);
            Zint z;
            ASSERT_TRUE(zint(Pdf417, DataMode, security, columns, 0, text, z)) << columns << " " << security;
            auto back = barcode::read(image_of(z, 2), {.kinds = {barcode::kind::pdf417}});
            EXPECT_TRUE(back) << "PDF417 columns " << columns << " security " << security;
            if (back) {
                EXPECT_EQ(str(back->text()), text);
            }
        }
    }
}

// GS1 element strings against libzint's own check of them (zint 2.16, its
// GS1 mode with parentheses, input mode 18; DESIGN 1009): libzint is another
// implementation of the GS1 General Specifications' AIs, its edition its own.
// Every AI of two to four digits is one libzint knows exactly when the
// table knows it (a decimal point's digit past its data's included: 3106 is
// no AI of 310n's N6); and for every row of the table, data at its format's
// longest is made by both and one character more refused by both (a
// refusal of libzint: a return code of 5 or more). Named differences:
//   - an AI of three or four digits written with a leading zero, "(0235)",
//     libzint reads as the AI without it, "(235)" (the table: the digits as
//     written, none of which starts so);
//   - libzint's warnings (a code below 5) are content it lints beyond the
//     format (a date's month, a key's check digit, a country code): made, as
//     the module makes them; its warning of a character outside a set is a
//     refusal here, the format's (the cases below hold no such character);
//   - libzint refuses the pad character '=' in AI 8030's data, which set 64
//     (Table 7-22) holds and the table takes anywhere in a set-64 part (the
//     rows below are filled with letters, so neither side meets it).
// The queries go to one process of the oracle (its batch mode), each answered
// within the test's run; none is dropped.
TEST(CodecBarcodeZint, Gs1ElementStringsAsLibzintChecksThem) {
    const std::string exe = zint_oracle();
    if (exe.empty()) {
        GTEST_SKIP() << "no libzint oracle (SGCL_ZINT_ORACLE)";
    }
    constexpr int Gs1Parens = 18;   // GS1_MODE | GS1PARENS_MODE
    sgcl_test::TempDir dir("gs1");
    std::vector<std::string> queries;
    // every AI of two to four digits, with a datum of one digit
    for (int digits = 2; digits <= 4; ++digits) {
        int count = 1;
        for (int k = 0; k < digits; ++k) {
            count *= 10;
        }
        for (int v = 0; v < count; ++v) {
            std::string ai = std::to_string(v);
            ai.insert(0, size_t(digits) - ai.size(), '0');
            queries.push_back("(" + ai + ")1");
        }
    }
    const size_t ais = queries.size();
    // each row at its longest and one past it (00, 01 and 02 with their
    // check digit, which the module checks)
    auto fill = [](char set) { return set == 'N' ? '1' : set == '-' ? '-' : 'A'; };
    for (const auto& r : codec::detail::Gs1Ais) {
        std::string ai = r.ai;
        if (ai.size() == 4 && (ai[3] == 'n' || ai[3] == 's')) {
            ai[3] = '0';
        }
        std::string data;
        for (uint8_t k = 0; k < r.parts; ++k) {
            data.append(r.part[k].max, fill(r.part[k].set));
        }
        if (ai == "00" || ai == "01" || ai == "02") {
            data.back() = char('0' + codec::detail::gtin_check(data.substr(0, data.size() - 1)));
        }
        const char more = r.part[r.parts - 1].set == '-' ? '1' : fill(r.part[r.parts - 1].set);
        queries.push_back("(" + ai + ")" + data);
        queries.push_back("(" + ai + ")" + data + more);
    }
    const std::string in = (dir.path() / "queries.txt").string();
    {
        std::ofstream f(in);
        for (const std::string& q : queries) {
            f << q << "\n";
        }
    }
    auto text = run_text("'" + exe + "' - " + std::to_string(DataMatrix) + " " + std::to_string(Gs1Parens) + " < '" + in + "'");
    ASSERT_TRUE(text);
    std::istringstream answers(*text);
    std::vector<std::string> lines;
    for (std::string line; std::getline(answers, line);) {
        lines.push_back(line);
    }
    ASSERT_EQ(lines.size(), queries.size());   // every query answered
    auto refused = [](const std::string& line) { return std::atoi(line.c_str()) >= 5; };
    size_t known = 0, leading_zero = 0;
    for (size_t i = 0; i < ais; ++i) {
        const std::string& q = queries[i];
        const std::string ai = q.substr(1, q.find(')') - 1);
        const codec::detail::Gs1Ai* r = codec::detail::gs1_ai(ai);
        const bool ours = r && !(r->ai[3] == 'n' && size_t(ai[3] - '0') + 1 > r->part[r->parts - 1].max);
        const bool theirs = lines[i].find("Error 260") == std::string::npos;
        if (ai.size() > 2 && ai[0] == '0') {
            EXPECT_FALSE(ours) << ai;   // read as written: no AI of the table starts so
            leading_zero += theirs;
            continue;
        }
        EXPECT_EQ(ours, theirs) << ai << ": " << lines[i];
        known += ours;
    }
    for (size_t i = ais; i < queries.size(); i += 2) {
        SCOPED_TRACE(queries[i]);
        EXPECT_FALSE(refused(lines[i])) << lines[i];
        EXPECT_TRUE(barcode::gs1_datamatrix(queries[i]));
        EXPECT_TRUE(refused(lines[i + 1])) << lines[i + 1];
        auto past = barcode::gs1_datamatrix(queries[i + 1]);
        ASSERT_FALSE(past);
        EXPECT_EQ(past.error().code(), codec::errc::invalid_argument);
    }
    std::printf("GS1 AIs known to both: %zu; written with a leading zero, libzint's alone: %zu; rows at their longest and past: %zu\n", known,
                leading_zero, (queries.size() - ais) / 2);
}
