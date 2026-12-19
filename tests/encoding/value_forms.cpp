//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// A value read through a view whose value form changes it (package 1565): an
// entry's own view of a number or a text "takes its place over that entry's
// values" (the page of mapper_view), and every writer of a format writes what
// the form's getter gives. Each case holds one writer under one view over one
// form against the same writer of the value the form would give, written by
// hand and through no view: writer(x, view) == writer(f(x), plain). The
// forms: a member, a library vector, a std vector and a std list, of a number
// (int32_t, ten times) and of a text (put in angle brackets). json::stringify
// applied every form on 0f1c59b08 (the reference); protobuf::to_json,
// protobuf::encode's packed numbers and avro::encode did not.
#include <tests/common/small_stack.h>
#include <tests/types.h>

#include <sgcl/core/collector.h>
#include <sgcl/core/deque.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/list.h>
#include <sgcl/core/map.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/hex.h>
#include <sgcl/encoding/json.h>
#include <sgcl/encoding/protobuf.h>
#include <src/core/detail/stack_guard.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <functional>
#include <limits>
#include <list>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <gtest/gtest.h>

using namespace sgcl;
using namespace sgcl::encoding;

namespace value_forms {
    // every form, in one record; the field numbers are protobuf's
    struct rec {
        int32_t n = 0;
        string s;
        vector<int32_t> lvn;
        vector<string> lvs;
        std::vector<int32_t> svn;
        std::vector<std::string> svs;
        std::list<int32_t> sln;
        std::list<std::string> sls;
    };

    int32_t tenfold(const int32_t& v) {
        return v * 10;
    }

    string bracket(const string& v) {
        return string("<" + v.str() + ">");
    }

    std::string bracket_std(const std::string& v) {
        return "<" + v + ">";
    }

    rec sample() {
        rec r;
        r.n = 3;
        r.s = "a";
        r.lvn = {1, 2, 3};
        r.lvs = {"b", "c"};
        r.svn = {4, 5};
        r.svs = {"d", "e"};
        r.sln = {6, 7, 8};
        r.sls = {"f", "g"};
        return r;
    }

    enum form : int {
        Member,       // n, s
        LibVector,    // lvn, lvs
        StdVector,    // svn, svs
        StdList,      // sln, sls
        Forms
    };

    // The record with the form applied by hand to the fields of one form,
    // number and text: what a writer through the view must write
    rec by_hand(const rec& x, form k) {
        rec r = x;
        switch (k) {
            case Member:
                r.n = tenfold(r.n);
                r.s = bracket(r.s);
                break;
            case LibVector:
                for (auto& e : r.lvn) {
                    e = tenfold(e);
                }
                for (auto& e : r.lvs) {
                    e = bracket(e);
                }
                break;
            case StdVector:
                for (auto& e : r.svn) {
                    e = tenfold(e);
                }
                for (auto& e : r.svs) {
                    e = bracket_std(e);
                }
                break;
            default:
                for (auto& e : r.sln) {
                    e = tenfold(e);
                }
                for (auto& e : r.sls) {
                    e = bracket_std(e);
                }
                break;
        }
        return r;
    }

    // The record's view: every entry numbered; the two entries of form k
    // through the forms' views (Forms: none)
    mapper_view<rec> view_of(int k) {
        const mapper_view<int32_t> ten(tenfold);
        const mapper_view<string> br(bracket);
        const mapper_view<std::string> brs(bracket_std);
        using V = mapper_view<rec>;
        auto nv = [&](int f) { return k == f; };
        auto sv = [&](int f) { return k == f; };
        // one table a form: the entries without a view are members
        return nv(Member) && sv(Member) ? V({{"n", &rec::n, ten, {.number = 1}}, {"s", &rec::s, br, {.number = 2}}, {"lvn", &rec::lvn, {.number = 3}},
                                             {"lvs", &rec::lvs, {.number = 4}}, {"svn", &rec::svn, {.number = 5}}, {"svs", &rec::svs, {.number = 6}},
                                             {"sln", &rec::sln, {.number = 7}}, {"sls", &rec::sls, {.number = 8}}})
             : nv(LibVector) && sv(LibVector) ? V({{"n", &rec::n, {.number = 1}}, {"s", &rec::s, {.number = 2}}, {"lvn", &rec::lvn, ten, {.number = 3}},
                                                    {"lvs", &rec::lvs, br, {.number = 4}}, {"svn", &rec::svn, {.number = 5}}, {"svs", &rec::svs, {.number = 6}},
                                                    {"sln", &rec::sln, {.number = 7}}, {"sls", &rec::sls, {.number = 8}}})
             : nv(StdVector) && sv(StdVector) ? V({{"n", &rec::n, {.number = 1}}, {"s", &rec::s, {.number = 2}}, {"lvn", &rec::lvn, {.number = 3}},
                                                    {"lvs", &rec::lvs, {.number = 4}}, {"svn", &rec::svn, ten, {.number = 5}}, {"svs", &rec::svs, brs, {.number = 6}},
                                                    {"sln", &rec::sln, {.number = 7}}, {"sls", &rec::sls, {.number = 8}}})
             : nv(StdList) && sv(StdList) ? V({{"n", &rec::n, {.number = 1}}, {"s", &rec::s, {.number = 2}}, {"lvn", &rec::lvn, {.number = 3}},
                                                {"lvs", &rec::lvs, {.number = 4}}, {"svn", &rec::svn, {.number = 5}}, {"svs", &rec::svs, {.number = 6}},
                                                {"sln", &rec::sln, ten, {.number = 7}}, {"sls", &rec::sls, brs, {.number = 8}}})
                                          : V({{"n", &rec::n, {.number = 1}}, {"s", &rec::s, {.number = 2}}, {"lvn", &rec::lvn, {.number = 3}},
                                               {"lvs", &rec::lvs, {.number = 4}}, {"svn", &rec::svn, {.number = 5}}, {"svs", &rec::svs, {.number = 6}},
                                               {"sln", &rec::sln, {.number = 7}}, {"sls", &rec::sls, {.number = 8}}});
    }

    void untenfold(int32_t& t, int32_t v) {
        t = v / 10;
    }

    void unbracket(string& t, const string& v) {
        t = v.size() >= 2 && v.str().front() == '<' && v.str().back() == '>' ? string(v.str().substr(1, v.size() - 2)) : v;
    }

    void unbracket_std(std::string& t, const std::string& v) {
        t = v.size() >= 2 && v.front() == '<' && v.back() == '>' ? v.substr(1, v.size() - 2) : v;
    }

    // The record's mapper: every entry written and read; the two entries of
    // form k through the forms' mappers, whose setters undo the getters
    mapper<rec> mapper_of(int k) {
        const mapper<int32_t> ten(untenfold, tenfold);
        const mapper<string> br(unbracket, bracket);
        const mapper<std::string> brs(unbracket_std, bracket_std);
        using M = mapper<rec>;
        if (k == Member) {
            return M({{"n", &rec::n, &rec::n, ten, {.number = 1}}, {"s", &rec::s, &rec::s, br, {.number = 2}}, {"lvn", &rec::lvn, &rec::lvn, {.number = 3}},
                      {"lvs", &rec::lvs, &rec::lvs, {.number = 4}}, {"svn", &rec::svn, &rec::svn, {.number = 5}}, {"svs", &rec::svs, &rec::svs, {.number = 6}},
                      {"sln", &rec::sln, &rec::sln, {.number = 7}}, {"sls", &rec::sls, &rec::sls, {.number = 8}}});
        }
        if (k == LibVector) {
            return M({{"n", &rec::n, &rec::n, {.number = 1}}, {"s", &rec::s, &rec::s, {.number = 2}}, {"lvn", &rec::lvn, &rec::lvn, ten, {.number = 3}},
                      {"lvs", &rec::lvs, &rec::lvs, br, {.number = 4}}, {"svn", &rec::svn, &rec::svn, {.number = 5}}, {"svs", &rec::svs, &rec::svs, {.number = 6}},
                      {"sln", &rec::sln, &rec::sln, {.number = 7}}, {"sls", &rec::sls, &rec::sls, {.number = 8}}});
        }
        if (k == StdVector) {
            return M({{"n", &rec::n, &rec::n, {.number = 1}}, {"s", &rec::s, &rec::s, {.number = 2}}, {"lvn", &rec::lvn, &rec::lvn, {.number = 3}},
                      {"lvs", &rec::lvs, &rec::lvs, {.number = 4}}, {"svn", &rec::svn, &rec::svn, ten, {.number = 5}}, {"svs", &rec::svs, &rec::svs, brs, {.number = 6}},
                      {"sln", &rec::sln, &rec::sln, {.number = 7}}, {"sls", &rec::sls, &rec::sls, {.number = 8}}});
        }
        if (k == StdList) {
            return M({{"n", &rec::n, &rec::n, {.number = 1}}, {"s", &rec::s, &rec::s, {.number = 2}}, {"lvn", &rec::lvn, &rec::lvn, {.number = 3}},
                      {"lvs", &rec::lvs, &rec::lvs, {.number = 4}}, {"svn", &rec::svn, &rec::svn, {.number = 5}}, {"svs", &rec::svs, &rec::svs, {.number = 6}},
                      {"sln", &rec::sln, &rec::sln, ten, {.number = 7}}, {"sls", &rec::sls, &rec::sls, brs, {.number = 8}}});
        }
        return M({{"n", &rec::n, &rec::n, {.number = 1}}, {"s", &rec::s, &rec::s, {.number = 2}}, {"lvn", &rec::lvn, &rec::lvn, {.number = 3}},
                  {"lvs", &rec::lvs, &rec::lvs, {.number = 4}}, {"svn", &rec::svn, &rec::svn, {.number = 5}}, {"svs", &rec::svs, &rec::svs, {.number = 6}},
                  {"sln", &rec::sln, &rec::sln, {.number = 7}}, {"sls", &rec::sls, &rec::sls, {.number = 8}}});
    }

    const char* form_name(int k) {
        static const char* const names[] = {"Member", "LibVector", "StdVector", "StdList"};
        return names[k];
    }

    std::string hex_of(const vector<byte>& b) {
        return encoding::hex::encode(span<const byte>(b.data(), b.size())).str();
    }
}

class ValueForms : public ::testing::TestWithParam<int> {};

// The reference: json::stringify applies the form in every form
TEST_P(ValueForms, Json) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const std::string got = json::stringify(x, view_of(k)).value().str();
    const std::string want = json::stringify(by_hand(x, k), view_of(Forms)).value().str();
    EXPECT_EQ(got, want) << form_name(k);
}

// protobuf::encode: the value form's numbers, packed, and texts
TEST_P(ValueForms, ProtobufEncode) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    EXPECT_EQ(hex_of(protobuf::encode(x, view_of(k))), hex_of(protobuf::encode(by_hand(x, k), view_of(Forms)))) << form_name(k);
}

// protobuf::to_json: what encode writes, in proto3's JSON
TEST_P(ValueForms, ProtobufToJson) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const std::string got = protobuf::to_json(x, view_of(k)).to_string().str();
    const std::string want = protobuf::to_json(by_hand(x, k), view_of(Forms)).to_string().str();
    EXPECT_EQ(got, want) << form_name(k);
}

// avro::encode by the schema of the view (the forms keep their types here)
TEST_P(ValueForms, AvroEncode) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const avro_schema s = avro_schema::of<rec>(view_of(k), "rec");
    const avro_schema plain = avro_schema::of<rec>(view_of(Forms), "rec");
    ASSERT_EQ(s.to_string().str(), plain.to_string().str());
    EXPECT_EQ(hex_of(avro::encode(x, s, view_of(k))), hex_of(avro::encode(by_hand(x, k), plain, view_of(Forms)))) << form_name(k);
}

INSTANTIATE_TEST_SUITE_P(Forms, ValueForms, ::testing::Range(0, int(value_forms::Forms)), [](const ::testing::TestParamInfo<int>& i) {
    return std::string(value_forms::form_name(i.param));
});

// The readers of the same formats under the mapper whose setters undo the
// forms: given what the writer writes of f(x) through no view, each gives x
class ReadValueForms : public ::testing::TestWithParam<int> {};

TEST_P(ReadValueForms, JsonParse) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const string text = json::stringify(by_hand(x, k), view_of(Forms)).value();
    auto back = json::parse(text, mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(json::stringify(*back, view_of(Forms)).value().str(), json::stringify(x, view_of(Forms)).value().str()) << form_name(k);
}

TEST_P(ReadValueForms, ProtobufDecode) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const vector<byte> wire = protobuf::encode(by_hand(x, k), view_of(Forms));
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(hex_of(protobuf::encode(*back, view_of(Forms))), hex_of(protobuf::encode(x, view_of(Forms)))) << form_name(k);
}

TEST_P(ReadValueForms, ProtobufFromJson) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const json j = protobuf::to_json(by_hand(x, k), view_of(Forms));
    auto back = protobuf::from_json(j, mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(protobuf::to_json(*back, view_of(Forms)).to_string().str(), protobuf::to_json(x, view_of(Forms)).to_string().str()) << form_name(k);
}

TEST_P(ReadValueForms, AvroDecode) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const avro_schema plain = avro_schema::of<rec>(view_of(Forms), "rec");
    const vector<byte> data = avro::encode(by_hand(x, k), plain, view_of(Forms));
    auto back = avro::decode(span<const byte>(data.data(), data.size()), plain, mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(hex_of(avro::encode(*back, plain, view_of(Forms))), hex_of(avro::encode(x, plain, view_of(Forms)))) << form_name(k);
}

INSTANTIATE_TEST_SUITE_P(Forms, ReadValueForms, ::testing::Range(0, int(value_forms::Forms)), [](const ::testing::TestParamInfo<int>& i) {
    return std::string(value_forms::form_name(i.param));
});

// read(write(x)) == x under one mapper whose setters undo its getters: the
// writer through the getters, the reader through the setters
class RoundValueForms : public ::testing::TestWithParam<int> {};

TEST_P(RoundValueForms, Protobuf) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const vector<byte> wire = protobuf::encode(x, mapper_of(k));
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(hex_of(protobuf::encode(*back, view_of(Forms))), hex_of(protobuf::encode(x, view_of(Forms)))) << form_name(k);
}

TEST_P(RoundValueForms, ProtobufJson) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    auto back = protobuf::from_json(protobuf::to_json(x, mapper_of(k)), mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(protobuf::to_json(*back, view_of(Forms)).to_string().str(), protobuf::to_json(x, view_of(Forms)).to_string().str()) << form_name(k);
}

// to_json and encode held together under one view: the JSON of what
// encode wrote, read back through no view, is to_json's under the view
TEST_P(RoundValueForms, ToJsonIsEncodesFieldByField) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const vector<byte> wire = protobuf::encode(x, view_of(k));
    auto plain = protobuf::decode(span<const byte>(wire.data(), wire.size()), mapper_of(Forms));
    ASSERT_TRUE(plain.has_value()) << plain.error().message();
    EXPECT_EQ(protobuf::to_json(x, view_of(k)).to_string().str(), protobuf::to_json(*plain, view_of(Forms)).to_string().str()) << form_name(k);
}

TEST_P(RoundValueForms, Avro) {
    using namespace value_forms;
    const form k = form(GetParam());
    const rec x = sample();
    const avro_schema s = avro_schema::of<rec>(mapper_of(k), "rec");
    const vector<byte> data = avro::encode(x, s, mapper_of(k));
    auto back = avro::decode(span<const byte>(data.data(), data.size()), s, mapper_of(k));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(hex_of(avro::encode(*back, s, view_of(Forms))), hex_of(avro::encode(x, s, view_of(Forms)))) << form_name(k);
}

INSTANTIATE_TEST_SUITE_P(Forms, RoundValueForms, ::testing::Range(0, int(value_forms::Forms)), [](const ::testing::TestParamInfo<int>& i) {
    return std::string(value_forms::form_name(i.param));
});

namespace value_forms {
    // one repeated field of numbers, in a library vector
    struct nums {
        vector<int32_t> v;
    };

    vector<byte> bytes_of(std::initializer_list<int> b) {
        vector<byte> out;
        for (int c : b) {
            out.push_back(byte(c));
        }
        return out;
    }

    std::string nums_text(const nums& n) {
        std::string s;
        for (int32_t e : n.v) {
            s += std::to_string(e) + ",";
        }
        return s;
    }
}

// The reader takes both spellings of a packable type under a form, as the
// wire format asks of a parser: packed (0a 03 0a 14 1e) and one occurrence an
// element (08 0a 08 14 08 1e), each element through the setter. On 0f1c59b08
// the setter was given the first element of the field alone (1,20,30)
TEST(ValueFormsPacked, TheReaderTakesBothSpellings) {
    using namespace value_forms;
    const mapper<int32_t> ten(untenfold, tenfold);
    const mapper<nums> m({{"v", &nums::v, &nums::v, ten, {.number = 1}}});
    for (const auto& wire : {bytes_of({0x0a, 0x03, 0x0a, 0x14, 0x1e}), bytes_of({0x08, 0x0a, 0x08, 0x14, 0x08, 0x1e})}) {
        auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), m);
        ASSERT_TRUE(back.has_value()) << back.error().message();
        EXPECT_EQ(nums_text(*back), "1,2,3,");
    }
    // a merge into elements there: the old ones written through the
    // getters and read again through the setters, the new ones after them
    nums held;
    held.v = {7, 8};
    const vector<byte> more = bytes_of({0x0a, 0x01, 0x1e});
    ASSERT_TRUE(protobuf::merge(held, span<const byte>(more.data(), more.size()), m).has_value());
    EXPECT_EQ(nums_text(held), "7,8,3,");
}

namespace value_forms {
    void from_text(int32_t& t, const string& v) {
        t = int32_t(std::atoi(v.str().c_str())) / 10;
    }

    string to_text(const int32_t& v) {
        return string(std::to_string(v * 10));
    }

    void from_double(int32_t& t, double v) {
        t = int32_t(v * 4);
    }

    double to_double(const int32_t& v) {
        return v / 4.0;
    }
}

// A form whose value type is a string over a packable type: the elements
// are strings, one LEN occurrence each, and the reader takes a LEN
// occurrence as one string, never as a packed record. On 0f1c59b08 encode
// packed the numbers as they lay (0a 03 01 02 03)
TEST(ValueFormsPacked, AStringFormOverANumberIsOneStringAnOccurrence) {
    using namespace value_forms;
    const mapper<int32_t> text(from_text, to_text);
    const mapper<nums> m({{"v", &nums::v, &nums::v, text, {.number = 1}}});
    nums x;
    x.v = {1, 2, 3};
    const vector<byte> wire = protobuf::encode(x, m);
    EXPECT_EQ(hex_of(wire), "0a0231300a0232300a023330");
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), m);
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(nums_text(*back), "1,2,3,");
    EXPECT_EQ(protobuf::to_json(x, m).to_string().str(), R"({"v":["10","20","30"]})");
}

// A form whose value type is a double: packed fixed64, read back by the
// form's type (0.25, 0.5, 0.75 as IEEE 754 doubles, little-endian)
TEST(ValueFormsPacked, ADoubleFormIsPackedFixed64) {
    using namespace value_forms;
    const mapper<int32_t> quarter(from_double, to_double);
    const mapper<nums> m({{"v", &nums::v, &nums::v, quarter, {.number = 1}}});
    nums x;
    x.v = {1, 2, 3};
    const vector<byte> wire = protobuf::encode(x, m);
    EXPECT_EQ(hex_of(wire), "0a18000000000000d03f000000000000e03f000000000000e83f");
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), m);
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(nums_text(*back), "1,2,3,");
}

// unpacked() keeps one occurrence an element under a form too
TEST(ValueFormsPacked, UnpackedStaysUnpacked) {
    using namespace value_forms;
    const mapper<int32_t> ten(untenfold, tenfold);
    const mapper<nums> m({{"v", &nums::v, &nums::v, ten, {.number = 1, .unpacked = true}}});
    nums x;
    x.v = {1, 2, 3};
    const vector<byte> wire = protobuf::encode(x, m);
    EXPECT_EQ(hex_of(wire), "080a0814081e");
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), m);
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(nums_text(*back), "1,2,3,");
}

namespace value_forms {
    struct texts {
        std::list<std::string> l;
    };

    void from_size(std::string& t, int64_t n) {
        t = std::string(size_t(n), 'x');
    }

    int64_t size_of(const std::string& s) {
        return int64_t(s.size());
    }
}

// A number form over a text in a list of std's: packed from the copies
TEST(ValueFormsPacked, ANumberFormOverATextIsPacked) {
    using namespace value_forms;
    const mapper<std::string> by_size(from_size, size_of);
    const mapper<texts> m({{"l", &texts::l, &texts::l, by_size, {.number = 1}}});
    texts x;
    x.l = {"x", "xx", "xxx"};
    const vector<byte> wire = protobuf::encode(x, m);
    EXPECT_EQ(hex_of(wire), "0a03010203");
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), m);
    ASSERT_TRUE(back.has_value()) << back.error().message();
    ASSERT_EQ(back->l.size(), 3u);
    EXPECT_EQ(back->l.back(), "xxx");
    EXPECT_EQ(protobuf::to_json(x, m).to_string().str(), R"({"l":["1","2","3"]})");
}

namespace value_forms {
    // maps whose values a form gives: a library hashed map, a sorted one,
    // a std map
    struct maps {
        map<string, int32_t> h;
        sorted_map<string, int32_t> s;
        std::map<std::string, int32_t> m;
    };

    mapper<maps> maps_mapper(bool viewed) {
        const mapper<int32_t> ten(untenfold, tenfold);
        if (!viewed) {
            return mapper<maps>({{"h", &maps::h, &maps::h, {.number = 1}}, {"s", &maps::s, &maps::s, {.number = 2}}, {"m", &maps::m, &maps::m, {.number = 3}}});
        }
        return mapper<maps>({{"h", &maps::h, &maps::h, ten, {.number = 1}}, {"s", &maps::s, &maps::s, ten, {.number = 2}}, {"m", &maps::m, &maps::m, ten, {.number = 3}}});
    }

    maps maps_sample(int scale) {
        maps x;
        for (int i = 1; i <= 3; ++i) {
            const std::string k = "k" + std::to_string(i);
            x.h[string(k)] = i * scale;
            x.s[string(k)] = i * scale;
            x.m[k] = i * scale;
        }
        return x;
    }
}

// A map's values through the form, every writer and reader of protobuf
TEST(ValueFormsMaps, ValuesThroughTheForm) {
    using namespace value_forms;
    const maps x = maps_sample(1);
    const maps tenfold_x = maps_sample(10);
    EXPECT_EQ(hex_of(protobuf::encode(x, maps_mapper(true))), hex_of(protobuf::encode(tenfold_x, maps_mapper(false))));
    EXPECT_EQ(protobuf::to_json(x, maps_mapper(true)).to_string().str(), protobuf::to_json(tenfold_x, maps_mapper(false)).to_string().str());
    EXPECT_EQ(json::stringify(x, maps_mapper(true)).value().str(), json::stringify(tenfold_x, maps_mapper(false)).value().str());
    const vector<byte> wire = protobuf::encode(tenfold_x, maps_mapper(false));
    auto back = protobuf::decode(span<const byte>(wire.data(), wire.size()), maps_mapper(true));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(hex_of(protobuf::encode(*back, maps_mapper(false))), hex_of(protobuf::encode(x, maps_mapper(false))));
    auto jback = protobuf::from_json(protobuf::to_json(tenfold_x, maps_mapper(false)), maps_mapper(true));
    ASSERT_TRUE(jback.has_value()) << jback.error().message();
    EXPECT_EQ(hex_of(protobuf::encode(*jback, maps_mapper(false))), hex_of(protobuf::encode(x, maps_mapper(false))));
    // avro: the map's values through the form, by the schema of the view
    const avro_schema s = avro_schema::of<maps>(maps_mapper(true), "maps");
    ASSERT_EQ(s.to_string().str(), avro_schema::of<maps>(maps_mapper(false), "maps").to_string().str());
    EXPECT_EQ(hex_of(avro::encode(x, s, maps_mapper(true))), hex_of(avro::encode(tenfold_x, s, maps_mapper(false))));
    const vector<byte> data = avro::encode(tenfold_x, s, maps_mapper(false));
    auto aback = avro::decode(span<const byte>(data.data(), data.size()), s, maps_mapper(true));
    ASSERT_TRUE(aback.has_value()) << aback.error().message();
    // compared by json::stringify, which writes a hashed map's keys sorted
    // (avro writes them in the map's own order, which the order of the
    // insertions decides)
    EXPECT_EQ(json::stringify(*aback, maps_mapper(false)).value().str(), json::stringify(x, maps_mapper(false)).value().str());
}

namespace value_forms {
    // a form that changes the type, a number written as its text: at an
    // entry, as an optional's inner type and under a list's items
    struct typed {
        int32_t n = 0;
        optional<int32_t> o;
        vector<int32_t> v;
    };

    // what the form gives, written by hand
    struct typed_text {
        string n;
        optional<string> o;
        vector<string> v;
    };

    mapper<typed> typed_mapper() {
        const mapper<int32_t> text(from_text, to_text);
        return mapper<typed>({{"n", &typed::n, &typed::n, text}, {"o", &typed::o, &typed::o, text}, {"v", &typed::v, &typed::v, text}});
    }

    mapper<typed_text> typed_text_mapper() {
        return mapper<typed_text>({{"n", &typed_text::n, &typed_text::n}, {"o", &typed_text::o, &typed_text::o}, {"v", &typed_text::v, &typed_text::v}});
    }

    typed typed_sample(bool with_optional) {
        typed x;
        x.n = 3;
        if (with_optional) {
            x.o = 4;
        }
        x.v = {1, 2};
        return x;
    }

    typed_text typed_by_hand(const typed& x) {
        typed_text t;
        t.n = to_text(x.n);
        if (x.o) {
            t.o = to_text(*x.o);
        }
        for (int32_t e : x.v) {
            t.v.push_back(to_text(e));
        }
        return t;
    }

    std::string typed_line(const typed& x) {
        return std::to_string(x.n) + "/" + (x.o ? std::to_string(*x.o) : std::string("-")) + "/" + std::to_string(x.v.size()) + ":" +
               (x.v.empty() ? std::string() : std::to_string(x.v.front()) + "," + std::to_string(x.v.back()));
    }
}

// avro_schema::of(view) is the schema of what avro::encode(value, view)
// writes: a getter's type at an entry, as an optional's inner type and under
// a list's items (the schema derived by hand from the getter's type, string);
// encode writes the getter's values, decode gives them to the setters, and
// json::stringify writes the same values
TEST(AvroValueForms, TheSchemaIsOfWhatTheGetterGives) {
    using namespace value_forms;
    const avro_schema s = avro_schema::of<typed>(typed_mapper(), "typed");
    const avro_schema want(string(R"({"type":"record","name":"typed","fields":[{"name":"n","type":"string"},)"
                                  R"({"name":"o","type":["null","string"]},{"name":"v","type":{"type":"array","items":"string"}}]})"));
    EXPECT_EQ(s.to_string().str(), want.to_string().str());
    EXPECT_EQ(s.fingerprint(), want.fingerprint());
    for (bool with_optional : {true, false}) {
        const typed x = typed_sample(with_optional);
        const typed_text t = typed_by_hand(x);
        const vector<byte> data = avro::encode(x, s, typed_mapper());
        EXPECT_EQ(hex_of(data), hex_of(avro::encode(t, want, typed_text_mapper())));
        auto back = avro::decode(span<const byte>(data.data(), data.size()), s, typed_mapper());
        ASSERT_TRUE(back.has_value()) << back.error().message();
        EXPECT_EQ(typed_line(*back), typed_line(x));
        EXPECT_EQ(json::stringify(x, typed_mapper()).value().str(), json::stringify(t, typed_text_mapper()).value().str());
    }
    // the getter's text where a schema has an int: the program's mistake
    const avro_schema ints(string(R"({"type":"record","name":"typed","fields":[{"name":"n","type":"int"},)"
                                  R"({"name":"o","type":["null","int"]},{"name":"v","type":{"type":"array","items":"int"}}]})"));
    EXPECT_THROW((void)avro::encode(typed_sample(true), ints, typed_mapper()), std::invalid_argument);
}

namespace value_forms {
    // a record whose view has no named entries: its value form alone, a
    // text ("12.34")
    struct money {
        int64_t cents = 0;
    };

    string money_text(const money& m) {
        return string(std::to_string(m.cents / 100) + "." + (m.cents % 100 < 10 ? "0" : "") + std::to_string(m.cents % 100));
    }

    void money_from(money& m, const string& t) {
        const std::string s = t.str();
        const size_t dot = s.find('.');
        m.cents = std::atoll(s.substr(0, dot).c_str()) * 100 + (dot == std::string::npos ? 0 : std::atoll(s.substr(dot + 1).c_str()));
    }

    struct priced {
        money price;
        vector<money> history;
    };

    mapper<priced> priced_mapper() {
        const mapper<money> form(money_from, money_text);
        return mapper<priced>({{"price", &priced::price, &priced::price, form}, {"history", &priced::history, &priced::history, form}});
    }
}

// A record whose view has no named entries is the form's type at its
// place, under a list's items and at the top (the call's name names nothing
// there: the schema is "string")
TEST(AvroValueForms, ARecordOfItsFormAloneIsTheFormsType) {
    using namespace value_forms;
    const avro_schema s = avro_schema::of<priced>(priced_mapper(), "priced");
    const avro_schema want(string(R"({"type":"record","name":"priced","fields":[{"name":"price","type":"string"},)"
                                  R"({"name":"history","type":{"type":"array","items":"string"}}]})"));
    EXPECT_EQ(s.to_string().str(), want.to_string().str());
    priced x;
    x.price.cents = 1234;
    x.history = {money{1205}, money{999}};
    const vector<byte> data = avro::encode(x, s, priced_mapper());
    // "12.34" (0a = 5 zigzag), an array of 2 (04): "12.05", "9.99" (08 = 4), its end (00)
    EXPECT_EQ(hex_of(data), "0a31322e3334040a31322e303508392e393900");
    auto back = avro::decode(span<const byte>(data.data(), data.size()), s, priced_mapper());
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(back->price.cents, 1234);
    ASSERT_EQ(back->history.size(), 2u);
    EXPECT_EQ(back->history[1].cents, 999);
    // at the top: the call's view
    const mapper<money> form(money_from, money_text);
    const avro_schema top = avro_schema::of<money>(form, "money");
    EXPECT_EQ(top.to_string().str(), "\"string\"");
    const vector<byte> one = avro::encode(x.price, top, form);
    EXPECT_EQ(hex_of(one), "0a31322e3334");
    auto again = avro::decode(span<const byte>(one.data(), one.size()), top, form);
    ASSERT_TRUE(again.has_value()) << again.error().message();
    EXPECT_EQ(again->cents, 1234);
    EXPECT_EQ(json::stringify(x.price, form).value().str(), "\"12.34\"");
}

namespace value_forms {
    // a form with a setter alone (from a text) over a number
    mapper<typed> setter_only_mapper() {
        const mapper<int32_t> only(from_text);
        return mapper<typed>({{"n", &typed::n, &typed::n, only}});
    }

    struct one_text {
        string n;
        void describe(field_list& f) {
            f.add("n", n);
        }
    };
}

// A setter alone: encode writes the type's own form and of() gives its own
// schema; decode fills the setter's type from the schema's, type_mismatch
// where the schema's type does not fill it; json::stringify and json::parse
// the reference, the same in each case
TEST(AvroValueForms, ASetterAloneWritesTheTypesOwnForm) {
    using namespace value_forms;
    const avro_schema s = avro_schema::of<typed>(setter_only_mapper(), "typed");
    EXPECT_EQ(s.to_string().str(), avro_schema(string(R"({"type":"record","name":"typed","fields":[{"name":"n","type":"int"}]})")).to_string().str());
    typed x;
    x.n = 3;
    const vector<byte> data = avro::encode(x, s, setter_only_mapper());
    EXPECT_EQ(hex_of(data), "06");
    EXPECT_EQ(json::stringify(x, setter_only_mapper()).value().str(), R"({"n":3})");
    // an int does not fill the setter's text
    auto refused = avro::decode(span<const byte>(data.data(), data.size()), s, setter_only_mapper());
    ASSERT_FALSE(refused.has_value());
    EXPECT_EQ(refused.error().code(), errc::type_mismatch);
    EXPECT_FALSE(json::parse(string(R"({"n":3})"), setter_only_mapper()).has_value());
    // a string does
    const avro_schema text = avro_schema::of<one_text>({}, "typed");
    one_text t;
    t.n = "30";
    const vector<byte> written = avro::encode(t, text);
    auto back = avro::decode(span<const byte>(written.data(), written.size()), text, setter_only_mapper());
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(back->n, 3);
    auto jback = json::parse(string(R"({"n":"30"})"), setter_only_mapper());
    ASSERT_TRUE(jback.has_value()) << jback.error().message();
    EXPECT_EQ(jback->n, 3);
}

namespace value_forms {
    // an entry's view of a record over a list's items: its named entries
    struct point {
        int32_t x = 0;
        int32_t y = 0;
    };

    struct shape {
        vector<point> points;
    };

    mapper<shape> shape_mapper() {
        const mapper<point> just_x({{"x", &point::x, &point::x}});
        return mapper<shape>({{"points", &shape::points, &shape::points, just_x}});
    }
}

// An entry's view of a record takes its place over the entry's values, the
// items of a list among them, as json::stringify writes them. On 0f1c59b08
// of() and encode gave the items no view (std::invalid_argument: a type with
// no view)
TEST(AvroValueForms, AnEntrysViewOfARecordOverAListsItems) {
    using namespace value_forms;
    const avro_schema s = avro_schema::of<shape>(shape_mapper(), "shape");
    EXPECT_EQ(s.to_string().str(), avro_schema(string(R"({"type":"record","name":"shape","fields":[{"name":"points","type":{"type":"array","items":)"
                                                      R"({"type":"record","name":"point","fields":[{"name":"x","type":"int"}]}}}]})"))
                                       .to_string()
                                       .str());
    shape x;
    x.points = {point{1, 2}, point{3, 4}};
    const vector<byte> data = avro::encode(x, s, shape_mapper());
    EXPECT_EQ(hex_of(data), "04020600");
    EXPECT_EQ(json::stringify(x, shape_mapper()).value().str(), R"({"points":[{"x":1},{"x":3}]})");
    auto back = avro::decode(span<const byte>(data.data(), data.size()), s, shape_mapper());
    ASSERT_TRUE(back.has_value()) << back.error().message();
    ASSERT_EQ(back->points.size(), 2u);
    EXPECT_EQ(back->points[1].x, 3);
    EXPECT_EQ(back->points[1].y, 0);
}

// A value form's getter that changes the container it is called for, at
// the first element and at the fourth (review of package 1565, D1, D1b).
// On f798ce56b avro::encode walked a vector's and a deque's numbers by
// their iteration with no step, and a library map's by its own iteration,
// as for elements that run no code of the program: the getter that grows
// the vector was given elements from the freed block, and one that erases
// its own entry of a library map lost entries silently or, of a sorted
// map, ended the program (signal 11); protobuf::merge into a std list or
// set ran the getter on its old elements inside std's own iteration
// (signal 11). Each case runs in a child process of its own
namespace value_forms {
    // plain data of the test's own
    struct change_t {
        int kind = 0;   // 0 std vector grows, 1 std deque grows, 2 library vector grows, 3 library map, 4 sorted map erases its entry; 5 std list, 6 std set erases its element
        void* c = nullptr;
        int32_t victim = 0;
        bool armed = false;
        bool fired = false;
        int getters = 0;
        int dead = 0;   // the getter given an element the container no longer holds where it was given
        const void* erased = nullptr;
    };
    change_t ch;

    struct changing {
        std::vector<int32_t> sv;
        std::deque<int32_t> sd;
        vector<int32_t> lv;
        map<string, int32_t> lm;
        sorted_map<string, int32_t> ls;
        std::list<int32_t> sl;
        std::set<int32_t> ss;
    };

    template<class M>
    void erase_entry_of(M& m, const int32_t& x) {
        string key;
        for (auto it = m.begin(); it != m.end(); ++it) {
            if (&it->second == &x) {
                key = it->first;
            }
        }
        ch.erased = &x;
        m.erase(key);
    }

    int32_t changing_getter(const int32_t& x) {
        ++ch.getters;
        if (ch.erased == &x) {
            ++ch.dead;
        }
        if (ch.kind == 0) {
            const auto& v = *static_cast<std::vector<int32_t>*>(ch.c);
            if (&x < v.data() || &x >= v.data() + v.size()) {
                ++ch.dead;   // outside the vector's block as it is now
            }
        } else if (ch.kind == 2) {
            const auto& v = *static_cast<vector<int32_t>*>(ch.c);
            if (&x < v.data() || &x >= v.data() + v.size()) {
                ++ch.dead;
            }
        }
        const int32_t r = x * 10;
        if (ch.armed && x == ch.victim) {
            ch.armed = false;
            ch.fired = true;
            const int32_t key = x;   // x may die below
            switch (ch.kind) {
                case 0:
                    for (int i = 0; i < 4096; ++i) {
                        static_cast<std::vector<int32_t>*>(ch.c)->push_back(1000 + i);
                    }
                    break;
                case 1:
                    for (int i = 0; i < 4096; ++i) {
                        static_cast<std::deque<int32_t>*>(ch.c)->push_back(1000 + i);
                    }
                    break;
                case 2:
                    for (int i = 0; i < 4096; ++i) {
                        static_cast<vector<int32_t>*>(ch.c)->push_back(1000 + i);
                    }
                    break;
                case 3: erase_entry_of(*static_cast<map<string, int32_t>*>(ch.c), x); break;
                case 4: erase_entry_of(*static_cast<sorted_map<string, int32_t>*>(ch.c), x); break;
                case 5: {
                    // the erased element's place in the container (the
                    // getter may be given a copy of it)
                    auto& l = *static_cast<std::list<int32_t>*>(ch.c);
                    for (const int32_t& e : l) {
                        if (e == key) {
                            ch.erased = &e;
                        }
                    }
                    l.remove(key);
                    break;
                }
                default: {
                    auto& t = *static_cast<std::set<int32_t>*>(ch.c);
                    ch.erased = &*t.find(key);
                    t.erase(key);
                    break;
                }
            }
            collector::force_collect(true);
            collector::force_collect(true);
        }
        return r;
    }

    void untenfold_into(int32_t& t, int32_t v) {
        t = v / 10;
    }

    mapper_view<changing> changing_view(int kind) {
        const mapper_view<int32_t> by(changing_getter);
        using V = mapper_view<changing>;
        switch (kind) {
            case 0: return V({{"sv", &changing::sv, by}});
            case 1: return V({{"sd", &changing::sd, by}});
            case 2: return V({{"lv", &changing::lv, by}});
            case 3: return V({{"lm", &changing::lm, by}});
            default: return V({{"ls", &changing::ls, by}});
        }
    }

    tracked_ptr<changing> changing_sample() {
        tracked_ptr<changing> b(make_tracked<changing>());
        for (int i = 0; i < 8; ++i) {
            b->sv.push_back(i + 1);
            b->sd.push_back(i + 1);
            b->lv.push_back(i + 1);
            b->lm[string(std::to_string(100 + i))] = i + 1;
            b->ls[string(std::to_string(100 + i))] = i + 1;
            b->sl.push_back(i + 1);
            b->ss.insert(i + 1);
        }
        b->sv.shrink_to_fit();
        return b;
    }

    // avro::encode under the getter. A vector's or a deque's (kinds 0 to
    // 2): exit 0 the walk refused with std::logic_error right after the
    // getter grew the container, no element given past it. A library map's
    // (3, 4), each entry's node held: exit 0 the walk's std::logic_error
    // right after the getter erased its own entry (the node asked after the
    // entry: package 1576; every entry written before, the victim's value
    // as it stood), no getter run past it. 1 an element given that the
    // container no longer held there; 2 the getter never fired; 3 written
    // on, no logic_error; 4 another failure; 5 a getter run after the
    // change
    int avro_changing_run(int kind, int victim) {
        tracked_ptr<changing> b = changing_sample();
        const auto v = changing_view(kind);
        ch = change_t{};
        ch.kind = kind;
        ch.c = kind == 0 ? static_cast<void*>(&b->sv) : kind == 1 ? static_cast<void*>(&b->sd) : kind == 2 ? static_cast<void*>(&b->lv)
             : kind == 3 ? static_cast<void*>(&b->lm) : static_cast<void*>(&b->ls);
        ch.victim = victim + 1;
        // of() reads the form's type from a value it makes, through the getter
        const avro_schema s = avro_schema::of<changing>(v, "changing");
        ch.getters = 0;
        ch.dead = 0;
        bool logic = false;
        bool other = false;
        std::string what;
        ch.armed = true;
        try {
            const vector<byte> data = avro::encode(*b, s, v);
            auto t = avro::to_json_text(span<const byte>(data.data(), data.size()), s);
            if (t) {
                what = std::string(t->as_string_view());   // written on: what, for the line below
            } else {
                other = true;
            }
        } catch (const std::logic_error& e) {
            logic = true;
            what = e.what();
        } catch (const std::exception& e) {
            other = true;
            what = e.what();
        }
        std::printf("AVRO kind %d victim %d: fired %d getters %d dead %d logic %d other %d %s\n", kind, victim, int(ch.fired), ch.getters, ch.dead, int(logic), int(other),
                    what.c_str());
        std::fflush(stdout);
        if (ch.dead) {
            return 1;
        }
        if (!ch.fired) {
            return 2;
        }
        if (other) {
            return 4;
        }
        if (!logic) {
            return 3;
        }
        // a vector's, a deque's and a sorted map's walk ends at the victim;
        // a hashed map's victim lies where its order puts it
        if (kind == 3) {
            return ch.getters >= 1 && ch.getters <= 8 ? 0 : 5;
        }
        return ch.getters == victim + 1 ? 0 : 5;
    }

    // protobuf::merge of the packed 100 (10 through the form) into a std
    // list (kind 5) or set (6) of 1..8 whose getter erases the victim while
    // the elements held before are written: exit 0 merged into 1..8 and 10
    // (protobuf's merge appends a repeated field's elements to those it held,
    // each read back through the setter), the getter run once an element held
    // before, none given dead; 1 dead; 2 never fired; 3 the merge failed or
    // threw; 4 other elements
    int merge_changing_run(int kind, int victim) {
        tracked_ptr<changing> b = changing_sample();
        const mapper<int32_t> by(untenfold_into, changing_getter);
        const mapper<changing> m = kind == 5 ? mapper<changing>({{"sl", &changing::sl, &changing::sl, by, {.number = 1}}})
                                             : mapper<changing>({{"ss", &changing::ss, &changing::ss, by, {.number = 1}}});
        ch = change_t{};
        ch.kind = kind;
        ch.c = kind == 5 ? static_cast<void*>(&b->sl) : static_cast<void*>(&b->ss);
        ch.victim = victim + 1;
        ch.armed = true;
        const std::vector<std::byte> more{std::byte(0x0a), std::byte(0x01), std::byte(0x64)};
        bool ok = false;
        std::string what;
        try {
            auto r = protobuf::merge(*b, span<const byte>(more.data(), more.size()), m);
            ok = r.has_value();
            if (!ok) {
                what = std::string(r.error().message().as_string_view());
            }
        } catch (const std::exception& e) {
            what = e.what();
        }
        std::vector<int32_t> got;
        if (kind == 5) {
            got.assign(b->sl.begin(), b->sl.end());
        } else {
            got.assign(b->ss.begin(), b->ss.end());
        }
        std::string text;
        for (int32_t x : got) {
            text += std::to_string(x) + ",";
        }
        std::printf("MERGE kind %d victim %d: fired %d getters %d dead %d ok %d %s got %s\n", kind, victim, int(ch.fired), ch.getters, ch.dead, int(ok), what.c_str(),
                    text.c_str());
        std::fflush(stdout);
        if (ch.dead) {
            return 1;
        }
        if (!ch.fired) {
            return 2;
        }
        if (!ok) {
            return 3;
        }
        if (text != "1,2,3,4,5,6,7,8,10," || ch.getters != 8) {
            return 4;
        }
        return 0;
    }
}

// avro::encode: a getter that grows a std vector, a std deque, a library
// vector (walked by index with a step) meets the walk's std::logic_error
// before anything is read past the change; one that erases its own entry of
// a library map or sorted map (each entry's node held) meets it too, the
// node asked after the entry (package 1576), nothing read after the erase,
// as the page of encode promises
TEST(AvroValueForms, AGetterThatChangesItsContainer) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    for (int kind = 0; kind <= 4; ++kind) {
        for (int victim : {0, 3}) {
            EXPECT_EXIT(std::_Exit(value_forms::avro_changing_run(kind, victim)), ::testing::ExitedWithCode(0), "") << "kind " << kind << " victim " << victim;
        }
    }
}

// protobuf::merge: the elements a std list or set held before are written
// through the form from copies, so a getter that erases one runs on no
// iterator of std's
TEST(ValueFormsPacked, MergeIntoAStdContainerWhoseGetterErases) {
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    for (int kind : {5, 6}) {
        for (int victim : {0, 3}) {
            EXPECT_EXIT(std::_Exit(value_forms::merge_changing_run(kind, victim)), ::testing::ExitedWithCode(0), "") << "kind " << kind << " victim " << victim;
        }
    }
}

namespace value_forms {
    // A merge whose old elements are read back and one of them refused
    // (DESIGN 1565, round 2): the field holds every old element, the error
    // is placed at the field's first occurrence in the input and says the
    // value refused is an old element. Plain state of the test, set before
    // each merge: the form's value its setter refuses
    int32_t refused_value = 0;
    int setter_calls = 0;   // the calls of the two setters below

    bool picky_untenfold(int32_t& t, int32_t v) {
        ++setter_calls;
        if (v == refused_value) {
            return false;
        }
        t = v / 10;
        return true;
    }

    bool picky_from_text(int32_t& t, const string& v) {
        ++setter_calls;
        const int32_t x = int32_t(std::atoi(v.str().c_str()));
        if (x == refused_value) {
            return false;
        }
        t = x / 10;
        return true;
    }

    struct olds {
        std::list<int32_t> l;
        std::vector<int32_t> v;
        vector<int32_t> lv;
    };

    std::string olds_text(const olds& o, int kind) {
        std::string s;
        auto add = [&](int32_t x) { s += std::to_string(x) + ","; };
        if (kind == 0) {
            for (int32_t x : o.l) add(x);
        } else if (kind == 1) {
            for (int32_t x : o.v) add(x);
        } else {
            for (int32_t x : o.lv) add(x);
        }
        return s;
    }

    // kind 0 a std list, 1 a std vector, 2 a library vector, each of 1..8,
    // its form the tenfold number (by: 0 a number, packed; 1 its decimal
    // text, an occurrence each)
    tracked_ptr<olds> olds_sample() {
        tracked_ptr<olds> o = make_tracked<olds>();
        for (int32_t i = 1; i <= 8; ++i) {
            o->l.push_back(i);
            o->v.push_back(i);
            o->lv.push_back(i);
        }
        return o;
    }

    mapper<olds> olds_mapper(int kind, int by) {
        const mapper<int32_t> number(picky_untenfold, tenfold);
        const mapper<int32_t> text(picky_from_text, to_text);
        const mapper<int32_t>& f = by == 0 ? number : text;
        switch (kind) {
            case 0: return mapper<olds>({{"l", &olds::l, &olds::l, f, {.number = 1}}});
            case 1: return mapper<olds>({{"v", &olds::v, &olds::v, f, {.number = 1}}});
            default: return mapper<olds>({{"lv", &olds::lv, &olds::lv, f, {.number = 1}}});
        }
    }

    // A word whose text is its number and whose from_text refuses the
    // number words_refused: the older case, a text type's own code
    int64_t words_refused = 0;

    struct word {
        int64_t id = 0;

        string to_text() const {
            return string(std::to_string(id));
        }

        static optional<word> from_text(const string& s) {
            const int64_t v = std::atoll(s.str().c_str());
            if (v == words_refused) {
                return nullopt;
            }
            return word{v};
        }
    };

    struct words {
        vector<word> w;

        void describe(field_list& f) {
            f.add("w", w).number(1);
        }
    };

    struct strs {
        std::vector<std::string> s;

        void describe(field_list& f) {
            f.add("s", s).number(1);
        }
    };

    // The input of every case: an unknown field 9 (varint 7) at offset 0,
    // then field 1 at offset 2: the packed 100 (10 through the form), or
    // the one occurrence "100"
    const std::vector<std::byte> packed_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x01), std::byte(0x64)};
    const std::vector<std::byte> text_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x03), std::byte('1'), std::byte('0'), std::byte('0')};
}

// A merge into {1..8} whose form's setter refuses the first, a middle and the
// last old element read back keeps 1..8 and fails at the field's first
// occurrence in the input (offset 2), its words naming the old element; on
// af9e947b8 the field held the old elements before the refused one and the
// error was placed at offset 0 of the old elements' own bytes
TEST(ValueFormsPacked, AMergeWhoseSetterRefusesAnOldElementKeepsThemAll) {
    using namespace value_forms;
    for (int by : {0, 1}) {
        for (int kind = 0; kind <= 2; ++kind) {
            for (int32_t victim : {1, 4, 8}) {
                tracked_ptr<olds> o = olds_sample();
                const mapper<olds> m = olds_mapper(kind, by);
                refused_value = victim * 10;
                const std::vector<std::byte>& more = by == 0 ? packed_more : text_more;
                auto r = protobuf::merge(*o, span<const byte>(more.data(), more.size()), m);
                refused_value = 0;
                const char* name = kind == 0 ? "l" : kind == 1 ? "v" : "lv";
                ASSERT_FALSE(r.has_value()) << "by " << by << " kind " << kind << " victim " << victim;
                EXPECT_EQ(r.error().code(), errc::invalid_value);
                EXPECT_EQ(r.error().offset(), 2u);
                EXPECT_EQ(std::string(r.error().message().as_string_view()),
                          "offset 2 /" + std::string(name) + ": old element " + std::to_string(victim) + " of the field, read back: the value was refused")
                    << "by " << by << " kind " << kind;
                EXPECT_EQ(olds_text(*o, kind), "1,2,3,4,5,6,7,8,") << "by " << by << " kind " << kind << " victim " << victim;
            }
        }
    }
}

// The same merges with nothing refused: 1..8 and 10, written as before
// (packed 10, 20, ..., 80, 100 through the form: 0a 09 0a 14 1e 28 32 3c 46
// 50 64; as text, one occurrence "10" ... "100" each)
TEST(ValueFormsPacked, AMergeWithNothingRefusedIsUnchanged) {
    using namespace value_forms;
    for (int by : {0, 1}) {
        for (int kind = 0; kind <= 2; ++kind) {
            tracked_ptr<olds> o = olds_sample();
            const mapper<olds> m = olds_mapper(kind, by);
            refused_value = 0;
            const std::vector<std::byte>& more = by == 0 ? packed_more : text_more;
            auto r = protobuf::merge(*o, span<const byte>(more.data(), more.size()), m);
            ASSERT_TRUE(r.has_value()) << r.error().message();
            EXPECT_EQ(olds_text(*o, kind), "1,2,3,4,5,6,7,8,10,");
            if (by == 0) {
                EXPECT_EQ(hex_of(protobuf::encode(*o, m)), "0a090a141e28323c465064") << "kind " << kind;
            } else {
                EXPECT_EQ(hex_of(protobuf::encode(*o, m)), "0a0231300a0232300a0233300a0234300a0235300a0236300a0237300a023830"
                                                           "0a03313030")
                    << "kind " << kind;
            }
        }
    }
}

namespace value_forms {
    // A double's form (R2-D2): the half kept, the double written; its setter
    // counted with the others
    bool unhalf(double& t, double v) {
        ++setter_calls;
        t = v / 2;
        return true;
    }

    double twice(const double& t) {
        return t * 2;
    }

    struct dbls {
        std::vector<double> d;
    };

    // an unknown field 9 (varint 7) at offset 0, then field 1 at offset 2:
    // the packed double 100.0 (0x4059000000000000, little-endian), 50
    // through the form
    const std::vector<std::byte> double_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x08), std::byte(0x00), std::byte(0x00),
                                             std::byte(0x00), std::byte(0x00), std::byte(0x00), std::byte(0x00), std::byte(0x59), std::byte(0x40)};

    // Messages merged with no view in force (R2-D1): records whose default
    // constructions are counted. Each element read in its place makes one;
    // a read-back apart makes one more an old element
    int made = 0;

    struct lite {
        int32_t id = 0;
        std::string name;
        std::string email;

        lite() {
            ++made;
        }

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("name", name).number(2);
            f.add("email", email).number(3);
        }
    };

    struct outer {
        int32_t id = 0;
        lite in;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("in", in).number(2);
        }
    };

    struct keyed {
        int32_t id = 0;
        std::map<int32_t, int32_t> nums;
        std::map<std::string, int32_t> names;

        keyed() {
            ++made;
        }

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("nums", nums).number(2);
            f.add("names", names).number(3);
        }
    };

    template<class E, class C>
    struct many {
        C l;

        void describe(field_list& f) {
            f.add("l", l).number(1);
        }
    };

    // the old elements: 8 of them, id 1..8, a name and an email each (a
    // nested lite's for outer, a key of each map for keyed); bad: the old
    // element (from 1) whose string is the byte 0xff, 0 none
    void fill(lite& e, int32_t i, int32_t bad) {
        e.id = i;
        e.name = i == bad ? std::string("\xff", 1) : "n" + std::to_string(i);
        e.email = "e" + std::to_string(i);
    }

    void fill(outer& e, int32_t i, int32_t bad) {
        e.id = i;
        fill(e.in, i, bad);
    }

    void fill(keyed& e, int32_t i, int32_t bad) {
        e.id = i;
        e.nums[i] = i * 2;
        e.names[i == bad ? std::string("\xff", 1) : "k" + std::to_string(i)] = i;
    }

    template<class M>
    tracked_ptr<M> sample(int32_t bad) {
        tracked_ptr<M> m = make_tracked<M>();
        for (int32_t i = 1; i <= 8; ++i) {
            typename decltype(m->l)::value_type e;
            fill(e, i, bad);
            m->l.push_back(e);
        }
        return m;
    }

    std::string said(const lite& e) {
        return std::to_string(e.id) + ":" + e.name + ":" + e.email;
    }

    std::string said(const outer& e) {
        return std::to_string(e.id) + "/" + said(e.in);
    }

    std::string said(const keyed& e) {
        std::string s = std::to_string(e.id);
        for (const auto& [k, v] : e.nums) {
            s += " " + std::to_string(k) + "=" + std::to_string(v);
        }
        for (const auto& [k, v] : e.names) {
            s += " " + k + "=" + std::to_string(v);
        }
        return s;
    }

    // an element of std's own type, which argument-dependent lookup does not
    // find here (round 4's vector inside a vector)
    std::string said(const std::vector<int32_t>& e);

    template<class C>
    std::string said_all(const C& l) {
        std::string s;
        for (const auto& e : l) {
            s += said(e) + ",";
        }
        return s;
    }

    // the new element after an unknown field 9 (varint 7) at offset 0, field
    // 1 at offset 2: lite{7, "z"} (08 07 12 01 7a), outer{7, {0, "z"}} (08 07
    // 12 03 12 01 7a), keyed{7} (08 07)
    const std::vector<std::byte> lite_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x05), std::byte(0x08),
                                           std::byte(0x07), std::byte(0x12), std::byte(0x01), std::byte('z')};
    const std::vector<std::byte> outer_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x07), std::byte(0x08), std::byte(0x07),
                                            std::byte(0x12), std::byte(0x03), std::byte(0x12), std::byte(0x01), std::byte('z')};
    const std::vector<std::byte> keyed_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x02), std::byte(0x08), std::byte(0x07)};

    template<class M>
    const std::vector<std::byte>& more_of() {
        using E = typename decltype(M::l)::value_type;
        if constexpr (std::is_same_v<E, lite>) {
            return lite_more;
        } else if constexpr (std::is_same_v<E, outer>) {
            return outer_more;
        } else {
            return keyed_more;
        }
    }

    // A merge of the new element into 8 old ones with no view in force, the
    // UTF-8 check on (the default) or off: the elements made, and the field
    template<class M>
    void merge_counted(bool check_utf8, const std::string& name) {
        {
            // the type's table made first (once a process, from a default
            // object of the type, which the count below must not see)
            tracked_ptr<M> warm = sample<M>(0);
            const std::vector<std::byte>& more = more_of<M>();
            ASSERT_TRUE(protobuf::merge(*warm, span<const byte>(more.data(), more.size())).has_value()) << name;
        }
        tracked_ptr<M> m = sample<M>(0);
        const std::string before = said_all(m->l);
        const std::vector<std::byte>& more = more_of<M>();
        protobuf::options o;
        o.check_utf8 = check_utf8;
        made = 0;
        auto r = protobuf::merge(*m, span<const byte>(more.data(), more.size()), o);
        ASSERT_TRUE(r.has_value()) << name << ": " << r.error().message();
        EXPECT_EQ(made, 9) << name << " check_utf8 " << check_utf8;
        ASSERT_EQ(m->l.size(), 9u) << name;
        EXPECT_EQ(said_all(m->l).substr(0, before.size()), before) << name;
    }

    // The same with old element bad's string not UTF-8: refused, every old
    // element kept, the error at the field's first occurrence naming it
    template<class M>
    void merge_refused(int32_t bad, const std::string& name) {
        tracked_ptr<M> m = sample<M>(bad);
        const std::string before = said_all(m->l);
        const std::vector<std::byte>& more = more_of<M>();
        auto r = protobuf::merge(*m, span<const byte>(more.data(), more.size()));
        ASSERT_FALSE(r.has_value()) << name << " " << bad;
        EXPECT_EQ(r.error().code(), errc::invalid_utf8) << name;
        EXPECT_EQ(r.error().offset(), 2u) << name;
        const std::string words(r.error().message().as_string_view());
        EXPECT_NE(words.find("old element " + std::to_string(bad) + " of the field, read back: "), std::string::npos) << name << ": " << words;
        EXPECT_EQ(said_all(m->l), before) << name << " " << bad;
    }
}

// How often a merge's setter runs (decode.md): an old element of an
// integer's form read back apart is taken from there, its setter run once (8
// old elements and the new one: 9 calls); one of a text form (a string's
// value, read by path 2) or of a double's is read again in its place, its
// setter run twice (8 + 8 + 1 = 17). An old std::string under the UTF-8
// check: checked once, merged whole
TEST(ValueFormsPacked, AMergeRunsTheSetterOfAnOldNumberOnce) {
    using namespace value_forms;
    for (int by : {0, 1}) {
        for (int kind = 0; kind <= 2; ++kind) {
            tracked_ptr<olds> o = olds_sample();
            const mapper<olds> m = olds_mapper(kind, by);
            refused_value = 0;
            setter_calls = 0;
            const std::vector<std::byte>& more = by == 0 ? packed_more : text_more;
            auto r = protobuf::merge(*o, span<const byte>(more.data(), more.size()), m);
            ASSERT_TRUE(r.has_value()) << r.error().message();
            EXPECT_EQ(setter_calls, by == 0 ? 9 : 17) << "by " << by << " kind " << kind;
            EXPECT_EQ(olds_text(*o, kind), "1,2,3,4,5,6,7,8,10,");
        }
    }
    strs x;
    x.s = {"a", "\xc3\xa9", "c"};
    auto r = protobuf::merge(x, span<const byte>(text_more.data(), text_more.size()));
    ASSERT_TRUE(r.has_value()) << r.error().message();
    ASSERT_EQ(x.s.size(), 4u);
    EXPECT_EQ(x.s[1], "\xc3\xa9");
    EXPECT_EQ(x.s[3], "100");
    // a double's form: read back apart, then read again in its place (a
    // signalling NaN would not come through a double unchanged), its setter
    // run twice for an old element: 8 + 8 + 1 = 17
    dbls d;
    for (int i = 1; i <= 8; ++i) {
        d.d.push_back(i);
    }
    const mapper<double> half(unhalf, twice);
    const mapper<dbls> dm({{"d", &dbls::d, &dbls::d, half, {.number = 1}}});
    setter_calls = 0;
    auto rd = protobuf::merge(d, span<const byte>(double_more.data(), double_more.size()), dm);
    ASSERT_TRUE(rd.has_value()) << rd.error().message();
    EXPECT_EQ(setter_calls, 17);
    ASSERT_EQ(d.d.size(), 9u);
    for (int i = 1; i <= 8; ++i) {
        EXPECT_EQ(d.d[size_t(i - 1)], double(i));
    }
    EXPECT_EQ(d.d[8], 50.0);
}

// A merge into a repeated field of messages with no view in force (R2-D1):
// with the UTF-8 check on or off, a record of numbers and strings, one
// holding it one level down, one holding maps of integer and string keys,
// in a vector, a deque and a list of the library (a std container holds no
// record): 9 elements made, one
// for each of the 8 old and the 1 new read in place, none read back apart
// (on 7dad45876 the 8 old ones were made a second time apart: 17)
TEST(ValueFormsPacked, AMergeOfMessagesWithNoViewReadsNoneBackApart) {
    using namespace value_forms;
    for (bool check : {true, false}) {
        merge_counted<many<lite, vector<lite>>>(check, "vector of lite");
        merge_counted<many<lite, deque<lite>>>(check, "deque of lite");
        merge_counted<many<lite, list<lite>>>(check, "list of lite");
        merge_counted<many<keyed, vector<keyed>>>(check, "vector of keyed");
        merge_counted<many<keyed, list<keyed>>>(check, "list of keyed");
    }
    // one level down: outer's lite counted (outer itself has no counter)
    for (bool check : {true, false}) {
        merge_counted<many<outer, vector<outer>>>(check, "vector of outer");
    }
}

// An old message holding a string that is not UTF-8 (the first, a middle,
// the last old element; a lite's name, a nested lite's, a map's key) still
// fails the merge, every old element kept byte for byte, the error at the
// field's first occurrence in the input naming the old element
TEST(ValueFormsPacked, AMergeWhoseOldMessageHoldsAStringNotUtf8KeepsThemAll) {
    using namespace value_forms;
    for (int32_t bad : {1, 4, 8}) {
        merge_refused<many<lite, vector<lite>>>(bad, "vector of lite");
        merge_refused<many<lite, deque<lite>>>(bad, "deque of lite");
        merge_refused<many<lite, list<lite>>>(bad, "list of lite");
        merge_refused<many<outer, vector<outer>>>(bad, "vector of outer");
        merge_refused<many<keyed, list<keyed>>>(bad, "list of keyed");
    }
}

// The old elements' strings not checked again when read (the writer found
// them UTF-8) leave the new ones checked: a new lite whose name is the byte
// 0xff after 8 valid old ones is refused at its own string (offset 6: the
// unknown field's 2 bytes, the field's tag and length, the id's 08 07), not
// as an old element
TEST(ValueFormsPacked, AMergeChecksTheNewMessagesStrings) {
    using namespace value_forms;
    const std::vector<std::byte> bad_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x05), std::byte(0x08),
                                          std::byte(0x07), std::byte(0x12), std::byte(0x01), std::byte(0xff)};
    tracked_ptr<many<lite, vector<lite>>> m = sample<many<lite, vector<lite>>>(0);
    auto r = protobuf::merge(*m, span<const byte>(bad_more.data(), bad_more.size()));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), errc::invalid_utf8);
    EXPECT_EQ(r.error().offset(), 6u);
    EXPECT_EQ(std::string(r.error().message().as_string_view()).find("old element"), std::string::npos) << r.error().message();
}

// The older case: a text type's from_text refusing an old element's text
// read back keeps every old element (on af9e947b8, and on the base before
// the package, the field held those before it)
TEST(ValueFormsPacked, AMergeWhoseFromTextRefusesAnOldElementKeepsThemAll) {
    using namespace value_forms;
    for (int64_t victim : {1, 4, 8}) {
        words x;
        for (int64_t i = 1; i <= 8; ++i) {
            x.w.push_back(word{i});
        }
        words_refused = victim;
        auto r = protobuf::merge(x, span<const byte>(text_more.data(), text_more.size()));
        words_refused = 0;
        ASSERT_FALSE(r.has_value()) << victim;
        EXPECT_EQ(r.error().offset(), 2u);
        const std::string said(r.error().message().as_string_view());
        EXPECT_NE(said.find("old element " + std::to_string(victim) + " of the field, read back: "), std::string::npos) << said;
        std::string got;
        for (const word& e : x.w) {
            got += std::to_string(e.id) + ",";
        }
        EXPECT_EQ(got, "1,2,3,4,5,6,7,8,") << victim;
    }
}

// A std::string the program set to bytes that are not UTF-8, read back under
// the UTF-8 check: the merge fails naming the old element and keeps them all
TEST(ValueFormsPacked, AMergeWhoseOldStringIsNotUtf8KeepsThemAll) {
    using namespace value_forms;
    strs x;
    x.s = {"a", std::string("\xff", 1), "c"};
    auto r = protobuf::merge(x, span<const byte>(text_more.data(), text_more.size()));
    ASSERT_FALSE(r.has_value());
    EXPECT_EQ(r.error().code(), errc::invalid_utf8);
    EXPECT_EQ(r.error().offset(), 2u);
    EXPECT_NE(std::string(r.error().message().as_string_view()).find("old element 2 of the field, read back: "), std::string::npos);
    ASSERT_EQ(x.s.size(), 3u);
    EXPECT_EQ(x.s[0], "a");
    EXPECT_EQ(x.s[1], std::string("\xff", 1));
    EXPECT_EQ(x.s[2], "c");
    // a string of 400 bytes (its length two bytes, the first 0x90 past
    // 0x80): the old elements' block is not UTF-8 as a whole, each string
    // told apart; all of UTF-8 merged, a third that is not refused by its
    // number
    std::string long_text;
    for (int i = 0; i < 200; ++i) {
        long_text += "\xc3\xa9";
    }
    strs y;
    y.s = {"a", long_text, "c"};
    auto ok = protobuf::merge(y, span<const byte>(text_more.data(), text_more.size()));
    ASSERT_TRUE(ok.has_value()) << ok.error().message();
    ASSERT_EQ(y.s.size(), 4u);
    EXPECT_EQ(y.s[1], long_text);
    EXPECT_EQ(y.s[3], "100");
    y.s = {"a", long_text, std::string("\xc3", 1)};
    auto bad = protobuf::merge(y, span<const byte>(text_more.data(), text_more.size()));
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error().code(), errc::invalid_utf8);
    EXPECT_EQ(bad.error().offset(), 2u);
    EXPECT_NE(std::string(bad.error().message().as_string_view()).find("old element 3 of the field, read back: "), std::string::npos);
    ASSERT_EQ(y.s.size(), 3u);
    EXPECT_EQ(y.s[1], long_text);
    EXPECT_EQ(y.s[2], std::string("\xc3", 1));
}

// --- Round 4 (the review of round 3: R3-D1, R3-O1) ---
//
// Every way the read in place of an old element can end without it, that the
// merge must know before the field is touched (DESIGN 1565, round 4): a
// message of an old element past max_depth, a record's kept unknown fields
// that do not read back as such, a shape protobuf has no wire form for, the
// program's own bytes, the net of the stack under containers of messages read
// by calls. Each refused merge keeps every old element as it was, its error
// at the field's first occurrence in the input (offset 2: each input starts
// with an unknown field 9, varint 7) naming the old element. And an
// enumeration of an unsigned type reads back as it was written (R3-O1), for
// every width and sign, flat, packed, as a map's value, inside a message and
// zigzagged, through to_json and from_json too.
namespace value_forms {
    // R3-O1: the enum the review met, an 8-bit unsigned type
    enum class hue : uint8_t {
        none = 0
    };

    std::string said(hue h) {
        return std::to_string(int(h));
    }

    struct colored {
        std::string name;
        hue h = hue::none;

        void describe(field_list& f) {
            f.add("name", name).number(1);
            f.add("h", h).number(2);
        }
    };

    struct plainc {
        int32_t id = 0;
        hue h = hue::none;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("h", h).number(2);
        }
    };

    // a message of numbers alone, one inside another
    struct innern {
        int32_t x = 0;

        void describe(field_list& f) {
            f.add("x", x).number(1);
        }
    };

    struct outern {
        int32_t id = 0;
        innern in;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("in", in).number(2);
        }
    };

    // a record keeping its unknown fields, which the program may set
    struct kept {
        int32_t id = 0;
        vector<byte> unknown;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.keep_unknown(unknown);
        }
    };

    // shapes protobuf has no wire form for, which encode writes and decode
    // refuses: a container inside an optional, a fixed array that is not
    // bytes
    struct shaped {
        int32_t id = 0;
        std::optional<std::vector<int32_t>> ov;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("ov", ov).number(2);
        }
    };

    struct arrayed {
        int32_t id = 0;
        std::array<int32_t, 2> a{};

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("a", a).number(2);
        }
    };

    // the program's own bytes: a block whose resize keeps at most short_keep
    // bytes (a test of its own, plain data)
    size_t short_keep = 16;

    struct short_block {
        using value_type = std::byte;
        using iterator = std::byte*;
        using const_iterator = const std::byte*;

        std::byte buf[16] = {};
        size_t n = 0;

        std::byte* begin() {
            return buf;
        }
        std::byte* end() {
            return buf + n;
        }
        const std::byte* begin() const {
            return buf;
        }
        const std::byte* end() const {
            return buf + n;
        }
        std::byte* data() {
            return buf;
        }
        const std::byte* data() const {
            return buf;
        }
        size_t size() const {
            return n;
        }
        void resize(size_t k) {
            n = k < short_keep ? k : short_keep;
        }
        void push_back(std::byte x) {
            if (n < 16) {
                buf[n++] = x;
            }
        }
        void clear() {
            n = 0;
        }
    };

    struct owned {
        int32_t id = 0;
        short_block b;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("b", b).number(2);
        }
    };

    // a message holding a vector of messages by value, read by calls
    struct holder {
        int32_t id = 0;
        vector<lite> in;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("in", in).number(2);
        }
    };

    std::string said(const colored& e) {
        return e.name + ":" + said(e.h);
    }

    std::string said(const plainc& e) {
        return std::to_string(e.id) + ":" + said(e.h);
    }

    std::string said(const outern& e) {
        return std::to_string(e.id) + "/" + std::to_string(e.in.x);
    }

    std::string said(const kept& e) {
        std::string s = std::to_string(e.id) + ":";
        for (byte b : e.unknown) {
            s += std::to_string(int(b)) + " ";
        }
        return s;
    }

    std::string said(const shaped& e) {
        std::string s = std::to_string(e.id) + ":";
        if (e.ov) {
            for (int32_t v : *e.ov) {
                s += std::to_string(v) + " ";
            }
        }
        return s;
    }

    std::string said(const arrayed& e) {
        return std::to_string(e.id) + ":" + std::to_string(e.a[0]) + " " + std::to_string(e.a[1]);
    }

    std::string said(const owned& e) {
        std::string s = std::to_string(e.id) + ":";
        for (size_t i = 0; i < e.b.n; ++i) {
            s += char(e.b.buf[i]);
        }
        return s;
    }

    std::string said(const holder& e) {
        std::string s = std::to_string(e.id) + "[";
        for (const lite& x : e.in) {
            s += said(x) + ";";
        }
        return s + "]";
    }

    std::string said(const std::vector<int32_t>& e) {
        std::string s = "{";
        for (int32_t v : e) {
            s += std::to_string(v) + " ";
        }
        return s + "}";
    }

    // the old elements, 8 of them, each filled by fill(e, i) for i 1..8
    template<class M, class F>
    tracked_ptr<M> eight(F fill) {
        tracked_ptr<M> m = make_tracked<M>();
        for (int32_t i = 1; i <= 8; ++i) {
            typename decltype(m->l)::value_type e{};
            fill(e, i);
            m->l.push_back(e);
        }
        return m;
    }

    // the inputs: the unknown field 9 (varint 7) at offset 0, then field 1
    // at offset 2 holding one new element: {id 7} (08 07) of a record whose
    // field 1 is an int32; colored{"n"} (0a 01 6e); the packed enum 5 (05)
    const std::vector<std::byte> id_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x02), std::byte(0x08), std::byte(0x07)};
    const std::vector<std::byte> colored_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x03),
                                              std::byte(0x0a), std::byte(0x01), std::byte('n')};
    const std::vector<std::byte> hue_more{std::byte(0x48), std::byte(0x07), std::byte(0x0a), std::byte(0x01), std::byte(0x05)};

    // A merge of more that is refused: every old element as it was, the
    // error's code, its place the field's first occurrence (2), its words
    // naming old element k
    template<class M>
    void refused_keeping(const tracked_ptr<M>& m, const std::vector<std::byte>& more, const protobuf::options& o, errc code, size_t k, const std::string& name) {
        const std::string before = said_all(m->l);
        auto r = protobuf::merge(*m, span<const byte>(more.data(), more.size()), o);
        ASSERT_FALSE(r.has_value()) << name;
        EXPECT_EQ(r.error().code(), code) << name << ": " << r.error().message();
        EXPECT_EQ(r.error().offset(), 2u) << name << ": " << r.error().message();
        const std::string words(r.error().message().as_string_view());
        EXPECT_NE(words.find("old element " + std::to_string(k) + " of the field, read back: "), std::string::npos) << name << ": " << words;
        EXPECT_EQ(said_all(m->l), before) << name;
    }

    // A merge of more that is taken: the 8 old elements as they were, then
    // the new one
    template<class M>
    void merged_keeping(const tracked_ptr<M>& m, const std::vector<std::byte>& more, const protobuf::options& o, const std::string& name) {
        const std::string before = said_all(m->l);
        auto r = protobuf::merge(*m, span<const byte>(more.data(), more.size()), o);
        ASSERT_TRUE(r.has_value()) << name << ": " << r.error().message();
        ASSERT_EQ(m->l.size(), 9u) << name;
        EXPECT_EQ(said_all(m->l).substr(0, before.size()), before) << name;
    }
}

// R3-D1, the review's first case: an old message holding a message, under
// max_depth 1 (the old element's message at depth 1, the one inside it at 2,
// past it), refused as old element 1 with every old element kept, in a
// vector, a deque and a list of the library, for a message holding strings
// (outer) and one of numbers alone (outern); max_depth 2 takes them. On
// 800538888 the field was left empty (outer) or cut (outern), the error at an
// offset of the old elements' own bytes
TEST(ValueFormsPacked, AMergeWhoseOldMessagePassesMaxDepthKeepsThemAll) {
    using namespace value_forms;
    protobuf::options shallow;
    shallow.max_depth = 1;
    protobuf::options enough;
    enough.max_depth = 2;
    refused_keeping(sample<many<outer, vector<outer>>>(0), outer_more, shallow, errc::depth_limit, 1, "vector of outer");
    refused_keeping(sample<many<outer, deque<outer>>>(0), outer_more, shallow, errc::depth_limit, 1, "deque of outer");
    refused_keeping(sample<many<outer, list<outer>>>(0), outer_more, shallow, errc::depth_limit, 1, "list of outer");
    auto numbers = [](outern& e, int32_t i) {
        e.id = i;
        e.in.x = i;
    };
    refused_keeping(eight<many<outern, vector<outern>>>(numbers), id_more, shallow, errc::depth_limit, 1, "vector of outern");
    refused_keeping(eight<many<outern, list<outern>>>(numbers), id_more, shallow, errc::depth_limit, 1, "list of outern");
    merged_keeping(sample<many<outer, vector<outer>>>(0), outer_more, enough, "vector of outer, max_depth 2");
    merged_keeping(eight<many<outern, vector<outern>>>(numbers), id_more, enough, "vector of outern, max_depth 2");
}

// R3-D1, the review's second case, and the flat enum field it names: an old
// element holding an enumeration of an unsigned 8-bit type at 200 reads back
// as it was written (R3-O1), so the merge takes the new element and keeps the
// old ones (a message of a string and the enum, one of numbers, the enum's
// own repeated field, packed). On 800538888 each was refused with 3 of 8 kept
TEST(ValueFormsPacked, AMergeWhoseOldElementHoldsAnUnsignedEnumKeepsThemAll) {
    using namespace value_forms;
    const protobuf::options o;
    auto c = [](colored& e, int32_t i) {
        e.name = "c" + std::to_string(i);
        e.h = i == 4 ? hue(200) : hue(i);
    };
    merged_keeping(eight<many<colored, vector<colored>>>(c), colored_more, o, "vector of colored");
    merged_keeping(eight<many<colored, deque<colored>>>(c), colored_more, o, "deque of colored");
    merged_keeping(eight<many<colored, list<colored>>>(c), colored_more, o, "list of colored");
    auto p = [](plainc& e, int32_t i) {
        e.id = i;
        e.h = i == 4 ? hue(200) : hue(i);
    };
    merged_keeping(eight<many<plainc, vector<plainc>>>(p), id_more, o, "vector of plainc");
    auto h = [](hue& e, int32_t i) {
        e = i == 4 ? hue(200) : i == 8 ? hue(255) : hue(i);
    };
    merged_keeping(eight<many<hue, vector<hue>>>(h), hue_more, o, "vector of hue");
    merged_keeping(eight<many<hue, std::vector<hue>>>(h), hue_more, o, "std vector of hue");
    merged_keeping(eight<many<hue, std::list<hue>>>(h), hue_more, o, "std list of hue");
}

// A record's kept unknown fields, which the program set, written as they are
// after its known fields and read back as unknown fields: old element 4's cut
// short (a tag with no varint, 10), with the number of a field it has and
// another wire type (0a 00: field 1 as bytes, where id is a varint), and
// groups nested past max_depth 2 (fields 3, 4, 5, 6 inside one another)
// refuse it, each as the reader refuses it, every old element kept. Kept
// fields that read back (field 9, varint 7; a group within the limit) are
// merged whole, each old element's unknown fields as they were
TEST(ValueFormsPacked, AMergeWhoseOldElementKeepsUnknownFieldsThatDoNotReadKeepsThemAll) {
    using namespace value_forms;
    auto with = [](std::vector<uint8_t> raw) {
        return [raw](kept& e, int32_t i) {
            e.id = i;
            if (i == 4) {
                for (uint8_t b : raw) {
                    e.unknown.push_back(byte(b));
                }
            }
        };
    };
    protobuf::options o;
    o.max_depth = 2;
    refused_keeping(eight<many<kept, vector<kept>>>(with({0x10})), id_more, o, errc::unexpected_end, 4, "cut short");
    refused_keeping(eight<many<kept, list<kept>>>(with({0x10})), id_more, o, errc::unexpected_end, 4, "cut short, list");
    refused_keeping(eight<many<kept, vector<kept>>>(with({0x0a, 0x00})), id_more, o, errc::type_mismatch, 4, "a field's number");
    refused_keeping(eight<many<kept, vector<kept>>>(with({0x1b, 0x23, 0x2b, 0x33, 0x34, 0x2c, 0x24, 0x1c})), id_more, o, errc::depth_limit, 4,
                    "groups past max_depth");
    merged_keeping(eight<many<kept, vector<kept>>>(with({0x48, 0x07})), id_more, o, "field 9");
    merged_keeping(eight<many<kept, vector<kept>>>(with({0x1b, 0x23, 0x24, 0x1c})), id_more, o, "a group within max_depth");
}

// Shapes protobuf has no form for, which the merge writes for its old
// elements alone and decode refuses: an old element holding a vector inside
// an optional (old element 4's), a vector inside a vector (each); a fixed
// array of int32 (each), which it reads back; and the program's own bytes whose resize keeps 2 of old element 4's 5. Each
// refused as the reader refuses it, every old element kept. On 800538888 the
// field was cut before the refused element
TEST(ValueFormsPacked, AMergeWhoseOldElementHasNoWireFormKeepsThemAll) {
    using namespace value_forms;
    const protobuf::options o;
    auto s = [](shaped& e, int32_t i) {
        e.id = i;
        if (i == 4) {
            e.ov = std::vector<int32_t>{1, 2};
        }
    };
    refused_keeping(eight<many<shaped, vector<shaped>>>(s), id_more, o, errc::type_mismatch, 4, "a vector inside an optional");
    auto a = [](arrayed& e, int32_t i) {
        e.id = i;
        e.a = {i, i};
    };
    merged_keeping(eight<many<arrayed, vector<arrayed>>>(a), id_more, o, "a fixed array");   // read since DESIGN 1653
    auto v = [](std::vector<int32_t>& e, int32_t i) {
        e = {i};
    };
    refused_keeping(eight<many<std::vector<int32_t>, vector<std::vector<int32_t>>>>(v), hue_more, o, errc::type_mismatch, 1, "a vector inside a vector");
    auto b = [](owned& e, int32_t i) {
        e.id = i;
        for (char ch : std::string(i == 4 ? "ABCDE" : "A")) {
            e.b.push_back(std::byte(ch));
        }
    };
    tracked_ptr<many<owned, vector<owned>>> m = eight<many<owned, vector<owned>>>(b);
    short_keep = 2;
    refused_keeping(m, id_more, o, errc::type_mismatch, 4, "the program's own bytes");
    short_keep = 16;
}

namespace value_forms {
    // f run where the stack left is at most left, by frames of this
    // function (256 bytes of locals each, kept until f returns)
    __attribute__((noinline)) void at_stack_left(size_t left, const std::function<void()>& f) {
        volatile char pad[256];
        pad[0] = 1;
        if (sgcl::detail::stack_left() > left + 512) {
            at_stack_left(left, f);
        } else {
            f();
        }
        pad[255] = pad[0];
    }
}

// The net of the stack left under an old element read in place: a message
// holding a vector of messages by value, whose elements are read by calls,
// each read under the net. A merge into 8 such messages run where the stack
// left is from the net's reserve to the reserve and 32 KB (steps of 512
// bytes): each either takes the new element (9) or is refused with
// depth_limit, every old element kept. On 800538888 the old elements' outer
// read passed the net and an inner one did not, the field cut there
TEST(ValueFormsPacked, AMergeNearTheStacksNetKeepsThemAll) {
    using namespace value_forms;
    int taken = 0;
    int refused = 0;
    int cut = 0;
    small_stack::on_stack([&] {
        for (size_t step = 0; step < 64; ++step) {
            at_stack_left(sgcl::detail::StackReserve + step * 512, [&] {
                tracked_ptr<many<holder, vector<holder>>> m = eight<many<holder, vector<holder>>>([](holder& e, int32_t i) {
                    e.id = i;
                    lite x;
                    fill(x, i, 0);
                    e.in.push_back(x);
                });
                const std::string before = said_all(m->l);
                auto r = protobuf::merge(*m, span<const byte>(id_more.data(), id_more.size()));
                if (r.has_value()) {
                    ++taken;
                    if (m->l.size() != 9 || said_all(m->l).substr(0, before.size()) != before) {
                        ++cut;
                    }
                } else {
                    ++refused;
                    if (r.error().code() != errc::depth_limit || said_all(m->l) != before) {
                        ++cut;
                    }
                }
            });
        }
    }, 1024 * 1024);
    std::printf("near the net: taken %d, refused %d, cut %d\n", taken, refused, cut);
    EXPECT_EQ(cut, 0);
    EXPECT_GT(taken, 0);
    EXPECT_GT(refused, 0);
}

namespace value_forms {
    // R3-O1: an enumeration of every width and sign, its type's extremes
    enum class e_u8 : uint8_t {};
    enum class e_i8 : int8_t {};
    enum class e_u16 : uint16_t {};
    enum class e_i16 : int16_t {};
    enum class e_u32 : uint32_t {};
    enum class e_i32 : int32_t {};
    enum class e_u64 : uint64_t {};
    enum class e_i64 : int64_t {};
    // plain enums: an unsigned underlying type (an enumerator past INT32_MAX)
    // and a signed one, each over its whole range
    enum plain_u {
        plain_u_zero = 0,
        plain_u_top = 0xFFFFFFFFu
    };
    enum plain_i {
        plain_i_low = -2147483647 - 1,
        plain_i_high = 2147483647
    };

    template<class E>
    struct enum_in {
        E e{};

        void describe(field_list& f) {
            f.add("e", e).number(1);
        }
    };

    template<class E>
    struct enum_all {
        E flat{};
        vector<E> packed;
        std::map<int32_t, E> mapped;
        enum_in<E> in;
        vector<enum_in<E>> ins;
        E zz{};
        vector<E> zzs;

        void describe(field_list& f) {
            f.add("flat", flat).number(1);
            f.add("packed", packed).number(2);
            f.add("mapped", mapped).number(3);
            f.add("in", in).number(4);
            f.add("ins", ins).number(5);
            f.add("zz", zz).number(6).zigzag();
            f.add("zzs", zzs).number(7).zigzag();
        }
    };

    // min, max, 0, 1, max - 1, half the range and the value under it, min + 1
    template<class E>
    std::vector<E> extremes() {
        using I = std::underlying_type_t<E>;
        const I lo = std::numeric_limits<I>::min();
        const I hi = std::numeric_limits<I>::max();
        return {E(lo), E(hi), E(I(0)), E(I(1)), E(I(hi - 1)), E(I(hi / 2)), E(I(hi / 2 + 1)), E(I(lo + 1))};
    }

    template<class E>
    std::string said_enum(E e) {
        using I = std::underlying_type_t<E>;
        if constexpr (std::is_signed_v<I>) {
            return std::to_string(int64_t(I(e)));
        } else {
            return std::to_string(uint64_t(I(e)));
        }
    }

    template<class E>
    std::string said_all_enum(const enum_all<E>& x) {
        std::string s = said_enum(x.flat) + "|" + said_enum(x.zz) + "|" + said_enum(x.in.e) + "|";
        for (E e : x.packed) {
            s += said_enum(e) + ",";
        }
        s += "|";
        for (const auto& [k, e] : x.mapped) {
            s += std::to_string(k) + "=" + said_enum(e) + ",";
        }
        s += "|";
        for (const enum_in<E>& e : x.ins) {
            s += said_enum(e.e) + ",";
        }
        s += "|";
        for (E e : x.zzs) {
            s += said_enum(e) + ",";
        }
        return s;
    }

    // each extreme flat, packed, as a map's value, inside a message, in a
    // repeated message and zigzagged: decode(encode(x)) and
    // from_json(to_json(x)) give x
    template<class E>
    void enum_round(const char* name) {
        const std::vector<E> values = extremes<E>();
        for (size_t k = 0; k < values.size(); ++k) {
            enum_all<E> x;
            x.flat = values[k];
            x.zz = values[k];
            x.in.e = values[k];
            for (size_t i = 0; i < values.size(); ++i) {
                x.packed.push_back(values[i]);
                x.mapped[int32_t(i)] = values[i];
                x.ins.push_back(enum_in<E>{values[i]});
                x.zzs.push_back(values[i]);
            }
            const std::string want = said_all_enum(x);
            const vector<byte> w = protobuf::encode(x);
            auto back = protobuf::decode<enum_all<E>>(span<const byte>(w.data(), w.size()));
            ASSERT_TRUE(back.has_value()) << name << " " << k << ": " << back.error().message();
            EXPECT_EQ(said_all_enum(*back), want) << name;
            auto from = protobuf::from_json<enum_all<E>>(protobuf::to_json(x));
            ASSERT_TRUE(from.has_value()) << name << " " << k << ": " << from.error().message();
            EXPECT_EQ(said_all_enum(*from), want) << name;
        }
    }

    // the flat field of an enum read from the varint v (field 1)
    template<class E>
    std::optional<std::string> enum_of_varint(uint64_t v) {
        std::vector<std::byte> in{std::byte(0x08)};
        do {
            in.push_back(std::byte(uint8_t(v & 0x7F) | (v >= 0x80 ? 0x80 : 0)));
            v >>= 7;
        } while (v);
        auto r = protobuf::decode<enum_in<E>>(span<const byte>(in.data(), in.size()));
        if (!r.has_value()) {
            EXPECT_EQ(r.error().code(), errc::out_of_range) << r.error().message();
            return std::nullopt;
        }
        return said_enum(r->e);
    }
}

// R3-O1: an enumeration of every underlying type, 8 to 64 bits, signed and
// unsigned, and a plain enum of each sign, reads back as it was written at its
// type's extremes: flat, packed, as a map's value, inside a message, in a
// repeated message, zigzagged; to_json and from_json alike (a 64-bit
// unsigned type's value past INT64_MAX written as the unsigned number it is).
// On 800538888 an unsigned type's value at or past half its range was written
// and refused by decode (out_of_range), and to_json wrote a 64-bit one as a
// negative number from_json refused
TEST(ValueFormsPacked, AnEnumOfEveryTypeReadsBackAsWritten) {
    using namespace value_forms;
    enum_round<e_u8>("uint8");
    enum_round<e_i8>("int8");
    enum_round<e_u16>("uint16");
    enum_round<e_i16>("int16");
    enum_round<e_u32>("uint32");
    enum_round<e_i32>("int32");
    enum_round<e_u64>("uint64");
    enum_round<e_i64>("int64");
    enum_round<plain_u>("plain unsigned");
    enum_round<plain_i>("plain signed");
}

// What the wire holds and an unsigned enum's type cannot stays refused
// (out_of_range): 456 (c8 03) and -1 as protobuf writes a negative int32 (ten
// bytes) for an 8-bit type, 2^32 + 2^31 for a 32-bit one; 200 reads as 200,
// and 300 as 44, the low 8 bits as an int8 enum's 300 reads (protobuf's
// truncation to the type's width, as before)
TEST(ValueFormsPacked, AnUnsignedEnumRefusesWhatItsTypeCannotHold) {
    using namespace value_forms;
    EXPECT_EQ(enum_of_varint<e_u8>(200), std::optional<std::string>("200"));
    EXPECT_EQ(enum_of_varint<e_u8>(255), std::optional<std::string>("255"));
    EXPECT_EQ(enum_of_varint<e_u8>(456), std::nullopt);
    EXPECT_EQ(enum_of_varint<e_u8>(UINT64_MAX), std::nullopt);
    EXPECT_EQ(enum_of_varint<e_u8>(300), std::optional<std::string>("44"));
    EXPECT_EQ(enum_of_varint<e_i8>(300), std::optional<std::string>("44"));
    EXPECT_EQ(enum_of_varint<e_u16>(65535), std::optional<std::string>("65535"));
    EXPECT_EQ(enum_of_varint<e_u16>(UINT64_MAX), std::nullopt);
    EXPECT_EQ(enum_of_varint<e_u32>(4294967295u), std::optional<std::string>("4294967295"));
    EXPECT_EQ(enum_of_varint<e_u32>((uint64_t(1) << 32) + (uint64_t(1) << 31)), std::nullopt);
    EXPECT_EQ(enum_of_varint<e_u64>(UINT64_MAX), std::optional<std::string>("18446744073709551615"));
}

namespace value_forms {
    // fixed() on an enum: an integer's option, which an enum's varint takes
    // no notice of (its tag says varint)
    struct fixed_hue {
        int32_t id = 0;
        hue h = hue::none;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("h", h).number(2).fixed();
        }
    };

    // a number past 2^29 - 1, which the reader refuses
    struct far_number {
        int32_t id = 0;
        int32_t far = 0;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("far", far).number(536870912);
        }
    };

    // a number two fields share, of two wire types
    struct shared_number {
        int32_t id = 0;
        std::string s;
        int32_t t = 0;

        void describe(field_list& f) {
            f.add("id", id).number(1);
            f.add("s", s).number(2);
            f.add("t", t).number(2);
        }
    };

    std::string said(const fixed_hue& e) {
        return std::to_string(e.id) + ":" + said(e.h);
    }

    std::string said(const far_number& e) {
        return std::to_string(e.id) + ":" + std::to_string(e.far);
    }

    std::string said(const shared_number& e) {
        return std::to_string(e.id) + ":" + e.s + ":" + std::to_string(e.t);
    }
}

// An enum marked fixed() is written as the varint its tag says (08 01 10 c8
// 01 for {1, 200}) and read back; a merge of messages holding one keeps
// them all. On 800538888 it was written as a varint's tag and four bytes,
// which decode read as another value and a field cut short
TEST(ValueFormsPacked, AnEnumMarkedFixedIsAVarint) {
    using namespace value_forms;
    fixed_hue x;
    x.id = 1;
    x.h = hue(200);
    const vector<byte> w = protobuf::encode(x);
    const std::vector<uint8_t> want{0x08, 0x01, 0x10, 0xc8, 0x01};
    ASSERT_EQ(w.size(), want.size());
    for (size_t i = 0; i < want.size(); ++i) {
        EXPECT_EQ(uint8_t(w[i]), want[i]) << i;
    }
    auto back = protobuf::decode<fixed_hue>(span<const byte>(w.data(), w.size()));
    ASSERT_TRUE(back.has_value()) << back.error().message();
    EXPECT_EQ(said(*back), "1:200");
    auto f = [](fixed_hue& e, int32_t i) {
        e.id = i;
        e.h = hue(uint8_t(i * 30));
    };
    merged_keeping(eight<many<fixed_hue, vector<fixed_hue>>>(f), id_more, protobuf::options{}, "vector of fixed_hue");
}

// A description's numbers the reader refuses or confuses: a field number past
// 2^29 - 1 (syntax) and one two fields of two wire types share (the reader
// reads both into the first: type_mismatch). The merge knows before the
// field is touched and keeps every old element. On 800538888 the field was
// cut at the first old element
TEST(ValueFormsPacked, AMergeWhoseOldElementsNumbersTheReaderRefusesKeepsThemAll) {
    using namespace value_forms;
    const protobuf::options o;
    auto far = [](far_number& e, int32_t i) {
        e.id = i;
        e.far = i;
    };
    refused_keeping(eight<many<far_number, vector<far_number>>>(far), id_more, o, errc::syntax, 1, "a number past 2^29 - 1");
    auto shared = [](shared_number& e, int32_t i) {
        e.id = i;
        e.s = "s";
        e.t = i;
    };
    refused_keeping(eight<many<shared_number, vector<shared_number>>>(shared), id_more, o, errc::type_mismatch, 1, "a number two fields share");
}
