//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The frames of the parses of yaml, toml and plist (DESIGN 1456, item 1) copy
// nothing that grows with the depth (pitfall 9): the memory of a parse of
// collections nested n deep is linear in n, a level the unit, at n and 4n.
// A frame that kept a copy of the path to it would make it quadratic. yaml
// and toml with max_depth raised to take 4n; plist's depth is fixed at 512,
// so its n is 120. Managed memory is counted in Debug only.
#include <tests/common/memory_meter.h>
#include <tests/encoding/common.h>

#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/yaml.h>

#include <cstddef>
#include <string>

using namespace sgcl;
using namespace sgcl::encoding;

namespace {
    // The bounds, a level the unit: its node (a collection of one element,
    // a managed block of its size class), its slot and its frame. Measured
    // in Debug (2026-11-18, the final code of round 1, the figures in the
    // test's record): yaml's flow sequences 499 B of peak and 664
    // allocated a level, its block mappings 489 and 675 (each level's
    // mapping and key), toml's 207 and 319, plist's 211 and 211 (its frames
    // past the 8 inline levels one block the depth limit sizes, taken
    // once); each bound half as much again
    constexpr memory_linearity::Options YamlFlow{.peak_per_unit = 750, .allocated_per_unit = 1000};
    constexpr memory_linearity::Options YamlBlock{.n = 200, .peak_per_unit = 740, .allocated_per_unit = 1020};
    constexpr memory_linearity::Options Toml{.peak_per_unit = 320, .allocated_per_unit = 480};
    constexpr memory_linearity::Options Plist{.n = 120, .peak_per_unit = 320, .allocated_per_unit = 320};

    // A document nine levels deep at its head and n entries of one value
    // after it, the unit an entry: what a parse takes past its values is
    // what the depth it reached needs, never room for the levels its text
    // could hold under a raised max_depth. Measured in Debug as above:
    // 99 B an entry of yaml and of toml, 144 of plist (an element of the
    // outer sequence or array, its block grown by doubling); each bound
    // half as much again
    constexpr memory_linearity::Options YamlWide{.n = 4000, .peak_per_unit = 150, .allocated_per_unit = 150};
    constexpr memory_linearity::Options TomlWide{.n = 4000, .peak_per_unit = 150, .allocated_per_unit = 150};
    constexpr memory_linearity::Options PlistWide{.n = 4000, .peak_per_unit = 220, .allocated_per_unit = 220};

    // EXPECT_MEMORY_LINEAR, its figures kept in the test's record (the XML
    // output) where the bounds above come from
    template<class G, class F>
    void linear(G gen, F call, const memory_linearity::Options& o) {
        const memory_linearity::Result r = memory_linearity::measure(gen, call, o);
        if (r.skipped) {
            GTEST_SKIP() << r.reason;
        }
        ::testing::Test::RecordProperty("memory", r.describe());
        EXPECT_TRUE(r.ok) << r.describe();
    }
}

TEST(DepthMemory, YamlFlowSequencesAreLinearInTheDepth) {
    linear([](size_t n) { return std::string(n, '[') + "1" + std::string(n, ']') + "\n"; },
                         [](const std::string& text) {
                             yaml::options o;
                             o.max_depth = 1 << 20;
                             return yaml::parse(string_view(text), o).has_value();
                         },
                         YamlFlow);
}

TEST(DepthMemory, YamlBlockMappingsAreLinearInTheDepth) {
    // a level's indentation grows with the depth: the text is quadratic, the
    // memory of the parse must not be; n of 200 (a text of 640 KB at 4n)
    linear(
        [](size_t n) {
            std::string s;
            for (size_t i = 0; i + 1 < n; ++i) {
                s += std::string(2 * i, ' ') + "a:\n";
            }
            return s + std::string(2 * (n - 1), ' ') + "a: 1\n";
        },
        [](const std::string& text) {
            yaml::options y;
            y.max_depth = 1 << 20;
            return yaml::parse(string_view(text), y).has_value();
        },
        YamlBlock);
}

TEST(DepthMemory, TomlArraysAndInlineTablesAreLinearInTheDepth) {
    linear(
        [](size_t n) {
            std::string open, close;
            for (size_t i = 0; i < n; ++i) {
                open += i % 2 ? "{b = " : "[";
                close.insert(0, i % 2 ? "}" : "]");
            }
            return "a = " + open + "1" + close + "\n";
        },
        [](const std::string& text) {
            toml::options o;
            o.max_depth = 1 << 20;
            return toml::parse(string_view(text), o).has_value();
        },
        Toml);
}

TEST(DepthMemory, PlistDictionariesAreLinearInTheDepth) {
    linear(
        [](size_t n) {
            std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">";
            for (size_t i = 0; i < n; ++i) {
                s += "<dict><key>k</key>";
            }
            s += "<true/>";
            for (size_t i = 0; i < n; ++i) {
                s += "</dict>";
            }
            return s + "</plist>\n";
        },
        [](const std::string& text) { return plist::parse(string_view(text)).has_value(); }, Plist);
}

TEST(DepthMemory, YamlShallowWideDocumentsCostTheirEntriesNotTheirText) {
    linear(
        [](size_t n) {
            std::string s = "- [[[[[[[[1]]]]]]]]\n";
            for (size_t i = 0; i < n; ++i) {
                s += "- 1\n";
            }
            return s;
        },
        [](const std::string& text) {
            yaml::options o;
            o.max_depth = 1 << 20;
            return yaml::parse(string_view(text), o).has_value();
        },
        YamlWide);
}

TEST(DepthMemory, TomlShallowWideDocumentsCostTheirEntriesNotTheirText) {
    linear(
        [](size_t n) {
            std::string s = "a = [[[[[[[[1]]]]]]]]\nb = [";
            for (size_t i = 0; i < n; ++i) {
                s += "1,";
            }
            return s + "]\n";
        },
        [](const std::string& text) {
            toml::options o;
            o.max_depth = 1 << 20;
            return toml::parse(string_view(text), o).has_value();
        },
        TomlWide);
}

TEST(DepthMemory, PlistShallowWideDocumentsCostTheirEntriesNotTheirText) {
    // plist's depth limit is fixed at 512: its frames and slots past the 8
    // inline levels take once the room of at most 505 levels
    linear(
        [](size_t n) {
            std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\"><array>";
            s += "<array><array><array><array><array><array><array><array><true/>";
            s += "</array></array></array></array></array></array></array></array>";
            for (size_t i = 0; i < n; ++i) {
                s += "<true/>";
            }
            return s + "</array></plist>\n";
        },
        [](const std::string& text) { return plist::parse(string_view(text)).has_value(); }, PlistWide);
}
