//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The parses of yaml, toml and plist, and the other walks over the
// documents they build (the writer, ==, the hash), go by frames on an
// explicit stack (DESIGN 1456, item 1; RULES section 5 "Small stack"): each
// form nested to the default max_depth (512), one level under it and one
// over it, on a thread of 128 KB. Before, the recursion took 154 KB (toml
// arrays) to 426 KB (yaml flow sequences) at the limit in the design
// review's probe V-A3, and a document deeper than the limit crashed the
// small thread too, the recursion reaching the limit before it refused. In
// a Release build toml's arrays, mixed containers and header tables still
// fitted in 128 KB at 512; at a raised max_depth (TomlRaisedDepth) they did
// not.
// Options the old code has too (max_depth), so that the file builds against
// it (pitfall 15).
#include <tests/encoding/common.h>
#include <tests/common/small_stack.h>

#include <sgcl/encoding/plist.h>
#include <sgcl/encoding/toml.h>
#include <sgcl/encoding/yaml.h>

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl::encoding;
using small_stack::on_stack;

namespace {
    constexpr size_t Limit = 512;           // the default max_depth of yaml, toml and plist
    constexpr size_t Small = 128 * 1024;    // musl's default thread stack (DESIGN 546)

    // ------------------------------------------------------------ toml

    // a = [[[…1…]]]: n arrays one inside another, the outer one at depth 1
    std::string toml_arrays(size_t n) {
        return "a = " + std::string(n, '[') + "1" + std::string(n, ']') + "\n";
    }

    // a = {b = {b = … {b = 1} …}}: n inline tables, the outer one at depth 1
    std::string toml_inline_tables(size_t n) {
        std::string s = "a = ";
        for (size_t i = 0; i < n; ++i) {
            s += "{b = ";
        }
        s += "1";
        for (size_t i = 0; i < n; ++i) {
            s += "}";
        }
        return s + "\n";
    }

    // [a.a.a…a] with n parts, then a value: n tables one inside another made by a header
    std::string toml_header(size_t n) {
        std::string s = "[a";
        for (size_t i = 1; i < n; ++i) {
            s += ".a";
        }
        return s + "]\nv = 1\n";
    }

    // an array of inline tables of arrays: [{b = [{b = [ … ]}]}], n containers
    std::string toml_mixed(size_t n) {
        std::string open, close;
        for (size_t i = 0; i < n; ++i) {
            open += i % 2 ? "{b = " : "[";
            close.insert(0, i % 2 ? "}" : "]");
        }
        return "a = " + open + "1" + close + "\n";
    }

    // The parse at and under the limit reads, over it is depth_limit; at the
    // limit the writer, ==, the hash and the inline text walk the document
    void toml_at_the_limit(std::string (*make)(size_t), const char* form, bool writes) {
        for (size_t n : {Limit - 1, Limit, Limit + 1}) {
            const std::string text = make(n);
            auto r = toml::parse(string_view(text));
            if (n > Limit) {
                ASSERT_FALSE(r.has_value()) << form;
                EXPECT_EQ(r.error().code(), errc::depth_limit) << form;
                continue;
            }
            ASSERT_TRUE(r.has_value()) << form << " " << n << ": " << r.error().message().as_string_view();
            auto again = toml::parse(string_view(text));
            ASSERT_TRUE(again.has_value());
            EXPECT_TRUE(*r == *again) << form;
            EXPECT_EQ(r->hash(), again->hash()) << form;
            if (writes) {
                const std::string written(r->to_string().as_string_view());
                auto back = toml::parse(string_view(written));
                ASSERT_TRUE(back.has_value()) << form << ": " << back.error().message().as_string_view();
                EXPECT_TRUE(*back == *r) << form;
                EXPECT_EQ(back->hash(), r->hash()) << form;
            }
            // one level changed at the bottom: unequal
            std::string other = text;
            other[other.find('1')] = '2';
            auto changed = toml::parse(string_view(other));
            ASSERT_TRUE(changed.has_value());
            EXPECT_FALSE(*changed == *r) << form;
        }
    }
}

TEST(ParseDepth, TomlArraysOnASmallStack) {
    on_stack([] { toml_at_the_limit(toml_arrays, "arrays", true); }, Small);
}

TEST(ParseDepth, TomlInlineTablesOnASmallStack) {
    on_stack([] { toml_at_the_limit(toml_inline_tables, "inline tables", true); }, Small);
}

TEST(ParseDepth, TomlMixedContainersOnASmallStack) {
    on_stack([] { toml_at_the_limit(toml_mixed, "mixed", true); }, Small);
}

TEST(ParseDepth, TomlTablesOfAHeaderOnASmallStack) {
    // a header's tables: the frozen copy and the writer's tables walk them
    on_stack([] { toml_at_the_limit(toml_header, "header", true); }, Small);
}

namespace {
    // A program may raise max_depth: a walk by frames takes any depth on the
    // small thread. At 4096 the recursion of the old code needed about 1 MB
    // for arrays (at 512 its frames still fitted in 128 KB, so the forms above
    // passed there but for inline tables); the parse, == and the hash, the
    // writer refusing a value deeper than 512 levels (its own limit, as
    // before: invalid_argument)
    constexpr size_t Raised = 4096;

    void toml_raised(std::string (*make)(size_t), const char* form) {
        toml::options o;
        o.max_depth = Raised;
        for (size_t n : {Raised, Raised + 1}) {
            const std::string text = make(n);
            auto r = toml::parse(string_view(text), o);
            if (n > Raised) {
                ASSERT_FALSE(r.has_value()) << form;
                EXPECT_EQ(r.error().code(), errc::depth_limit) << form;
                continue;
            }
            ASSERT_TRUE(r.has_value()) << form << ": " << r.error().message().as_string_view();
            auto again = toml::parse(string_view(text), o);
            ASSERT_TRUE(again.has_value());
            EXPECT_TRUE(*r == *again) << form;
            EXPECT_EQ(r->hash(), again->hash()) << form;
            EXPECT_THROW((void)r->to_string(), std::invalid_argument) << form;
            std::string other = text;
            other[other.find('1')] = '2';
            auto changed = toml::parse(string_view(other), o);
            ASSERT_TRUE(changed.has_value());
            EXPECT_FALSE(*changed == *r) << form;
        }
    }
}

TEST(ParseDepth, TomlRaisedDepthOnASmallStack) {
    on_stack([] {
        toml_raised(toml_arrays, "arrays");
        toml_raised(toml_mixed, "mixed");
        toml_raised(toml_header, "header");
    }, Small);
}

// ------------------------------------------------------------------ plist

namespace {
    // n containers one inside another in XML (dicts: each the value of the
    // key "k"; arrays), the innermost holding <true/>. The outer one is at
    // depth 0 and a value deeper than 512 is refused, so 512 read
    std::string plist_xml(size_t n, bool dicts) {
        std::string s = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">";
        for (size_t i = 0; i < n; ++i) {
            s += dicts ? "<dict><key>k</key>" : "<array>";
        }
        s += "<true/>";
        for (size_t i = 0; i < n; ++i) {
            s += dicts ? "</dict>" : "</array>";
        }
        return s + "</plist>\n";
    }

    // The same in the binary form: object i a container holding object i + 1
    // (a dictionary holds it under the key, the last object), object n
    // true; references and offsets of 2 bytes
    std::vector<byte> plist_binary(size_t n, bool dicts) {
        std::vector<byte> b;
        auto put = [&](unsigned v) { b.push_back(byte(v)); };
        auto put2 = [&](size_t v) {
            put(unsigned(v >> 8) & 0xFF);
            put(unsigned(v) & 0xFF);
        };
        for (const char c : std::string("bplist00")) {
            put(unsigned(c));
        }
        const size_t count = n + 2;   // n containers, true, the key "k"
        std::vector<size_t> offsets;
        for (size_t i = 0; i < n; ++i) {
            offsets.push_back(b.size());
            if (dicts) {
                put(0xD1);
                put2(n + 1);   // the key
                put2(i + 1);   // the value
            } else {
                put(0xA1);
                put2(i + 1);
            }
        }
        offsets.push_back(b.size());
        put(0x09);   // true
        offsets.push_back(b.size());
        put(0x51);   // "k"
        put('k');
        const size_t table = b.size();
        for (size_t o : offsets) {
            put2(o);
        }
        for (int i = 0; i < 6; ++i) {
            put(0);
        }
        put(2);   // offset size
        put(2);   // reference size
        auto be8 = [&](uint64_t v) {
            for (int k = 7; k >= 0; --k) {
                put(unsigned(v >> (8 * k)) & 0xFF);
            }
        };
        be8(count);
        be8(0);   // the top object
        be8(table);
        return b;
    }

    void plist_at_the_limit(bool binary, bool dicts) {
        const char* form = binary ? (dicts ? "binary dictionaries" : "binary arrays") : (dicts ? "XML dictionaries" : "XML arrays");
        for (size_t n : {Limit - 1, Limit, Limit + 1}) {
            const std::string text = plist_xml(n, dicts);
            const std::vector<byte> bytes = plist_binary(n, dicts);
            auto r = binary ? plist::parse(span<const byte>(bytes.data(), bytes.size())) : plist::parse(string_view(text));
            if (n > Limit) {
                ASSERT_FALSE(r.has_value()) << form;
                EXPECT_EQ(r.error().code(), errc::depth_limit) << form;
                continue;
            }
            ASSERT_TRUE(r.has_value()) << form << " " << n << ": " << r.error().message().as_string_view();
            // the other form of the same document: equal, and each writer's text read back equal
            auto other = binary ? plist::parse(string_view(text)) : plist::parse(span<const byte>(bytes.data(), bytes.size()));
            ASSERT_TRUE(other.has_value()) << form;
            EXPECT_TRUE(*r == *other) << form;
            const std::string xml(r->to_xml().as_string_view());
            auto from_xml = plist::parse(string_view(xml));
            ASSERT_TRUE(from_xml.has_value()) << form << ": " << from_xml.error().message().as_string_view();
            EXPECT_TRUE(*from_xml == *r) << form;
            const auto bin = r->to_binary();
            auto from_binary = plist::parse(span<const byte>(bin.data(), bin.size()));
            ASSERT_TRUE(from_binary.has_value()) << form << ": " << from_binary.error().message().as_string_view();
            EXPECT_TRUE(*from_binary == *r) << form;
            // the innermost value changed: unequal
            std::string changed = text;
            changed.replace(changed.find("<true/>"), 7, "<false/>");
            auto c = plist::parse(string_view(changed));
            ASSERT_TRUE(c.has_value());
            EXPECT_FALSE(*c == *r) << form;
        }
    }
}

TEST(ParseDepth, PlistXmlDictionariesOnASmallStack) {
    on_stack([] { plist_at_the_limit(false, true); }, Small);
}

TEST(ParseDepth, PlistXmlArraysOnASmallStack) {
    on_stack([] { plist_at_the_limit(false, false); }, Small);
}

TEST(ParseDepth, PlistBinaryDictionariesOnASmallStack) {
    on_stack([] { plist_at_the_limit(true, true); }, Small);
}

TEST(ParseDepth, PlistBinaryArraysOnASmallStack) {
    on_stack([] { plist_at_the_limit(true, false); }, Small);
}

// ------------------------------------------------------------------- yaml

namespace {
    // n collections one inside another, the innermost holding the scalar 1;
    // the root collection is at depth 1, max_depth 512
    std::string yaml_flow_sequences(size_t n) {
        return std::string(n, '[') + "1" + std::string(n, ']') + "\n";
    }

    std::string yaml_flow_mappings(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "{a: ";
        }
        s += "1";
        return s + std::string(n, '}') + "\n";
    }

    // a:\n  a:\n    … a: 1: each mapping indented under its key
    std::string yaml_block_mappings(size_t n) {
        std::string s;
        for (size_t i = 0; i + 1 < n; ++i) {
            s += std::string(2 * i, ' ') + "a:\n";
        }
        return s + std::string(2 * (n - 1), ' ') + "a: 1\n";
    }

    // - - - … - 1: each sequence the first entry of the one before
    std::string yaml_block_sequences(size_t n) {
        std::string s;
        for (size_t i = 0; i < n; ++i) {
            s += "- ";
        }
        return s + "1\n";
    }

    // a:\n- a:\n  - a:\n    - 1: mappings whose values are indentless
    // sequences, n collections in all
    std::string yaml_indentless(size_t n) {
        const size_t k = n / 2;   // the sequences
        std::string s = "a:\n";
        for (size_t j = 1; j < k; ++j) {
            s += std::string(2 * (j - 1), ' ') + "- a:\n";
        }
        if (n % 2) {
            s += std::string(2 * (k - 1), ' ') + "- a: 1\n";
        } else {
            s += std::string(2 * (k - 1), ' ') + "- 1\n";
        }
        return s;
    }

    void yaml_at_the_limit(std::string (*make)(size_t), const char* form) {
        for (size_t n : {Limit - 1, Limit, Limit + 1}) {
            const std::string text = make(n);
            auto r = yaml::parse(string_view(text));
            if (n > Limit) {
                ASSERT_FALSE(r.has_value()) << form;
                EXPECT_EQ(r.error().code(), errc::depth_limit) << form;
                continue;
            }
            ASSERT_TRUE(r.has_value()) << form << " " << n << ": " << r.error().message().as_string_view();
            auto again = yaml::parse(string_view(text));
            ASSERT_TRUE(again.has_value());
            EXPECT_TRUE(*r == *again) << form;
            EXPECT_EQ(r->hash(), again->hash()) << form;
            const std::string written(r->to_string().as_string_view());
            auto back = yaml::parse(string_view(written));
            ASSERT_TRUE(back.has_value()) << form << ": " << back.error().message().as_string_view();
            EXPECT_TRUE(*back == *r) << form;
            EXPECT_EQ(back->hash(), r->hash()) << form;
            // the innermost scalar changed: unequal
            std::string other = text;
            other[other.rfind('1')] = '2';
            auto changed = yaml::parse(string_view(other));
            ASSERT_TRUE(changed.has_value());
            EXPECT_FALSE(*changed == *r) << form;
        }
    }
}

TEST(ParseDepth, YamlFlowSequencesOnASmallStack) {
    on_stack([] { yaml_at_the_limit(yaml_flow_sequences, "flow sequences"); }, Small);
}

TEST(ParseDepth, YamlFlowMappingsOnASmallStack) {
    on_stack([] { yaml_at_the_limit(yaml_flow_mappings, "flow mappings"); }, Small);
}

TEST(ParseDepth, YamlBlockMappingsOnASmallStack) {
    on_stack([] { yaml_at_the_limit(yaml_block_mappings, "block mappings"); }, Small);
}

TEST(ParseDepth, YamlBlockSequencesOnASmallStack) {
    on_stack([] { yaml_at_the_limit(yaml_block_sequences, "block sequences"); }, Small);
}

TEST(ParseDepth, YamlIndentlessSequencesOnASmallStack) {
    on_stack([] { yaml_at_the_limit(yaml_indentless, "indentless sequences"); }, Small);
}

TEST(ParseDepth, YamlKeysThatAreCollectionsOnASmallStack) {
    // a flow mapping whose key is a flow sequence nested 510 deep, as a key
    // of a mapping: the key's node, the members' hashes, == and the writer
    on_stack([] {
        const std::string key = std::string(510, '[') + "1" + std::string(510, ']');
        const std::string text = "{" + key + ": v}\n";
        auto r = yaml::parse(string_view(text));
        ASSERT_TRUE(r.has_value()) << r.error().message().as_string_view();
        auto again = yaml::parse(string_view(text));
        ASSERT_TRUE(again.has_value());
        EXPECT_TRUE(*r == *again);
        EXPECT_EQ(r->hash(), again->hash());
        const std::string written(r->to_string().as_string_view());
        auto back = yaml::parse(string_view(written));
        ASSERT_TRUE(back.has_value()) << back.error().message().as_string_view();
        EXPECT_TRUE(*back == *r);
    }, Small);
}
