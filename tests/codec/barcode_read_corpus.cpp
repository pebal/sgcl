//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// codec: the distortion corpus against Vision. Scenes of each symbology
// under each class of distortion at three strengths (seeded, the same every
// run), read by the module and by Vision (the system's reader); per class
// and symbology the module must read no fewer than on 2026-10-18 (the floors
// below) and never a wrong text. The table of both rates is printed.
#include <tests/codec/barcode_scene.h>
#include <tests/codec/oracle.h>
#include <tests/expected_access.h>

#include <cstdio>
#include <fstream>
#include <functional>
#include <map>
#include <string>
#include <vector>

using namespace sgcl;
using namespace codec_test;
using codec::barcode;

namespace {
    std::string str(const string& s) {
        return std::string(s.data(), s.size());
    }

    string s(const std::string& x) {
        return string(x.data(), x.size());
    }

    struct Symbology {
        const char* name;
        const char* vision;   // Vision's symbology name
        std::function<codec_scene::Modules(int)> make;
        bool qr;
    };

    struct Class {
        const char* name;
        std::function<codec_scene::Distortion(int strength, int seed)> make;
    };

    std::string data_of(int i) {
        return "SGCL-" + std::to_string(1000 + i * 37);
    }
}

// The reads of each class/symbology on 2026-10-18 (670 of 840 in 70 rows;
// Vision 789), printed by this test. The owner merged the readers below
// Vision's rate: the test holds no misread and no fewer reads than these,
// and prints the gap to Vision; a reader-robustness package raises them
// until every row reaches Vision (blur, rotation and tilt, cylinder, clutter,
// damage), and with them these floors
const std::map<std::string, int> ReadsOf20261018 = {
        {"blur/aztec", 4},
        {"blur/code128", 0},
        {"blur/datamatrix", 4},
        {"blur/ean13", 8},
        {"blur/pdf417", 5},
        {"blur/qr", 8},
        {"clutter/aztec", 12},
        {"clutter/code128", 9},
        {"clutter/datamatrix", 8},
        {"clutter/ean13", 12},
        {"clutter/pdf417", 0},
        {"clutter/qr", 12},
        {"contrast/aztec", 12},
        {"contrast/code128", 12},
        {"contrast/datamatrix", 12},
        {"contrast/ean13", 12},
        {"contrast/pdf417", 12},
        {"contrast/qr", 12},
        {"cylinder/aztec", 12},
        {"cylinder/code128", 0},
        {"cylinder/datamatrix", 12},
        {"cylinder/ean13", 12},
        {"cylinder/pdf417", 12},
        {"cylinder/qr", 12},
        {"damage/aztec", 3},
        {"damage/datamatrix", 9},
        {"damage/pdf417", 3},
        {"damage/qr", 7},
        {"inverted/aztec", 12},
        {"inverted/code128", 7},
        {"inverted/datamatrix", 11},
        {"inverted/ean13", 12},
        {"inverted/pdf417", 2},
        {"inverted/qr", 12},
        {"jpeg/aztec", 12},
        {"jpeg/code128", 12},
        {"jpeg/datamatrix", 12},
        {"jpeg/ean13", 12},
        {"jpeg/pdf417", 12},
        {"jpeg/qr", 12},
        {"light/aztec", 12},
        {"light/code128", 12},
        {"light/datamatrix", 6},
        {"light/ean13", 12},
        {"light/pdf417", 12},
        {"light/qr", 12},
        {"noise/aztec", 12},
        {"noise/code128", 12},
        {"noise/datamatrix", 9},
        {"noise/ean13", 12},
        {"noise/pdf417", 12},
        {"noise/qr", 12},
        {"rotation/aztec", 12},
        {"rotation/code128", 7},
        {"rotation/datamatrix", 7},
        {"rotation/ean13", 12},
        {"rotation/pdf417", 0},
        {"rotation/qr", 12},
        {"small/aztec", 12},
        {"small/code128", 12},
        {"small/datamatrix", 12},
        {"small/ean13", 12},
        {"small/pdf417", 12},
        {"small/qr", 12},
        {"tilt/aztec", 12},
        {"tilt/code128", 7},
        {"tilt/datamatrix", 7},
        {"tilt/ean13", 10},
        {"tilt/pdf417", 1},
        {"tilt/qr", 12},
};

TEST(CodecBarcodeReadCorpus, NeverMisreadsAndKeepsItsReads) {
    const std::string& exe = barcode_oracle();
    if (exe.empty()) {
        GTEST_SKIP() << "no Vision";
    }
    const std::vector<Symbology> symbologies = {
        {"qr", "QR", [](int i) { return codec_scene::of(value_of(codec::qr::encode(s(data_of(i)))), data_of(i)); }, true},
        {"datamatrix", "DataMatrix", [](int i) { return codec_scene::of(value_of(barcode::datamatrix(s(data_of(i)))), data_of(i), "dm"); }, false},
        {"aztec", "Aztec", [](int i) { return codec_scene::of(value_of(barcode::aztec(s(data_of(i)))), data_of(i), "aztec"); }, false},
        {"pdf417", "PDF417", [](int i) { return codec_scene::of(value_of(barcode::pdf417(s(data_of(i)))), data_of(i), "pdf417"); }, false},
        {"code128", "Code128", [](int i) { return codec_scene::of(value_of(barcode::code128(s(data_of(i)))), data_of(i), "code128", 40); }, false},
        {"ean13", "EAN13", [](int i) {
             const std::string d = std::to_string(400638133390LL + i);
             const barcode b = value_of(barcode::ean13(s(d)));
             return codec_scene::of(b, str(b.text()), "ean13", 50);
         }, false},
    };
    const std::vector<Class> classes = {
        {"rotation", [](int k, int seed) { return codec_scene::Distortion{.module = 4, .angle = double(seed * 37 % 360) + k}; }},
        {"tilt", [](int k, int seed) { return codec_scene::Distortion{.module = 5, .angle = double(seed * 11), .tilt_x = 15.0 * (k + 1), .tilt_y = 8.0 * k}; }},
        {"small", [](int k, int) { return codec_scene::Distortion{.module = 3.0 - 0.5 * k}; }},
        {"blur", [](int k, int) { return codec_scene::Distortion{.module = 5, .blur = 0.25 + 0.15 * k}; }},
        {"noise", [](int k, int seed) { return codec_scene::Distortion{.module = 4, .noise = 15.0 + 12 * k, .seed = uint32_t(seed)}; }},
        {"contrast", [](int k, int) { return codec_scene::Distortion{.module = 4, .contrast = 0.4 - 0.12 * k}; }},
        {"light", [](int k, int) { return codec_scene::Distortion{.module = 4, .gradient = 2.0 + 2 * k, .shadow = k > 0}; }},
        {"jpeg", [](int k, int) { return codec_scene::Distortion{.module = 4, .jpeg = 60 - 20 * k}; }},
        {"cylinder", [](int k, int) { return codec_scene::Distortion{.module = 5, .cylinder = 2.0 - 0.5 * k}; }},
        {"inverted", [](int k, int seed) { return codec_scene::Distortion{.module = 4, .angle = double(seed * 23 + k * 7), .invert = true}; }},
        {"damage", [](int k, int seed) { return codec_scene::Distortion{.module = 5, .damage = 0.02 + 0.03 * k, .seed = uint32_t(seed)}; }},
        {"clutter", [](int k, int seed) { return codec_scene::Distortion{.module = 4, .angle = double(seed * 19), .background = 2 + k % 2, .seed = uint32_t(seed)}; }},
    };
    const std::filesystem::path dir = scratch_path("sgcl_barcode_corpus");
    std::filesystem::create_directories(dir);
    struct Score {
        int ours = 0, vision = 0, total = 0;
    };
    std::map<std::string, Score> table;
    bool misread = false;
    for (const auto& sym : symbologies) {
        std::string list;
        std::vector<std::string> truths, keys;
        int n = 0;
        for (const auto& cls : classes) {
            if (std::string(cls.name) == "damage" && (std::string(sym.name) == "code128" || std::string(sym.name) == "ean13")) {
                continue;   // damage is for symbols with error correction: the linear ones have none
            }
            for (int k = 0; k < 3; ++k) {
                for (int seed = 0; seed < 4; ++seed) {
                    const codec_scene::Modules m = sym.make(seed + 10 * k);
                    const codec::image im = codec_scene::render(m, 640, 480, cls.make(k, seed + 1));
                    const std::string path = (dir / (std::string(sym.name) + std::to_string(n++) + ".png")).string();
                    ASSERT_TRUE(im.save(path.c_str()));
                    list += path + "\n";
                    truths.push_back(m.data);
                    const std::string key = std::string(cls.name) + "/" + sym.name;
                    keys.push_back(key);
                    Score& sc = table[key];
                    ++sc.total;
                    std::string got;
                    bool ok = false;
                    if (sym.qr) {
                        auto r = codec::qr::read(im);
                        ok = bool(r);
                        got = ok ? str(r->text()) : "";
                    } else {
                        auto r = barcode::read(im);
                        ok = bool(r);
                        got = ok ? str(r->text()) : "";
                    }
                    if (ok && got == m.data) {
                        ++sc.ours;
                    } else if (ok) {
                        misread = true;
                        ADD_FAILURE() << key << " " << path << ": read " << got << " for " << m.data;
                    }
                }
            }
        }
        std::ofstream(dir / (std::string(sym.name) + ".txt")) << list;
        auto out = run_text("'" + exe + "' --batch '" + (dir / (std::string(sym.name) + ".txt")).string() + "' " + sym.vision, convert_cap);
        ASSERT_TRUE(out);
        size_t at = 0;
        int index = -1;
        std::vector<bool> seen(truths.size(), false);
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
            if (index >= 0 && !seen[size_t(index)] && text.find(truths[size_t(index)]) != std::string::npos) {
                seen[size_t(index)] = true;
                ++table[keys[size_t(index)]].vision;
            }
        }
    }
    std::printf("%-24s %8s %8s %6s\n", "class/symbology", "ours", "Vision", "of");
    for (const auto& [key, sc] : table) {
        std::printf("%-24s %8d %8d %6d\n", key.c_str(), sc.ours, sc.vision, sc.total);
        const auto floor = ReadsOf20261018.find(key);
        ASSERT_NE(floor, ReadsOf20261018.end()) << key << ": a row with no floor";
        EXPECT_GE(sc.ours, floor->second) << key << ": the module reads fewer than on 2026-10-18";
    }
    // every row has its floor and every floor its row: 70 of them, 670 reads
    int floors = 0;
    for (const auto& [key, n] : ReadsOf20261018) {
        floors += n;
        EXPECT_EQ(table.count(key), 1u) << key << ": a floor with no row";
    }
    EXPECT_EQ(ReadsOf20261018.size(), 70u);
    EXPECT_EQ(floors, 670);
    EXPECT_FALSE(misread);
}
