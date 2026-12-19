//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The repairs of the audit of the text encodings (DESIGN 540, package P16b,
// .agent/review-code-encoding-text.md and -text-rest.md): each test fails on
// the code before them. YAML's mappings indexed and hashed by their pairs, its
// aliases weighed by their bytes, its floats past a double by their
// magnitude, its wide integers, its long keys written back, its keys in JSON;
// settings' YAML keys that become one, the environment's strangers passed
// over and its names applied in order; TOML's floats, its unsigned integers
// and its hash; INI's values over comments and blank lines; CSV's streams of
// separators bounded, its records of 4 GiB and its byte order mark; JSON5's
// numbers glued together and its escaped keys; CBOR's count of 2^64 - 1;
// XPath's tiny numbers; JSON Schema's uniqueItems, its messages, its
// references and its exponents; JSON's merge_patch, patch and diff in
// linear time, its stream's keys bounded, its variants read in one pass
// wherever their tags are, the key "", and the quoted enum.
//
// The tables of keys from the input in TOML, INI, dotenv and JSON Schema are
// under the keyed hash now (enc-text-rest 5): no test here, as none fails on
// the old code without a multicollision of libc++'s std::hash made for it.
#include <tests/encoding/common.h>
#include <tests/common/temp_dir.h>
#include <tests/common/linearity.h>
#include <tests/common/small_stack.h>
#include <tests/common/watchdog.h>
#include <tests/encoding/document_values.h>

#include <algorithm>
#include <bit>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <sys/resource.h>

using namespace sgcl::encoding;
using namespace enc_test;

namespace {
    template<class F>
    double seconds_of(F&& f) {
        const auto start = std::chrono::steady_clock::now();
        f();
        return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    }

    std::string text_of(const sgcl::string& s) {
        return std::string(s.as_string_view());
    }

    json j(const char* text) {
        auto v = json::parse(sgcl::string(text));
        if (!v) {
            throw std::runtime_error(std::string("bad test JSON: ") + text);
        }
        return *v;
    }

    json::options json5() {
        json::options o;
        o.json5 = true;
        return o;
    }

    // The index-th permutation of 0 .. m-1 (its Lehmer code), as a flow
    // mapping {k0: p0, k1: p1, ...}: the same keys and the same values,
    // paired differently for each index
    std::string permuted_mapping(size_t index, size_t m) {
        std::vector<size_t> left(m);
        for (size_t i = 0; i < m; ++i) {
            left[i] = i;
        }
        std::string s = "{";
        for (size_t i = 0; i < m; ++i) {
            const size_t k = index % left.size();
            index /= left.size();
            if (i) {
                s += ", ";
            }
            s += "k" + std::to_string(i) + ": " + std::to_string(left[k]);
            left.erase(left.begin() + long(k));
        }
        return s + "}";
    }
}

// ---------------------------------------------------------------- YAML

TEST(TextRepairs, YamlMappingOfManyKeysParsesInLinearTime) {
    auto gen = [](size_t n) {
        std::string t;
        t.reserve(n * 16);
        for (size_t i = 0; i < n; ++i) {
            t += "k" + std::to_string(i) + ": " + std::to_string(i) + "\n";
        }
        return sgcl::string(t);
    };
    auto small = yaml::parse(gen(100));
    ASSERT_TRUE(small) << small.error().message();
    EXPECT_EQ(small->size(), 100u);
    EXPECT_EQ(exact_int((*small)["k77"]), 77);
    // a key given twice found by the table, past its threshold of 16
    auto twice = yaml::parse(sgcl::string(text_of(gen(40)) + "k3: 0\n"));
    ASSERT_FALSE(twice);
    EXPECT_EQ(twice.error().code(), errc::duplicate_key);
    yaml::options last;
    last.allow_duplicate_keys = true;
    auto kept = yaml::parse(sgcl::string(text_of(gen(40)) + "k3: 9\n"), last);
    ASSERT_TRUE(kept);
    EXPECT_EQ(kept->size(), 40u);
    EXPECT_EQ(exact_int((*kept)["k3"]), 9);
    EXPECT_LINEAR(gen, [](const sgcl::string& s) { return yaml::parse(s); }, linearity::Options{.n = 20000, .max_n = size_t(1) << 18});
}

TEST(TextRepairs, YamlMappingHashMixesEachPair) {
    auto y = [](const char* text) { return yaml::parse(sgcl::string(text)).value(); };
    EXPECT_NE(y("{a: 1, b: 2}").hash(), y("{a: 2, b: 1}").hash());
    EXPECT_NE(y("{a: {x: 1, y: 2}, b: 0}").hash(), y("{a: {x: 2, y: 1}, b: 0}").hash());
    EXPECT_NE(y("{1: 2, 3: 4}").hash(), y("{1: 4, 3: 2}").hash());
    // equal mappings, in any order, hash alike
    EXPECT_EQ(y("{a: 1, b: 2}").hash(), y("{b: 2, a: 1}").hash());
    EXPECT_EQ(y("{a: 1, b: 2}"), y("{b: 2, a: 1}"));
}

TEST(TextRepairs, YamlPermutedComplexKeysParseInLinearTime) {
    // keys of 20 members each, the same keys and values paired differently:
    // their hashes were one (31·Σk + Σv), every key compared with every
    // earlier one, each comparison a scan of members
    auto gen = [](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            t += "? " + permuted_mapping(i, 20) + "\n: " + std::to_string(i) + "\n";
        }
        return sgcl::string(t);
    };
    auto small = yaml::parse(gen(50));
    ASSERT_TRUE(small) << small.error().message();
    EXPECT_EQ(small->size(), 50u);
    auto key = yaml::parse(sgcl::string(permuted_mapping(7, 20))).value();
    EXPECT_EQ(exact_int((*small)[key]), 7);
    EXPECT_LINEAR(gen, [](const sgcl::string& s) { return yaml::parse(s); }, linearity::Options{.n = 200, .max_n = size_t(1) << 14});
}

TEST(TextRepairs, YamlEqualityOfLargeMappingsInLinearTime) {
    auto gen = [](size_t n) {
        sgcl::vector<yaml::member> a, b;
        for (size_t i = 0; i < n; ++i) {
            a.push_back(yaml::member{yaml(int64_t(i)), yaml(int64_t(i))});
            b.push_back(yaml::member{yaml(int64_t(n - 1 - i)), yaml(int64_t(n - 1 - i))});
        }
        return yaml::sequence({yaml::mapping(a), yaml::mapping(b)});
    };
    const yaml pair = gen(100);
    EXPECT_EQ(pair[size_t(0)], pair[size_t(1)]);
    sgcl::vector<yaml::member> c;
    for (size_t i = 0; i < 100; ++i) {
        c.push_back(yaml::member{yaml(int64_t(i)), yaml(int64_t(i == 50 ? 0 : i))});
    }
    EXPECT_NE(pair[size_t(0)], yaml::mapping(c));
    EXPECT_LINEAR(gen, [](const yaml& p) { return p[size_t(0)] == p[size_t(1)]; }, linearity::Options{.n = 2000, .max_n = size_t(1) << 18});
}

namespace {
    // The keys of level `levels`: level 0 sixteen strings; each key of a
    // level a mapping of the sixteen keys of the level below, all of value
    // 0 but its own (1): keys of one level differ in one value alone, found
    // only after every key of it is matched. Built anew each call: no node
    // of one call is another's
    yaml keys_of_keys(int levels, size_t which) {
        sgcl::vector<yaml> below;
        for (size_t j = 0; j < 16; ++j) {
            below.push_back(yaml(sgcl::string("k" + std::to_string(j))));
        }
        for (int level = 1; level <= levels; ++level) {
            sgcl::vector<yaml> keys;
            for (size_t j = 0; j < 16; ++j) {
                sgcl::vector<yaml::member> ms;
                for (size_t i = 0; i < 16; ++i) {
                    ms.push_back(yaml::member{below[i], yaml(int64_t(i == j ? 1 : 0))});
                }
                keys.push_back(yaml::mapping(ms));
            }
            below = keys;
        }
        return below[which];
    }
}

TEST(TextRepairs, YamlEqualityOfSmallMappingsOfKeysOfKeys) {
    // a mapping of up to 16 members found each key of one in the other by
    // a full == with every candidate: through keys of keys, 136 comparisons
    // of the level below a level, while the text grows 16 times a level
    // (about 3·10^8 comparisons at four levels, under 1 MB of text); now a
    // key is matched by its hash and compared once
    for (int levels : {1, 2, 3}) {
        EXPECT_EQ(keys_of_keys(levels, 5), keys_of_keys(levels, 5)) << levels;
        EXPECT_NE(keys_of_keys(levels, 5), keys_of_keys(levels, 6)) << levels;
        // the lookup of a key that is a collection
        const yaml outer = yaml::mapping({yaml::member{keys_of_keys(levels, 3), yaml(int64_t(7))}, yaml::member{keys_of_keys(levels, 4), yaml(int64_t(8))}});
        EXPECT_EQ(exact_int(outer[keys_of_keys(levels, 4)]), 8) << levels;
        EXPECT_FALSE(outer.contains(keys_of_keys(levels, 9))) << levels;
    }
    // the parse: a key of four levels given twice, refused after one ==
    auto doc = [](int levels) {
        const std::string one = text_of(yaml::mapping({yaml::member{keys_of_keys(levels, 0), yaml(int64_t(0))}}).to_string());
        return sgcl::string(one + one);
    };
    auto best = [&](int levels) {
        const sgcl::string text = doc(levels);
        double t = 1e300;
        for (int i = 0; i < 3; ++i) {
            // the work counted, not the clock (RULES, tests under
            // load: the ratio read 60, 50 allowed, beside 16 burners on a
            // loaded machine, fix-fuzz-five's run of 2026-10-17)
            t = std::min(t, linearity::work_of([&] {
                auto r = yaml::parse(text);
                EXPECT_FALSE(r);
                if (!r) {
                    EXPECT_EQ(r.error().code(), errc::duplicate_key);
                }
            }));
        }
        return t;
    };
    // the text 16 times longer: about 16 times the time, not 136 (a ratio
    // of one run, not the clock: a bound of 5 s read 12.2 s under TSan,
    // cm-test 2026-10-13, where the ratio stays that of a linear parse)
    const double three = best(3), four = best(4);
    EXPECT_LT(four / std::max(three, 1e-6), 50.0) << three << " s, " << four << " s";
    // == of two such keys parsed apart (no node shared), as the parse
    auto apart = [](int levels) {
        return yaml::parse(yaml::mapping({yaml::member{keys_of_keys(levels, 2), yaml(int64_t(0))}}).to_string()).value();
    };
    auto equal_best = [&](int levels, bool& same) {
        const yaml a = apart(levels), b = apart(levels);
        double t = 1e300;
        for (int i = 0; i < 3; ++i) {
            t = std::min(t, linearity::work_of([&] { same = a == b; }));
        }
        return t;
    };
    bool same2 = false, same3 = false;
    const double eq2 = equal_best(2, same2), eq3 = equal_best(3, same3);
    EXPECT_TRUE(same2);
    EXPECT_TRUE(same3);
    EXPECT_LT(eq3 / std::max(eq2, 1e-6), 50.0) << eq2 << " s, " << eq3 << " s";
}

TEST(TextRepairs, YamlAliasesOfALongScalarWeighItsBytes) {
    // 2000 aliases of a scalar of 64 KB: 128 MB written out by to_string,
    // 2000 nodes before; 2000 · (1 + 1024) nodes now, past 2^20
    const std::string head = "a: &x " + std::string(65536, 'a') + "\nb: [";
    auto doc = [&](int aliases) {
        std::string t = head;
        for (int i = 0; i < aliases; ++i) {
            t += i ? ", *x" : "*x";
        }
        return sgcl::string(t + "]\n");
    };
    auto r = yaml::parse(doc(2000));
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::limit_exceeded);
    // 900 of them weigh 922 500 nodes: within the bound
    auto fine = yaml::parse(doc(900));
    ASSERT_TRUE(fine) << fine.error().message();
    EXPECT_EQ((*fine)["b"].size(), 900u);
    // the bound raised takes the 2000
    yaml::options o;
    o.max_alias_nodes = 2000 * 1025;
    EXPECT_TRUE(yaml::parse(doc(2000), o));
    o.max_alias_nodes = 2000 * 1025 - 1;
    EXPECT_FALSE(yaml::parse(doc(2000), o));
    // a long tag weighs too: 64 KB of it, written with each alias
    const std::string tag = "!" + std::string(65536, 't');
    std::string tagged = "a: &x " + tag + " v\nb: [";
    for (int i = 0; i < 2000; ++i) {
        tagged += i ? ", *x" : "*x";
    }
    auto t = yaml::parse(sgcl::string(tagged + "]\n"));
    ASSERT_FALSE(t);
    EXPECT_EQ(t.error().code(), errc::limit_exceeded);
    // a %TAG prefix of 64 KB written into 2000 nodes of its handle
    std::string prefixed = "%TAG !e! tag:e.test," + std::string(65536, 'p') + "\n---\n[";
    for (int i = 0; i < 2000; ++i) {
        prefixed += i ? ", !e!x 1" : "!e!x 1";
    }
    auto p = yaml::parse(sgcl::string(prefixed + "]\n"));
    ASSERT_FALSE(p);
    EXPECT_EQ(p.error().code(), errc::limit_exceeded);
    std::string few = "%TAG !e! tag:e.test," + std::string(65536, 'p') + "\n---\n[!e!x 1, !e!y 2]\n";
    EXPECT_TRUE(yaml::parse(sgcl::string(few)));
}

TEST(TextRepairs, YamlFloatsPastADoubleByTheirMagnitude) {
    const std::string zeros(400, '0');
    auto v = yaml::parse(sgcl::string("tiny: 0." + zeros + "1\nhuge: 1" + zeros + "e-10\nneg: -0." + zeros + "1\nbig: 1" + zeros +
                                      ".5\nsmall: 1e-400\n"));
    ASSERT_TRUE(v) << v.error().message();
    EXPECT_TRUE((*v)["tiny"].is_number());
    EXPECT_EQ(exact_double((*v)["tiny"]), 0.0);
    EXPECT_EQ(exact_double((*v)["huge"]), INFINITY);
    auto neg = exact_double((*v)["neg"]);
    ASSERT_TRUE(neg);
    EXPECT_EQ(*neg, 0.0);
    EXPECT_TRUE(std::signbit(*neg));
    EXPECT_EQ(exact_double((*v)["big"]), INFINITY);
    EXPECT_EQ(exact_double((*v)["small"]), 0.0);
}

TEST(TextRepairs, YamlIntegersOfBasesPastSixtyFourBits) {
    auto v = yaml::parse(sgcl::string("f: !!float 0x10\nh: 0x1FFFFFFFFFFFFFFFFF\no: 0o7777777777777777777777\nx: 0xFFFFFFFFFFFFFFFF\n"));
    ASSERT_TRUE(v) << v.error().message();
    EXPECT_EQ(exact_double((*v)["f"]), 16.0);
    EXPECT_EQ(exact_double((*v)["h"]), std::ldexp(1.0, 69));
    EXPECT_EQ(exact_double((*v)["o"]), std::ldexp(1.0, 66));
    EXPECT_EQ(exact_double((*v)["x"]), std::ldexp(1.0, 64));
    // past a double's range: infinity, not 0
    auto wide = yaml::parse(sgcl::string("w: 0x1" + std::string(300, '0') + "\n"));
    ASSERT_TRUE(wide);
    EXPECT_EQ(exact_double((*wide)["w"]), INFINITY);
    // in JSON: the nearest double
    EXPECT_EQ(exact_double(v->to_json()["h"]), std::ldexp(1.0, 69));
    // past 64 bits, one value written two ways is one key (its base kept)
    auto y = [](const char* text) { return yaml::parse(sgcl::string(text)).value(); };
    EXPECT_EQ(y("+18446744073709551616"), y("018446744073709551616"));
    EXPECT_EQ(y("+18446744073709551616").hash(), y("018446744073709551616").hash());
    EXPECT_EQ(y("0x000FFFFFFFFFFFFFFFFF"), y("0xfffffffffffffffff"));
    EXPECT_EQ(y("0x000FFFFFFFFFFFFFFFFF").hash(), y("0xfffffffffffffffff").hash());
    EXPECT_NE(y("18446744073709551617"), y("18446744073709551616"));
    // an 0o and an 0x of one value: their bits regrouped
    EXPECT_EQ(y("0o2000000000000000000000"), y("0x10000000000000000"));
    EXPECT_EQ(y("0o2000000000000000000000").hash(), y("0x10000000000000000").hash());
    EXPECT_EQ(y("0o0077777777777777777777777"), y("0x1fffffffffffffffff"));
    EXPECT_NE(y("0o2000000000000000000001"), y("0x10000000000000000"));
    auto twice = yaml::parse(sgcl::string("+18446744073709551616: a\n018446744073709551616: b\n"));
    ASSERT_FALSE(twice);
    EXPECT_EQ(twice.error().code(), errc::duplicate_key);
    EXPECT_EQ(text_of(y("0x0001FFFFFFFFFFFFFFFFF: a").to_json().to_string()), R"({"0x1fffffffffffffffff":"a"})");
}

TEST(TextRepairs, YamlLongKeysWrittenAsTheyReadBack) {
    // a key of 600 tabs is 1202 characters written ("\t" each): an implicit
    // key of more than 1024 the parse refuses; written as an explicit one
    for (const std::string& k : {std::string(600, '\t'), std::string(300, '\x01'), std::string(990, 'a'), std::string(1500, 'b')}) {
        const yaml m = yaml::mapping({yaml::member{yaml(sgcl::string(k)), yaml(int64_t(1))}, yaml::member{yaml("next"), yaml(int64_t(2))}});
        const sgcl::string written = m.to_string();
        auto back = yaml::parse(written);
        ASSERT_TRUE(back) << k.size() << ": " << back.error().message();
        EXPECT_EQ(*back, m) << k.size();
    }
    // a tagged key: the tag counts
    const yaml tagged = yaml::mapping({yaml::member{yaml::parse(sgcl::string("!" + std::string(600, 'q') + " " + std::string(500, 'k'))).value(), yaml(int64_t(1))}});
    auto back = yaml::parse(tagged.to_string());
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(*back, tagged);
}

TEST(TextRepairs, YamlKeysAndBigIntegersInJson) {
    auto v = yaml::parse(sgcl::string("0x10: a\n0o17: b\n-0005: c\n123456789012345678901234567890: d\nn: 123456789012345678901234567890\n"
                                      "m: -000123456789012345678901234567890\n"));
    ASSERT_TRUE(v) << v.error().message();
    EXPECT_EQ(text_of(v->to_json().to_string()),
              R"({"16":"a","15":"b","-5":"c","123456789012345678901234567890":"d","n":123456789012345678901234567890,"m":-123456789012345678901234567890})");
    // a map of integers reads the keys as their values
    struct counts {
        sgcl::map<int32_t, string> by;
        void describe(field_list& f) {
            f.add("by", by);
        }
    };
    auto c = yaml::parse(sgcl::string("by:\n  0x10: a\n  7: b\n")).value().to_json().as<counts>();
    ASSERT_TRUE(c) << c.error().message();
    EXPECT_EQ(c->by.size(), 2u);
    EXPECT_EQ(c->by.at(16), sgcl::string("a"));
}

namespace {
    // The mix the structural hashes of YAML and JSON used before they were
    // keyed (json.h detail::mix), and its inverse: what an attacker needs to
    // make many values of one hash ahead
    uint64_t old_mix(uint64_t h) {
        h ^= h >> 33;
        h *= 0xff51afd7ed558ccdull;
        h ^= h >> 33;
        return h;
    }

    uint64_t old_unmix(uint64_t h) {
        const uint64_t c = 0xff51afd7ed558ccdull;
        uint64_t inverse = c;   // Newton's iteration mod 2^64
        for (int i = 0; i < 6; ++i) {
            inverse *= 2 - c * inverse;
        }
        h ^= h >> 33;
        h *= inverse;
        h ^= h >> 33;
        return h;
    }
}

TEST(TextRepairs, YamlKeysCraftedForOneHashParseInLinearTime) {
    // n keys [a, b], each b chosen from a so that the unkeyed hash of the
    // pair is one value (a sequence folded mix(acc ^ h), a scalar mix(x ^ m),
    // both inverted): n² comparisons in the parse before; through the
    // per-process key now, the b's chosen so hash apart like any others
    auto h = [](int64_t v) { return uint64_t(yaml(v).hash()); };
    const uint64_t x = old_unmix(h(0));   // an integer's scalar part, untagged
    const uint64_t pair = uint64_t(yaml::parse(sgcl::string("[0, 0]")).value().hash());
    const uint64_t start = old_unmix(old_unmix(pair) ^ h(0)) ^ h(0);
    const uint64_t target = 0x5eed;
    auto gen = [&](size_t n) {
        std::string t;
        for (size_t i = 0; i < n; ++i) {
            const int64_t a = int64_t(i) + 1;
            const uint64_t first = old_mix(start ^ h(a));
            const uint64_t b = x ^ old_unmix(old_unmix(target) ^ first);
            t += "? [" + std::to_string(a) + ", " + std::to_string(b) + "]\n: 0\n";
        }
        return sgcl::string(t);
    };
    auto small = yaml::parse(gen(100));
    ASSERT_TRUE(small) << small.error().message();
    EXPECT_EQ(small->size(), 100u);
    EXPECT_LINEAR(gen, [](const sgcl::string& s) { return yaml::parse(s); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 17});
    // and the equality of two such mappings
    auto both = [&](size_t n) {
        const yaml m = yaml::parse(gen(n)).value();
        return yaml::sequence({m, yaml::parse(gen(n)).value()});
    };
    EXPECT_LINEAR(both, [](const yaml& p) { return p[size_t(0)] == p[size_t(1)]; }, linearity::Options{.n = 5000, .max_n = size_t(1) << 17});
}

TEST(TextRepairs, SchemaUniqueItemsOfArraysCraftedForOneHash) {
    // n arrays [a, b], b a double chosen so that the unkeyed hash of the
    // array is one value (folded mix(acc·31 + h), a number mix(its bits)):
    // uniqueItems compared each with all before it
    const json_schema schema = json_schema::compile(j(R"({"uniqueItems": true})")).value();
    const uint64_t start = 0x61727261u + 2;   // an array of two, before its elements
    const uint64_t target = 0x5eed;
    auto gen = [&](size_t n) {
        json::builder items;
        size_t made = 0;
        for (int64_t a = 1; made < n; ++a) {
            const uint64_t first = old_mix(start * 31 + uint64_t(json(a).hash()));
            const uint64_t bits = old_unmix(old_unmix(target) - first * 31);
            const double b = std::bit_cast<double>(bits);
            if (!std::isfinite(b) || bits == 0x8000000000000000ull) {
                continue;   // no JSON number, or -0.0, which hashes as 0.0
            }
            char text[40];
            const auto r = std::to_chars(text, text + sizeof text, b);
            items.push_back(json::array({json(a), json::parse(sgcl::string(std::string(text, r.ptr))).value()}));
            ++made;
        }
        return items.build();
    };
    EXPECT_TRUE(schema.valid(gen(100)));
    EXPECT_LINEAR(gen, [&](const json& a) { return schema.valid(a); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 17});
}

// ---------------------------------------------------------------- settings

namespace {
    struct flat_settings {
        int32_t port = 1;
        string name = "n";
        sgcl::map<string, int32_t> limits;

        void describe(field_list& f) {
            f.add("port", port);
            f.add("name", name);
            f.add("limits", limits);
        }
    };

    struct TextRepairsSettings : testing::Test {
        std::string _dir;

        void SetUp() override {
            _dir = sgcl::io::make_temp_dir(sgcl_test::temp_root_str(), "sgcl-p16b-*").value().str();
        }

        void TearDown() override {
            sgcl::io::remove_all(sgcl::string(_dir));
        }

        sgcl::string file(const std::string& name, std::string_view text) const {
            const sgcl::string p(_dir + "/" + name);
            EXPECT_TRUE(sgcl::io::write_file(p, sgcl::string(text)));
            return p;
        }
    };
}

TEST_F(TextRepairsSettings, YamlKeysThatBecomeOneSettingAreRefused) {
    settings<flat_settings>::options o;
    o.watch = false;
    for (const char* text : {"limits:\n  1: 5\n  '1': 6\n", "limits:\n  true: 5\n  'true': 6\n", "limits:\n  0x10: 5\n  '16': 6\n"}) {
        o.file = file("c.yaml", text);
        auto r = settings<flat_settings>::load(o);
        ASSERT_FALSE(r) << text;
        EXPECT_EQ(r.error().code(), errc::duplicate_key) << text;
    }
    o.file = file("d.yaml", "limits:\n  1: 5\n  '2': 6\n");
    auto fine = settings<flat_settings>::load(o);
    ASSERT_TRUE(fine) << fine.error().message();
    EXPECT_EQ(fine->get()->limits.at(sgcl::string("2")), 6);
}

TEST_F(TextRepairsSettings, EnvironmentVariablesOfNoSettingArePassedOver) {
    settings<flat_settings>::options o;
    o.watch = false;
    o.env_prefix = "SGCLP16B_";
    ::setenv("SGCLP16B_ENGINE_VERSION", "3", 1);
    ::setenv("SGCLP16B_", "x", 1);
    ::setenv("SGCLP16B_PORT", "7", 1);
    auto r = settings<flat_settings>::load(o);
    ::unsetenv("SGCLP16B_ENGINE_VERSION");
    ::unsetenv("SGCLP16B_");
    ::unsetenv("SGCLP16B_PORT");
    ASSERT_TRUE(r) << r.error().message();
    EXPECT_EQ(r->get()->port, 7);
    // a .env file is the program's own: a name of no setting is refused there
    o.dotenv = file("x.env", "SGCLP16B_NOPE=1\n");
    auto e = settings<flat_settings>::load(o);
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), errc::unknown_field);
    // a value that does not read is still an error
    o.dotenv = "";
    ::setenv("SGCLP16B_PORT", "many", 1);
    auto bad = settings<flat_settings>::load(o);
    ::unsetenv("SGCLP16B_PORT");
    ASSERT_FALSE(bad);
    EXPECT_EQ(bad.error().code(), errc::type_mismatch);
}

TEST_F(TextRepairsSettings, EnvironmentVariablesAppliedInTheOrderOfTheirNames) {
    // two names of one setting in another case: the one later in byte
    // order wins ("SGCLP16B_port" after "SGCLP16B_PORT"), whichever the
    // environment lists first
    settings<flat_settings>::options o;
    o.watch = false;
    o.env_prefix = "SGCLP16B_";
    for (bool lower_first : {true, false}) {
        if (lower_first) {
            ::setenv("SGCLP16B_port", "2222", 1);
            ::setenv("SGCLP16B_PORT", "1111", 1);
        } else {
            ::setenv("SGCLP16B_PORT", "1111", 1);
            ::setenv("SGCLP16B_port", "2222", 1);
        }
        auto r = settings<flat_settings>::load(o);
        ::unsetenv("SGCLP16B_port");
        ::unsetenv("SGCLP16B_PORT");
        ASSERT_TRUE(r) << r.error().message();
        EXPECT_EQ(r->get()->port, 2222) << lower_first;
    }
}

// ---------------------------------------------------------------- TOML, INI

TEST(TextRepairs, TomlFloatsPastADoubleByTheirMagnitude) {
    const std::string zeros(400, '0');
    auto t = toml::parse(sgcl::string("tiny = 0." + zeros + "1\nhuge = 1" + zeros + "e-10\nneg = -0." + zeros + "1\nsmall = 1e-400\n"));
    ASSERT_TRUE(t) << t.error().message();
    EXPECT_EQ(exact_double((*t)["tiny"]), 0.0);
    EXPECT_EQ(exact_double((*t)["huge"]), INFINITY);
    auto neg = exact_double((*t)["neg"]);
    ASSERT_TRUE(neg);
    EXPECT_EQ(*neg, 0.0);
    EXPECT_TRUE(std::signbit(*neg));
    EXPECT_EQ(exact_double((*t)["small"]), 0.0);
}

TEST(TextRepairs, TomlUnsignedPastInt64IsRefused) {
    EXPECT_THROW((void)toml(uint64_t(-1)), sgcl::invalid_argument);
    EXPECT_THROW((void)toml(uint64_t(INT64_MAX) + 1), sgcl::invalid_argument);
    const toml max = toml(uint64_t(INT64_MAX));
    const toml doc = toml::table({toml::member{"a", max}, toml::member{"b", toml(uint32_t(7))}});
    auto back = toml::parse(doc.to_string());
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(exact_int((*back)["a"]), INT64_MAX);
    EXPECT_EQ(exact_int((*back)["b"]), 7);
    // noexcept where nothing throws
    static_assert(noexcept(toml(int64_t(1))));
    static_assert(noexcept(toml(uint32_t(1))));
    static_assert(!noexcept(toml(uint64_t(1))));
}

TEST(TextRepairs, TomlArraysCraftedForOneHashHashApart) {
    // n arrays [a, b], b made from a so that the unkeyed fold of the hash
    // (h = mix(h ^ x), x an integer's kind·C ^ value·C2) was one value:
    // a table of TOML values by std::hash compared all of them; now each
    // step through the per-process key
    const uint64_t c = 0x9E3779B97F4A7C15ull, c2 = 0xff51afd7ed558ccdull;
    uint64_t c2_inverse = c2;
    for (int i = 0; i < 6; ++i) {
        c2_inverse *= 2 - c2 * c2_inverse;
    }
    const uint64_t integer = uint64_t(toml::kind::integer) * c;
    const uint64_t h1 = old_mix(uint64_t(toml::kind::array) * c ^ 2);
    const uint64_t target = 0x5eed;
    std::set<size_t> hashes;
    for (int64_t a = 1; a <= 1000; ++a) {
        const uint64_t xa = integer ^ (uint64_t(a) * c2);
        const uint64_t h2 = old_unmix(target) ^ xa;     // the elements folded last first: b, then a
        const uint64_t xb = old_unmix(h2) ^ h1;
        const int64_t b = int64_t((xb ^ integer) * c2_inverse);
        hashes.insert(toml::array({toml(a), toml(b)}).hash());
    }
    EXPECT_GE(hashes.size(), 999u);
}

TEST(TextRepairs, TomlTableHashMixesEachPair) {
    auto t = [](const char* text) { return toml::parse(sgcl::string(text)).value(); };
    EXPECT_NE(t("a = 1\nb = 2\n").hash(), t("a = 2\nb = 1\n").hash());
    EXPECT_NE(t("[x]\np = 'a'\nq = 'b'\n").hash(), t("[x]\np = 'b'\nq = 'a'\n").hash());
    EXPECT_EQ(t("a = 1\nb = 2\n").hash(), t("b = 2\na = 1\n").hash());
}

TEST(TextRepairs, IniValueGoesOnOverCommentsAndBlankLines) {
    // configparser (empty_lines_in_values): "a\nb\n\nc"
    auto v = ini::parse(sgcl::string("[s]\nkey = a\n    b\n# note\n\n    c\nnext = 1\n"));
    ASSERT_TRUE(v) << v.error().message();
    EXPECT_EQ(v->get("s", "key"), sgcl::string("a\nb\n\nc"));
    EXPECT_EQ(v->get("s", "next"), sgcl::string("1"));
    // a ';' comment inside, blank lines at the value's end dropped
    auto w = ini::parse(sgcl::string("[s]\nk = a\n  ; c\n  b\n\n\n[t]\nx = 2\n"));
    ASSERT_TRUE(w) << w.error().message();
    EXPECT_EQ(w->get("s", "k"), sgcl::string("a\nb"));
    EXPECT_EQ(w->get("t", "x"), sgcl::string("2"));
    // a key alone given a line of value: a value, which takes the blank line
    ini::options alone;
    alone.allow_no_value = true;
    auto n = ini::parse(sgcl::string("[s]\nk\n  x\n\n  y\n"), alone);
    ASSERT_TRUE(n) << n.error().message();
    EXPECT_EQ(n->get("s", "k"), sgcl::string("\nx\n\ny"));
    // written and read back
    const ini written = ini().set("s", "k", "a\nb\n\nc");
    auto back = ini::parse(written.to_string());
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(*back, written);
}

// ---------------------------------------------------------------- CSV

TEST(TextRepairs, CsvStreamOfSeparatorsIsBounded) {
    // 20 MB of commas, no line end: 12 bytes of each field's place held,
    // 240 MB, while the fields' text is empty
    csv::reader r(make_tracked<dribble>(std::string(size_t(20) << 20, ','), size_t(1) << 16));
    EXPECT_FALSE(r.next());
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), errc::out_of_range);
    // the bound counts the places: 4 fields of 1 byte hold 4 + 4 · 12
    csv::options o;
    o.max_record_size = 4 + 4 * 12;
    o.same_field_count = false;
    csv::reader exact(make_tracked<dribble>(std::string("a,b,c,d\n"), 1), o);
    EXPECT_TRUE(exact.next());
    csv::reader past(make_tracked<dribble>(std::string("a,b,c,d,\n"), 1), o);
    EXPECT_FALSE(past.next());
    ASSERT_TRUE(past.last_error());
    EXPECT_EQ(past.last_error()->code(), errc::out_of_range);
}

TEST(TextRepairs, CsvRecordOf4GiBIsRefused) {
    if (!std::getenv("SGCL_HUGE_TESTS")) {
        GTEST_SKIP() << "a record of 4 GiB: set SGCL_HUGE_TESTS=1";
    }
    test_watchdog::long_mode("SGCL_HUGE_TESTS");
    std::string big = "a,b\n";
    big.append(size_t(1) << 32, 'x');
    big += ",y\n";
    const sgcl::string text(big);
    big.clear();
    big.shrink_to_fit();
    // as rows, and as a type (its fields' ends were cut to 32 bits there)
    csv::reader r(text);
    ASSERT_TRUE(r.next());   // the header
    EXPECT_FALSE(r.next());
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), errc::out_of_range);
    struct two {
        string a, b;
        void describe(field_list& f) {
            f.add("a", a);
            f.add("b", b);
        }
    };
    csv::reader typed(text);
    EXPECT_FALSE(typed.read<two>());
    ASSERT_TRUE(typed.last_error());
    EXPECT_EQ(typed.last_error()->code(), errc::out_of_range);
}

namespace {
    struct id_record {
        int64_t id = 0;
        string name;

        void describe(field_list& f) {
            f.add("id", id).required();
            f.add("name", name);
        }
    };
}

TEST(TextRepairs, CsvByteOrderMarkIsPassedOver) {
    const std::string text = "\xEF\xBB\xBF" "id,name\n7,x\n";
    auto all = csv::parse<id_record>(sgcl::string(text));
    ASSERT_TRUE(all) << all.error().message();
    ASSERT_EQ(all->size(), 1u);
    EXPECT_EQ((*all)[0].id, 7);
    EXPECT_EQ((*all)[0].name, sgcl::string("x"));
    // a stream, the mark cut across its blocks
    for (size_t piece : {size_t(1), size_t(2), size_t(4096)}) {
        csv::reader r(make_tracked<dribble>(text, piece));
        auto rec = r.read<id_record>();
        ASSERT_TRUE(rec) << piece;
        EXPECT_EQ(rec->id, 7) << piece;
    }
    // the rows: the first field without it; a mark alone is no record
    auto rows = csv::parse(sgcl::string(text));
    ASSERT_TRUE(rows);
    EXPECT_EQ((*rows)[0][0].size(), 2u);
    auto none = csv::parse(sgcl::string("\xEF\xBB\xBF"));
    ASSERT_TRUE(none);
    EXPECT_EQ(none->size(), 0u);
    // only at the start: inside, a field's bytes
    auto inside = csv::parse(sgcl::string("a\n\xEF\xBB\xBF" "b\n"));
    ASSERT_TRUE(inside);
    EXPECT_EQ((*inside)[1][0].size(), 4u);
}

// ---------------------------------------------------------------- JSON5, CBOR, XPath

TEST(TextRepairs, Json5NumbersGluedTogetherAreSyntax) {
    for (const char* bad : {"[1+2]", "[1+.5]", "[0x1.5]", "[0x10+1]", "[1Infinity]", "[NaN1]", "[Infinity1]", "[.5.5]", "[1-1]"}) {
        auto r = json::parse(sgcl::string(bad), json5());
        ASSERT_FALSE(r) << bad << " read as " << text_of(r->to_string());
        EXPECT_EQ(r.error().code(), errc::syntax) << bad;
    }
    for (const char* good : {"[1, +2]", "[0x10, .5, +.5, -0x1F]", "[1 , -1]", "{a: 1, b: +2, c: .5}", "[1e5, 0x1F]"}) {
        EXPECT_TRUE(json::parse(sgcl::string(good), json5())) << good;
    }
    // Infinity and NaN after a sign, a comma or white space: a json holds
    // neither (unsupported_value), a double field both
    struct doubles {
        sgcl::vector<double> v;
        void describe(field_list& f) {
            f.add("v", v);
        }
    };
    auto d = json::parse<doubles>(sgcl::string("{v: [+Infinity, NaN, -Infinity, 0x10]}"), json5());
    ASSERT_TRUE(d) << d.error().message();
    ASSERT_EQ(d->v.size(), 4u);
    EXPECT_EQ(d->v[0], INFINITY);
    EXPECT_TRUE(std::isnan(d->v[1]));
    EXPECT_EQ(d->v[2], -INFINITY);
    EXPECT_EQ(d->v[3], 16.0);
}

TEST(TextRepairs, Json5EscapedIdentifierKeysAreIdentifiers) {
    for (const char* bad : {R"({\u0020:1})", R"({a\u0022:1})", R"({\u0031a:1})", R"({\uD800:1})"}) {
        auto r = json::parse(sgcl::string(bad), json5());
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), errc::syntax) << bad;
    }
    auto good = json::parse(sgcl::string(R"({\u0061b:1, \u00e9:2, a\u0031:3, \u0024:4})"), json5());
    ASSERT_TRUE(good) << good.error().message();
    EXPECT_EQ(exact_int((*good)["ab"]), 1);
    EXPECT_EQ(exact_int((*good)["\xC3\xA9"]), 2);
    EXPECT_EQ(exact_int((*good)["a1"]), 3);
    EXPECT_EQ(exact_int((*good)["$"]), 4);
}

TEST(TextRepairs, CborArrayOfTwoToTheSixtyFourMinusOneItems) {
    // its count read as the mark of an indefinite array: the scan of the
    // stream ended the item at the next 0xFF
    const std::string b = "\x9B" + std::string(8, '\xFF') + "\xFF";
    for (size_t piece : {size_t(1), size_t(4096)}) {
        sgcl::io::reader in(make_tracked<dribble>(b, piece));
        auto r = cbor::parse(in);
        ASSERT_FALSE(r) << piece;
        EXPECT_EQ(r.error().code(), errc::limit_exceeded) << piece;
        EXPECT_NE(text_of(r.error().message()).find("2^64 - 1"), std::string::npos) << text_of(r.error().message());
    }
    // one item fewer is a count the scan takes (the stream then ends)
    const std::string fewer = "\x9B" + std::string(7, '\xFF') + "\xFE";
    sgcl::io::reader in(make_tracked<dribble>(fewer, 4096));
    auto r = cbor::parse(in);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::unexpected_end);
}

TEST(TextRepairs, XPathNumberBelowTheLeastDoubleIsZero) {
    const xml tree = xml::parse(sgcl::string("<a/>")).value();
    const std::string zeros(400, '0');
    auto number = [&](const std::string& literal) {
        auto x = xpath::parse(sgcl::string("number('" + literal + "')"));
        EXPECT_TRUE(x) << literal;
        return x ? x->number_of(tree) : std::nan("");
    };
    EXPECT_EQ(number("0." + zeros + "1"), 0.0);
    const double neg = number("-0." + zeros + "1");
    EXPECT_EQ(neg, 0.0);
    EXPECT_TRUE(std::signbit(neg));
    EXPECT_EQ(number("1" + zeros), INFINITY);
    EXPECT_EQ(number("-1" + zeros), -INFINITY);
}

// ---------------------------------------------------------------- JSON Schema

TEST(TextRepairs, SchemaUniqueItemsOfBigIntegersInLinearTime) {
    const json_schema schema = json_schema::compile(j(R"({"uniqueItems": true})")).value();
    // 10^23 + i: integers past 64 bits, kept as text, one double for all
    auto gen = [](size_t n) {
        std::string t = "[";
        char item[40];
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(item, sizeof item, "%s1%023zu", i ? "," : "", i);
            t += item;
        }
        return json::parse(sgcl::string(t + "]")).value();
    };
    const json big = gen(50000);
    ASSERT_TRUE(big[size_t(0)].number_text());
    // in linear time: the growth below, not the clock (RULES, tests under load)
    EXPECT_TRUE(schema.valid(big));
    // the same value written otherwise is the same item
    EXPECT_FALSE(schema.valid(j("[100000000000000000000001, 100000000000000000000002, 1000000000000000000000010e-1]")));
    EXPECT_FALSE(schema.valid(j("[100000000000000000000000, 1e23]")));   // a text and its double: == says equal
    EXPECT_TRUE(schema.valid(j("[100000000000000000000001, 100000000000000000000002]")));
    EXPECT_LINEAR(gen, [&](const json& a) { return schema.valid(a); }, linearity::Options{.n = 2000, .max_n = size_t(1) << 17});
}

TEST(TextRepairs, SchemaUniqueItemsOfIntegersPastTwoToTheFiftyThree) {
    // integers held as int64 or uint64 past 2^53 share a double, 1024 to
    // 2048 of them: each was compared with all of its double before it
    const json_schema schema = json_schema::compile(j(R"({"uniqueItems": true})")).value();
    auto gen = [](size_t n) {
        json::builder items;
        for (size_t i = 0; i < n; ++i) {
            items.push_back(json(uint64_t(1) << 63 | uint64_t(i)));
        }
        return items.build();
    };
    const json big = gen(50000);
    // in linear time: the growth below, not the clock (RULES, tests under load)
    EXPECT_TRUE(schema.valid(big));
    // with the double they round to, and with themselves, they are equal
    EXPECT_FALSE(schema.valid(json::array({json(uint64_t(1) << 63 | 1), json(9223372036854775808.0)})));
    EXPECT_FALSE(schema.valid(json::array({json(9223372036854775808.0), json(uint64_t(1) << 63 | 1)})));
    EXPECT_FALSE(schema.valid(json::array({json(uint64_t(1) << 63 | 7), json(int64_t(5)), json(uint64_t(1) << 63 | 7)})));
    EXPECT_TRUE(schema.valid(json::array({json(uint64_t(1) << 63 | 7), json(uint64_t(1) << 63 | 8)})));
    EXPECT_LINEAR(gen, [&](const json& a) { return schema.valid(a); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 18});
}

TEST(TextRepairs, SchemaUniqueItemsAsEqualityHasIt) {
    // uniqueItems against every pair compared by ==: numbers of every kind
    // (integers, doubles, texts past 64 bits and kept ones), and in arrays
    // and objects
    const json_schema schema = json_schema::compile(j(R"({"uniqueItems": true})")).value();
    const char* pool[] = {"1", "1.0", "0", "-0.0", "0.0", "-0", "9007199254740992", "9007199254740993", "9007199254740992.0",
                          "18446744073709551615", "18446744073709551616", "100000000000000000000000", "1e23", "100000000000000000000001",
                          "99999999999999991611392", "1.5", "15e-1", "\"1\"", "[1]", "[1.0]", "[100000000000000000000000]", "[1e23]",
                          "{\"a\":1}", "{\"a\":1.0}", "{\"a\":100000000000000000000001}", "true", "null", "-9223372036854775808",
                          "9223372036854775808", "9223372036854775809", "9223372036854777856", "9223372036854775808.0",
                          "-9007199254740993", "-9007199254740992.0", "18446744073709549568", "1.8446744073709548e19"};
    const size_t n = sizeof pool / sizeof pool[0];
    std::mt19937_64 rng(16);
    for (int round = 0; round < 4000; ++round) {
        json::options o;
        o.keep_number_text = (round & 1) != 0;
        const size_t len = 2 + rng() % 6;
        std::string t = "[";
        for (size_t i = 0; i < len; ++i) {
            t += (i ? "," : "") + std::string(pool[rng() % n]);
        }
        const json a = json::parse(sgcl::string(t + "]"), o).value();
        bool duplicate = false;
        for (size_t x = 0; x < a.size() && !duplicate; ++x) {
            for (size_t y = x + 1; y < a.size() && !duplicate; ++y) {
                duplicate = a[x] == a[y];
            }
        }
        ASSERT_EQ(schema.valid(a), !duplicate) << t << "] keep_number_text " << o.keep_number_text;
        ASSERT_EQ(schema.validate(a).empty(), !duplicate) << t;
    }
}

TEST(TextRepairs, SchemaValidBuildsNoMessages) {
    // at each level an enum fails before the branch that passes: its message
    // wrote the whole value below (depth times the input); valid() writes none
    const json_schema schema = json_schema::compile(j(R"({"$defs": {"n": {"anyOf": [{"enum": [0]},
        {"type": "array", "prefixItems": [{"items": {"type": "number"}}, {"$ref": "#/$defs/n"}]}]}}, "$ref": "#/$defs/n"})")).value();
    auto gen = [](size_t depth) {
        json::builder pad;
        for (int i = 0; i < 2000; ++i) {
            pad.push_back(json(int64_t(i)));
        }
        const json flat = pad.build();
        json v = json(int64_t(0));
        for (size_t d = 0; d < depth; ++d) {
            v = json::array({flat, v});
        }
        return v;
    };
    EXPECT_TRUE(schema.valid(gen(3)));
    EXPECT_TRUE(schema.validate(gen(3)).empty());
    EXPECT_FALSE(schema.valid(json::array({json(int64_t(1)), json(int64_t(1))})));
    EXPECT_LINEAR(gen, [&](const json& v) { return schema.valid(v); }, linearity::Options{.n = 20, .max_n = 80});
    // a message names the value by its first 80 characters, written so far only
    auto many = schema.validate(json::array({gen(1), json("x")}));
    ASSERT_FALSE(many.empty());
    for (const auto& m : many) {
        EXPECT_LT(m.message.size(), 400u) << text_of(m.message);
    }
}

TEST(TextRepairs, SchemaReferencesToUnscannedPlacesAreSchemas) {
    // a $ref to an object under default: its keywords read, not taken for {}
    auto under_default = json_schema::compile(j(R"({"$defs": {"x": {"default": {"type": "string"}}}, "$ref": "#/$defs/x/default"})"));
    ASSERT_TRUE(under_default) << under_default.error().message();
    EXPECT_FALSE(under_default->valid(json(int64_t(5))));
    EXPECT_TRUE(under_default->valid(json("s")));
    // under examples and under a keyword no one knows
    auto examples = json_schema::compile(j(R"({"$defs": {"x": {"examples": [{"minimum": 3}]}}, "$ref": "#/$defs/x/examples/0"})"));
    ASSERT_TRUE(examples) << examples.error().message();
    EXPECT_FALSE(examples->valid(json(int64_t(2))));
    EXPECT_TRUE(examples->valid(json(int64_t(4))));
    auto unknown = json_schema::compile(j(R"({"unknown": {"type": "integer"}, "properties": {"a": {"$ref": "#/unknown"}}})"));
    ASSERT_TRUE(unknown) << unknown.error().message();
    EXPECT_FALSE(unknown->valid(j(R"({"a": "s"})")));
    EXPECT_TRUE(unknown->valid(j(R"({"a": 1})")));
    // a target that refers on, to a place of its own
    auto chained = json_schema::compile(j(R"({"$defs": {"x": {"default": {"$ref": "#/$defs/y"}}, "y": {"type": "string"}}, "$ref": "#/$defs/x/default"})"));
    ASSERT_TRUE(chained) << chained.error().message();
    EXPECT_FALSE(chained->valid(json(int64_t(5))));
    EXPECT_TRUE(chained->valid(json("s")));
    // a reference to a value that is no schema fails the compile
    for (const char* bad : {R"({"$ref": "#/$defs/n", "$defs": {"n": 1}})", R"({"$ref": "#/$defs/n", "$defs": {"n": "s"}})",
                            R"({"$ref": "#/$defs/n", "$defs": {"n": [true]}})"}) {
        auto r = json_schema::compile(j(bad));
        ASSERT_FALSE(r) << bad;
        EXPECT_EQ(r.error().code(), errc::type_mismatch) << bad;
    }
    // an $id under default names no resource (only a schema's does),
    // whichever reference comes first
    for (const char* order : {R"({"$defs": {"x": {"default": {"$id": "http://e.test/x", "type": "string"}}},
                                  "properties": {"b": {"$ref": "#/$defs/x/default"}, "a": {"$ref": "http://e.test/x"}}})",
                              R"({"$defs": {"x": {"default": {"$id": "http://e.test/x", "type": "string"}}},
                                  "properties": {"a": {"$ref": "http://e.test/x"}, "b": {"$ref": "#/$defs/x/default"}}})"}) {
        auto r = json_schema::compile(j(order));
        ASSERT_FALSE(r) << order;
        EXPECT_EQ(r.error().code(), errc::missing_field) << order;
    }
    // booleans are schemas
    auto never = json_schema::compile(j(R"({"$ref": "#/$defs/n", "$defs": {"n": false}})"));
    ASSERT_TRUE(never);
    EXPECT_FALSE(never->valid(json(int64_t(1))));
}

TEST(TextRepairs, SchemaReferenceCyclesEndWhereTheyClose) {
    // a cycle of $refs that reads nothing went max_depth (512) levels deep
    // before it failed: frames of tens of KB under a sanitizer, past the
    // stack of the main thread; it ends where it closes now
    for (const char* cyc : {R"({"$defs": {"a": {"$ref": "#/$defs/b"}, "b": {"$ref": "#/$defs/a"}}, "$ref": "#/$defs/a"})",
                            R"({"$defs": {"a": {"$ref": "#/$defs/a"}}, "$ref": "#/$defs/a"})",
                            R"({"allOf": [{"$ref": "#"}]})"}) {
        const json_schema schema = json_schema::compile(j(cyc)).value();
        EXPECT_FALSE(schema.valid(json(int64_t(1)))) << cyc;
        auto errors = schema.validate(json(int64_t(1)));
        ASSERT_FALSE(errors.empty()) << cyc;
        EXPECT_NE(text_of(errors[0].message).find("cycle"), std::string::npos) << text_of(errors[0].message);
    }
    // a recursion that steps into the instance is no cycle
    const json_schema tree = json_schema::compile(j(R"({"properties": {"child": {"$ref": "#"}, "n": {"type": "integer"}}})")).value();
    EXPECT_TRUE(tree.valid(j(R"({"child": {"child": {"n": 1}}})")));
    EXPECT_FALSE(tree.valid(j(R"({"child": {"child": {"n": "x"}}})")));
}

// A schema and an instance 10 000 deep, and a recursive schema walking an
// instance 10 000 deep, under the default options, on a thread of 128 KB
// (DESIGN 545, 546: musl's default stack): a level of the evaluation, and
// of the compile's scan, is a frame on the heap, not a call. The default
// max_depth was the depth a thread of 512 KB held (204): the walk refused
// both, and the compile's scan recursed. The paths of a violation 10 000
// steps long are one buffer, not a path a level
namespace {
    std::string repeat(std::string_view s, size_t n) {
        std::string out;
        out.reserve(s.size() * n);
        for (size_t i = 0; i < n; ++i) {
            out += s;
        }
        return out;
    }

    json deep_json(const std::string& text) {
        json::options o;
        o.max_depth = 20000;
        return json::parse(sgcl::string(text), o).value();
    }
}

TEST(TextRepairs, SchemaAndInstance10000DeepOnA128KBStack) {
    constexpr size_t Deep = 10000;
    EXPECT_EQ(json_schema::options{}.max_depth, 100000u);
    const json schema = deep_json(repeat("{\"items\": ", Deep) + R"({"type": "integer"})" + repeat("}", Deep));
    const json good = deep_json(repeat("[", Deep) + "1" + repeat("]", Deep));
    const json bad = deep_json(repeat("[", Deep) + "\"x\"" + repeat("]", Deep));
    const json tree = j(R"({"type": "object", "properties": {"child": {"$ref": "#"}, "n": {"type": "integer"}}, "required": ["n"]})");
    const json tree_good = deep_json(repeat("{\"n\": 1, \"child\": ", Deep) + R"({"n": 1})" + repeat("}", Deep));
    const json tree_bad = deep_json(repeat("{\"n\": 1, \"child\": ", Deep) + R"({"n": "x"})" + repeat("}", Deep));
    bool compiled = false, good_valid = false, bad_valid = true, tree_valid = false, tree_bad_valid = true;
    sgcl::vector<json_schema::violation> violations, tree_violations;
    small_stack::on_stack([&] {
        auto s = json_schema::compile(schema);
        compiled = bool(s);
        if (!s) {
            return;
        }
        good_valid = s->valid(good);
        bad_valid = s->valid(bad);
        violations = s->validate(bad);
        const json_schema t = json_schema::compile(tree).value();
        tree_valid = t.valid(tree_good);
        tree_bad_valid = t.valid(tree_bad);
        tree_violations = t.validate(tree_bad);
    }, 128 * 1024);
    ASSERT_TRUE(compiled);
    EXPECT_TRUE(good_valid);
    EXPECT_FALSE(bad_valid);
    ASSERT_EQ(violations.size(), 1u);
    EXPECT_EQ(text_of(violations[0].instance_location), repeat("/0", Deep));
    EXPECT_EQ(text_of(violations[0].keyword_location), repeat("/items", Deep) + "/type");
    EXPECT_EQ(text_of(violations[0].absolute_location), "https://schema.invalid/root.json#" + repeat("/items", Deep) + "/type");
    EXPECT_TRUE(tree_valid);
    EXPECT_FALSE(tree_bad_valid);
    ASSERT_EQ(tree_violations.size(), 1u);
    EXPECT_EQ(text_of(tree_violations[0].instance_location), repeat("/child", Deep) + "/n");
    EXPECT_EQ(text_of(tree_violations[0].keyword_location), repeat("/properties/child/$ref", Deep) + "/properties/n/type");
    EXPECT_EQ(text_of(tree_violations[0].absolute_location), "https://schema.invalid/root.json#/properties/n/type");
}

// A cycle of $dynamicRefs that reads nothing went max_depth levels deep
// before it failed (100 000 frames now): it ends where it closes, as a
// cycle of $refs does; a recursion through $dynamicRef that steps into the
// instance is no cycle
TEST(TextRepairs, SchemaDynamicReferenceCyclesEndWhereTheyClose) {
    const json_schema loop = json_schema::compile(j(R"({"$dynamicAnchor": "a", "$dynamicRef": "#a"})")).value();
    EXPECT_FALSE(loop.valid(json(int64_t(1))));
    auto errors = loop.validate(json(int64_t(1)));
    ASSERT_EQ(errors.size(), 1u);
    EXPECT_EQ(text_of(errors[0].keyword_location), "/$dynamicRef/$dynamicRef");
    EXPECT_NE(text_of(errors[0].message).find("cycle"), std::string::npos);
    const json_schema list = json_schema::compile(j(R"({"$dynamicAnchor": "a", "type": "array", "items": {"$dynamicRef": "#a"}})")).value();
    EXPECT_TRUE(list.valid(j("[[[], []], [[[]]]]")));
    EXPECT_FALSE(list.valid(j("[[[], 1]]")));
}

// A chain of $refs through $defs, each to the next, all on one value: each
// reference looked for its target among every one open on the value (a
// chain of 90 000 took 2.5 s); the first ones of a run are scanned, the
// rest found in a table: linear in the chain
TEST(TextRepairs, SchemaReferenceChainsInLinearTime) {
    auto chain = [](size_t n) {
        std::string s = R"({"$ref": "#/$defs/d0", "$defs": {)";
        for (size_t i = 0; i < n; ++i) {
            s += (i ? "," : "") + std::string("\"d") + std::to_string(i) + "\": ";
            s += i + 1 < n ? R"({"$ref": "#/$defs/d)" + std::to_string(i + 1) + "\"}" : std::string(R"({"type": "integer"})");
        }
        s += "}}";
        return json_schema::parse(sgcl::string(s)).value();
    };
    EXPECT_TRUE(chain(100).valid(json(int64_t(1))));
    EXPECT_FALSE(chain(100).valid(json("x")));
    EXPECT_LINEAR(chain, [](const json_schema& s) { return s.valid(json(int64_t(1))); }, linearity::Options{.n = 1000, .max_n = 64000});
}

// $dynamicRef in a dynamic scope that grows a resource a level: two
// resources whose definitions refer to each other in turn, each with a
// $dynamicRef to an anchor of a third resource the walk never enters. Each
// $dynamicRef looked for the outermost resource of the anchor's name through
// the whole scope, a string made twice for each (20 000 levels: 17 s); the
// scope keeps, for each name, its outermost resource now: linear, and the
// walk's memory a bounded number of bytes a level
namespace {
    json_schema alternating_scopes(size_t n) {
        std::string a = R"({"$id": "https://a.example/", "$defs": {)", b = R"({"$id": "https://b.example/", "$defs": {)";
        const std::string dynamic = R"(, "$dynamicRef": "https://c.example/#x")";
        for (size_t i = 0; i < n; ++i) {
            const std::string d = "\"d" + std::to_string(i) + "\": ";
            a += (i ? ", " : "") + d + R"({"$ref": "https://b.example/#/$defs/d)" + std::to_string(i) + "\"" + dynamic + "}";
            b += (i ? ", " : "") + d + (i + 1 < n ? R"({"$ref": "https://a.example/#/$defs/d)" + std::to_string(i + 1) + "\"" + dynamic + "}" : std::string("true"));
        }
        a += "}}";
        b += "}}";
        const std::string text = R"({"$ref": "https://a.example/#/$defs/d0", "$defs": {"A": )" + a + R"(, "B": )" + b +
                                 R"(, "C": {"$id": "https://c.example/", "$dynamicAnchor": "x", "type": "integer"}}})";
        return json_schema::parse(sgcl::string(text)).value();
    }

    size_t peak_rss() {
        rusage u {};
        getrusage(RUSAGE_SELF, &u);
#if defined(__APPLE__)
        return size_t(u.ru_maxrss);          // bytes
#else
        return size_t(u.ru_maxrss) * 1024;   // KiB
#endif
    }
}

TEST(TextRepairs, SchemaDynamicReferencesInAGrowingScopeInLinearTime) {
    // the anchor's resource never entered: each $dynamicRef goes to C itself
    EXPECT_TRUE(alternating_scopes(50).valid(json(int64_t(1))));
    EXPECT_FALSE(alternating_scopes(50).valid(json("x")));
    EXPECT_LINEAR(alternating_scopes, [](const json_schema& s) { return s.valid(json(int64_t(1))); }, linearity::Options{.n = 500, .max_n = 16000});
    // 20 000 pairs: 40 000 levels of references (a frame each, the scope an
    // entry each), at most 1.5 KB a level of resident memory in all. Not
    // under TSan: its shadow of every page touched counts in the resident
    // memory (6632 B a level measured, 2026-10-13), as the other resident
    // memory tests of the module skip it
#if defined(SGCL_TSAN)
    GTEST_SKIP() << "the thread sanitizer's shadow memory counts in the resident memory measured";
#endif
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    EXPECT_EXIT(([] {
                    constexpr size_t Pairs = 20000;
                    const json_schema s = alternating_scopes(Pairs);
                    const size_t before = peak_rss();
                    const bool ok = s.valid(json(int64_t(1)));
                    const size_t grew = peak_rss() - before;
                    std::fprintf(stderr, "grew by %zu bytes, %zu a level\n", grew, grew / (2 * Pairs));
                    std::_Exit(ok && grew < 2 * Pairs * 1536 ? 0 : 1);
                }()),
                ::testing::ExitedWithCode(0), "");
}

TEST(TextRepairs, SchemaNumberExponentsDoNotOverflow) {
    json::options keep;
    keep.keep_number_text = true;
    const json tiny = json::parse(sgcl::string("1.5e-2147483648"), keep).value();
    ASSERT_TRUE(tiny.number_text());
    const json_schema one = json_schema::compile(j(R"({"multipleOf": 1})")).value();
    EXPECT_FALSE(one.valid(tiny));
    const json_schema integer = json_schema::compile(j(R"({"type": "integer"})")).value();
    EXPECT_FALSE(integer.valid(tiny));
    // an exponent past 32 bits either way, and one past 2^40
    const json huge = json::parse(sgcl::string("15e2147483648"), keep).value();
    ASSERT_TRUE(huge.number_text());
    EXPECT_FALSE(json_schema::compile(j(R"({"multipleOf": 7})")).value().valid(json::parse(sgcl::string("1e-99999999999999"), keep).value()));
    EXPECT_TRUE(json_schema::compile(j(R"({"multipleOf": 0.5})")).value().valid(json::parse(sgcl::string("1.5e0"), keep).value()));
}

// ---------------------------------------------------------------- JSON

TEST(TextRepairs, JsonMergePatchInLinearTime) {
    auto object_of = [](size_t n, size_t from) {
        std::string t = "{";
        for (size_t i = 0; i < n; ++i) {
            t += (i ? ",\"k" : "\"k") + std::to_string(from + i) + "\":" + std::to_string(i);
        }
        return json::parse(sgcl::string(t + "}")).value();
    };
    // into {}
    auto gen = [&](size_t n) { return object_of(n, 0); };
    const json merged = json::object({}).merge_patch(gen(1000));
    EXPECT_EQ(merged, gen(1000));
    EXPECT_LINEAR(gen, [](const json& p) { return json::object({}).merge_patch(p); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 18});
    // into an object of as many keys, half of them the patch's
    auto both = [&](size_t n) { return json::array({object_of(n, 0), object_of(n, n / 2)}); };
    EXPECT_LINEAR(both, [](const json& p) { return p[size_t(0)].merge_patch(p[size_t(1)]); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 18});
    // the members' places: kept ones where they were, new ones at the end,
    // removed ones gone; nested objects merged
    const json target = j(R"({"a":1,"b":{"x":1,"y":2},"c":3,"d":4})");
    const json patch = j(R"({"c":null,"e":5,"b":{"x":null,"z":3},"a":7,"zz":null})");
    EXPECT_EQ(text_of(target.merge_patch(patch).to_string()), R"({"a":7,"b":{"y":2,"z":3},"d":4,"e":5})");
    EXPECT_EQ(text_of(j(R"({"a":[1]})").merge_patch(j(R"({"a":{"b":null,"c":1}})")).to_string()), R"({"a":{"c":1}})");
    EXPECT_EQ(text_of(j(R"({"a":1})").merge_patch(j(R"({"a":null})")).to_string()), "{}");
}

TEST(TextRepairs, JsonPatchOfManyOperationsInLinearTime) {
    auto gen = [](size_t n) {
        json::builder ops;
        for (size_t i = 0; i < n; ++i) {
            ops.push_back(json::object({{"op", json("add")}, {"path", json("/-")}, {"value", json(int64_t(i))}}));
        }
        return ops.build();
    };
    auto r = json::array({}).patch(gen(100000));
    ASSERT_TRUE(r) << r.error().message();
    ASSERT_EQ(r->size(), 100000u);
    EXPECT_EQ(exact_int((*r)[size_t(99999)]), 99999);
    // in linear time: the growth, not the clock (RULES, tests under load)
    EXPECT_LINEAR(gen, [](const json& ops) { return json::array({}).patch(ops); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 17});
    // members of one large object, added and replaced by their keys
    auto keyed = [](size_t n) {
        json::builder ops;
        for (size_t i = 0; i < n; ++i) {
            ops.push_back(json::object({{"op", json("add")}, {"path", json(sgcl::string("/k" + std::to_string(i)))}, {"value", json(int64_t(i))}}));
        }
        for (size_t i = 0; i < n; i += 2) {
            ops.push_back(json::object({{"op", json("replace")}, {"path", json(sgcl::string("/k" + std::to_string(i)))}, {"value", json(true)}}));
        }
        return ops.build();
    };
    EXPECT_LINEAR(keyed, [](const json& ops) { return json::object({}).patch(ops); }, linearity::Options{.n = 5000, .max_n = size_t(1) << 17});
    // tests between the changes: compared with what is there, nothing made a
    // value again for them
    auto tested = [](size_t n) {
        json::builder ops;
        for (size_t i = 0; i < n; ++i) {
            ops.push_back(json::object({{"op", json("add")}, {"path", json("/-")}, {"value", json(int64_t(i))}}));
            if (i % 2 == 1) {
                ops.push_back(json::object({{"op", json("test")}, {"path", json("/1")}, {"value", json(int64_t(1))}}));
                ops.push_back(json::object({{"op", json("test")}, {"path", json("")}, {"value", json::array({})}}));
            }
        }
        return ops.build();
    };
    // the second test fails (the array is not empty): its error, at its place
    auto failed = json::array({}).patch(tested(2));
    ASSERT_FALSE(failed);
    EXPECT_EQ(failed.error().code(), errc::type_mismatch);
    EXPECT_EQ(failed.error().path(), sgcl::string("/3"));
    auto whole_tests = [](size_t n) {
        json::builder ops;
        for (size_t i = 0; i < n; ++i) {
            ops.push_back(json::object({{"op", json("add")}, {"path", json("/a/-")}, {"value", json(int64_t(i))}}));
            ops.push_back(json::object({{"op", json("test")}, {"path", json("/b")}, {"value", json::object({{"x", json(int64_t(1))}})}}));
            ops.push_back(json::object({{"op", json("test")}, {"path", json("/a/0")}, {"value", json(int64_t(0))}}));
        }
        return ops.build();
    };
    const json doc = j(R"({"a": [], "b": {"x": 1}})");
    auto passed = doc.patch(whole_tests(1000));
    ASSERT_TRUE(passed) << passed.error().message();
    EXPECT_EQ((*passed)["a"].size(), 1000u);
    EXPECT_LINEAR(whole_tests, [&](const json& ops) { return doc.patch(ops); }, linearity::Options{.n = 2000, .max_n = size_t(1) << 16});
    // a test of a container changed in place, against equal and unequal values
    const json base = j(R"({"o": {"k": [1, {"z": 2}]}, "n": 1})");
    const json same = j(R"([{"op": "add", "path": "/o/k/1/y", "value": 3}, {"op": "remove", "path": "/n"},
        {"op": "test", "path": "", "value": {"o": {"k": [1.0, {"y": 3, "z": 2}]}}},
        {"op": "test", "path": "/o/k", "value": [1, {"z": 2, "y": 3}]}])");
    auto ok = base.patch(same);
    ASSERT_TRUE(ok) << ok.error().message();
    for (const char* other : {R"({"o": {"k": [1, {"y": 3}]}})", R"({"o": {"k": [1, {"y": 3, "z": 2}, 3]}})", R"({"o": {"k": [1, {"y": 3, "z": 2}]}, "n": 1})",
                              R"({"o": {"k": [2, {"y": 3, "z": 2}]}})", R"({"o": {"k": {"0": 1}}})", R"([])"}) {
        const json bad = json::array({same[size_t(0)], same[size_t(1)], json::object({{"op", json("test")}, {"path", json("")}, {"value", j(other)}})});
        auto r = base.patch(bad);
        ASSERT_FALSE(r) << other;
        EXPECT_EQ(r.error().code(), errc::type_mismatch) << other;
    }
}

namespace {
    // Every place of a value as a JSON Pointer ("" the whole), keys without '~' or '/'
    void places_of(const json& v, const std::string& at, std::vector<std::string>& out) {
        out.push_back(at);
        if (v.is_array()) {
            for (size_t i = 0; i < v.size(); ++i) {
                places_of(v[i], at + "/" + std::to_string(i), out);
            }
        } else if (v.is_object()) {
            for (const auto& m : v.members()) {
                places_of(m.value, at + "/" + std::string(m.key.as_string_view()), out);
            }
        }
    }
}

// A patch of many operations on one document opened in place gives what
// the operations give one by one, each in a patch of its own: values, the
// order of members, the first operation that fails and its error, and what
// the operations before it made
TEST(TextRepairs, JsonPatchInPlaceAsOperationsOneByOne) {
    std::mt19937_64 rng(1602);
    auto pick = [&](size_t n) { return size_t(rng() % n); };
    const char* keys[] = {"a", "b", "c", "d", "e", "f", "g", "h"};
    auto value = [&]() -> json {
        switch (pick(5)) {
            case 0: return json(int64_t(pick(4)));
            case 1: return json(keys[pick(8)]);
            case 2: return json::object({{keys[pick(8)], json(int64_t(pick(3)))}});
            case 3: return json::array({json(int64_t(pick(3))), json(int64_t(pick(3)))});
            default: return json::object({});
        }
    };
    const json start = j(R"({"a":{"b":[1,2,{"c":3}],"d":"e"},"f":[[],{}],"g":0})");
    size_t failed_rounds = 0, operations = 0;
    for (int round = 0; round < 400; ++round) {
        json ref = start;
        sgcl::vector<json> ops;
        optional<size_t> fails_at;
        optional<errc> code;
        for (size_t i = 0; i < 40 && !fails_at; ++i) {
            std::vector<std::string> places, containers;
            places_of(ref, "", places);
            for (const auto& p : places) {
                const json c = *ref.at_path(sgcl::string(p));
                if (c.is_array() || c.is_object()) {
                    containers.push_back(p);
                }
            }
            // a place inside a container: a new key or an index (or "-")
            auto inside = [&]() -> std::string {
                if (containers.empty()) {
                    return std::string();   // the whole document
                }
                const std::string& p = containers[pick(containers.size())];
                const json c = *ref.at_path(sgcl::string(p));
                if (c.is_array()) {
                    const size_t k = pick(c.size() + 2);
                    return p + "/" + (k == c.size() + 1 ? std::string("-") : std::to_string(k));
                }
                return p + "/" + keys[pick(8)];
            };
            const std::string at = places[pick(places.size())];
            const json there = *ref.at_path(sgcl::string(at));
            json op;
            switch (pick(8)) {
                case 0:
                case 1:
                    op = json::object({{"op", json("add")}, {"path", json(sgcl::string(inside()))}, {"value", value()}});
                    break;
                case 2:
                    op = json::object({{"op", json("remove")}, {"path", json(sgcl::string(at))}});
                    break;
                case 3:
                    op = json::object({{"op", json("replace")}, {"path", json(sgcl::string(at))}, {"value", value()}});
                    break;
                case 4:
                case 5:
                    op = json::object({{"op", json(pick(2) ? "move" : "copy")}, {"from", json(sgcl::string(at))}, {"path", json(sgcl::string(inside()))}});
                    break;
                default:
                    // mostly the value there; now and then another, which fails
                    op = json::object({{"op", json("test")}, {"path", json(sgcl::string(at))}, {"value", pick(10) ? there : value()}});
                    break;
            }
            ops.push_back(op);
            auto one = ref.patch(json::array({op}));
            if (!one) {
                fails_at = i;
                code = one.error().code();
            } else {
                ref = *one;
                ++operations;
            }
        }
        auto whole = start.patch(json::array(ops));
        if (fails_at) {
            ++failed_rounds;
            ASSERT_FALSE(whole) << round << ": " << text_of(json::array(ops).to_string());
            EXPECT_EQ(whole.error().code(), *code) << round;
            EXPECT_EQ(whole.error().path(), sgcl::string("/" + std::to_string(*fails_at))) << round;
            // the operations before the one that failed, in one patch
            sgcl::vector<json> before;
            for (size_t i = 0; i < *fails_at; ++i) {
                before.push_back(ops[i]);
            }
            auto prefix = start.patch(json::array(before));
            ASSERT_TRUE(prefix) << round << ": " << prefix.error().message();
            ASSERT_EQ(text_of(prefix->to_string()), text_of(ref.to_string())) << round << ": " << text_of(json::array(before).to_string());
        } else {
            ASSERT_TRUE(whole) << round << ": " << whole.error().message() << " " << text_of(json::array(ops).to_string());
            ASSERT_EQ(text_of(whole->to_string()), text_of(ref.to_string())) << round << ": " << text_of(json::array(ops).to_string());
        }
    }
    EXPECT_GT(failed_rounds, 0u);
    EXPECT_GT(operations, 2000u);
}

TEST(TextRepairs, JsonDiffOfADeepPairInLinearTime) {
    // a chain of n objects over an array of 50·n elements, the last one
    // changed: each level compared its whole subtree before
    auto gen = [](size_t n) {
        json::builder a, b;
        for (size_t i = 0; i < 50 * n; ++i) {
            a.push_back(json(int64_t(i)));
            b.push_back(json(int64_t(i + 1 == 50 * n ? -1 : int64_t(i))));
        }
        json x = a.build(), y = b.build();
        for (size_t d = 0; d < n; ++d) {
            x = json::object({{"a", x}});
            y = json::object({{"a", y}});
        }
        return json::array({x, y});
    };
    const json small = gen(3);
    const json d = json::diff(small[size_t(0)], small[size_t(1)]);
    EXPECT_EQ(text_of(d.to_string()), R"([{"op":"replace","path":"/a/a/a/149","value":-1}])");
    EXPECT_EQ(*small[size_t(0)].patch(d), small[size_t(1)]);
    EXPECT_EQ(text_of(json::diff(small[size_t(0)], small[size_t(0)]).to_string()), "[]");
    EXPECT_LINEAR(gen, [](const json& p) { return json::diff(p[size_t(0)], p[size_t(1)]); }, linearity::Options{.n = 100, .max_n = 1600});
}

TEST(TextRepairs, JsonReaderKeysOfOpenObjectsAreBounded) {
    // one object of 200 000 keys that differ: what the duplicate check
    // keeps of them weighs against max_token_size
    std::string doc = "{";
    for (size_t i = 0; i < 200000; ++i) {
        doc += (i ? ",\"k" : "\"k") + std::to_string(i) + "\":0";
    }
    doc += "}";
    json::options o;
    o.max_token_size = size_t(1) << 20;
    json::reader r(make_tracked<dribble>(doc, size_t(1) << 16), o);
    size_t tokens = 0;
    while (r.next()) {
        ++tokens;
    }
    ASSERT_TRUE(r.last_error());
    EXPECT_EQ(r.last_error()->code(), errc::out_of_range);
    EXPECT_LT(tokens, 400000u);
    // a bound above them: to the end
    o.max_token_size = size_t(64) << 20;
    json::reader whole(make_tracked<dribble>(doc, size_t(1) << 16), o);
    while (whole.next()) {
    }
    EXPECT_FALSE(whole.last_error());
    // duplicates allowed: no keys kept, no bound on them
    o.max_token_size = size_t(1) << 20;
    o.allow_duplicate_keys = true;
    json::reader dup(make_tracked<dribble>(doc, size_t(1) << 16), o);
    while (dup.next()) {
    }
    EXPECT_FALSE(dup.last_error());
}

namespace {
    struct vnode;

    struct vleaf {
        int64_t v = 0;

        void describe(field_list& f) {
            f.add("v", v);
        }
    };

    struct vbranch {
        sgcl::vector<int64_t> pad;
        sgcl::map<string, string> meta;
        sgcl::tracked_ptr<vnode> child;

        void describe(field_list& f) {
            f.add("pad", pad);
            f.add("meta", meta);
            f.add("child", child);
        }
    };

    struct vnode {
        sgcl::variant<vleaf, vbranch> node;

        void describe(field_list& f) {
            f.add("node", node).tagged("type", {"leaf", "branch"});
        }
    };

    // A chain of `levels` branches over a leaf of 7, each branch with a pad
    // of `pad` numbers; the tag first, last, or (where) among the members
    enum class tag_at { first, last, middle };

    std::string chain(size_t levels, size_t pad, tag_at where) {
        std::string numbers;
        for (size_t i = 0; i < pad; ++i) {
            numbers += i ? ",1" : "1";
        }
        std::string t = R"({"node":{"v":7,"type":"leaf"}})";
        for (size_t d = 0; d < levels; ++d) {
            const std::string p = "\"pad\":[" + numbers + "]";
            const std::string c = "\"child\":" + t;
            const std::string m = R"("meta":{"type":"leaf","x":"y"})";
            switch (where) {
                case tag_at::first: t = "{\"node\":{\"type\":\"branch\"," + p + "," + m + "," + c + "}}"; break;
                case tag_at::last: t = "{\"node\":{" + p + "," + m + "," + c + ",\"type\":\"branch\"}}"; break;
                case tag_at::middle: t = "{\"node\":{" + c + ",\"type\":\"branch\"," + m + "," + p + "}}"; break;
            }
        }
        return t;
    }

    size_t levels_of(const vnode& n, int64_t& leaf) {
        const vnode* p = &n;
        size_t d = 0;
        while (p->node.index() == 1) {
            p = sgcl::get<vbranch>(p->node).child.get();
            ++d;
        }
        leaf = sgcl::get<vleaf>(p->node).v;
        return d;
    }
}

TEST(TextRepairs, JsonVariantsOfVariantsReadInOnePass) {
    // each level's scan for its tag went over the levels below it: depth
    // times the input, the tag first (the scan did not stop at it) or last
    for (tag_at where : {tag_at::first, tag_at::last, tag_at::middle}) {
        auto v = json::parse<vnode>(sgcl::string(chain(30, 5, where)));
        ASSERT_TRUE(v) << int(where) << ": " << v.error().message();
        int64_t leaf = 0;
        EXPECT_EQ(levels_of(*v, leaf), 30u);
        EXPECT_EQ(leaf, 7);
        // as the tree reads it
        auto tree = json::parse(sgcl::string(chain(30, 5, where))).value().as<vnode>();
        ASSERT_TRUE(tree);
        EXPECT_EQ(text_of(json::stringify(*v).value()), text_of(json::stringify(*tree).value()));
        auto gen = [where](size_t n) { return sgcl::string(chain(n, 2000, where)); };
        EXPECT_LINEAR(gen, [](const sgcl::string& s) { return json::parse<vnode>(s); }, linearity::Options{.n = 40, .max_n = 160});
    }
}

TEST(TextRepairs, JsonVariantsWithTheirTagsAnywhereReadAsTheTreeReadsThem) {
    // the tags of random levels first, last or between, the errors of a
    // level below one whose tag came last: as through the tree, with the
    // place of the text
    std::mt19937_64 rng(17);
    for (int round = 0; round < 200; ++round) {
        std::string t = R"({"node":{"v":)" + std::to_string(round) + R"(,"type":"leaf"}})";
        const size_t levels = 1 + rng() % 6;
        for (size_t d = 0; d < levels; ++d) {
            const std::string p = "\"pad\":[" + std::to_string(d) + "]";
            const std::string c = "\"child\":" + t;
            const std::string m = rng() % 2 ? R"("meta":{"type":"branch"})" : R"("meta":{})";
            const std::string g = R"("type":"branch")";
            const std::string parts[4] = {p, c, m, g};
            size_t order[4] = {0, 1, 2, 3};
            std::shuffle(order, order + 4, rng);
            t = "{\"node\":{" + parts[order[0]] + "," + parts[order[1]] + "," + parts[order[2]] + "," + parts[order[3]] + "}}";
        }
        auto v = json::parse<vnode>(sgcl::string(t));
        ASSERT_TRUE(v) << t << ": " << v.error().message();
        auto tree = json::parse(sgcl::string(t)).value().as<vnode>();
        ASSERT_TRUE(tree) << t;
        ASSERT_EQ(text_of(json::stringify(*v).value()), text_of(json::stringify(*tree).value())) << t;
        int64_t leaf = -1;
        EXPECT_EQ(levels_of(*v, leaf), levels);
        EXPECT_EQ(leaf, round);
    }
    // an error two levels down, below tags that came last: its path and its place
    const std::string bad = R"({"node":{"child":{"node":{"child":{"node":{"v":"x","type":"leaf"}},"type":"branch"}},"type":"branch"}})";
    auto e = json::parse<vnode>(sgcl::string(bad));
    ASSERT_FALSE(e);
    EXPECT_EQ(e.error().code(), errc::type_mismatch);
    EXPECT_EQ(e.error().path(), sgcl::string("/node/child/node/child/node/v"));
    EXPECT_EQ(e.error().offset(), uint64_t(bad.find("\"x\"")));
    // a tag of no alternative found below a late one
    const std::string none = R"({"node":{"child":{"node":{"type":"hexagon"}},"type":"branch"}})";
    auto h = json::parse<vnode>(sgcl::string(none));
    ASSERT_FALSE(h);
    EXPECT_EQ(h.error().code(), errc::type_mismatch);
    EXPECT_EQ(h.error().path(), sgcl::string("/node/child/node/type"));
    // a tag given twice: refused, first or last
    EXPECT_EQ(json::parse<vnode>(sgcl::string(R"({"node":{"v":1,"type":"leaf","type":"leaf"}})")).error().code(), errc::duplicate_key);
    EXPECT_EQ(json::parse<vnode>(sgcl::string(R"({"node":{"type":"leaf","v":1,"type":"leaf"}})")).error().code(), errc::duplicate_key);
}

TEST(TextRepairs, JsonVariantDuplicateTagsTheLastWins) {
    // with allow_duplicate_keys the last of a key wins, a variant's tag too,
    // as through the tree: an earlier tag, even one of no alternative, gives way
    json::options dup;
    dup.allow_duplicate_keys = true;
    for (const char* text : {R"({"node":{"type":"leaf","v":1,"type":"branch","pad":[2],"meta":{},"child":null}})",
                             R"({"node":{"type":"hexagon","pad":[2],"type":"branch"}})", R"({"node":{"type":5,"v":3,"type":"leaf"}})",
                             R"({"node":{"pad":[1],"child":{"node":{"type":"branch","v":1,"type":"leaf"}},"type":"leaf","type":"branch"}})",
                             R"({"node":{"child":{"node":{"v":4,"type":"branch","type":"leaf"}},"type":"branch"}})"}) {
        auto v = json::parse<vnode>(sgcl::string(text), dup);
        ASSERT_TRUE(v) << text << ": " << v.error().message();
        auto tree = json::parse(sgcl::string(text), dup).value().as<vnode>(dup);
        ASSERT_TRUE(tree) << text << ": " << tree.error().message();
        EXPECT_EQ(text_of(json::stringify(*v).value()), text_of(json::stringify(*tree).value())) << text;
    }
    auto branch = json::parse<vnode>(sgcl::string(R"({"node":{"type":"leaf","v":1,"type":"branch","pad":[2]}})"), dup);
    ASSERT_TRUE(branch);
    EXPECT_EQ(branch->node.index(), 1u);
    // the last of no alternative is still refused
    auto none = json::parse<vnode>(sgcl::string(R"({"node":{"type":"leaf","type":"hexagon"}})"), dup);
    ASSERT_FALSE(none);
    EXPECT_EQ(none.error().code(), errc::type_mismatch);
    EXPECT_EQ(none.error().path(), sgcl::string("/node/type"));
}

namespace {
    struct named_only {
        string name;

        void describe(field_list& f) {
            f.add("name", name);
        }
    };

    enum class level_p16b : int32_t { low, high };

    struct quoted_level {
        level_p16b lvl = level_p16b::high;

        void describe(field_list& f) {
            f.add("lvl", lvl).quoted();
        }
    };
}

TEST(TextRepairs, JsonEmptyKeyIsAnUnknownField) {
    json::options strict;
    strict.reject_unknown_fields = true;
    const sgcl::string text(R"({"": 1, "name": "x"})");
    auto r = json::parse<named_only>(text, strict);
    ASSERT_FALSE(r);
    EXPECT_EQ(r.error().code(), errc::unknown_field);
    EXPECT_EQ(r.error().path(), sgcl::string("/"));
    auto tree = json::parse(text).value().as<named_only>(strict);
    ASSERT_FALSE(tree);
    EXPECT_EQ(tree.error().code(), errc::unknown_field);
    EXPECT_EQ(tree.error().path(), sgcl::string("/"));
    // not refused unless asked
    EXPECT_TRUE(json::parse<named_only>(text));
    // a variant's tag is no unknown field; "" beside it is one
    EXPECT_TRUE(json::parse<vnode>(sgcl::string(R"({"node":{"type":"leaf","v":1}})"), strict));
    auto beside = json::parse<vnode>(sgcl::string(R"({"node":{"type":"leaf","v":1,"":2}})"), strict);
    ASSERT_FALSE(beside);
    EXPECT_EQ(beside.error().code(), errc::unknown_field);
    EXPECT_EQ(beside.error().path(), sgcl::string("/node/"));
    auto beside_tree = json::parse(sgcl::string(R"({"node":{"type":"leaf","v":1,"":2}})")).value().as<vnode>(strict);
    ASSERT_FALSE(beside_tree);
    EXPECT_EQ(beside_tree.error().code(), errc::unknown_field);
}

TEST(TextRepairs, JsonQuotedEnumWithoutNamesReadsBack) {
    auto text = json::stringify(quoted_level{});
    ASSERT_TRUE(text) << text.error().message();
    EXPECT_EQ(text->as_string_view(), R"({"lvl":"1"})");
    auto back = json::parse<quoted_level>(*text);
    ASSERT_TRUE(back) << back.error().message();
    EXPECT_EQ(back->lvl, level_p16b::high);
    auto tree = json::parse(*text).value().as<quoted_level>();
    ASSERT_TRUE(tree) << tree.error().message();
    EXPECT_EQ(tree->lvl, level_p16b::high);
    // a number unquoted is not what the field reads
    EXPECT_EQ(json::parse<quoted_level>(sgcl::string(R"({"lvl":1})")).error().code(), errc::type_mismatch);
    // its schema says so
    const json s = json_schema::of<quoted_level>();
    EXPECT_NE(text_of(s.to_string()).find(R"("lvl":{"type":"string")"), std::string::npos) << text_of(s.to_string());
    EXPECT_TRUE(json_schema::compile(s).value().valid(json::parse(*text).value()));
}
