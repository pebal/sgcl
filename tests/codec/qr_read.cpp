//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: reading QR codes (qr::read, read_all). Every version at every level
// read back from the writer's image — the version, level, mask and modules
// the writer wrote — in the four turns and mirrored; every mode, ECI and
// FNC1 and structured append through symbols built here from their bit
// streams; Micro QR at every version and level; damage within the correction
// and past it (never a wrong text); the distortions a camera gives at the
// strengths where a reading is required; CoreImage's own symbols; Vision and
// CIDetector reading the same images to the same text; every pixel format,
// transparency, the bounds of an image.
#include <tests/codec/barcode_scene.h>
#include <tests/codec/oracle.h>
#include <tests/expected_access.h>

#include <src/codec/detail/qr_decoder.h>
#include <src/codec/detail/qr_micro.h>

#include <algorithm>
#include <cstdlib>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace sgcl;
using namespace codec_test;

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

    // A text that needs about `fill` of a version's capacity at a level, in byte mode
    std::string text_for(int v, codec::qr::level l, double fill = 0.9) {
        const int cap = codec::detail::qr_data_codewords(v, l);
        const int n = std::max(1, int((cap - 3) * fill));
        std::string s;
        for (int i = 0; i < n; ++i) {
            s += char('a' + i % 26);
        }
        return s;
    }

    // An image of a QrSymbol (a symbol built here, not by encode): scale
    // pixels a module, a border of 4 modules
    codec::image image_of(const codec::detail::QrSymbol& s, uint32_t scale = 4, uint32_t border = 4) {
        const uint32_t side = (uint32_t(s.size) + 2 * border) * scale;
        codec::image out(side, side, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < side; ++y) {
            auto row = out.row(y);
            for (uint32_t x = 0; x < side; ++x) {
                const int mx = int(x / scale) - int(border), my = int(y / scale) - int(border);
                const bool d = mx >= 0 && my >= 0 && mx < s.size && my < s.size && s.at(mx, my);
                row[x] = byte(d ? 0 : 255);
            }
        }
        return out;
    }

    // A bit stream into a version's data codewords at a level, padded as the writer pads
    struct Bits {
        std::vector<bool> b;
        void put(uint32_t v, int n) {
            for (int i = n - 1; i >= 0; --i) {
                b.push_back((v >> i) & 1);
            }
        }
        std::vector<uint8_t> codewords(int v, codec::qr::level l) {
            const size_t cap = size_t(codec::detail::qr_data_codewords(v, l)) * 8;
            std::vector<bool> s = b;
            for (int i = 0; i < 4 && s.size() < cap; ++i) {
                s.push_back(false);
            }
            while (s.size() % 8) {
                s.push_back(false);
            }
            for (uint32_t pad = 0xEC; s.size() < cap; pad ^= 0xEC ^ 0x11) {
                for (int i = 7; i >= 0; --i) {
                    s.push_back((pad >> i) & 1);
                }
            }
            std::vector<uint8_t> out(cap / 8);
            for (size_t i = 0; i < cap; ++i) {
                out[i / 8] = uint8_t(out[i / 8] | (s[i] ? 0x80 >> (i % 8) : 0));
            }
            return out;
        }
    };

    codec::detail::QrSymbol built(Bits& bits, int v = 2, codec::qr::level l = codec::qr::level::medium) {
        codec::detail::QrSymbol s;
        s.build(bits.codewords(v, l), v, l, -1);
        return s;
    }

    void put_bytes(Bits& b, const std::string& s, int count_bits = 8) {
        b.put(4, 4);
        b.put(uint32_t(s.size()), count_bits);
        for (unsigned char c : s) {
            b.put(c, 8);
        }
    }
}

TEST(CodecQrRead, EveryVersionAndLevel) {
    for (int v = 1; v <= 40; ++v) {
        for (auto l : {codec::qr::level::low, codec::qr::level::medium, codec::qr::level::quartile, codec::qr::level::high}) {
            const std::string text = text_for(v, l);
            auto made = codec::qr::encode(string(text.data(), text.size()), {.level = l, .min_version = v, .max_version = v, .boost_level = false});
            ASSERT_TRUE(made) << v;
            const uint32_t scale = v <= 10 ? 4 : 3;
            auto back = codec::qr::read(made->to_image(scale));
            ASSERT_TRUE(back) << "version " << v << " level " << int(l) << ": " << str(back.error().message());
            EXPECT_EQ(str(back->text()), text);
            EXPECT_EQ(back->version(), v);
            EXPECT_EQ(back->correction(), l);
            EXPECT_EQ(back->mask(), made->mask());
            EXPECT_FALSE(back->micro());
            bool same = true;
            for (uint32_t y = 0; y < made->size() && same; ++y) {
                for (uint32_t x = 0; x < made->size(); ++x) {
                    same &= made->dark(x, y) == back->dark(x, y);
                }
            }
            EXPECT_TRUE(same) << "version " << v << ": the modules rebuilt differ";
        }
    }
}

TEST(CodecQrRead, TurnsAndMirror) {
    for (int v : {1, 2, 6, 7, 14, 25, 40}) {
        const std::string text = text_for(v, codec::qr::level::medium, 0.5);
        auto made = codec::qr::encode(string(text.data(), text.size()), {.min_version = v, .max_version = v});
        ASSERT_TRUE(made);
        codec::image im = made->to_image(3);
        for (int turn : {90, 180, 270}) {
            auto back = codec::qr::read(im.rotated(turn));
            ASSERT_TRUE(back) << "version " << v << " turned " << turn;
            EXPECT_EQ(str(back->text()), text);
        }
        for (auto f : {codec::flip::horizontal, codec::flip::vertical}) {
            auto back = codec::qr::read(im.flipped(f));
            ASSERT_TRUE(back) << "version " << v << " mirrored";
            EXPECT_EQ(str(back->text()), text);
        }
    }
}

TEST(CodecQrRead, Modes) {
    struct Case {
        const char* text;
        const char* data;   // the bytes as carried
    };
    const Case cases[] = {
        {"0123456789012345678901234567890123456789", "0123456789012345678901234567890123456789"},
        {"HELLO WORLD $%*+-./:", "HELLO WORLD $%*+-./:"},
        {"hello, world", "hello, world"},
        {"日本語のテキスト", nullptr},
        {"Zürich ÆØÅ €", "Zürich ÆØÅ €"},
        {"ORDER 12345678901234 ref: abc", "ORDER 12345678901234 ref: abc"},
    };
    for (const Case& c : cases) {
        auto made = codec::qr::encode(c.text);
        ASSERT_TRUE(made);
        auto back = codec::qr::read(made->to_image(4));
        ASSERT_TRUE(back) << c.text;
        EXPECT_EQ(str(back->text()), c.text);
        if (c.data) {
            EXPECT_EQ(bytes(back->data()), c.data);
        }
    }
    // Kanji mode's bytes are Shift JIS: 2 a character
    auto kanji = codec::qr::read(value_of(codec::qr::encode("漢字")).to_image(4));
    ASSERT_TRUE(kanji);
    EXPECT_EQ(bytes(kanji->data()), std::string("\x8a\xbf\x8e\x9a"));
    // bytes that are not UTF-8 and no ECI: ISO-8859-1
    vector<byte> latin = {byte(0x41), byte(0xE9), byte(0x42)};
    auto l1 = codec::qr::read(value_of(codec::qr::encode(latin)).to_image(4));
    ASSERT_TRUE(l1);
    EXPECT_EQ(str(l1->text()), "A\xC3\xA9" "B");
    EXPECT_EQ(bytes(l1->data()), "A\xE9" "B");
}

TEST(CodecQrRead, EciFnc1AndStructuredAppend) {
    // ECI 4 (ISO-8859-2): 0xB1 is ą
    {
        Bits b;
        b.put(7, 4);
        b.put(4, 8);
        put_bytes(b, "\xB1x");
        b.put(0, 4);
        auto back = codec::qr::read(image_of(built(b)));
        ASSERT_TRUE(back);
        EXPECT_EQ(str(back->text()), "\xC4\x85x");
        EXPECT_EQ(bytes(back->data()), "\xB1x");
    }
    // FNC1 first: GS1, % is GS in alphanumeric
    {
        Bits b;
        b.put(5, 4);
        b.put(1, 4);   // numeric
        b.put(16, 10);
        const char* digits = "0109501101530003";
        for (int i = 0; i < 16; i += 3) {
            const int n = std::min(3, 16 - i);
            uint32_t v = 0;
            for (int k = 0; k < n; ++k) {
                v = v * 10 + uint32_t(digits[i + k] - '0');
            }
            b.put(v, n * 3 + 1);
        }
        b.put(2, 4);   // alphanumeric "10AB%", % then GS
        const std::string an = "10AB";
        static const std::string Alnum = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
        b.put(uint32_t(an.size()), 9);
        for (size_t i = 0; i < an.size(); i += 2) {
            b.put(uint32_t(Alnum.find(an[i]) * 45 + Alnum.find(an[i + 1])), 11);
        }
        b.put(0, 4);
        auto back = codec::qr::read(image_of(built(b)));
        ASSERT_TRUE(back);
        EXPECT_TRUE(back->gs1());
        EXPECT_EQ(str(back->text()), "(01)09501101530003(10)AB");
    }
    // FNC1 second: the application indicator in front
    {
        Bits b;
        b.put(9, 4);
        b.put(37, 8);
        put_bytes(b, "data");
        b.put(0, 4);
        auto back = codec::qr::read(image_of(built(b)));
        ASSERT_TRUE(back);
        EXPECT_FALSE(back->gs1());
        EXPECT_EQ(str(back->text()), "37data");
    }
    // structured append: three symbols, joined by index
    {
        vector<codec::image> images;
        const char* parts[3] = {"first ", "second ", "third"};
        for (uint32_t i = 0; i < 3; ++i) {
            Bits b;
            b.put(3, 4);
            b.put(i, 4);
            b.put(2, 4);    // total - 1
            b.put(0x5A, 8);
            put_bytes(b, parts[i]);
            b.put(0, 4);
            images.push_back(image_of(built(b)));
        }
        std::string joined;
        for (uint32_t want = 0; want < 3; ++want) {
            for (const auto& im : images) {
                auto back = codec::qr::read(im);
                ASSERT_TRUE(back);
                auto p = back->part();
                ASSERT_TRUE(p.has_value());
                EXPECT_EQ(p->count, 3u);
                EXPECT_EQ(str(p->id), "90");
                if (p->index == want) {
                    joined += str(back->text());
                }
            }
        }
        EXPECT_EQ(joined, "first second third");
    }
    // Hanzi mode: valid, not decoded yet
    {
        Bits b;
        b.put(13, 4);
        b.put(1, 4);
        b.put(1, 8);
        b.put(0, 13);
        b.put(0, 4);
        auto back = codec::qr::read(image_of(built(b)));
        ASSERT_FALSE(back);
        EXPECT_EQ(back.error().code(), codec::errc::unsupported);
    }
}

TEST(CodecQrRead, MicroQr) {
    using L = codec::qr::level;
    struct Case {
        const char* text;
        L level;
        int version;
    };
    const Case cases[] = {{"12345", L::detection, 1}, {"A1-77", L::medium, 2}, {"HELLO", L::low, 2},
                          {"hello", L::low, 3},       {"Micro QR!", L::medium, 4}, {"0123456789", L::quartile, 4},
                          {"漢字", L::low, 3}};
    for (const Case& c : cases) {
        auto made = codec::qr::encode(c.text, {.level = c.level, .boost_level = false, .micro = true});
        ASSERT_TRUE(made) << c.text;
        EXPECT_TRUE(made->micro());
        EXPECT_EQ(made->version(), c.version) << c.text;
        EXPECT_EQ(made->size(), uint32_t(9 + 2 * c.version));
        for (int turn : {0, 90, 180, 270}) {
            auto back = codec::qr::read(made->to_image(6).rotated(turn));
            ASSERT_TRUE(back) << c.text << " turned " << turn;
            EXPECT_TRUE(back->micro());
            EXPECT_EQ(str(back->text()), c.text);
            EXPECT_EQ(back->version(), c.version);
            EXPECT_EQ(back->correction(), c.level);
            EXPECT_EQ(back->mask(), made->mask());
        }
    }
    EXPECT_EQ(error_of(codec::qr::encode(std::string(40, 'x').c_str(), {.micro = true})).code(), codec::errc::too_large);
    EXPECT_THROW(codec::qr::encode("x", {.level = L::high, .micro = true}), std::invalid_argument);
    EXPECT_THROW(codec::qr::encode("x", {.level = L::detection}), std::invalid_argument);
    EXPECT_THROW(codec::qr::encode("x", {.mask = 5, .micro = true}), std::invalid_argument);
}

TEST(CodecQrRead, Damage) {
    std::mt19937 rng(7);
    // version 5-H: 4 blocks of 22 check words (11 errors each); flip modules
    // of at most 11 codewords in all, the decoding restores them
    const std::string text = text_for(5, codec::qr::level::high, 0.8);
    auto made = codec::qr::encode(string(text.data(), text.size()), {.level = codec::qr::level::high, .min_version = 5, .max_version = 5});
    ASSERT_TRUE(made);
    codec::detail::QrSymbol s;
    s.level = codec::qr::level::high;
    s.layout(5);   // the function patterns: where the data's modules are
    const std::vector<uint32_t> positions = s.data_positions();
    for (int trial = 0; trial < 50; ++trial) {
        codec::image im = made->to_image(4);
        std::vector<size_t> words(positions.size() / 8);
        for (size_t i = 0; i < words.size(); ++i) {
            words[i] = i;
        }
        std::shuffle(words.begin(), words.end(), rng);
        for (size_t k = 0; k < 11; ++k) {
            const uint32_t p = positions[words[k] * 8 + rng() % 8];
            const uint32_t mx = p % 37 + 4, my = p / 37 + 4;
            for (uint32_t dy = 0; dy < 4; ++dy) {
                auto row = im.row(my * 4 + dy);
                for (uint32_t dx = 0; dx < 4; ++dx) {
                    row[mx * 4 + dx] = byte(255 - uint8_t(row[mx * 4 + dx]));
                }
            }
        }
        auto back = codec::qr::read(im);
        ASSERT_TRUE(back) << trial;
        EXPECT_EQ(str(back->text()), text);
    }
    // past the correction: refused, never another text
    for (int trial = 0; trial < 200; ++trial) {
        codec::image im = made->to_image(4);
        for (int k = 0; k < 120; ++k) {
            const uint32_t p = positions[rng() % positions.size()];
            const uint32_t mx = p % 37 + 4, my = p / 37 + 4;
            for (uint32_t dy = 0; dy < 4; ++dy) {
                auto row = im.row(my * 4 + dy);
                for (uint32_t dx = 0; dx < 4; ++dx) {
                    row[mx * 4 + dx] = byte(255 - uint8_t(row[mx * 4 + dx]));
                }
            }
        }
        auto back = codec::qr::read(im);
        if (back) {
            EXPECT_EQ(str(back->text()), text) << "a wrong text read from a damaged symbol";
        } else {
            EXPECT_TRUE(back.error().code() == codec::errc::checksum || back.error().code() == codec::errc::not_found);
        }
    }
}

TEST(CodecQrRead, Distortions) {
    // the envelope where a reading is required: each distortion alone at a
    // strength a phone's camera gives
    const std::string text = "https://example.com/path?query=0123456789";
    auto made = codec::qr::encode(string(text.data(), text.size()));
    ASSERT_TRUE(made);
    const codec_scene::Modules m = codec_scene::of(*made, text);
    std::vector<std::pair<const char*, codec_scene::Distortion>> cases;
    for (int a = 0; a < 360; a += 15) {
        cases.push_back({"angle", {.module = 5, .angle = double(a), .seed = uint32_t(a)}});
    }
    cases.push_back({"tilt x 40", {.module = 6, .tilt_x = 40}});
    cases.push_back({"tilt y 40", {.module = 6, .tilt_y = 40}});
    cases.push_back({"tilt both", {.module = 6, .angle = 20, .tilt_x = 25, .tilt_y = -25}});
    cases.push_back({"small", {.module = 2.2}});
    cases.push_back({"blur", {.module = 6, .blur = 0.35}});
    cases.push_back({"noise", {.module = 5, .noise = 25}});
    cases.push_back({"contrast", {.module = 5, .contrast = 0.25}});
    cases.push_back({"gradient", {.module = 5, .gradient = 4}});
    cases.push_back({"shadow", {.module = 5, .shadow = true}});
    cases.push_back({"jpeg", {.module = 4, .jpeg = 30}});
    cases.push_back({"cylinder", {.module = 5, .cylinder = 1.2}});
    cases.push_back({"inverted", {.module = 5, .invert = true}});
    cases.push_back({"mirrored", {.module = 5, .mirror = true}});
    cases.push_back({"texture", {.module = 5, .background = 2}});
    cases.push_back({"photo", {.module = 5, .background = 3}});
    for (const auto& [name, d] : cases) {
        const codec::image im = codec_scene::render(m, 640, 480, d);
        auto back = codec::qr::read(im);
        ASSERT_TRUE(back) << name << " " << d.angle << ": " << str(back.error().message());
        EXPECT_EQ(str(back->text()), text) << name;
    }
}

TEST(CodecQrRead, Corners) {
    auto made = codec::qr::encode("SGCL");
    ASSERT_TRUE(made);
    auto c = made->corners();
    EXPECT_EQ(c[2].x, 21.0f);
    EXPECT_EQ(c[2].y, 21.0f);
    auto back = codec::qr::read(made->to_image(4));
    ASSERT_TRUE(back);
    const float want[4][2] = {{16, 16}, {100, 16}, {100, 100}, {16, 100}};
    for (int i = 0; i < 4; ++i) {
        EXPECT_NEAR(back->corners()[i].x, want[i][0], 1.0);
        EXPECT_NEAR(back->corners()[i].y, want[i][1], 1.0);
    }
    // in a scene: within a module of the truth, in the symbol's own order
    const codec_scene::Distortion d{.module = 5, .angle = 130, .tilt_x = 15};
    const codec_scene::Modules m = codec_scene::of(*made, "SGCL");
    const auto truth = codec_scene::corners(m, d, 640, 480);
    auto scene = codec::qr::read(codec_scene::render(m, 640, 480, d));
    ASSERT_TRUE(scene);
    for (int i = 0; i < 4; ++i) {
        EXPECT_NEAR(scene->corners()[i].x, truth[size_t(i)].x, 5.0) << i;
        EXPECT_NEAR(scene->corners()[i].y, truth[size_t(i)].y, 5.0) << i;
    }
}

TEST(CodecQrRead, ManyInOneImage) {
    std::vector<std::pair<codec_scene::Modules, codec_scene::Distortion>> symbols;
    std::vector<std::string> texts = {"top left", "top right", "bottom left", "bottom right", "middle"};
    const double where[5][2] = {{0.2, 0.2}, {0.8, 0.2}, {0.2, 0.8}, {0.8, 0.8}, {0.5, 0.5}};
    for (size_t i = 0; i < texts.size(); ++i) {
        auto q = codec::qr::encode(string(texts[i].data(), texts[i].size()));
        ASSERT_TRUE(q);
        symbols.push_back({codec_scene::of(*q, texts[i]), {.module = 4, .angle = double(17 * i), .cx = where[i][0], .cy = where[i][1]}});
    }
    const codec::image im = codec_scene::render(symbols, 1000, 800, {});
    vector<codec::qr> all = codec::qr::read_all(im);
    ASSERT_EQ(all.size(), 5u);
    EXPECT_EQ(str(all[0].text()), "top left");
    EXPECT_EQ(str(all[1].text()), "top right");
    EXPECT_EQ(str(all[2].text()), "middle");
    EXPECT_EQ(str(all[3].text()), "bottom left");
    EXPECT_EQ(str(all[4].text()), "bottom right");
    // read: the one nearest the centre
    EXPECT_EQ(str(value_of(codec::qr::read(im)).text()), "middle");
}

// Label sheets: QR codes side by side with their quiet zones, 4 pixels a
// module, as a printer lays them out. A reading capped at the 40 strongest
// finders read 2 of 24, 0 of 35 (and read() said checksum: triples of three
// symbols' finders), 8 of 48 and 0 of 80 (review M2); each finder now pairs
// with its nearest finders, so every symbol of a sheet reads
namespace {
    codec::image sheet(const vector<codec::image>& tiles, uint32_t cols) {
        const uint32_t w = tiles[0].width(), h = tiles[0].height();
        const uint32_t rows = uint32_t((tiles.size() + cols - 1) / cols);
        codec::image out(w * cols, h * rows, codec::pixel_format::gray8);
        for (uint32_t y = 0; y < out.height(); ++y) {
            for (byte& b : out.row(y)) {
                b = byte(255);
            }
        }
        for (size_t i = 0; i < tiles.size(); ++i) {
            const uint32_t x0 = uint32_t(i % cols) * w, y0 = uint32_t(i / cols) * h;
            for (uint32_t y = 0; y < h; ++y) {
                const auto src = tiles[i].row(y);
                auto dst = out.row(y0 + y);
                for (uint32_t x = 0; x < w; ++x) {
                    dst[x0 + x] = src[x];
                }
            }
        }
        return out;
    }
}

TEST(CodecQrRead, LabelSheets) {
    for (const auto [cols, rows] : {std::pair{4u, 6u}, std::pair{5u, 7u}, std::pair{6u, 8u}, std::pair{8u, 10u}}) {
        vector<codec::image> tiles;
        std::set<std::string> texts;
        for (uint32_t i = 0; i < cols * rows; ++i) {
            const std::string text = "LABEL " + std::to_string(1000 + i);
            texts.insert(text);
            tiles.push_back(value_of(codec::qr::encode(string(text.data(), text.size()), {.min_version = 2, .max_version = 2})).to_image(4));
        }
        const codec::image im = sheet(tiles, cols);
        vector<codec::qr> all = codec::qr::read_all(im);
        std::set<std::string> got;
        for (const auto& q : all) {
            got.insert(str(q.text()));
        }
        EXPECT_EQ(all.size(), size_t(cols) * rows) << cols << " x " << rows;
        EXPECT_EQ(got, texts) << cols << " x " << rows;
        auto one = codec::qr::read(im);
        ASSERT_TRUE(one) << cols << " x " << rows << ": " << str(one.error().message());
        EXPECT_EQ(texts.count(str(one->text())), 1u);
    }
    // a sheet of 80 version 1 codes at 3, 4, 6 and 8 pixels a module (8: a
    // scan at 300 dpi): triples of three symbols' finders ran an alignment
    // search each before their timing patterns were looked at, and the
    // budget ran out at 55, 35 and 30 codes of 80 (re-review M2)
    for (const uint32_t scale : {3u, 4u, 6u, 8u}) {
        vector<codec::image> tiles;
        std::set<std::string> texts;
        for (uint32_t i = 0; i < 80; ++i) {
            const std::string text = "item-" + std::to_string(100 + i);
            texts.insert(text);
            tiles.push_back(value_of(codec::qr::encode(string(text.data(), text.size()), {.max_version = 1})).to_image(scale));
        }
        vector<codec::qr> all = codec::qr::read_all(sheet(tiles, 8));
        std::set<std::string> got;
        for (const auto& q : all) {
            got.insert(str(q.text()));
        }
        EXPECT_EQ(all.size(), 80u) << scale << " pixels a module";
        EXPECT_EQ(got, texts) << scale << " pixels a module";
    }
}

TEST(CodecQrRead, PixelFormatsAndTransparency) {
    auto made = codec::qr::encode("formats");
    ASSERT_TRUE(made);
    const codec::image gray = made->to_image(4);
    for (auto f : {codec::pixel_format::gray8, codec::pixel_format::gray_alpha8, codec::pixel_format::rgb8, codec::pixel_format::rgba8,
                   codec::pixel_format::gray16, codec::pixel_format::gray_alpha16, codec::pixel_format::rgb16, codec::pixel_format::rgba16,
                   codec::pixel_format::cmyk8, codec::pixel_format::rgb_f16, codec::pixel_format::rgba_f16, codec::pixel_format::rgb_f32,
                   codec::pixel_format::rgba_f32}) {
        auto back = codec::qr::read(gray.convert(f));
        ASSERT_TRUE(back) << int(f);
        EXPECT_EQ(str(back->text()), "formats");
    }
    // black modules on transparent pixels whose colour is black too
    codec::image rgba(gray.width(), gray.height(), codec::pixel_format::rgba8);
    for (uint32_t y = 0; y < gray.height(); ++y) {
        auto src = gray.row(y);
        auto dst = rgba.row(y);
        for (uint32_t x = 0; x < gray.width(); ++x) {
            dst[4 * x + 3] = src[x] == byte(0) ? byte(255) : byte(0);
        }
    }
    auto back = codec::qr::read(rgba);
    ASSERT_TRUE(back);
    EXPECT_EQ(str(back->text()), "formats");
}

TEST(CodecQrRead, Boundaries) {
    EXPECT_EQ(error_of(codec::qr::read(codec::image(1, 1, codec::pixel_format::gray8))).code(), codec::errc::not_found);
    codec::image white(300, 200, codec::pixel_format::gray8);
    for (uint32_t y = 0; y < 200; ++y) {
        for (byte& b : white.row(y)) {
            b = byte(255);
        }
    }
    EXPECT_EQ(error_of(codec::qr::read(white)).code(), codec::errc::not_found);
    EXPECT_EQ(error_of(codec::qr::read(codec::image(300, 200, codec::pixel_format::gray8))).code(), codec::errc::not_found);
    EXPECT_TRUE(codec::qr::read_all(white).empty());
    // a finder pattern alone (a target): nothing
    codec::image target = white.clone();
    for (int y = 0; y < 70; ++y) {
        for (int x = 0; x < 70; ++x) {
            const int d = std::max(std::abs(x / 10 - 3), std::abs(y / 10 - 3));
            target.row(uint32_t(60 + y))[uint32_t(100 + x)] = byte(d == 2 ? 255 : 0);
        }
    }
    EXPECT_FALSE(codec::qr::read(target));
    // fast reads a clean symbol as the cascade does
    auto made = codec::qr::encode("fast");
    ASSERT_TRUE(made);
    EXPECT_EQ(str(value_of(codec::qr::read(made->to_image(), {.fast = true})).text()), "fast");
    // a quiet zone cut to one module on the left
    codec::image cut = made->to_image(4, 1);
    EXPECT_EQ(str(value_of(codec::qr::read(cut)).text()), "fast");
    // made symbols: text, data, corners in modules, no GS1, no part
    EXPECT_EQ(str(made->text()), "fast");
    EXPECT_EQ(bytes(made->data()), "fast");
    EXPECT_FALSE(made->gs1());
    EXPECT_FALSE(made->part().has_value());
}

TEST(CodecQrRead, CoreImageSymbols) {
    const std::string& exe = qr_oracle();
    if (exe.empty()) {
        GTEST_SKIP() << "no CoreImage";
    }
    for (const char* text : {"CoreImage", "https://example.com/a?b=c", "0123456789", "Grüße 日本"}) {
        for (const char* level : {"L", "M", "Q", "H"}) {
            auto out = run_text("'" + exe + "' make '" + std::string(text) + "' " + level);
            ASSERT_TRUE(out);
            const size_t nl = out->find('\n');
            const int side = std::stoi(out->substr(0, nl));
            codec::image im(uint32_t(side + 8) * 4, uint32_t(side + 8) * 4, codec::pixel_format::gray8);
            for (uint32_t y = 0; y < im.height(); ++y) {
                for (byte& b : im.row(y)) {
                    b = byte(255);
                }
            }
            size_t at = nl + 1;
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    if ((*out)[at + size_t(x)] == '1') {
                        for (uint32_t dy = 0; dy < 4; ++dy) {
                            for (uint32_t dx = 0; dx < 4; ++dx) {
                                im.row(uint32_t(y + 4) * 4 + dy)[uint32_t(x + 4) * 4 + dx] = byte(0);
                            }
                        }
                    }
                }
                at += size_t(side) + 1;
            }
            auto back = codec::qr::read(im);
            ASSERT_TRUE(back) << text << " " << level;
            EXPECT_EQ(str(back->text()), text);
        }
    }
}

TEST(CodecQrRead, OraclesAgree) {
    const std::string& vision = barcode_oracle();
    const std::string& ci = qr_oracle();
    if (vision.empty() || ci.empty()) {
        GTEST_SKIP() << "no Vision or CoreImage";
    }
    const std::filesystem::path dir = scratch_path("sgcl_qr_read_oracles");
    std::filesystem::create_directories(dir);
    std::string list;
    std::vector<std::string> texts;
    std::mt19937 rng(11);
    for (int i = 0; i < 40; ++i) {
        const std::string text = "item " + std::to_string(i) + " " + std::string(size_t(rng() % 60), 'x');
        auto q = codec::qr::encode(string(text.data(), text.size()));
        ASSERT_TRUE(q);
        const codec_scene::Distortion d{.module = 4.0 + double(rng() % 3), .angle = double(rng() % 360), .tilt_x = double(rng() % 20),
                                        .noise = double(rng() % 12), .seed = uint32_t(i)};
        const codec::image im = codec_scene::render(codec_scene::of(*q, text), 640, 480, d);
        const std::string path = (dir / ("scene" + std::to_string(i) + ".png")).string();
        ASSERT_TRUE(im.save(path.c_str()));
        list += path + "\n";
        texts.push_back(text);
        auto ours = codec::qr::read(im);
        ASSERT_TRUE(ours) << i;
        EXPECT_EQ(str(ours->text()), text);
        // CIDetector reads it to the same text
        auto out = run_text("'" + ci + "' read '" + path + "'");
        if (out) {
            EXPECT_EQ(out->substr(0, out->find('\n')), text) << "CIDetector, scene " << i;
        }
    }
    std::ofstream(dir / "list.txt") << list;
    auto out = run_text("'" + vision + "' --batch '" + (dir / "list.txt").string() + "' QR", convert_cap);
    ASSERT_TRUE(out);
    // every scene Vision read, it read to our text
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
        for (size_t i = t1 + 1; i + 1 < t2; i += 2) {
            text += char(std::stoi(line.substr(i, 2), nullptr, 16));
        }
        EXPECT_EQ(text, texts[size_t(index)]) << "Vision, scene " << index;
    }
}

// The search for a finder's neighbours walks a ring of cells by its four
// sides (DESIGN 1009, the module review's D2): the steps of ring r are its
// 8r cells, so ring 2r costs twice ring r (a walk of the whole square,
// (2r + 1)^2 steps, costs four times), each cell at Chebyshev distance r
// visited once, those past the grid's edge left out, and the steps walked
// are what the search charges to its budget
TEST(CodecQrRead, TheNeighbourSearchWalksTheRingsSidesAlone) {
    const int side = 401, centre = 200;
    for (const int r : {1, 7, 20, 50}) {
        std::set<std::pair<int, int>> seen;
        const uint64_t steps = codec::detail::qr_ring(centre, centre, r, side, side, [&](int x, int y) {
            EXPECT_EQ(std::max(std::abs(x - centre), std::abs(y - centre)), r);
            EXPECT_TRUE(seen.insert({x, y}).second);
        });
        EXPECT_EQ(steps, uint64_t(8 * r));
        EXPECT_EQ(seen.size(), size_t(8 * r));
        const uint64_t twice = codec::detail::qr_ring(centre, centre, 2 * r, side, side, [](int, int) {});
        EXPECT_EQ(double(twice) / double(steps), 2.0) << r;
    }
    // at the grid's corner only the cells inside: ring 3 of (0, 0) holds 7
    std::set<std::pair<int, int>> corner;
    const uint64_t steps = codec::detail::qr_ring(0, 0, 3, 10, 10, [&](int x, int y) { EXPECT_TRUE(corner.insert({x, y}).second); });
    EXPECT_EQ(steps, 7u);
    EXPECT_EQ(corner.size(), 7u);
    // ring 0 is the cell itself
    EXPECT_EQ(codec::detail::qr_ring(4, 4, 0, 10, 10, [](int x, int y) { EXPECT_TRUE(x == 4 && y == 4); }), 1u);
}
