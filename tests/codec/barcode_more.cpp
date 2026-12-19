//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the symbologies of round 2's items 6 and 7, written and read: Code
// 39 (its mod 43 check and full ASCII), Code 93 (its checks C and K),
// Codabar, GS1 DataBar Omnidirectional in its four layouts and Expanded (one
// row and stacked), the EAN-2 and EAN-5 add-ons, Micro QR. The writers are
// held to Vision, the system's reader, which reads each of these but the
// add-ons (no reader on the machine takes them: their rules' known answers
// and our own round trip hold them); the readers to the writers, in every
// turn. The specifications' worked examples where the symbology has them.
#include <tests/codec/barcode_scene.h>
#include <tests/codec/oracle.h>
#include <tests/expected_access.h>

#include <src/codec/detail/barcode_more.h>
#include <src/codec/detail/databar.h>

#include <fstream>
#include <random>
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

    // What Vision reads of each image, limited to one symbology: the texts
    std::vector<std::vector<std::string>> vision(const vector<codec::image>& images, const std::string& name, const std::string& symbology) {
        std::vector<std::vector<std::string>> found(images.size());
        const std::string& exe = barcode_oracle();
        if (exe.empty()) {
            return found;
        }
        const std::filesystem::path dir = scratch_path("sgcl_barcode_more_tests");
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
        auto out = run_text("'" + exe + "' --batch '" + (dir / (name + ".txt")).string() + "' " + symbology, convert_cap);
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
                found[size_t(index)].push_back(text);
            }
        }
        return found;
    }

    bool has(const std::vector<std::string>& texts, const std::string& want) {
        for (const auto& t : texts) {
            if (t == want) {
                return true;
            }
        }
        return false;
    }

    // Read back in four turns: the text each time
    void turns(const barcode& made, const std::string& text, const barcode::read_options& o = {}, uint32_t scale = 2) {
        const codec::image im = made.to_image(scale);
        for (int turn : {0, 90, 180, 270}) {
            auto back = barcode::read(turn ? im.rotated(turn) : im, o);
            ASSERT_TRUE(back) << text << " turned " << turn;
            EXPECT_EQ(back->type(), made.type());
            EXPECT_EQ(str(back->text()), text) << "turned " << turn;
        }
    }
}

TEST(CodecBarcodeMore, Code39) {
    // the check character: the sum of the values mod 43 ("CODE 39": 12+24+13+14+38+3+9 = 113, 113 mod 43 = 27, R)
    auto checked = barcode::code39("CODE 39", {.check = true});
    ASSERT_TRUE(checked);
    auto plain = barcode::code39("CODE 39");
    ASSERT_TRUE(plain);
    EXPECT_EQ(checked->width(), plain->width() + 16);   // one character of 15 modules and its gap
    turns(*plain, "CODE 39");
    turns(*checked, "CODE 39", {.code39 = {.check = true}});
    // read without the check option: the check character in the text
    auto as_plain = barcode::read(checked->to_image(2));
    ASSERT_TRUE(as_plain);
    EXPECT_EQ(str(as_plain->text()), "CODE 39R");
    // full ASCII
    auto full = barcode::code39("Lot 7, $5%", {.full_ascii = true});
    ASSERT_TRUE(full);
    turns(*full, "Lot 7, $5%", {.code39 = {.full_ascii = true}});
    EXPECT_EQ(str(value_of(barcode::read(full->to_image(2))).text()), "L+O+T 7/L /D5/E");
    EXPECT_EQ(error_of(barcode::code39("lower")).code(), codec::errc::invalid_argument);
    EXPECT_EQ(error_of(barcode::code39("")).code(), codec::errc::invalid_argument);
    EXPECT_EQ(error_of(barcode::code39("\xC3\xA9", {.full_ascii = true})).code(), codec::errc::invalid_argument);
    // Vision reads each variant by its own symbology
    vector<codec::image> images = {plain->to_image(2), checked->to_image(2), full->to_image(2)};
    const auto a = vision(images, "c39", "Code39");
    const auto b = vision(images, "c39c", "Code39Checksum");
    const auto c = vision(images, "c39f", "Code39FullASCII");
    if (!barcode_oracle().empty()) {
        EXPECT_TRUE(has(a[0], "CODE 39"));
        EXPECT_TRUE(has(b[1], "CODE 39"));
        EXPECT_TRUE(has(c[2], "Lot 7, $5%"));
    }
}

TEST(CodecBarcodeMore, Code93) {
    for (const std::string text : {std::string("CODE93"), std::string("Serial 0042"), std::string("\x01\x7F tab\t!@[`{"), std::string("TEST93")}) {
        auto made = barcode::code93(s(text));
        ASSERT_TRUE(made) << text;
        turns(*made, text);
        EXPECT_EQ(bytes(value_of(barcode::read(made->to_image(2))).data()), text);
    }
    // the checks of the specification's example "TEST93": C = '+', K = '6'
    std::vector<int> v;
    for (char c : std::string("TEST93")) {
        v.push_back(codec::detail::code39_value(c));
    }
    const int c = codec::detail::code93_check(v, 20);
    v.push_back(c);
    const int k = codec::detail::code93_check(v, 15);
    EXPECT_EQ(codec::detail::Code39Chars[c], '+');
    EXPECT_EQ(codec::detail::Code39Chars[k], '6');
    EXPECT_EQ(error_of(barcode::code93("\x80")).code(), codec::errc::invalid_argument);
    vector<codec::image> images = {value_of(barcode::code93("CODE93")).to_image(2), value_of(barcode::code93("Serial 0042")).to_image(2)};
    const auto found = vision(images, "c93", "Code93,Code93i");
    if (!barcode_oracle().empty()) {
        EXPECT_TRUE(has(found[0], "CODE93"));
        EXPECT_TRUE(has(found[1], "Serial 0042"));
    }
}

TEST(CodecBarcodeMore, Codabar) {
    for (const char* text : {"A40156B", "C1234-5678$:/.+D", "31117013206375"}) {
        auto made = barcode::codabar(text);
        ASSERT_TRUE(made) << text;
        const std::string full = std::string(text)[0] == '3' ? "A" + std::string(text) + "A" : text;
        const std::string inner = full.substr(1, full.size() - 2);
        EXPECT_EQ(str(made->text()), inner);
        EXPECT_EQ(bytes(made->data()), full);
        turns(*made, inner);
    }
    EXPECT_EQ(error_of(barcode::codabar("A12")).code(), codec::errc::invalid_argument);    // one letter only
    EXPECT_EQ(error_of(barcode::codabar("A1B2B")).code(), codec::errc::invalid_argument);  // a letter inside
    EXPECT_EQ(error_of(barcode::codabar("12X4")).code(), codec::errc::invalid_argument);
    vector<codec::image> images = {value_of(barcode::codabar("A40156B")).to_image(2)};
    const auto found = vision(images, "codabar", "Codabar");
    if (!barcode_oracle().empty()) {
        bool any = false;
        for (const auto& t : found[0]) {
            any |= t.find("40156") != std::string::npos;
        }
        EXPECT_TRUE(any) << "Vision did not read the Codabar";
    }
}

TEST(CodecBarcodeMore, DataBarCharacterSets) {
    // the groups' sizes add to the values the symbology uses: outside 0..2840
    // and inside 0..1596 (Omnidirectional), 0..4095 at least (Expanded); each
    // value's widths read back to it
    EXPECT_EQ(codec::detail::databar_outside().total, 2841);
    EXPECT_EQ(codec::detail::databar_inside().total, 1597);
    EXPECT_GE(codec::detail::databar_expanded_chars().total, 4096);
    for (const auto* set : {&codec::detail::databar_outside(), &codec::detail::databar_inside(), &codec::detail::databar_expanded_chars()}) {
        for (int v = 0; v < set->total; v += 7) {
            int o[4], e[4];
            ASSERT_TRUE(set->widths(v, o, e)) << v;
            EXPECT_EQ(set->value(o, e), v);
        }
    }
}

TEST(CodecBarcodeMore, DataBar) {
    const std::string gtin = "0950110153000";
    vector<codec::image> images;
    for (bool stacked : {false, true}) {
        for (bool truncated : {false, true}) {
            auto made = barcode::databar(s(gtin), {.stacked = stacked, .truncated = truncated});
            ASSERT_TRUE(made);
            EXPECT_EQ(str(made->text()), "(01)09501101530003");
            EXPECT_TRUE(made->gs1());
            EXPECT_EQ(made->width(), stacked ? 50u : 96u);
            turns(*made, "(01)09501101530003", {}, 3);
            images.push_back(made->to_image(3));
        }
    }
    EXPECT_EQ(error_of(barcode::databar("0950110153001X")).code(), codec::errc::invalid_argument);
    EXPECT_EQ(error_of(barcode::databar("09501101530004")).code(), codec::errc::invalid_argument);   // a wrong check digit
    EXPECT_TRUE(barcode::databar("(01)09501101530003"));
    const auto found = vision(images, "databar", "GS1DataBar");
    if (!barcode_oracle().empty()) {
        // the one-row layout must read; the others are reported (Vision may not take them)
        bool any = false;
        for (const auto& t : found[0]) {
            any |= t.find("09501101530003") != std::string::npos;
        }
        EXPECT_TRUE(any) << "Vision did not read DataBar Omnidirectional";
        for (size_t i = 1; i < images.size(); ++i) {
            bool read = false;
            for (const auto& t : found[i]) {
                read |= t.find("09501101530003") != std::string::npos;
            }
            std::printf("DataBar layout %zu: Vision %s\n", i, read ? "reads it" : "does not read it (held by our round trip alone)");
        }
    }
}

TEST(CodecBarcodeMore, DataBarExpanded) {
    const char* texts[] = {"(01)98898765432106(3202)012345(15)991231", "(01)90012345678908(3103)001750", "(10)ABC123(21)xyz/42",
                           "(01)00012345678905", "(01)98898765432106(3922)0399", "(01)98898765432106(3932)9781234"};
    vector<codec::image> images;
    for (const char* text : texts) {
        auto made = barcode::databar_expanded(text);
        ASSERT_TRUE(made) << text;
        EXPECT_TRUE(made->gs1());
        turns(*made, text, {}, 2);
        images.push_back(made->to_image(2));
        auto stacked = barcode::databar_expanded(text, {.segments = 4});
        ASSERT_TRUE(stacked);
        auto back = barcode::read(stacked->to_image(2));
        ASSERT_TRUE(back) << "stacked " << text;
        EXPECT_EQ(str(back->text()), text);
    }
    EXPECT_EQ(error_of(barcode::databar_expanded("(01)123")).code(), codec::errc::invalid_argument);
    EXPECT_EQ(error_of(barcode::databar_expanded(s("(91)" + std::string(80, 'A')))).code(), codec::errc::too_large);   // past its 22 characters (91 holds 90)
    EXPECT_EQ(error_of(barcode::databar_expanded("(10)A", {.segments = 3})).code(), codec::errc::invalid_argument);
    const auto found = vision(images, "databar_exp", "GS1DataBarExpanded");
    if (!barcode_oracle().empty()) {
        for (size_t i = 0; i < images.size(); ++i) {
            // the element strings' characters alone: Vision may give the GS
            // between them, or the parentheses
            auto plain = [](const std::string& x) {
                std::string out;
                for (char c : x) {
                    if (c != '(' && c != ')' && c != '\x1D') {
                        out += c;
                    }
                }
                return out;
            };
            bool any = false;
            for (const auto& t : found[i]) {
                any |= plain(t).find(plain(texts[i])) != std::string::npos;
            }
            EXPECT_TRUE(any) << "Vision, DataBar Expanded " << texts[i];
        }
    }
}

// A finder's five widths among a character's elements and the next pair's:
// the fuzzer's symbol (barcode_roundtrip, seed
// regression-databar-expanded-false-finder) holds one across its fifth
// pair's right character and its sixth's left, and the reader missed it at
// 2 to 4 pixels a module in every turn but one (2 pixels, 270 degrees).
// Then 200 symbols of 1 to 20 of the letters it was made of, drawn at 2
// pixels a module: each read to its text, the text Vision gives. Drawn
// with a light border of 4 modules: with DataBar's own of 1 (quiet_zone())
// Vision misses some of the shortest (two pairs), which libzint 2.16 makes
// module for module the same and Vision reads with the wider border. On the
// old code the reader missed 7 of the 203 (checked: the figure is the line
// this test prints)
TEST(CodecBarcodeMore, DataBarExpandedFalseFinderInACharacter) {
    const std::string fuzzed = "(10)F6DDaDACDDEFab0A";
    const barcode made = value_of(barcode::databar_expanded(s(fuzzed)));
    vector<codec::image> images;
    std::vector<std::string> texts;
    for (uint32_t scale : {2u, 3u, 4u}) {
        turns(made, fuzzed, {}, scale);
        images.push_back(made.to_image(scale, 4));
        texts.push_back(fuzzed);
    }
    std::mt19937 rng(7);
    for (int k = 0; k < 200; ++k) {
        std::string t = "(10)";
        const int n = 1 + int(rng() % 20);
        for (int i = 0; i < n; ++i) {
            t += "0123456789ABCDEFabc"[rng() % 19];
        }
        texts.push_back(t);
        images.push_back(value_of(barcode::databar_expanded(s(t))).to_image(2, 4));
    }
    const auto found = vision(images, "databar_exp_finder", "GS1DataBarExpanded");
    int missed = 0, by_vision = 0;
    for (size_t i = 0; i < images.size(); ++i) {
        const std::string bare = "10" + texts[i].substr(4);   // what a scanner sends: the AI's digits, then the data
        if (!barcode_oracle().empty()) {
            by_vision += has(found[i], bare);
            EXPECT_TRUE(has(found[i], bare)) << "Vision, " << texts[i];
        }
        auto back = barcode::read(images[i]);
        const bool read = back && str(back->text()) == texts[i];
        missed += !read;
        EXPECT_TRUE(read) << texts[i];
    }
    std::printf("DataBar Expanded, false finders: %d of %zu missed, %d read by Vision\n", missed, images.size(), by_vision);
}

TEST(CodecBarcodeMore, AddOns) {
    // EAN-5 of 51995 (a book's price, $19.95): checksum 3·(5+9+5) + 9·(1+9) = 147, 7: parities LGLGL
    // (ISO/IEC 15420's table of the add-on's parities: 7 is LGLGL, 6 LLLGG)
    EXPECT_EQ(codec::detail::ean5_checksum("51995"), 7);
    EXPECT_EQ(codec::detail::ean_add_on_parity("51995"), "LGLGL");
    EXPECT_EQ(codec::detail::ean_add_on_parity("12"), "LL");   // 12 mod 4 = 0
    EXPECT_EQ(codec::detail::ean_add_on_parity("07"), "GG");   // 7 mod 4 = 3
    for (const auto& [main, add] : std::vector<std::pair<std::string, std::string>>{{"9781234567897", "51995"}, {"590123412345", "07"}}) {
        auto made = barcode::ean13(s(main), s(add));
        ASSERT_TRUE(made);
        EXPECT_EQ(str(made->add_on()), add);
        const codec::image im = made->to_image(2);
        for (int turn : {0, 90, 180, 270}) {
            auto back = barcode::read(turn ? im.rotated(turn) : im);
            ASSERT_TRUE(back) << main << " turned " << turn;
            EXPECT_EQ(str(back->add_on()), add);
            EXPECT_EQ(back->type(), barcode::kind::ean13);
        }
    }
    auto upca = barcode::upca("03600029145", "12");
    ASSERT_TRUE(upca);
    EXPECT_EQ(str(value_of(barcode::read(upca->to_image(2))).add_on()), "12");
    auto upce = barcode::upce("0425261", "12345");
    ASSERT_TRUE(upce);
    EXPECT_EQ(str(value_of(barcode::read(upce->to_image(2))).add_on()), "12345");
    EXPECT_EQ(error_of(barcode::ean13("590123412345", "123")).code(), codec::errc::invalid_argument);
    EXPECT_EQ(error_of(barcode::ean13("590123412345", "1a")).code(), codec::errc::invalid_argument);
    EXPECT_TRUE(str(value_of(barcode::ean13("590123412345")).add_on()).empty());
}

TEST(CodecBarcodeMore, MicroQrVision) {
    vector<codec::image> images;
    std::vector<std::string> texts;
    for (const auto& [text, level] : std::vector<std::pair<std::string, codec::qr::level>>{
             {"12345", codec::qr::level::detection}, {"A1-77", codec::qr::level::low}, {"A1-77", codec::qr::level::medium},
             {"hello", codec::qr::level::low},       {"MICRO QR 4", codec::qr::level::medium}, {"0123456789", codec::qr::level::quartile}}) {
        auto made = codec::qr::encode(s(text), {.level = level, .boost_level = false, .micro = true});
        ASSERT_TRUE(made) << text;
        images.push_back(made->to_image(6));
        texts.push_back(text);
    }
    const auto found = vision(images, "microqr", "MicroQR");
    if (barcode_oracle().empty()) {
        GTEST_SKIP() << "no Vision";
    }
    for (size_t i = 0; i < images.size(); ++i) {
        EXPECT_TRUE(has(found[i], texts[i])) << "Vision, Micro QR " << texts[i];
    }
}
